/* core/mods/mod_prepare_shelf.c - the size and the deletion of stored results (mod_prepare_shelf.h). */
#include "mod_prepare_shelf.h"

#include "mod_prepare.h"
#include "mod_prepare_store.h"
#include "openpete_log.h"
#include "openpete_paths.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One pass on the lookup thread: a deletion when it names a mod, then a count. */
typedef struct {
    char root[OPENPETE_PATH_MAX];
    char id[64], game[32];
    int  left;    /* openpete_prep_remove's answer */
    openpete_prep_shelf_row_t* rows;
    int  n, cap;
    int  failed;  /* a row could not be kept: the count is not whole */
    mod_prep_job_t* job; /* the sim thread's; the lookup thread leaves it alone */
} shelf_pass_t;

static atomic_int s_asked;       /* a menu shows the list */
static atomic_int s_changed = 1; /* the list is older than the store */
static atomic_int s_counts;
static const op_lock_cap_t s_shelf_lock;
static atomic_int s_shelf_busy;
static openpete_prep_shelf_row_t* s_rows OP_GUARDED_BY_CAP(s_shelf_lock);
static int s_n OP_GUARDED_BY_CAP(s_shelf_lock) = -1;
static shelf_pass_t* s_pass OP_GUARDED_BY_CAP(s_shelf_lock); /* the one that runs; the sim thread sets, reads and frees it */

/** @brief Take the list, for a copy or a swap of pointers. */
static void shelf_lock(void) OP_ACQUIRE_CAP(s_shelf_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_shelf_busy, 1, memory_order_acquire)) { }
}

/** @brief Release the list. */
static void shelf_unlock(void) OP_RELEASE_CAP(s_shelf_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_shelf_busy, 0, memory_order_release);
}

/** @brief Return the pass that runs, or NULL. */
static shelf_pass_t* pass_now(void) {
    shelf_lock();
    shelf_pass_t* const p = s_pass;
    shelf_unlock();
    return p;
}

void openpete_prep_shelf_ask(void) { atomic_store_explicit(&s_asked, 1, memory_order_relaxed); }

void openpete_prep_shelf_changed(void) { atomic_store(&s_changed, 1); }

int openpete_prep_shelf_counts(void) { return atomic_load(&s_counts); }

int openpete_prep_shelf_list(openpete_prep_shelf_row_t* rows, int cap) {
    shelf_lock();
    const int n = s_n;
    for (int i = 0; i < n && i < cap; i++) rows[i] = s_rows[i];
    shelf_unlock();
    return n;
}

/** @brief Keep one row of a count (an openpete_prep_size_fn). */
static void pass_row(void* user, const char* id, const char* game, uint64_t bytes) {
    shelf_pass_t* p = (shelf_pass_t*)user;
    if (strlen(id) >= sizeof p->rows->id || strlen(game) >= sizeof p->rows->game) return;
    if (p->n == p->cap) {
        const int cap = p->cap ? p->cap * 2 : 16;
        openpete_prep_shelf_row_t* grown = (openpete_prep_shelf_row_t*)realloc(p->rows, (size_t)cap * sizeof *grown);
        if (!grown) {
            p->failed = 1;
            return;
        }
        p->rows = grown;
        p->cap = cap;
    }
    openpete_prep_shelf_row_t* row = &p->rows[p->n++];
    memset(row, 0, sizeof *row);
    snprintf(row->id, sizeof row->id, "%s", id);
    snprintf(row->game, sizeof row->game, "%s", game);
    row->bytes = bytes;
    if (strcmp(id, p->id) == 0 && strcmp(game, p->game) == 0 && p->left)
        snprintf(row->why, sizeof row->why, "%s",
                 p->left > 0 ? "not deleted: a running game still uses them" : "some of them could not be deleted");
}

/** @brief Order two rows by mod, then by game. */
static int row_order(const void* a, const void* b) {
    const openpete_prep_shelf_row_t* const x = (const openpete_prep_shelf_row_t*)a;
    const openpete_prep_shelf_row_t* const y = (const openpete_prep_shelf_row_t*)b;
    const int c = strcmp(x->id, y->id);
    return c ? c : strcmp(x->game, y->game);
}

/** @brief Lookup-thread step: delete what the pass names, then count the store.
 * @param arg The pass, which the sim thread frees. */
static int pass_run(void* arg) {
    shelf_pass_t* p = (shelf_pass_t*)arg;
    if (p->id[0]) {
        p->left = openpete_prep_remove(p->root, p->id, p->game);
        OPL_INFO_F("mods", "%s: stored files for %s: %s", p->id, p->game,
                   p->left == 0 ? "deleted" : p->left > 0 ? "not deleted, another process uses them" : "not all deleted");
    }
    openpete_prep_sizes(p->root, pass_row, p);
    if (p->n > 1) qsort(p->rows, (size_t)p->n, sizeof *p->rows, row_order);
    return 0;
}

/** @brief Start a pass, while none runs.
 * @param id The mod whose results it deletes first, "" for none.
 * @param game The game of those.
 * @return 0, or -1. */
static int pass_start(const char* id, const char* game) {
    shelf_pass_t* p = (shelf_pass_t*)calloc(1, sizeof *p);
    if (!p) return -1;
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->game, sizeof p->game, "%s", game);
    if (openpete_paths_data_dir("prepared", p->root, sizeof p->root, 0) != 0 ||
        !(p->job = mod_prep_submit_to(MOD_PREP_LOOKUPS, "storage", pass_run, p, NULL))) {
        free(p);
        return -1;
    }
    shelf_lock();
    s_pass = p;
    shelf_unlock();
    return 0;
}

int openpete_prep_shelf_delete(const char* id, const char* game) {
    if (pass_now()) return 1;
    if (!id[0] || pass_start(id, game) != 0) return -1;
    atomic_store(&s_changed, 0);
    shelf_lock();
    for (int i = 0; i < s_n; i++)
        if (strcmp(s_rows[i].id, id) == 0 && strcmp(s_rows[i].game, game) == 0) s_rows[i].busy = 1;
    shelf_unlock();
    return 0;
}

/** @brief Publish an ended pass's count and free the pass.
 * @param p The pass that ran. */
static void pass_take(shelf_pass_t* p) {
    const int whole = mod_prep_result(p->job) == 0 && !p->failed;
    openpete_prep_shelf_row_t* old = p->rows;
    shelf_lock();
    s_pass = NULL;
    if (whole) {
        old = s_rows;
        s_rows = p->rows;
        s_n = p->n;
    }
    shelf_unlock();
    if (whole) atomic_fetch_add(&s_counts, 1);
    mod_prep_release(p->job);
    free(old);
    free(p);
}

int openpete_prep_shelf_step(void) {
    const int asked = atomic_load_explicit(&s_asked, memory_order_relaxed);
    shelf_pass_t* const p = pass_now();
    if (!asked && !p) return 0;
    if (p) {
        if (!mod_prep_done(p->job)) return 0;
        pass_take(p);
        return 1;
    }
    if (atomic_load(&s_changed)) {
        atomic_store(&s_changed, 0);
        (void)pass_start("", "");
    }
    atomic_store_explicit(&s_asked, 0, memory_order_relaxed);
    return 0;
}
