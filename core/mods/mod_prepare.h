/* core/mods/mod_prepare.h - the mod prepare workers: one thread for each lane.
 * Jobs of one lane run in order, and lanes do not wait for each other. The
 * shader lane runs a
 * mod's blocking file work (shader compiles) for a live enable, so the sim
 * thread's tick boundary never waits on it. The live-toggle drain submits a
 * job and keeps the enable request queued until the job is done; entry then
 * runs on the sim thread against a warm cache. A job is an opaque step
 * function and its argument, so any work an enable must finish before entry
 * (a code-object compile included) rides the same queue. The lookup lane runs
 * the searches for stored prepare results (mod_prepare_store.h), the
 * conversion lane the mods' prepare steps (mod_prepare_run.h). A job whose code
 * does not return can be abandoned: its lane stays taken, and nothing waits
 * for it.
 * Engine-internal. */
#ifndef OPENPETE_MODS_MOD_PREPARE_H
#define OPENPETE_MODS_MOD_PREPARE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One submitted job. Shared by the submitter and the worker; freed by
 * whichever of them lets go of it last. */
typedef struct mod_prep_job mod_prep_job_t;

/* A job's step: runs on the worker with the job's argument.
 * Returns 0 on success, nonzero on failure. */
typedef int (*mod_prep_fn)(void* arg);

/** The workers. */
typedef enum mod_prep_lane {
    MOD_PREP_SHADERS = 0,
    MOD_PREP_LOOKUPS,
    MOD_PREP_CONVERSIONS,
    MOD_PREP_LANES
} mod_prep_lane_t;

/** @brief Queue a job on a lane's worker as mod_prep_submit does on the shader lane's.
 * @param lane The lane.
 * @param tag A name for the worker's log lines; copied.
 * @param run The step.
 * @param arg Its argument, owned by the job from here.
 * @param free_arg Frees @p arg after the run, or NULL.
 * @return As mod_prep_submit. */
mod_prep_job_t* mod_prep_submit_to(mod_prep_lane_t lane, const char* tag, mod_prep_fn run, void* arg,
                                   void (*free_arg)(void*));

/** @brief Queue a job on the prepare worker, starting the worker on first use.
 *
 * The worker runs @p run with @p arg and then frees @p arg with
 * @p free_arg (when not NULL). Without a worker (its creation failed) the
 * job runs on the calling thread before return.
 * @param tag A name for the worker's log lines (a mod id); copied.
 * @param run The step.
 * @param arg Its argument, owned by the job from here.
 * @param free_arg Frees @p arg after the run, or NULL.
 * @return The job, which the caller releases with mod_prep_release; NULL on
 *         allocation failure, when @p arg has been freed and nothing ran. */
mod_prep_job_t* mod_prep_submit(const char* tag, mod_prep_fn run, void* arg,
                                void (*free_arg)(void*));

/** @brief Return whether a job's step has finished; an atomic read.
 *
 * @param job The job.
 * @return 1 when finished, 0 while queued or running. */
int mod_prep_done(const mod_prep_job_t* job);

/** @brief Return a finished job's step result.
 *
 * @param job The job; mod_prep_done must have returned 1.
 * @return The step's result. */
int mod_prep_result(const mod_prep_job_t* job);

/** @brief Drop the submitter's hold on a job; a job still queued or running is freed by the worker when it finishes.
 *
 * @param job The job, or NULL. */
void mod_prep_release(mod_prep_job_t* job);

/** @brief Return whether the calling thread is one of the workers.
 *
 * @return 1 on the worker, else 0. */
int mod_prep_on_worker(void);

/** @brief Give up a job: nothing waits for it any more, and the submitter's hold is dropped.
 *
 * While the job runs its lane starts no other. A job that still waits in its
 * queue is run when its turn comes, so its step has to test for this itself.
 * @param job The job. */
void mod_prep_abandon(mod_prep_job_t* job);

/** @brief Report whether an abandoned job still runs on a lane.
 * @param lane The lane.
 * @return 1 when it does. */
int mod_prep_blocked(mod_prep_lane_t lane);

/** @brief Name the job a lane runs.
 * @param lane The lane.
 * @param tag Receives the tag it was submitted with, "" for an idle lane.
 * @param cap Size of @p tag. */
void mod_prep_running(mod_prep_lane_t lane, char* tag, size_t cap);

/** @brief Stop every lane: drop the queued jobs unrun, let the running ones finish, and join the threads.
 *
 * A dropped job reads as done with result -1. A lane an abandoned job runs on
 * is not joined. Safe without a worker. A job with many parts asks
 * mod_prep_ending between two of them. */
void mod_prep_shutdown(void);

/** @brief Report whether mod_prep_shutdown was called: what a job still makes is for nobody.
 * @return 1 when it was. */
int mod_prep_ending(void);

#ifdef __cplusplus
}
#endif

#endif
