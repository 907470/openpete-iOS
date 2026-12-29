/* core/runtime/state_op_queue.h - the queue of one-shot savestate requests
 * and the order they run in. The host loop's side is host_state_ops.c. */

#ifndef STATE_OP_QUEUE_H
#define STATE_OP_QUEUE_H

typedef enum {
    STATE_OP_SAVE_SLOT,   /* openpete_state_save to a slot */
    STATE_OP_LOAD_SLOT,   /* openpete_state_load from a slot */
    STATE_OP_SAVE_FILE,   /* openpete_state_save_file to a path */
    STATE_OP_LOAD_FILE,   /* openpete_state_load_file from a path */
    STATE_OP_BUG_REPORT,  /* openpete_bugreport_press: the bug-report bundle's press */
} state_op_kind;

typedef struct {
    state_op_kind kind;
    unsigned slot;        /* the slot of a slot op */
    const char* path;     /* the file the op writes or reads; NULL for a report or a slot without one */
    int deferred;         /* counted once in s_state_ops_deferred */
    unsigned site_waits;  /* final yields a load spent at another park site */
    int waited;           /* a drain at a final yield has left it in the queue, tried or behind another load */
} state_op_t;

/* A request's outcome: the first three are openpete_state_save /
 * openpete_state_load's return values. */
enum {
    STATE_OP_FAILED = -1,   /* save or load failed or refused; running state untouched */
    STATE_OP_DONE = 0,      /* saved, or loaded */
    STATE_OP_SITE = 1,      /* a load found another park site than its state's and stays queued */
    STATE_OP_SITE_REFUSED = 2, /* that load waited STATE_LOAD_SITE_WAIT final yields */
    STATE_OP_SUPERSEDED = 3,   /* a waiting load whose state a later save wrote over */
};

/* A player's save and load requests between two collections, by key and
 * from the dev overlay. */
enum { STATE_REQ_SAVE = 1, STATE_REQ_LOAD = 2 };

/** @brief Name the operation one collection's requests ask for.
 *
 * A save and a load of the active slot asked for together leave no right
 * order: the save first loses the state the load was for, the load first
 * loses the moment the save was for, and a load that has to wait for its
 * park site lets the save pass it. Neither runs.
 * @param req The STATE_REQ_* bits of the keys and the overlay.
 * @param op Receives the operation when there is one.
 * @return 1 for one operation, 0 for none, -1 for a save and a load. */
int state_req_op(int req, state_op_kind* op);

/** @brief Return the notification of a slot request's outcome.
 * @param kind The operation.
 * @param rc Its outcome, STATE_OP_SITE for a load that goes on waiting.
 * @param present Nonzero when the slot's file exists.
 * @return A printf format that takes the slot number, or NULL for a request no player made. */
const char* state_op_notice(state_op_kind kind, int rc, int present);

/** @brief Report whether a request loads a state. */
static inline int state_op_is_load(const state_op_t* op) {
    return op->kind == STATE_OP_LOAD_SLOT || op->kind == STATE_OP_LOAD_FILE;
}

/** @brief Run the queued requests that can run at this final yield, in arrival order, and close the queue over the rest.
 *
 * A load whose state was saved at another park site stays queued, and so
 * does every load behind it. A save or a bug report behind a load that an
 * earlier drain left waiting runs before any load is tried: it was asked for
 * the moment on screen, which the load would replace. A save that wrote over
 * the file a load ahead of it waits for ends that load, so no load reads
 * what a later request wrote.
 * @param q The queue.
 * @param n Its length.
 * @param run Runs a request and returns its outcome.
 * @param finish Reports a request that leaves the queue, with its outcome.
 * @return The new length. */
int state_op_queue_run(state_op_t* q, int n, int (*run)(state_op_t* op),
                       void (*finish)(const state_op_t* op, int rc));

#endif /* STATE_OP_QUEUE_H */
