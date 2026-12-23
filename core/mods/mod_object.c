/* core/mods/mod_object.c - the stamp, the soundness test and the placement
 * of a mod's compiled object. See mod_object.h. */

#include "mod_object.h"
#include "openpete_atomic_file.h"
#include "openpete_log.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __linux__
#include <elf.h>
#endif

/** @brief Return a regular file's size, or -1 when there is none. */
static long long file_size(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (long long)st.st_size;
}

void openpete_mod_stamp_read(const char* path, openpete_mod_stamp_t* out) {
    char text[160];
    out->key[0] = '\0';
    out->size = -1;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    const size_t got = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[got] = '\0';
    const size_t key_len = strcspn(text, "\r\n");
    snprintf(out->key, sizeof out->key, "%.*s", (int)(key_len < 64 ? key_len : 64), text);
    long long size;
    if (sscanf(text + key_len, " object" MOD_DL_EXT " %lld", &size) == 1 && size > 0)
        out->size = size;
}

int openpete_mod_stamp_write(const char* path, const char* key, long long size) {
    char text[160];
    int n = snprintf(text, sizeof text, "%.64s\n", key);
    if (size >= 0)
        n += snprintf(text + n, sizeof text - (size_t)n, "object" MOD_DL_EXT " %lld\n", size);
    return op_atomic_write_file(path, text, (size_t)n);
}

#ifdef __linux__
/* An offset or a length past this is garbage; no object is this large. */
#define ELF_EXTENT_MAX (1ll << 40)

/** @brief Return the file size a 64-bit ELF object's loaded segments need.
 *
 * @param f The object, open for reading at any position.
 * @return The end of the last segment in the file; 0 when the file has no
 *         ELF header or its program headers cannot be read; -1 for an ELF
 *         class this does not read, which is left to dlopen. */
static long long elf_extent(FILE* f) {
    Elf64_Ehdr eh;
    if (fseek(f, 0, SEEK_SET) != 0 || fread(&eh, sizeof eh, 1, f) != 1 ||
        memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0)
        return 0;
    if (eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_phentsize != sizeof(Elf64_Phdr)) return -1;
    if (fseek(f, (long)eh.e_phoff, SEEK_SET) != 0) return 0;
    long long end = 0;
    for (unsigned i = 0; i < eh.e_phnum; i++) {
        Elf64_Phdr ph;
        if (fread(&ph, sizeof ph, 1, f) != 1) return 0;
        if (ph.p_type != PT_LOAD) continue;
        if (ph.p_offset > ELF_EXTENT_MAX || ph.p_filesz > ELF_EXTENT_MAX) return ELF_EXTENT_MAX;
        const long long seg = (long long)ph.p_offset + (long long)ph.p_filesz;
        if (seg > end) end = seg;
    }
    return end;
}
#endif

int openpete_mod_object_damaged(const char* path, char* why, size_t cap) {
    const long long size = file_size(path);
    if (size <= 0) {
        snprintf(why, cap, "%s", size < 0 ? "the file is missing" : "the file is empty");
        return 1;
    }
#ifdef __linux__
    FILE* f = fopen(path, "rb");
    if (!f) return 0; /* unreadable: dlopen names the cause */
    const long long need = elf_extent(f);
    fclose(f);
    if (need == 0) {
        snprintf(why, cap, "its ELF headers are missing or cut short (%lld bytes)", size);
        return 1;
    }
    if (need > size) {
        snprintf(why, cap, "it is cut short (%lld bytes of at least %lld)", size, need);
        return 1;
    }
#endif
    return 0;
}

openpete_mod_object_state_t openpete_mod_object_state(const char* id, const char* object,
                                                      const char* stamp, const char* key) {
    openpete_mod_stamp_t s;
    openpete_mod_stamp_read(stamp, &s);
    const long long size = file_size(object);
    if (size < 0 || strcmp(s.key, key) != 0) return MOD_OBJECT_STALE;
    if (s.size == size) return MOD_OBJECT_CURRENT;
    char why[128];
    if (s.size > 0)
        snprintf(why, sizeof why, "it holds %lld bytes, its build wrote %lld", size, s.size);
    else if (!openpete_mod_object_damaged(object, why, sizeof why))
        return MOD_OBJECT_UNPROVEN;
    OPL_WARN_F("mods", "%s: %s is damaged: %s - treated as not built", id, object, why);
    return MOD_OBJECT_STALE;
}

int openpete_mod_object_publish(const char* built, const char* object,
                                const char* stamp, const char* key) {
    const long long size = file_size(built);
    openpete_mod_stamp_t old;
    openpete_mod_stamp_read(stamp, &old);
    if (strcmp(old.key, key) != 0) (void)remove(stamp);
    const int rc = size > 0 ? op_atomic_copy_file(built, object) : -1;
    (void)remove(built);
    if (rc != 0) return -1;
    if (openpete_mod_stamp_write(stamp, key, size) != 0)
        OPL_WARN_F("mods", "%s: no stamp written; the next boot compiles again", object);
    return 0;
}
