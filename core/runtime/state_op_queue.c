/* core/runtime/state_op_queue.c - see state_op_queue.h. */

#include "state_op_queue.h"

#include "openpete_paths.h"

#include <string.h>

int state_req_op(int req, state_op_kind* op) {
    if (req == (STATE_REQ_SAVE | STATE_REQ_LOAD)) return -1;
    if (!req) return 0;
    *op = req == STATE_REQ_SAVE ? STATE_OP_SAVE_SLOT : STATE_OP_LOAD_SLOT;
    return 1;
}

const char* state_op_notice(state_op_kind kind, int rc, int present) {
    if (kind == STATE_OP_SAVE_SLOT) return rc == STATE_OP_DONE ? "STATE SAVED: SLOT %u" : "SAVE FAILED: SLOT %u";
    if (kind != STATE_OP_LOAD_SLOT) return NULL;
    switch (rc) {
    case STATE_OP_DONE:         return "STATE LOADED: SLOT %u";
    case STATE_OP_SITE:         return "LOAD WAITS: SLOT %u";
    case STATE_OP_SUPERSEDED:   return "LOAD DROPPED: SLOT %u SAVED OVER";
    case STATE_OP_SITE_REFUSED: return "LOAD REFUSED: SLOT %u";
    default:                    return present ? "LOAD REFUSED: SLOT %u" : "LOAD: SLOT %u EMPTY";
    }
}

/** @brief Report whether two paths name one file, however each is spelled. */
static int same_file(const char* a, const char* b) {
    return a && b && (strcmp(a, b) == 0 || (openpete_paths_within(a, b) && openpete_paths_within(b, a)));
}

/** @brief Report whether a save writes the state a load reads: the same slot, or the same file by whichever kind of request. */
static int save_replaces(const state_op_t* save, const state_op_t* load) {
    if (save->kind != STATE_OP_SAVE_SLOT && save->kind != STATE_OP_SAVE_FILE) return 0;
    if (save->kind == STATE_OP_SAVE_SLOT && load->kind == STATE_OP_LOAD_SLOT && save->slot == load->slot) return 1;
    return same_file(save->path, load->path);
}

/** @brief Take the waiting loads a save has written over out of the kept part of the queue.
 *
 * A save that failed wrote over nothing and is not passed here.
 * @param q The queue.
 * @param kept The length of its kept part.
 * @param save The save that was written.
 * @param finish Reports each load taken out.
 * @return The number of loads left. */
static int drop_replaced(state_op_t* q, int kept, const state_op_t* save,
                         void (*finish)(const state_op_t* op, int rc)) {
    int left = 0;
    for (int i = 0; i < kept; i++) {
        if (save_replaces(save, &q[i])) finish(&q[i], STATE_OP_SUPERSEDED);
        else q[left++] = q[i];
    }
    return left;
}

/** @brief Report whether a load in the kept part of the queue has already waited. */
static int one_waits(const state_op_t* q, int kept) {
    for (int i = 0; i < kept; i++)
        if (state_op_is_load(&q[i]) && q[i].waited) return 1;
    return 0;
}

/** @brief Run each save and bug report that stands behind a load which has already waited.
 *
 * It runs before the queue is tried again, since this may be the yield the
 * load has waited for. A request behind loads that are all new keeps its
 * place, also when a waiting load ahead of it has just been superseded.
 * @param q The queue.
 * @param n Its length.
 * @param run Runs a request.
 * @param finish Reports a request that leaves the queue.
 * @return The new length. */
static int run_behind_waiting(state_op_t* q, int n, int (*run)(state_op_t* op),
                              void (*finish)(const state_op_t* op, int rc)) {
    int kept = 0;
    for (int i = 0; i < n; i++) {
        state_op_t op = q[i];
        if (state_op_is_load(&op) || !one_waits(q, kept)) {
            q[kept++] = op;
            continue;
        }
        const int rc = run(&op);
        if (rc == STATE_OP_DONE) kept = drop_replaced(q, kept, &op, finish);
        finish(&op, rc);
    }
    return kept;
}

int state_op_queue_run(state_op_t* q, int n, int (*run)(state_op_t* op),
                       void (*finish)(const state_op_t* op, int rc)) {
    n = run_behind_waiting(q, n, run, finish);
    int kept = 0;
    for (int i = 0; i < n; i++) {
        state_op_t op = q[i];
        const int rc = kept > 0 && state_op_is_load(&op) ? STATE_OP_SITE : run(&op);
        if (rc == STATE_OP_SITE) {
            q[kept++] = op;
            continue;
        }
        if (rc == STATE_OP_DONE) kept = drop_replaced(q, kept, &op, finish);
        finish(&op, rc);
    }
    for (int i = 0; i < kept; i++) q[i].waited = 1;
    return kept;
}
