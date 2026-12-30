/* core/mods/mod_files.c - where a mod's files are looked for (contract in mod_files.h). */
#include "mod_files.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/** @brief Join two parts of a path and test what it names.
 * @param a The directory.
 * @param b The rest.
 * @param want_dir Nonzero to look for a directory, 0 for anything else.
 * @param out Receives the path.
 * @param cap Size of @p out.
 * @return 1 when it is there, 0 when it is not or the path does not fit. */
static int there(const char* a, const char* b, int want_dir, char* out, size_t cap) {
    struct stat st;
    const int n = snprintf(out, cap, "%s/%s", a, b);
    return n >= 0 && (size_t)n < cap && stat(out, &st) == 0 && !!S_ISDIR(st.st_mode) == !!want_dir;
}

int openpete_mod_files_find(const openpete_mod_files_t* f, const char* rel, char* out, size_t cap) {
    if (there(f->dir, rel, 0, out, cap)) return 0;
    if (f->made && f->made[0] && there(f->made, rel, 0, out, cap)) return 1;
    snprintf(out, cap, "%s/%s", f->dir, rel);
    return -1;
}

/** @brief Append `<base>/<form>` to a list when that directory exists.
 * @return 1 when it does. */
static int add_dir(openpete_mod_asset_dirs_t* out, const char* base, const char* form) {
    if (!there(base, form, 1, out->dir[out->n], sizeof out->dir[0])) return 0;
    out->n++;
    return 1;
}

void openpete_mod_files_asset_dirs(const openpete_mod_files_t* f, const char* game, openpete_mod_asset_dirs_t* out) {
    char form[96];
    snprintf(form, sizeof form, "assets/%s", game);
    memset(out, 0, sizeof *out);
    const int own = add_dir(out, f->dir, form);
    if (!own || f->prepares) (void)add_dir(out, f->dir, "assets");
    if (f->made && f->made[0] && !add_dir(out, f->made, form)) (void)add_dir(out, f->made, "assets");
}

int openpete_mod_files_asset_find(const openpete_mod_asset_dirs_t* dirs, const char* rel, char* out, size_t cap) {
    for (int i = 0; i < dirs->n; i++)
        if (there(dirs->dir[i], rel, 0, out, cap)) return i;
    snprintf(out, cap, "%s/%s", dirs->n ? dirs->dir[0] : "", rel);
    return -1;
}

/** @brief Return whether a path ends as a file the shader compiler reads. */
static int is_shader(const char* rel) {
    static const char* const k_ext[] = { ".frag", ".vert", ".glsl", ".spv" };
    const char* dot = strrchr(rel, '.');
    for (size_t i = 0; dot && i < sizeof k_ext / sizeof *k_ext; i++)
        if (strcmp(dot, k_ext[i]) == 0) return 1;
    return 0;
}

int openpete_mod_files_overridden(const char* dir, const char* rel, const char* game, char* by, size_t cap) {
    char path[OPENPETE_PATH_MAX], form[96];
    if (strncmp(rel, "assets/", 7) != 0) {
        snprintf(by, cap, "%s", rel);
        if (!is_shader(rel) || there(dir, rel, 0, path, sizeof path)) return is_shader(rel);
        snprintf(by, cap, "%s.spv", rel);
        return there(dir, by, 0, path, sizeof path);
    }
    const size_t n = (size_t)snprintf(form, sizeof form, "assets/%s/", game);
    const char* tail = strncmp(rel, form, n) == 0 ? rel + n : rel + 7;
    snprintf(by, cap, "%s%s", form, tail);
    if (there(dir, by, 0, path, sizeof path)) return 1;
    snprintf(by, cap, "assets/%s", tail);
    return there(dir, by, 0, path, sizeof path);
}
