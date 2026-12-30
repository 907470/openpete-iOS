/* core/mods/mod_prepare.c - the mod prepare workers (mod_prepare.h).
 *
 * One SDL thread for each lane takes jobs off the lane's FIFO and runs each
 * step; one mutex guards every lane.
 * A job carries two holds, the submitter's and the worker's (or the
 * dropping shutdown's); the last release frees it. `done` is published
 * with release order after `result` is written, so a submitter that reads
 * done == 1 reads the step's result and everything the step wrote. */
#include "mod_prepare.h"
#include "openpete_crash.h"
#include "openpete_log.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

struct mod_prep_job {
    mod_prep_job_t* next;          /* FIFO link, under the queue lock */
    mod_prep_fn     run;
    void*           arg;
    void          (*free_arg)(void*);
    char            tag[64];
    int             result;        /* written before done is published */
    _Atomic int     done;
    _Atomic int     holds;         /* submitter + worker */
};

/* The queue's lock: s_wk_mx, created once from the first submit. */
static const op_lock_cap_t s_wk_lock;
static SDL_Mutex* s_wk_mx;
static atomic_int s_wk_mx_once;

typedef struct {
    SDL_Condition*  cv;
    SDL_Thread*     th;
    mod_prep_job_t* head;
    mod_prep_job_t* tail;
    mod_prep_job_t* running;
    int             blocked;       /* the running job was abandoned */
    int             quit;
    int             failed;        /* thread creation failed: run inline */
} prep_lane;

static prep_lane s_lanes[MOD_PREP_LANES] OP_GUARDED_BY_CAP(s_wk_lock);

/** @brief Lock the lanes, creating its mutex on first use from any thread. */
static void wk_lock(void) OP_ACQUIRE_CAP(s_wk_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    if (atomic_load_explicit(&s_wk_mx_once, memory_order_acquire) != 2) {
        if (atomic_compare_exchange_strong(&s_wk_mx_once, &(int){0}, 1)) {
            s_wk_mx = SDL_CreateMutex();
            atomic_store_explicit(&s_wk_mx_once, 2, memory_order_release);
        } else {
            while (atomic_load_explicit(&s_wk_mx_once, memory_order_acquire) != 2) SDL_Delay(0);
        }
    }
    SDL_LockMutex(s_wk_mx);
}

/** @brief Unlock the lanes. */
static void wk_unlock(void) OP_RELEASE_CAP(s_wk_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_UnlockMutex(s_wk_mx);
}

static _Thread_local int t_on_worker;

/** @brief Drop one hold on a job, freeing it when it was the last. */
static void job_unhold(mod_prep_job_t* job) {
    if (atomic_fetch_sub(&job->holds, 1) == 1) free(job);
}

/** @brief Run a job's step, free its argument and publish its result; the runner's hold, when it has one, is dropped by its caller. */
static void job_run(mod_prep_job_t* job) {
    const Uint64 t0 = SDL_GetTicksNS(); /* clock-guard: wall */
    job->result = job->run(job->arg);
    if (job->free_arg) job->free_arg(job->arg);
    job->arg = NULL;
    OPL_INFO_F("mods", "%s: prepare finished (result %d) in %.1f ms on the prepare worker",
               job->tag, job->result,
               (double)(SDL_GetTicksNS() - t0) / 1e6); /* clock-guard: wall */
    atomic_store_explicit(&job->done, 1, memory_order_release);
}

/** @brief Body of a lane's thread: run the lane's jobs in order until shutdown.
 *
 * @param ud The lane.
 * @return 0. */
static int SDLCALL prep_worker_main(void* ud) {
    OP_ROLE_BIND(modprep);
    openpete_crash_thread_attach();
    prep_lane* wk = (prep_lane*)ud;
    t_on_worker = 1;
    for (;;) {
        wk_lock();
        while (!wk->head && !wk->quit) SDL_WaitCondition(wk->cv, s_wk_mx);
        if (wk->quit) { wk_unlock(); return 0; }
        mod_prep_job_t* job = wk->head;
        wk->head = job->next;
        if (!wk->head) wk->tail = NULL;
        wk->running = job;
        wk_unlock();
        job_run(job);
        wk_lock();
        wk->running = NULL;
        wk->blocked = 0;
        wk_unlock();
        job_unhold(job);
    }
}

/** @brief Create a lane's condition and thread on first use; called under the lock.
 *
 * @param wk The lane.
 * @return 1 when the worker runs, 0 when jobs must run inline (creation
 *         failed, or the worker was shut down). */
static int prep_worker_start(prep_lane* wk) OP_REQUIRES_CAP(s_wk_lock) {
    if (wk->th) return 1;
    if (wk->failed || wk->quit) return 0;   /* after shutdown: inline */
    if (!wk->cv) wk->cv = SDL_CreateCondition();
    if (s_wk_mx && wk->cv)
        wk->th = SDL_CreateThread(prep_worker_main, "openpete-modprep", wk);
    if (!wk->th) {
        OPL_WARN_F("mods", "prepare worker: thread creation failed (%s) - "
                   "enables prepare on the calling thread", SDL_GetError());
        wk->failed = 1;
        return 0;
    }
    return 1;
}

mod_prep_job_t* mod_prep_submit(const char* tag, mod_prep_fn run, void* arg,
                                void (*free_arg)(void*)) {
    return mod_prep_submit_to(MOD_PREP_SHADERS, tag, run, arg, free_arg);
}

mod_prep_job_t* mod_prep_submit_to(mod_prep_lane_t lane, const char* tag, mod_prep_fn run, void* arg,
                                   void (*free_arg)(void*)) {
    mod_prep_job_t* job = (mod_prep_job_t*)calloc(1, sizeof *job);
    if (!job) {
        if (free_arg) free_arg(arg);
        return NULL;
    }
    job->run = run;
    job->arg = arg;
    job->free_arg = free_arg;
    snprintf(job->tag, sizeof job->tag, "%s", tag ? tag : "?");
    atomic_init(&job->done, 0);
    wk_lock();
    prep_lane* wk = &s_lanes[lane];
    if (!prep_worker_start(wk)) {
        wk_unlock();
        atomic_init(&job->holds, 1);   /* the submitter's alone */
        job_run(job);
        return job;
    }
    atomic_init(&job->holds, 2);
    if (wk->tail) wk->tail->next = job;
    else wk->head = job;
    wk->tail = job;
    SDL_SignalCondition(wk->cv);
    wk_unlock();
    return job;
}

int mod_prep_done(const mod_prep_job_t* job) {
    return atomic_load_explicit(&job->done, memory_order_acquire);
}

int mod_prep_result(const mod_prep_job_t* job) { return job->result; }

void mod_prep_release(mod_prep_job_t* job) {
    if (job) job_unhold(job);
}

void mod_prep_abandon(mod_prep_job_t* job) {
    wk_lock();
    for (int lane = 0; lane < MOD_PREP_LANES; lane++)
        if (s_lanes[lane].running == job) s_lanes[lane].blocked = 1;
    wk_unlock();
    job_unhold(job);
}

int mod_prep_blocked(mod_prep_lane_t lane) {
    wk_lock();
    const int blocked = s_lanes[lane].blocked;
    wk_unlock();
    return blocked;
}

void mod_prep_running(mod_prep_lane_t lane, char* tag, size_t cap) {
    wk_lock();
    snprintf(tag, cap, "%s", s_lanes[lane].running ? s_lanes[lane].running->tag : "");
    wk_unlock();
}

int mod_prep_on_worker(void) { return t_on_worker; }

/** @brief Stop one lane (mod_prep_shutdown).
 * @param lane The lane. */
static void lane_shutdown(int lane) {
    wk_lock();
    prep_lane* wk = &s_lanes[lane];
    SDL_Thread* th = wk->th;
    wk->quit = 1;
    mod_prep_job_t* drop = wk->head;
    wk->head = wk->tail = NULL;
    wk->th = NULL;
    if (wk->cv) SDL_SignalCondition(wk->cv);
    const int blocked = wk->blocked;
    wk_unlock();
    if (th && blocked) SDL_DetachThread(th);
    else if (th) SDL_WaitThread(th, NULL);
    while (drop) {
        mod_prep_job_t* next = drop->next;
        if (drop->free_arg) drop->free_arg(drop->arg);
        drop->arg = NULL;
        drop->result = -1;
        atomic_store_explicit(&drop->done, 1, memory_order_release);
        job_unhold(drop);
        drop = next;
    }
}

static _Atomic int s_ending;

int mod_prep_ending(void) { return atomic_load(&s_ending); }

void mod_prep_shutdown(void) {
    atomic_store(&s_ending, 1);
    for (int lane = 0; lane < MOD_PREP_LANES; lane++) lane_shutdown(lane);
}
