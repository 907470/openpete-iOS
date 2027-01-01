/* mod_filter_result.c - the results of checks on the disk (see
 * mod_filter_result.h). */

#include "mod_filter_result.h"

#include "mod_glsl.h"
#include "mod_shader_stamp.h"
#include "openpete_atomic_file.h"
#include "openpete_mods.h"
#include "../host/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXTENSION ".filter"
#define HEX 64
/* The two hashes, each with the line break behind it. */
#define HEAD (2 * (HEX + 1))
#define PATH_CAP 2048

/** @brief Hash bytes.
 *
 * @param out Receives the hash in hex. */
static void hash(const char* s, size_t len, char out[HEX + 1]) {
    openpete_sha256_ctx c;
    uint8_t digest[32];
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, s, len);
    openpete_sha256_final(&c, digest);
    openpete_sha256_hex(digest, out);
}

/** @brief Name a block's result: two blocks of one file with other keys have one each. */
static void path_of(const char* mod_dir, const openpete_mod_filter_t* row, char out[PATH_CAP]) {
    char suffix[96], params[OPENPETE_MOD_FILTER_PARAMS_TEXT], is[HEX + 1] = "";
    openpete_mod_filter_params_text(row->owner, row->param, row->params, params);
    if (row->params) hash(params, strlen(params), is);
    snprintf(suffix, sizeof suffix, ".%d-%d-%d%s%.16s" EXTENSION, row->footprint, row->picks, row->sees, row->params ? "-" : "", is);
    openpete_mods_shader_cache_path(mod_dir, row->shader, suffix, out, PATH_CAP);
}

void openpete_mod_filter_result_key(const char* src, size_t len, const openpete_mod_filter_t* row, char out[65]) {
    char keys[160], params[OPENPETE_MOD_FILTER_PARAMS_TEXT];
    const int n = snprintf(keys, sizeof keys, "%s %d %d %d", openpete_mod_filter_checker(), row->footprint, row->picks, row->sees);
    openpete_sha256_ctx c;
    uint8_t digest[32];
    openpete_sha256_init(&c);
    openpete_mod_filter_params_text(row->owner, row->param, row->params, params);
    openpete_sha256_update(&c, keys, (size_t)n + 1);
    openpete_sha256_update(&c, params, strlen(params));
    openpete_sha256_update(&c, src, len);
    openpete_sha256_final(&c, digest);
    openpete_sha256_hex(digest, out);
}

/** @brief Take a result apart whose hashes fit.
 *
 * @param s What follows the hashes, NUL-terminated.
 * @param len Its bytes.
 * @return 1, or 0 when it has another form or memory ran out. */
static int result_parse(const char* s, size_t len, openpete_mod_filter_source_t* out) {
    openpete_mod_filter_source_t got;
    int at = 0;
    long text = 0;
    memset(&got, 0, sizeof got);
    openpete_mod_filter_notes_t* o = &got.notes;
    if (sscanf(s, "%d %ld %d %d %d %d %d %d %d %d%n", &got.line, &text, &o->counted, &o->counted_line, &o->counted_turns, &o->past_line, &o->past_index, &o->past_size, &o->bare_line, &o->idle, &at) != 10 ||
        s[at] != '\n')
        return 0;
    const char* body = s + at + 1;
    const size_t rest = len - (size_t)at - 1;
    if (text > (long)rest || (text < 0 && (!rest || rest >= sizeof out->why))) return 0;
    *out = got;
    if (text < 0) {
        memcpy(out->why, body, rest);
        out->in_file = 1;
        return 1;
    }
    const size_t n = (size_t)text;
    out->text = (char*)calloc(rest + 2, 1);   /* the text, its NUL, `spent` and its NUL */
    if (!out->text) return 0;
    memcpy(out->text, body, n);
    memcpy(out->text + n + 1, body + n, rest - n);
    if (rest > n) out->spent = out->text + n + 1;
    return 1;
}

int openpete_mod_filter_result_read(const char* mod_dir, const openpete_mod_filter_t* row, const char* key,
                                    openpete_mod_filter_source_t* out) {
    char path[PATH_CAP], is[HEX + 1];
    size_t len = 0;
    path_of(mod_dir, row, path);
    char* s = openpete_mod_glsl_read_file(path, &len);
    int ok = s && len > HEAD && strncmp(s, key, HEX) == 0 && s[HEX] == '\n' && s[HEAD - 1] == '\n';
    if (ok) {
        hash(s + HEAD, len - HEAD, is);
        ok = strncmp(s + HEX + 1, is, HEX) == 0 && result_parse(s + HEAD, len - HEAD, out);
    }
    free(s);
    return ok;
}

void openpete_mod_filter_result_write(const char* mod_dir, const openpete_mod_filter_t* row, const char* key,
                                      const openpete_mod_filter_source_t* r) {
    const char *body = r->text ? r->text : r->why, *spent = r->spent ? r->spent : "";
    const openpete_mod_filter_notes_t* o = &r->notes;
    const size_t cap = HEAD + 128 + strlen(body) + strlen(spent);
    char path[PATH_CAP], is[HEX + 1];
    char* s = (char*)malloc(cap);
    if (!s) return;
    const int n = snprintf(s + HEAD, cap - HEAD, "%d %ld %d %d %d %d %d %d %d %d\n%s%s", r->line, r->text ? (long)strlen(body) : -1L, o->counted, o->counted_line, o->counted_turns,
                           o->past_line, o->past_index, o->past_size, o->bare_line, o->idle, body, spent);
    hash(s + HEAD, (size_t)n, is);
    memcpy(s, key, HEX);
    memcpy(s + HEX + 1, is, HEX);
    s[HEX] = s[HEAD - 1] = '\n';
    path_of(mod_dir, row, path);
    /* Not forced to the disk, and quiet: a file that a power loss cut is seen
     * by its hash, and a folder that cannot be written costs a check. */
    (void)op_atomic_write_file_ex(path, s, HEAD + (size_t)n, OP_ATOMIC_NOSYNC | OP_ATOMIC_QUIET);
    free(s);
}

void openpete_mod_filter_result_sweep(const char* mod_dir, const openpete_mod_filters_t* f) {
    char dir[PATH_CAP], path[PATH_CAP];
    char (*name)[128] = (char (*)[128])calloc(OPENPETE_MOD_FILTER_RESULTS_MAX, sizeof *name);
    openpete_mods_shader_cache_path(mod_dir, "", "", dir, sizeof dir);
    const int n = name ? openpete_mod_shader_list_dir_sorted(dir, EXTENSION, name, OPENPETE_MOD_FILTER_RESULTS_MAX) : 0;
    for (int i = 0; i < n; i++) {
        int used = 0;
        for (int k = 0; k < f->n && !used; k++) {
            path_of(mod_dir, &f->filter[k], path);
            const char* base = strrchr(path, '/');
            used = base && strcmp(base + 1, name[i]) == 0;
        }
        if (!used && snprintf(path, sizeof path, "%s%s", dir, name[i]) < (int)sizeof path) remove(path);
    }
    free(name);
}
