/* core/mods/mod_prepare_task.h - getting the files of one mod's prepare step,
 * from the lookup to the outcome, without waiting for any of it.
 *
 * A task looks the inputs up on the lookup thread and, when there is no
 * result, runs the mod's step on the conversion lane. Its owner polls it from
 * one thread, at the tick boundaries of a session or in the loop of the boot
 * screen. A task that is cancelled ends at once while none of the mod's code
 * runs; after that it ends when the code returns, or OPENPETE_PREP_STOP_MS later by
 * abandoning the step. The lane then stays taken until the step's thread
 * returns, and later tasks wait. Engine-internal. */
#ifndef OPENPETE_MODS_MOD_PREPARE_TASK_H
#define OPENPETE_MODS_MOD_PREPARE_TASK_H

#include "mod_prepare_run.h"

/** What a task works on. */
typedef struct openpete_prep_task_desc {
    openpete_prep_step_desc_t step;  /**< Its inputs, edits and texts are copied, its config is taken over. With a key, which is
                                      * taken over too, the lookup was made already and the step runs. */
    unsigned                  flags; /**< OPENPETE_PREP_RETRY, for the lookup. */
    int                       again; /**< Run the step also when there is a result or a remembered failure. */
} openpete_prep_task_desc_t;

/** Where a task is. */
typedef enum openpete_prep_phase {
    OPENPETE_PREP_LOOKING = 0, /**< Hashing the inputs. */
    OPENPETE_PREP_WAITING,     /**< Another mod's step holds the lane. */
    OPENPETE_PREP_RUNNING,
    OPENPETE_PREP_STOPPING,    /**< Cancelled; the mod's code has not returned yet. */
    OPENPETE_PREP_ENDED,
} openpete_prep_phase_t;

/** How far a task is. */
typedef struct openpete_prep_progress {
    openpete_prep_phase_t phase;
    uint64_t              done, total; /**< The bytes hashed, or what the mod reports; total 0 when it is unknown. */
    char                  label[96];   /**< The mod's text; while waiting the id of the mod waited for. */
} openpete_prep_progress_t;

/** A task. */
typedef struct openpete_prep_task openpete_prep_task_t;

/** @brief Start a task.
 * @param desc What to work on.
 * @return The task, for openpete_prep_task_finish; NULL when out of memory, with what it takes over freed. */
openpete_prep_task_t* openpete_prep_task_start(const openpete_prep_task_desc_t* desc);

/** @brief Take a task to its next phase when the last one is over.
 * @param t The task.
 * @return 1 once it has ended. */
int openpete_prep_task_poll(openpete_prep_task_t* t);

/** @brief Ask a task to stop.
 *
 * A result that is complete by then stays its outcome.
 * @param t The task; openpete_prep_task_poll says when it has ended. */
void openpete_prep_task_cancel(openpete_prep_task_t* t);

/** @brief Report whether a task was asked to stop.
 * @param t The task.
 * @return 1 when it was. */
int openpete_prep_task_cancelled(const openpete_prep_task_t* t);

/** @brief Read how far a task is.
 * @param t The task.
 * @param out Receives it. */
void openpete_prep_task_progress(openpete_prep_task_t* t, openpete_prep_progress_t* out);

/** @brief Take an ended task's outcome and free the task.
 * @param t The task.
 * @param out Receives the outcome, for openpete_prep_found_free. */
void openpete_prep_task_finish(openpete_prep_task_t* t, openpete_prep_found_t* out);

#endif /* OPENPETE_MODS_MOD_PREPARE_TASK_H */
