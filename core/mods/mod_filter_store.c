/* mod_filter_store.c - the files of mods' texture filters, checked and kept
 * (mod_filter_store.h).
 *
 * One list under one lock. The check itself runs outside the lock; of two
 * threads that check one file at once, the first to finish is kept. */

#include "mod_filter_store.h"

#include "mod_filter_result.h"
#include "mod_filter_source.h"
#include "mod_filter_text.h"
#include "mod_glsl.h"
#include "openpete_crash.h"   /* the breadcrumb of a compile in progress */
#include "openpete_thread_roles.h"
#include "../host/sha256.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert((int)OPENPETE_FILTER_2X2 == OPENPETE_MOD_FILTER_2X2 && (int)OPENPETE_FILTER_5X5 == OPENPETE_MOD_FILTER_5X5 &&
                   (int)OPENPETE_FILTER_TEXELS == OPENPETE_MOD_FILTER_TEXELS,
               "the manifest's words and the renderer's have one numbering");

/* What one file gave: a filter, or the refusal. */
typedef struct entry {
    struct entry* next;
    char seen[65];                             /* hash of the file's bytes and the block's keys */
    openpete_filter_t* filter;         /* NULL when refused; shared by entries of equal content */
    openpete_mod_filter_report_t said;
    int  remembered;                           /* an earlier start checked it */
} entry_t;

static const op_lock_cap_t s_store_lock;
static atomic_int          s_store_busy;
static entry_t*            s_entries OP_GUARDED_BY_CAP(s_store_lock);
static unsigned            s_checks OP_GUARDED_BY_CAP(s_store_lock);
static unsigned            s_remembered OP_GUARDED_BY_CAP(s_store_lock);

/** @brief Lock the list, spinning over the other side's look through it. */
static void store_lock(void) OP_ACQUIRE_CAP(s_store_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_store_busy, 1, memory_order_acquire)) { }
}

/** @brief Unlock the list. */
static void store_unlock(void) OP_RELEASE_CAP(s_store_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_store_busy, 0, memory_order_release);
}

/** @brief Hash a text and the keys of a block.
 *
 * @param out Receives the hash in hex. */
static void hash_of(const char* text, size_t len, const openpete_mod_filter_t* row, char out[65]) {
    char keys[96];
    const int n = snprintf(keys, sizeof keys, "%d %d %d %d %d %a", row->footprint, row->picks, row->sees, row->light != 0,
                           row->turned != 0, (double)row->hold);
    char params[OPENPETE_MOD_FILTER_PARAMS_TEXT];
    openpete_sha256_ctx c;
    uint8_t digest[32];
    openpete_mod_filter_params_text(row->owner, row->param, row->params, params);
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, keys, (size_t)n + 1);
    openpete_sha256_update(&c, params, strlen(params));
    openpete_sha256_update(&c, text, len);
    openpete_sha256_final(&c, digest);
    openpete_sha256_hex(digest, out);
}

/** @brief Find what a file gave before.
 *
 * @return The entry, or NULL. */
static const entry_t* entry_find(const char* seen) OP_REQUIRES_CAP(s_store_lock) {
    const entry_t* e = s_entries;
    while (e && strcmp(e->seen, seen) != 0) e = e->next;
    return e;
}

/** @brief Find a kept filter of equal content.
 *
 * @return The filter, or NULL. */
static openpete_filter_t* filter_find(const char* key) OP_REQUIRES_CAP(s_store_lock) {
    for (entry_t* e = s_entries; e; e = e->next)
        if (e->filter && strcmp(e->filter->key, key) == 0) return e->filter;
    return NULL;
}

/** @brief Make a filter of a checked text, which it takes over.
 *
 * @return The filter, or NULL on allocation failure, the text freed. */
static openpete_filter_t* filter_new(char* text, const char* spent, const openpete_mod_filter_t* row) {
    openpete_filter_t* f = (openpete_filter_t*)calloc(1, sizeof *f);
    if (!f) {
        free(text);
        return NULL;
    }
    f->text = text;
    f->len = strlen(text);
    f->spent = spent;
    f->footprint = row->footprint;
    f->picks = row->picks;
    f->sees = row->sees;
    f->light = row->light;
    f->turned = row->turned;
    f->hold = row->hold;
    f->params = row->params;
    hash_of(text, f->len, row, f->key);
    return f;
}

/** @brief Put what a file gave into the list, unless another thread was first.
 *
 * @param e The new entry; it is freed when an equal one stands there.
 * @return The entry that is kept. */
static const entry_t* entry_keep(entry_t* e) OP_REQUIRES_CAP(s_store_lock) {
    const entry_t* had = entry_find(e->seen);
    openpete_filter_t* same = e->filter ? filter_find(e->filter->key) : NULL;
    if (had || same) {
        if (e->filter) free((void*)(uintptr_t)e->filter->text);
        free(e->filter);
        e->filter = same;
    }
    if (had) {
        free(e);
        return had;
    }
    e->next = s_entries;
    s_entries = e;
    if (e->remembered) s_remembered++;
    else s_checks++;
    return e;
}

/** @brief Return what the check of a file comes to, from the disk when an earlier start kept it there; a new one is kept.
 *
 * The check hands the text to glslang, so the calling thread's crash
 * breadcrumb names the file while it runs.
 * @param mod_dir The mod's folder.
 * @param got Receives it.
 * @return 1 when it was remembered, else 0. */
static int result_of(const char* mod_dir, const char* src, size_t len, const openpete_mod_filter_t* row, openpete_mod_filter_source_t* got) {
    char key[65];
    openpete_mod_filter_result_key(src, len, row, key);
    if (openpete_mod_filter_result_read(mod_dir, row, key, got)) return 1;
    char line[OPENPETE_CRASH_CRUMB_MAX];
    snprintf(line, sizeof line, "compiling mod texture filter %s/%s", mod_dir, row->shader);
    openpete_crash_crumb_set(line);
    (void)openpete_mod_filter_source_check(src, len, row->footprint, row->picks, row->sees, row->param, row->params, got);
    openpete_crash_crumb_clear();
    if (got->text || got->in_file) openpete_mod_filter_result_write(mod_dir, row, key, got);
    return 0;
}

/** @brief Make an entry of a file's bytes.
 *
 * @return A new entry, or NULL on allocation failure. */
static entry_t* entry_new(const char* seen, const char* mod_dir, const char* src, size_t len, const openpete_mod_filter_t* row) {
    entry_t* e = (entry_t*)calloc(1, sizeof *e);
    if (!e) return NULL;
    openpete_mod_filter_source_t got;
    snprintf(e->seen, sizeof e->seen, "%s", seen);
    e->remembered = result_of(mod_dir, src, len, row, &got);
    e->said = (openpete_mod_filter_report_t){ .line = got.line, .notes = got.notes };
    snprintf(e->said.why, sizeof e->said.why, "%s", got.why);
    if (!got.text) return e;
    e->filter = filter_new(got.text, got.spent, row);
    if (e->filter) return e;
    free(e);
    return NULL;
}

const openpete_filter_t* openpete_mod_filter_load(const openpete_mod_files_t* at, const openpete_mod_filter_t* row,
                                                  openpete_mod_filter_report_t* said) {
    char path[2048], seen[65];
    size_t len = 0;
    memset(said, 0, sizeof *said);
    (void)openpete_mod_files_find(at, row->shader, path, sizeof path);
    char* src = openpete_mod_glsl_read_file(path, &len);
    if (!src) {
        snprintf(said->why, sizeof said->why, "the file is not there, cannot be read or is larger than %u KB", OPENPETE_MOD_GLSL_SRC_MAX / 1024u);
        return NULL;
    }
    hash_of(src, len, row, seen);
    store_lock();
    const entry_t* e = entry_find(seen);
    store_unlock();
    if (!e) {
        entry_t* fresh = entry_new(seen, at->dir, src, len, row);
        store_lock();
        e = fresh ? entry_keep(fresh) : NULL;
        store_unlock();
    }
    free(src);
    if (!e) {
        snprintf(said->why, sizeof said->why, "%s", OPENPETE_MOD_FILTER_NO_MEMORY);
        return NULL;
    }
    *said = e->said;
    return e->filter;
}

unsigned openpete_mod_filter_checks(void) {
    store_lock();
    const unsigned n = s_checks;
    store_unlock();
    return n;
}

unsigned openpete_mod_filter_remembered(void) {
    store_lock();
    const unsigned n = s_remembered;
    store_unlock();
    return n;
}
