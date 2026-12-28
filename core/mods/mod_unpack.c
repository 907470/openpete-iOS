/* core/mods/mod_unpack.c - the unpacked tree of a zip mod: its check against
 * the archive, the extraction and the swap. See mod_unpack.h. */

#include "mod_unpack.h"
#include "mod_object.h" /* a shipped object's own check */
#include "../host/sha256.h"
#include "miniz.h"
#include "openpete_atomic_file.h"
#include "openpete_log.h"
#include "openpete_paths.h" /* openpete_paths_is_link */

#include <dirent.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define mod_mkdir(p) _mkdir(p)
#else
#include <unistd.h>
#define mod_mkdir(p) mkdir((p), 0755)
#endif

#define MOD_PATH_MAX 1024

/** @brief Return a regular file's size, or -1 when there is none. */
static long long file_size(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (long long)st.st_size;
}

/** @brief Report whether a path names a file or a directory. */
static int path_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

/** @brief Remove a directory tree (or a file) at path, depth first, removing each link itself without following it.
 *
 * A link (a symbolic link, or a junction on Windows; openpete_paths_is_link)
 * is removed as an entry and never entered, so a link in the tree to a
 * directory outside it leaves that directory's contents alone. Entries that
 * cannot be removed (a DLL the process holds on Windows) are left, and the
 * removal of their parents then fails.
 * @param path The tree's root.
 * @return 0 when nothing remains at path, -1 otherwise. */
static int mod_rmtree(const char* path) {
    if (openpete_paths_is_link(path)) {
        if (remove(path) == 0) return 0;
#ifdef _WIN32
        return _rmdir(path) == 0 ? 0 : -1; /* a directory link or junction */
#else
        return -1;
#endif
    }
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return remove(path) == 0 ? 0 : -1;
    DIR* d = opendir(path);
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[MOD_PATH_MAX];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            (void)mod_rmtree(child);
        }
        closedir(d);
    }
#ifdef _WIN32
    return _rmdir(path) == 0 ? 0 : -1;
#else
    return rmdir(path) == 0 ? 0 : -1;
#endif
}

/** @brief Find the single top-level directory that wraps every entry of a zip with no root-level mod.toml.
 *
 * @param zip The open archive.
 * @param wrap Receives the wrapper with its trailing '/', or "".
 * @param cap Capacity of wrap.
 * @return The wrapper's length, 0 when the archive has none. */
static size_t zip_wrapper_prefix(mz_zip_archive* zip, char* wrap, size_t cap) {
    size_t wrap_len = 0;
    int root_toml = 0, single = 1;
    wrap[0] = '\0';
    mz_uint n = mz_zip_reader_get_num_files(zip);
    for (mz_uint i = 0; i < n && single; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(zip, i, &st)) { single = 0; break; }
        if (strcmp(st.m_filename, "mod.toml") == 0) root_toml = 1;
        const char* slash = strchr(st.m_filename, '/');
        if (!slash) { single = 0; break; } /* root-level file */
        size_t len = (size_t)(slash - st.m_filename) + 1;
        if (wrap_len == 0) {
            if (len >= cap) { single = 0; break; }
            memcpy(wrap, st.m_filename, len);
            wrap[len] = '\0';
            wrap_len = len;
        } else if (len != wrap_len || memcmp(wrap, st.m_filename, len) != 0) {
            single = 0;
        }
    }
    return (root_toml || !single) ? 0 : wrap_len;
}

/* What an archive may hold: more would fill the disk before anything of it is
 * refused. Images and sounds hardly shrink in a zip, so a large pack stands
 * under the ratio however large it is. */
#define ZIP_ENTRIES_MAX 100000u
#define ZIP_TOTAL_MAX   ((mz_uint64)8 << 30)
#define ZIP_RATIO_MAX   20u

/** @brief Hold an archive's own figures against the bounds before a byte is written.
 * @param zip The open archive.
 * @param id Mod id, for log lines.
 * @return 1 when it may be extracted, else 0 (logged). */
static int zip_within_bounds(mz_zip_archive* zip, const char* id) {
    const mz_uint n = mz_zip_reader_get_num_files(zip);
    if (n > ZIP_ENTRIES_MAX) {
        OPL_ERROR_F("mods", "%s.zip: holds %u entries, over the bound of %u - skipped", id, n, ZIP_ENTRIES_MAX);
        return 0;
    }
    const mz_uint64 packed = zip->m_archive_size;
    const mz_uint64 most = packed > ZIP_TOTAL_MAX / ZIP_RATIO_MAX ? packed * ZIP_RATIO_MAX : ZIP_TOTAL_MAX;
    mz_uint64 total = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(zip, i, &st)) return 0;
        if (st.m_uncomp_size > most - total) {
            OPL_ERROR_F("mods", "%s.zip: unpacks to more than %llu GiB, %u times its size - skipped", id,
                        (unsigned long long)(ZIP_TOTAL_MAX >> 30), ZIP_RATIO_MAX);
            return 0;
        }
        total += st.m_uncomp_size;
    }
    return 1;
}

/** @brief Extract every entry of a zip into dest, with the wrapper prefix stripped from each path.
 *
 * An entry path that is absolute or contains ".." aborts the extraction.
 * Intermediate directories are made as needed (zips may omit them).
 * @param zip The open archive.
 * @param dest Destination directory, existing.
 * @param wrap_len Length of the wrapper prefix to strip, 0 for none.
 * @param id Mod id, for log lines.
 * @param files Receives the number of files written.
 * @return 1 when every entry extracted, 0 otherwise. */
static int zip_extract_all(mz_zip_archive* zip, const char* dest, size_t wrap_len,
                           const char* id, int* files) {
    mz_uint n = mz_zip_reader_get_num_files(zip);
    *files = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(zip, i, &st)) return 0;
        if (st.m_filename[0] == '/' || strstr(st.m_filename, "..")) {
            OPL_ERROR_F("mods", "%s.zip: unsafe entry path \"%s\" - "
                        "skipped archive", id, st.m_filename);
            return 0;
        }
        const char* rel = st.m_filename + wrap_len;
        if (!*rel) continue; /* the wrapper directory entry itself */
        char out[MOD_PATH_MAX * 2];
        snprintf(out, sizeof out, "%s/%s", dest, rel);
        if (mz_zip_reader_is_file_a_directory(zip, i)) {
            mod_mkdir(out);
            continue;
        }
        for (char* p = out + strlen(dest) + 1; *p; p++) {
            if (*p != '/') continue;
            *p = '\0';
            mod_mkdir(out);
            *p = '/';
        }
        if (!mz_zip_reader_extract_to_file(zip, i, out, 0)) {
            OPL_ERROR_F("mods", "%s.zip: extract failed for \"%s\"", id,
                        st.m_filename);
            return 0;
        }
        (*files)++;
    }
    return 1;
}

/** @brief SHA-256 of a file as hex.
 *
 * @param path The file.
 * @param hex Receives the digest.
 * @return 0, or -1 when the file does not open. */
static int file_sha_hex(const char* path, char hex[65]) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    uint8_t buf[4096], digest[32];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) openpete_sha256_update(&hc, buf, got);
    fclose(f);
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, hex);
    return 0;
}

/* The player's state in an unpacked zip mod's tree: the data directory
 * api->data_dir returns (`<mod dir>/data`) and the config.toml the Mods
 * tab writes. A changed zip replaces the tree; these two move into the new
 * tree first, so data_dir keeps its path and its contents. */
#define ZIP_KEEP_DATA "data"
#define ZIP_KEEP_ZIPDATA ".zip-data"

/** @brief Move every entry of the zip's own data directory that the player's lacks into the player's, then remove the rest.
 *
 * @param staging The staged tree, holding the player's data/ and the zip's under ZIP_KEEP_ZIPDATA. */
static void zip_merge_data(const char* staging) {
    char zd[MOD_PATH_MAX + 16], ud[MOD_PATH_MAX + 16];
    snprintf(zd, sizeof zd, "%s/" ZIP_KEEP_ZIPDATA, staging);
    snprintf(ud, sizeof ud, "%s/" ZIP_KEEP_DATA, staging);
    DIR* d = opendir(zd);
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char from[MOD_PATH_MAX * 2], to[MOD_PATH_MAX * 2];
            snprintf(from, sizeof from, "%s/%s", zd, e->d_name);
            snprintf(to, sizeof to, "%s/%s", ud, e->d_name);
            if (!path_exists(to)) (void)rename(from, to);
        }
        closedir(d);
    }
    (void)mod_rmtree(zd);
}

/** @brief Move the player's data directory and edited config.toml from the unpacked tree into the staged one.
 *
 * data/ moves whole (one rename); entries the zip ships under data/ that
 * the player's lacks join it. config.toml is copied over the zip's when the
 * player changed it: when its hash differs from the shipped copy's the
 * stamp recorded, or the stamp records none (an older stamp). An empty one
 * is not carried: it says nothing a player wrote.
 * @param dest The unpacked tree.
 * @param staging The staged tree.
 * @param shipped_cfg The stamp's hash of the config.toml the previous zip shipped, "-" for none, "" when unrecorded.
 * @param id The mod id, for log lines.
 * @return 1 when data/ moved (zip_return_data puts it back if the swap fails), 0 when there was none, -1 when it could not move. */
static int zip_carry_player_state(const char* dest, const char* staging, const char* shipped_cfg,
                                  const char* id) {
    char ucfg[MOD_PATH_MAX + 16], scfg[MOD_PATH_MAX + 16], hex[65];
    snprintf(ucfg, sizeof ucfg, "%s/config.toml", dest);
    snprintf(scfg, sizeof scfg, "%s/config.toml", staging);
    if (file_size(ucfg) > 0 && file_sha_hex(ucfg, hex) == 0 && (!shipped_cfg[0] || strcmp(hex, shipped_cfg) != 0)) {
        if (op_atomic_copy_file(ucfg, scfg) != 0) {
            OPL_ERROR_F("mods", "%s.zip: cannot carry the player's config.toml into the new tree", id);
            return -1;
        }
        OPL_INFO_F("mods", "%s.zip: kept the player's config.toml", id);
    }
    char udata[MOD_PATH_MAX + 16], sdata[MOD_PATH_MAX + 16], zdata[MOD_PATH_MAX + 16];
    snprintf(udata, sizeof udata, "%s/" ZIP_KEEP_DATA, dest);
    snprintf(sdata, sizeof sdata, "%s/" ZIP_KEEP_DATA, staging);
    snprintf(zdata, sizeof zdata, "%s/" ZIP_KEEP_ZIPDATA, staging);
    if (!path_exists(udata)) return 0;
    const int zip_has = path_exists(sdata);
    if (zip_has && rename(sdata, zdata) != 0) return -1;
    if (rename(udata, sdata) != 0) {
        OPL_ERROR_F("mods", "%s.zip: cannot move the player's data directory %s: %s", id, udata,
                    strerror(errno));
        if (zip_has) (void)rename(zdata, sdata);
        return -1;
    }
    if (zip_has) zip_merge_data(staging);
    OPL_INFO_F("mods", "%s.zip: kept the player's data directory", id);
    return 1;
}

/** @brief Put the player's data directory back into the unpacked tree after a failed swap.
 *
 * @param dest The unpacked tree, still the previous one.
 * @param staging The staged tree holding the player's data/. */
static void zip_return_data(const char* dest, const char* staging) {
    char udata[MOD_PATH_MAX + 16], sdata[MOD_PATH_MAX + 16];
    snprintf(udata, sizeof udata, "%s/" ZIP_KEEP_DATA, dest);
    snprintf(sdata, sizeof sdata, "%s/" ZIP_KEEP_DATA, staging);
    if (rename(sdata, udata) != 0)
        OPL_ERROR_F("mods", "cannot return the player's data directory to %s: %s (it is at %s)", udata,
                    strerror(errno), sdata);
}

/* The stamp's last line, written once the tree's files matched the archive's
 * checksums at a start late enough to have read them from the device. */
#define ZIP_STAMP_CHECKED "checked"
/* Seconds from the stamp to a check that counts. The unpack flushes nothing,
 * so files read sooner may come from memory and not have reached the device. */
#define ZIP_CHECK_AGE_S 120

/* A stamp file's content. */
typedef struct {
    char key[65];     /* the zip's hash; "" when the file does not open */
    char config[65];  /* the hash of the config.toml the zip ships, "-" for none, "" when unrecorded */
    int  checked;     /* the stamp has the line ZIP_STAMP_CHECKED */
    int  settled;     /* the stamp is at least ZIP_CHECK_AGE_S old, or of a time to come */
} zip_stamp_t;

/** @brief Read a stamp file; every field is empty when it does not open. */
static void zip_stamp_read(const char* path, zip_stamp_t* out) {
    char text[200];
    struct stat st;
    memset(out, 0, sizeof *out);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    const size_t got = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[got] = '\0';
    const size_t key_len = strcspn(text, "\n");
    snprintf(out->key, sizeof out->key, "%.*s", (int)(key_len < 64 ? key_len : 64), text);
    if (sscanf(text + key_len, " config %64s", out->config) != 1) out->config[0] = '\0';
    out->checked = strstr(text + key_len, "\n" ZIP_STAMP_CHECKED "\n") != NULL;
    if (stat(path, &st) != 0) return;
    const double age = difftime(time(NULL), st.st_mtime);
    out->settled = age < 0.0 || age >= ZIP_CHECK_AGE_S;
}

/** @brief Write a stamp file, flushed to the device before it replaces the old one.
 * @param path The stamp file.
 * @param s The content; settled is not written.
 * @return 0, or -1 with the old stamp in place. */
static int zip_stamp_write(const char* path, const zip_stamp_t* s) {
    char text[200];
    const int n = snprintf(text, sizeof text, "%s\n%s%s%s%s", s->key, s->config[0] ? "config " : "",
                           s->config, s->config[0] ? "\n" : "", s->checked ? ZIP_STAMP_CHECKED "\n" : "");
    return op_atomic_write_file(path, text, (size_t)n);
}

/** @brief Report whether a path ends in the platform's object extension. */
static int is_object(const char* rel) {
    const size_t n = strlen(rel), e = sizeof MOD_DL_EXT - 1;
    return n > e && strcmp(rel + n - e, MOD_DL_EXT) == 0;
}

/** @brief Report whether a file's bytes have a checksum.
 * @param path The file, read whole.
 * @param want The CRC-32 the archive records.
 * @return 1 when they do, 0 when not or when the file cannot be read. */
static int file_crc_is(const char* path, mz_uint32 want) {
    unsigned char buf[65536];
    mz_ulong crc = MZ_CRC32_INIT;
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) crc = mz_crc32(crc, buf, got);
    const int bad = ferror(f);
    fclose(f);
    return !bad && (mz_uint32)crc == want;
}

/** @brief Hold one file of an unpacked tree against its archive entry.
 *
 * data/ and config.toml are the player's once unpacked and always pass. The
 * loader rewrites .build/, whose objects have a check of their own
 * (openpete_mod_object_damaged) and whose other files pass. A longer file is
 * left to whoever edited it.
 * @param dest The unpacked tree.
 * @param rel The file's path below it.
 * @param st The archive entry.
 * @param crc Nonzero to compare the bytes too, not the size alone.
 * @param why Receives what is wrong, for a log line.
 * @param cap Size of @p why.
 * @return 1 when the file is damaged, else 0. */
static int zip_file_damaged(const char* dest, const char* rel, const mz_zip_archive_file_stat* st,
                            int crc, char* why, size_t cap) {
    if (strncmp(rel, ZIP_KEEP_DATA "/", sizeof ZIP_KEEP_DATA) == 0 || strcmp(rel, "config.toml") == 0)
        return 0;
    char path[MOD_PATH_MAX * 2];
    snprintf(path, sizeof path, "%s/%s", dest, rel);
    if (strncmp(rel, ".build/", 7) == 0)
        return is_object(rel) && openpete_mod_object_damaged(path, why, cap);
    const long long size = file_size(path), want = (long long)st->m_uncomp_size;
    if (size > want || (size == want && (!crc || file_crc_is(path, st->m_crc32)))) return 0;
    if (size < 0) snprintf(why, cap, "the file is missing");
    else if (size < want) snprintf(why, cap, "it holds %lld bytes of %lld", size, want);
    else snprintf(why, cap, "its content is not the zip's");
    return 1;
}

/** @brief Find the first damaged file of an unpacked tree (zip_file_damaged), logging it.
 *
 * @param zip The open archive.
 * @param id The mod id, for the log line.
 * @param dest The unpacked tree.
 * @param wrap_len Length of the wrapper prefix to strip, 0 for none.
 * @param crc Nonzero to read every file; else each costs one stat, and only a
 *        shipped object is opened.
 * @return 1 when a file is damaged, else 0. */
static int zip_tree_damaged(mz_zip_archive* zip, const char* id, const char* dest, size_t wrap_len,
                            int crc) {
    const mz_uint n = mz_zip_reader_get_num_files(zip);
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        char why[128];
        if (mz_zip_reader_is_file_a_directory(zip, i) || !mz_zip_reader_file_stat(zip, i, &st)) continue;
        const char* rel = st.m_filename + wrap_len;
        if (!zip_file_damaged(dest, rel, &st, crc, why, sizeof why)) continue;
        OPL_WARN_F("mods", "%s: %s/%s is damaged: %s - unpacking %s.zip again", id, dest, rel, why, id);
        return 1;
    }
    return 0;
}

/** @brief Report whether an unpacked tree may be loaded for its zip, and record a check of its bytes that passed.
 *
 * The bytes are read once a zip, at the first start whose stamp is settled;
 * every other start compares sizes.
 * @param zip The open archive.
 * @param id The mod id, for log lines.
 * @param dest The unpacked tree.
 * @param wrap_len Length of the wrapper prefix.
 * @param stamp_path The stamp's path.
 * @param stamp The stamp, as read.
 * @param key The archive's hash.
 * @return 1 when the tree is this zip's and whole, else 0. */
static int zip_tree_current(mz_zip_archive* zip, const char* id, const char* dest, size_t wrap_len,
                            const char* stamp_path, const zip_stamp_t* stamp, const char* key) {
    if (strcmp(stamp->key, key) != 0) return 0;
    const int crc = !stamp->checked && stamp->settled;
    if (zip_tree_damaged(zip, id, dest, wrap_len, crc)) return 0;
    if (!crc) return 1;
    zip_stamp_t done = *stamp;
    done.checked = 1;
    if (zip_stamp_write(stamp_path, &done) != 0)
        OPL_WARN_F("mods", "%s: no stamp written; the next start reads the unpacked files again", id);
    return 1;
}

/** @brief Extract the archive beside the unpacked tree and check that it holds a mod.
 * @param zip The open archive.
 * @param staging The directory to extract into; a leftover one is removed first.
 * @param wrap_len Length of the wrapper prefix.
 * @param id The mod id, for log lines.
 * @param files Receives the number of files written.
 * @return 0, or -1 with nothing left at @p staging. */
static int zip_stage(mz_zip_archive* zip, const char* staging, size_t wrap_len, const char* id,
                     int* files) {
    char toml[MOD_PATH_MAX + 24];
    snprintf(toml, sizeof toml, "%s/mod.toml", staging);
    (void)mod_rmtree(staging);
    mod_mkdir(staging);
    int ok = zip_within_bounds(zip, id) && zip_extract_all(zip, staging, wrap_len, id, files);
    if (ok && !path_exists(toml)) {
        OPL_ERROR_F("mods", "%s.zip: no mod.toml at the archive root "
                    "(or inside a single wrapper directory) - skipped", id);
        ok = 0;
    }
    if (ok) return 0;
    (void)mod_rmtree(staging);
    return -1;
}

/** @brief Put a staged tree in the unpacked one's place, with the player's state, and stamp it.
 * @param staging The staged tree; removed on failure.
 * @param dest The unpacked tree.
 * @param stamp_path The stamp's path.
 * @param old The previous tree's stamp.
 * @param id The mod id, for log lines.
 * @param key The archive's hash.
 * @return 0, or -1 with the previous tree in place. */
static int zip_install(const char* staging, const char* dest, const char* stamp_path,
                       const zip_stamp_t* old, const char* id, const char* key) {
    char new_cfg[65] = "-", staged_cfg[MOD_PATH_MAX + 24];
    snprintf(staged_cfg, sizeof staged_cfg, "%s/config.toml", staging);
    if (file_sha_hex(staged_cfg, new_cfg) != 0) snprintf(new_cfg, sizeof new_cfg, "-");
    const int moved = zip_carry_player_state(dest, staging, old->config, id);
    if (moved < 0) {
        OPL_ERROR_F("mods", "%s.zip: the player's data could not move to the new version - previous "
                    "tree kept, skipped", id);
        (void)mod_rmtree(staging);
        return -1;
    }
    if (op_atomic_replace_dir(staging, dest, mod_rmtree) != 0) {
        OPL_ERROR_F("mods", "%s.zip: cannot replace %s (a file in it is in "
                    "use?) - skipped", id, dest);
        if (moved) zip_return_data(dest, staging);
        (void)mod_rmtree(staging);
        return -1;
    }
    zip_stamp_t stamp = { .checked = 0 };
    snprintf(stamp.key, sizeof stamp.key, "%s", key);
    snprintf(stamp.config, sizeof stamp.config, "%s", new_cfg);
    if (zip_stamp_write(stamp_path, &stamp) != 0)
        OPL_WARN_F("mods", "%s: no stamp written; the next start unpacks %s.zip again", id, id);
    return 0;
}

int openpete_mod_unpack_zip(const char* mods_dir, const char* id) {
    char zip_path[MOD_PATH_MAX], key[65];
    snprintf(zip_path, sizeof zip_path, "%s/%s.zip", mods_dir, id);
    if (file_sha_hex(zip_path, key) != 0) {
        OPL_ERROR_F("mods", "%s.zip: cannot be opened (%s) - skipped", id, strerror(errno));
        return -1;
    }

    char root[MOD_PATH_MAX], dest[MOD_PATH_MAX], stamp_path[MOD_PATH_MAX + 8], staging[MOD_PATH_MAX + 8];
    snprintf(root, sizeof root, "%s/.unpacked", mods_dir);
    snprintf(dest, sizeof dest, "%s/.unpacked/%s", mods_dir, id);
    snprintf(stamp_path, sizeof stamp_path, "%s.hash", dest);
    snprintf(staging, sizeof staging, "%s.new", dest);

    mz_zip_archive zip;
    memset(&zip, 0, sizeof zip);
    if (!mz_zip_reader_init_file(&zip, zip_path, 0)) {
        OPL_ERROR_F("mods", "%s.zip: not a readable zip - skipped", id);
        return -1;
    }
    char wrap[MOD_PATH_MAX];
    const size_t wrap_len = zip_wrapper_prefix(&zip, wrap, sizeof wrap);
    zip_stamp_t stamp;
    zip_stamp_read(stamp_path, &stamp);
    if (zip_tree_current(&zip, id, dest, wrap_len, stamp_path, &stamp, key)) {
        mz_zip_reader_end(&zip);
        return 0;
    }
    if (wrap_len)
        OPL_INFO_F("mods", "%s.zip: stripping wrapper directory \"%s\"", id, wrap);
    mod_mkdir(root);
    int files = 0;
    int rc = zip_stage(&zip, staging, wrap_len, id, &files);
    mz_zip_reader_end(&zip);
    if (rc == 0) rc = zip_install(staging, dest, stamp_path, &stamp, id, key);
    if (rc == 0)
        OPL_INFO_F("mods", "%s: unpacked %d file%s from %s.zip", id, files, files == 1 ? "" : "s", id);
    return rc;
}

/* A zip this process has unpacked or found whole. */
typedef struct unpacked_zip {
    struct unpacked_zip* next;
    char tree[MOD_PATH_MAX];
} unpacked_zip_t;

/* The zips openpete_mod_unpack_zip_once answered 0 for; rows are only added. */
static _Atomic(unpacked_zip_t*) s_unpacked;

int openpete_mod_unpack_zip_once(const char* mods_dir, const char* id) {
    char tree[MOD_PATH_MAX];
    snprintf(tree, sizeof tree, "%s/.unpacked/%s", mods_dir, id);
    for (const unpacked_zip_t* z = atomic_load(&s_unpacked); z; z = z->next)
        if (strcmp(z->tree, tree) == 0) return 0;
    if (openpete_mod_unpack_zip(mods_dir, id) != 0) return -1;
    unpacked_zip_t* z = (unpacked_zip_t*)malloc(sizeof *z);
    if (!z) return 0; /* the next call checks the zip again */
    snprintf(z->tree, sizeof z->tree, "%s", tree);
    z->next = atomic_load(&s_unpacked);
    while (!atomic_compare_exchange_weak(&s_unpacked, &z->next, z)) { }
    return 0;
}
