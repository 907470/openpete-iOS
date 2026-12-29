/* mod_shader_stamp.c - the files of the mod shader compile cache (see
 * mod_shader_stamp.h). */

#include "mod_shader_stamp.h"
#include "openpete_atomic_file.h"
#include "../host/sha256.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

int openpete_mod_shader_list_dir_sorted(const char* dir, const char* exts, char names[][128], int cap) {
    DIR* d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent* de;
    while ((de = readdir(d)) != NULL && n < cap) {
        const char* name = de->d_name;
        const char* dot = strrchr(name, '.');
        if (!dot) continue;
        char pat[16];
        snprintf(pat, sizeof pat, "%s;", dot);
        char hay[256];
        snprintf(hay, sizeof hay, "%s;", exts);
        if (!strstr(hay, pat)) continue;
        if (strlen(name) >= 128) continue;
        snprintf(names[n++], 128, "%.127s", name);
    }
    closedir(d);
    for (int i = 1; i < n; i++)          /* insertion sort, tiny n */
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
            char tmp[128];
            memcpy(tmp, names[j - 1], 128);
            memcpy(names[j - 1], names[j], 128);
            memcpy(names[j], tmp, 128);
        }
    return n;
}

static _Thread_local openpete_mod_shader_dep_fn t_dep_fn;
static _Thread_local void* t_dep_ud;

void openpete_mod_shader_stamp_dep_hook(openpete_mod_shader_dep_fn fn, void* ud) {
    t_dep_fn = fn;
    t_dep_ud = ud;
}

int openpete_mod_shader_file_hex(const char* path, char hex[65]) {
    size_t len = 0;
    MOD_LT_BEGIN(lt_rd);
    char* data = openpete_mod_glsl_read_file(path, &len);
    MOD_LT_END(MOD_LT_S_DEP, lt_rd);
    if (!data) return -1;
    MOD_LT_BEGIN(lt_sha);
    openpete_sha256_ctx hc;
    uint8_t digest[32];
    openpete_sha256_init(&hc);
    openpete_sha256_update(&hc, data, len);
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, hex);
    free(data);
    MOD_LT_END(MOD_LT_S_SHA, lt_sha);
    return 0;
}

/* The tags a stamp writes for the two roots. No Windows path holds `<`,
 * and every path a compile probes starts with one of the two roots. */
static const char k_sdk_tag[] = "<sdk>";
static const char k_mod_tag[] = "<mod>";
#define ROOT_TAG_LEN (sizeof k_sdk_tag - 1)

typedef struct {
    const char* sdk;        /* the SDK root */
    const char* mod;        /* the mod's directory, not terminated: a head of the stamp path */
    size_t      sdk_len, mod_len;   /* 0 = no such root */
} stamp_roots_t;

/** @brief Return the roots of one stamp: the SDK root and the directory holding the stamp's `.build/shaders`. */
static stamp_roots_t stamp_roots(const char* stamp_path, const char* sdk_dir) {
    static const char k_cache[] = "/.build/shaders/";
    stamp_roots_t r = { sdk_dir, stamp_path, strlen(sdk_dir), 0 };
    for (const char* p = strstr(stamp_path, k_cache); p; p = strstr(p + 1, k_cache))
        r.mod_len = (size_t)(p - stamp_path);
    return r;
}

/** @brief Return whether a path lies under a root: the root's text, then a `/`.
 *
 * The comparison is of text. The compile builds each path it probes by
 * appending to the root it is given, so the spelling of the root (drive
 * letter, separators, case, links) is the same on both sides. */
static int path_under(const char* path, const char* root, size_t n) {
    return n > 0 && strncmp(path, root, n) == 0 && path[n] == '/';
}

/** @brief Split a probed path into the tag a stamp writes for its root ("" under neither) and the text after the root; of two nested roots the longer wins. */
static const char* dep_name(const stamp_roots_t* r, const char* path, const char** rest) {
    const int sdk = path_under(path, r->sdk, r->sdk_len);
    const int mod = path_under(path, r->mod, r->mod_len);
    const int use_mod = mod && (!sdk || r->mod_len > r->sdk_len);
    *rest = path + (use_mod ? r->mod_len : sdk ? r->sdk_len : 0);
    return use_mod ? k_mod_tag : sdk ? k_sdk_tag : "";
}

/** @brief Write the path a stamp's name stands for, its tag replaced by the current root.
 *
 * @param r The stamp's roots.
 * @param name The name, @p n bytes.
 * @param n Its length.
 * @param out Receives the path.
 * @param cap Capacity of @p out.
 * @return 0, or -1 when the name is empty, its root is unknown or the path does not fit. */
static int dep_path(const stamp_roots_t* r, const char* name, size_t n, char* out, size_t cap) {
    const char* root = "";
    size_t root_len = 0;
    if (n > ROOT_TAG_LEN && name[ROOT_TAG_LEN] == '/') {
        const int sdk = memcmp(name, k_sdk_tag, ROOT_TAG_LEN) == 0;
        if (sdk || memcmp(name, k_mod_tag, ROOT_TAG_LEN) == 0) {
            root = sdk ? r->sdk : r->mod;
            root_len = sdk ? r->sdk_len : r->mod_len;
            if (root_len == 0) return -1;
            name += ROOT_TAG_LEN;
            n -= ROOT_TAG_LEN;
        }
    }
    if (n == 0 || root_len + n >= cap) return -1;
    memcpy(out, root, root_len);
    memcpy(out + root_len, name, n);
    out[root_len + n] = '\0';
    return 0;
}

/** @brief Build a stamp's text: the key's line, the count of files and a line for each path probed.
 *
 * @param stamp_path The stamp's path, which gives the mod's root.
 * @param key The build key.
 * @param sdk_dir The SDK root.
 * @param deps The probed files, or NULL.
 * @return The malloc'd text, or NULL when the list overflowed or changed under the compile, or an allocation fails. */
static char* stamp_text(const char* stamp_path, const char* key, const char* sdk_dir,
                        const openpete_mod_glsl_deps_t* deps) {
    const int n = deps ? deps->n : 0;
    if (deps && (deps->overflow || deps->changed)) return NULL;
    const size_t cap = 160 + (size_t)n * (sizeof deps->path[0] + 72);
    char* text = (char*)malloc(cap);
    if (!text) return NULL;
    const stamp_roots_t roots = stamp_roots(stamp_path, sdk_dir);
    size_t len = (size_t)snprintf(text, cap, "%s\nfiles %d\n", key, n);
    for (int i = 0; i < n && len < cap; i++) {
        char hex[65] = "-";
        if (deps->present[i]) openpete_sha256_hex(deps->digest[i], hex);
        const char* rest;
        const char* tag = dep_name(&roots, deps->path[i], &rest);
        len += (size_t)snprintf(text + len, cap - len, "%s %s%s\n", hex, tag, rest);
    }
    if (len < cap) return text;
    free(text);
    return NULL;
}

/* A cache file's name ends in a dot, 16 digits and the extension. */
#define CACHE_DIGITS 16
static const char k_stamp_ext[] = ".hash", k_words_ext[] = ".spv";

/** @brief Return the length of a cache file's name without its extension and, when they are there, the 16 digits in front of it; 0 for another extension. */
static size_t cache_base(const char* name) {
    const char* dot = strrchr(name, '.');
    if (!dot || (strcmp(dot, k_stamp_ext) != 0 && strcmp(dot, k_words_ext) != 0)) return 0;
    const size_t n = (size_t)(dot - name);
    if (n <= CACHE_DIGITS || name[n - CACHE_DIGITS - 1] != '.') return n;
    for (size_t i = n - CACHE_DIGITS; i < n; i++)
        if (!strchr("0123456789abcdef", name[i])) return n;
    return n - CACHE_DIGITS - 1;
}

void openpete_mod_shader_stamp_path(const char* build_dir, const char* name, const char* key, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s.%.*s%s", build_dir, name, CACHE_DIGITS, key, k_stamp_ext);
}

/** @brief Write the path of the words a stamp's text names: beside the stamp, under the first digits of the text's SHA-256.
 *
 * @param stamp_path The stamp's path.
 * @param text The stamp's text.
 * @param out Receives the path.
 * @param cap Capacity of @p out. */
static void words_path(const char* stamp_path, const char* text, char* out, size_t cap) {
    openpete_sha256_ctx hc;
    uint8_t digest[32];
    char hex[65];
    openpete_sha256_init(&hc);
    openpete_sha256_update(&hc, text, strlen(text));
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, hex);
    snprintf(out, cap, "%.*s.%.*s%s", (int)cache_base(stamp_path), stamp_path, CACHE_DIGITS, hex, k_words_ext);
}

/** @brief Delete the cache files of one name but for two of them.
 *
 * Names without digits, which earlier versions wrote, are among them.
 * @param dir The cache directory.
 * @param name The name.
 * @param base Its length.
 * @param keep File names that stay, or NULL. */
static void sweep(const char* dir, const char* name, size_t base, const char* const keep[2]) {
    char path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX + 256];
    DIR* d = opendir(dir);
    const struct dirent* de;
    while (d && (de = readdir(d)) != NULL) {
        const char* const f = de->d_name;
        if (strncmp(f, name, base) != 0 || cache_base(f) != base) continue;
        if (keep && (strcmp(f, keep[0]) == 0 || strcmp(f, keep[1]) == 0)) continue;
        const int n = snprintf(path, sizeof path, "%s/%s", dir, f);
        if (n > 0 && n < (int)sizeof path) remove(path);
    }
    if (d) closedir(d);
}

void openpete_mod_shader_cache_forget(const char* build_dir, const char* name) {
    sweep(build_dir, name, strlen(name), NULL);
}

/** @brief Return whether a cache file is that of an author's shader: its name keeps the source's extension, and a module made from others has no source. */
static int of_a_source(const char* name) { return strstr(name, ".frag.") != NULL || strstr(name, ".vert.") != NULL; }

/** @brief Return the 16 digits of the filter a file's name is of, or NULL.
 *
 * A name in which a source's extension follows the digits is that of an
 * author's own shader, whatever he called it. */
static const char* filter_digits(const char* name) {
    static const char k_mark[] = "flt-";
    for (const char* p = strstr(name, k_mark); p; p = strstr(p + 1, k_mark)) {
        const char* const at = p + sizeof k_mark - 1;
        if ((p == name || p[-1] == '.') && strspn(at, "0123456789abcdef") == CACHE_DIGITS && !of_a_source(at)) return at;
    }
    return NULL;
}

int openpete_mod_shader_cache_sweep_filters(const char* build_dir, const char* (*key)(void* ud, int i), void* ud, int stages) {
    char path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX + 256];
    DIR* d = opendir(build_dir);
    const struct dirent* de;
    int gone = 0;
    while (d && (de = readdir(d)) != NULL) {
        const char* const at = filter_digits(de->d_name);
        const char* k = NULL;
        int there = 0;
        for (int i = 0; at && !there && (k = key(ud, i)) != NULL; i++) there = strncmp(k, at, CACHE_DIGITS) == 0;
        if (!at || there || (stages && strncmp(de->d_name, "flt-", 4) != 0)) continue;
        const int n = snprintf(path, sizeof path, "%s/%s", build_dir, de->d_name);
        gone += n > 0 && n < (int)sizeof path && remove(path) == 0;
    }
    if (d) closedir(d);
    return gone;
}

/* Stores begun and ended since the start: no store runs, and none has begun
 * since, when the first equals an earlier reading of the second. */
static atomic_uint s_stores_begun, s_stores_ended;

int openpete_mod_shader_cache_store(const char* stamp_path, const char* key, const char* sdk_dir,
                                    const openpete_mod_glsl_deps_t* deps, const uint32_t* words, size_t n,
                                    int alone) {
    char* text = stamp_text(stamp_path, key, sdk_dir, deps);
    if (!text) return -1;
    char path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    words_path(stamp_path, text, path, sizeof path);
    atomic_fetch_add(&s_stores_begun, 1);
    int rc = op_atomic_write_file(path, words, n * sizeof *words);
    if (rc == 0) rc = op_atomic_write_file(stamp_path, text, strlen(text));
    atomic_fetch_add(&s_stores_ended, 1);
    free(text);
    const char* const slash = strrchr(stamp_path, '/');
    if (rc == 0 && alone && slash) {
        const char* const keep[2] = { slash + 1, path + (slash + 1 - stamp_path) };
        char dir[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - stamp_path), stamp_path);
        sweep(dir, keep[0], cache_base(keep[0]), keep);
    }
    return rc;
}

/** @brief Report whether one stamp dependency still holds: a hashed file reads to that hash, one recorded absent is absent.
 *
 * The calling thread's dependency lookup (openpete_mod_shader_stamp_dep_hook)
 * answers in place of the file when one is set.
 * @param want The recorded digest's 64 characters, or NULL for a path recorded absent.
 * @param path The dependency's path.
 * @return 1 when it holds, else 0. */
static int dep_current(const char* want, const char* path) {
    char hex[65];
    if (t_dep_fn) {
        const int present = t_dep_fn(t_dep_ud, path, hex);
        return want ? present && memcmp(hex, want, 64) == 0 : !present;
    }
    if (want) return openpete_mod_shader_file_hex(path, hex) == 0 && memcmp(hex, want, 64) == 0;
    size_t n = 0;
    MOD_LT_BEGIN(lt);
    char* d = openpete_mod_glsl_read_file(path, &n);
    free(d);
    MOD_LT_END(MOD_LT_S_DEP, lt);
    return d == NULL;
}

/* A stamp text's dependency lines, read in order by stamp_next. */
typedef struct {
    stamp_roots_t roots;
    const char*   at;       /* the next line */
    int           left;     /* dependency lines the count still promises */
    const char*   want;     /* the line's digest, 64 characters, or NULL for a path recorded absent */
    char          path[OPENPETE_MOD_GLSL_PATH_MAX * 2];   /* the line's path, its root put in */
} stamp_iter_t;

/** @brief Start reading a stamp text's dependency lines.
 *
 * @param it The iterator.
 * @param text The text; must outlive the iterator.
 * @param stamp_path The path the text was read from.
 * @param sdk_dir The current SDK root.
 * @return 0, or -1 when the second line is not `files <n>`. */
static int stamp_open(stamp_iter_t* it, const char* text, const char* stamp_path, const char* sdk_dir) {
    const char* nl = strchr(text, '\n');
    const char* end = nl ? strchr(nl + 1, '\n') : NULL;
    if (!end || sscanf(nl + 1, "files %d", &it->left) != 1 || it->left < 0) return -1;
    it->roots = stamp_roots(stamp_path, sdk_dir);
    it->at = end + 1;
    return 0;
}

/** @brief Read the next dependency line into the iterator's want and path.
 *
 * @param it The iterator.
 * @return 1 for a line, 0 after the last one, -1 for a malformed line, a path that does not fit, or a line count other than the one recorded. */
static int stamp_next(stamp_iter_t* it) {
    if (it->left == 0) return *it->at ? -1 : 0;
    const char* nl = strchr(it->at, '\n');
    const char* sp = nl ? (const char*)memchr(it->at, ' ', (size_t)(nl - it->at)) : NULL;
    if (!sp) return -1;
    const size_t digest = (size_t)(sp - it->at);
    if (digest != 64 && !(digest == 1 && it->at[0] == '-')) return -1;
    it->want = digest == 64 ? it->at : NULL;
    if (dep_path(&it->roots, sp + 1, (size_t)(nl - sp - 1), it->path, sizeof it->path) != 0) return -1;
    it->at = nl + 1;
    it->left--;
    return 1;
}

int openpete_mod_shader_stamp_current(const char* stamp_path, const char* key, const char* sdk_dir,
                                      char* words, size_t cap) {
    MOD_LT_BEGIN(lt);
    char* text = openpete_mod_glsl_read_file(stamp_path, NULL);
    MOD_LT_END(MOD_LT_S_READ, lt);
    if (!text) return 0;
    const size_t kl = strlen(key);
    stamp_iter_t it;
    int more = strncmp(text, key, kl) == 0 && text[kl] == '\n' &&
               stamp_open(&it, text, stamp_path, sdk_dir) == 0 ? 1 : -1;
    while (more > 0 && (more = stamp_next(&it)) > 0)
        if (!dep_current(it.want, it.path)) more = -1;
    if (more == 0 && words) words_path(stamp_path, text, words, cap);
    free(text);
    return more == 0;
}

/** @brief Call a function with the path of a stamp text's dependency lines.
 *
 * @param text The text.
 * @param stamp_path The path the text was read from.
 * @param sdk_dir The current SDK root.
 * @param read_only Nonzero skips the paths recorded absent.
 * @param fn Called per path.
 * @param ud Passed to @p fn.
 * @return The number of calls, or -1 when the text has another form. */
static int text_each(const char* text, const char* stamp_path, const char* sdk_dir, int read_only,
                     void (*fn)(void* ud, const char* path), void* ud) {
    stamp_iter_t it;
    if (stamp_open(&it, text, stamp_path, sdk_dir) != 0) return -1;
    int n = 0;
    while (stamp_next(&it) > 0) {
        if (read_only && !it.want) continue;
        fn(ud, it.path);
        n++;
    }
    return n;
}

int openpete_mod_shader_stamp_each_dep(const char* stamp_path, const char* sdk_dir,
                                       void (*fn)(void* ud, const char* path), void* ud) {
    char* text = openpete_mod_glsl_read_file(stamp_path, NULL);
    if (!text) return -1;
    const int n = text_each(text, stamp_path, sdk_dir, 0, fn, ud);
    free(text);
    return n;
}

int openpete_mod_shader_stamp_text_each_read(const char* text, const char* stamp_path, const char* sdk_dir,
                                             void (*fn)(void* ud, const char* path), void* ud) {
    return text_each(text, stamp_path, sdk_dir, 1, fn, ud);
}

void openpete_mod_shader_dep_add(openpete_mod_glsl_deps_t* deps, const char* path) {
    size_t len = 0;
    char* data = openpete_mod_glsl_read_file(path, &len);
    if (!data) return;
    if (deps->n == OPENPETE_MOD_GLSL_DEPS_MAX || strlen(path) >= sizeof deps->path[0]) {
        deps->overflow = 1;
    } else {
        openpete_sha256_ctx hc;
        openpete_sha256_init(&hc);
        openpete_sha256_update(&hc, data, len);
        openpete_sha256_final(&hc, deps->digest[deps->n]);
        snprintf(deps->path[deps->n], sizeof deps->path[0], "%s", path);
        deps->present[deps->n++] = 1;
    }
    free(data);
}

/* The files of a cache directory under one prefix. */
typedef struct { char name[256]; int goes; } cache_file_t;
typedef struct { cache_file_t* f; int n, cap; } cache_list_t;

/** @brief List a directory's cache files whose names begin with a prefix; one that finds no memory is left out and so kept. */
static void cache_list(const char* dir, const char* prefix, cache_list_t* l) {
    DIR* d = opendir(dir);
    const struct dirent* de;
    while (d && (de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, prefix, strlen(prefix)) != 0 || !cache_base(de->d_name) ||
            strlen(de->d_name) >= sizeof l->f[0].name)
            continue;
        if (l->n == l->cap) {
            const int cap = l->cap ? l->cap * 2 : 64;
            cache_file_t* f = (cache_file_t*)realloc(l->f, (size_t)cap * sizeof *f);
            if (!f) break;
            l->f = f;
            l->cap = cap;
        }
        cache_file_t* const f = &l->f[l->n++];
        snprintf(f->name, sizeof f->name, "%s", de->d_name);
        f->goes = 1;
    }
    if (d) closedir(d);
}

/** @brief Note that a stamp records a module (a stamp_text_each_read callback). */
static void sees_module(void* ud, const char* path) { *(int*)ud |= strstr(path, "/.build/shaders/") != NULL; }

/** @brief Return whether a stamp of a module made from others still holds, and where its words lie.
 *
 * @param path The stamp.
 * @param sdk_dir The current SDK root.
 * @param words Receives the words' path.
 * @param cap Its size. */
static int made_current(const char* path, const char* sdk_dir, char* words, size_t cap) {
    char* text = openpete_mod_glsl_read_file(path, NULL);
    char key[65];
    int module = 0;
    if (!text) return 0;
    snprintf(key, sizeof key, "%.*s", (int)strcspn(text, "\n"), text);
    const int form = openpete_mod_shader_stamp_text_each_read(text, path, sdk_dir, sees_module, &module);
    free(text);
    return form >= 0 && module && openpete_mod_shader_stamp_current(path, key, sdk_dir, words, cap);
}

int openpete_mod_shader_cache_sweep(const char* build_dir, const char* prefix, const char* sdk_dir) {
    cache_list_t l = { NULL, 0, 0 };
    const unsigned ended = atomic_load(&s_stores_ended);
    cache_list(build_dir, prefix, &l);
    const size_t head = strlen(build_dir) + 1;
    char path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX], words[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    for (int i = 0; i < l.n; i++) {
        const char* const dot = strrchr(l.f[i].name, '.');
        if (of_a_source(l.f[i].name)) { l.f[i].goes = 0; continue; }
        if (strcmp(dot, k_stamp_ext) != 0) continue;
        snprintf(path, sizeof path, "%s/%s", build_dir, l.f[i].name);
        if (!made_current(path, sdk_dir, words, sizeof words)) continue;
        l.f[i].goes = 0;
        for (int k = 0; k < l.n; k++)
            if (strcmp(l.f[k].name, words + head) == 0) l.f[k].goes = 0;
    }
    /* A store that ran since before the list was made can have words in it
     * whose stamp came too late for it. */
    const int quiet = atomic_load(&s_stores_begun) == ended;
    int gone = 0;
    for (int i = 0; i < l.n; i++) {
        const int is_stamp = strcmp(strrchr(l.f[i].name, '.'), k_stamp_ext) == 0;
        snprintf(path, sizeof path, "%s/%s", build_dir, l.f[i].name);
        gone += l.f[i].goes && (is_stamp || quiet) && remove(path) == 0;
    }
    free(l.f);
    return gone;
}
