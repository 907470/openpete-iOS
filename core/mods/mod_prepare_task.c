/* core/mods/mod_prepare_task.c - a lookup and, when needed, a run, polled (mod_prepare_task.h). */
#include "mod_prepare_task.h"

#include "mod_prepare.h"
#include "openpete_log.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct openpete_prep_task {
    openpete_prep_inputs_t* in;
    openpete_mod_config_t*  config;  /* until the step takes it over */
    openpete_mod_edits_t    edits;
    char*                   object;
    char                    log_tag[96];
    int                     kind;
    openpete_prep_open_fn   open;
    int                     again;
    openpete_prep_job_t*    lookup;  /* one of these two while the task has not ended */
    openpete_prep_step_t*   step;
    int                     cancelled;
    Uint64                  stop_at; /* when a cancelled step is abandoned */
    openpete_prep_found_t   out;
};

/** @brief End a task without a result.
 * @param t The task; it holds neither a lookup nor a step any more.
 * @param state The outcome.
 * @param why Its reason. */
static void task_end(openpete_prep_task_t* t, openpete_prep_state_t state, const char* why) {
    openpete_prep_found_free(&t->out);
    memset(&t->out, 0, sizeof t->out);
    t->out.state = state;
    snprintf(t->out.why, sizeof t->out.why, "%s", why);
}

/** @brief Put a task's step on the lane with the key in its outcome. */
static void task_run(openpete_prep_task_t* t) {
    const openpete_prep_step_desc_t desc = {
        .in = t->in, .key = t->out.key, .config = t->config, .edits = &t->edits, .log_tag = t->log_tag,
        .object = t->object, .kind = t->kind, .open = t->open,
    };
    t->out.key = NULL;
    t->config = NULL;
    openpete_prep_found_free(&t->out);
    t->step = openpete_prep_step_start(&desc);
    if (!t->step) task_end(t, OPENPETE_PREP_ERROR, "out of memory");
}

/** @brief Take a lookup's outcome, and run the step when that asks for it. */
static void task_looked(openpete_prep_task_t* t) {
    openpete_prep_lookup_finish(t->lookup, &t->out);
    t->lookup = NULL;
    const int stored = t->out.state == OPENPETE_PREP_HIT || t->out.state == OPENPETE_PREP_FAILED;
    if (t->out.key && (t->out.state == OPENPETE_PREP_MISS || (stored && t->again))) task_run(t);
}

openpete_prep_task_t* openpete_prep_task_start(const openpete_prep_task_desc_t* desc) {
    openpete_prep_task_t* t = (openpete_prep_task_t*)calloc(1, sizeof *t);
    const openpete_prep_step_desc_t* d = &desc->step;
    char* object = SDL_strdup(d->object);
    if (!t || !object || (d->edits && openpete_mod_edits_copy(&t->edits, d->edits) != 0)) {
        openpete_prep_found_t key = { .key = d->key };
        openpete_prep_found_free(&key);
        openpete_mod_config_free(d->config);
        SDL_free(object);
        free(t);
        return NULL;
    }
    t->in = openpete_prep_inputs_copy(d->in);
    t->config = d->config;
    t->object = object;
    snprintf(t->log_tag, sizeof t->log_tag, "%s", d->log_tag);
    t->kind = d->kind;
    t->open = d->open;
    t->again = desc->again;
    t->out.key = d->key;
    if (d->key) task_run(t);
    else if (!(t->lookup = openpete_prep_lookup_start(t->in, desc->flags))) task_end(t, OPENPETE_PREP_ERROR, "out of memory");
    return t;
}

/** @brief Give up a step whose code did not return in time. */
static void task_abandon(openpete_prep_task_t* t) {
    openpete_prep_step_abandon(t->step);
    t->step = NULL;
    OPL_ERROR_F("mods", "%s: its prepare step did not stop within %d ms; its next call does not return", t->in->mod_id,
                OPENPETE_PREP_STOP_MS);
    task_end(t, OPENPETE_PREP_CANCELLED, "cancelled");
}

int openpete_prep_task_poll(openpete_prep_task_t* t) {
    if (t->lookup && openpete_prep_lookup_done(t->lookup, NULL, NULL)) task_looked(t);
    if (t->step && openpete_prep_step_done(t->step)) {
        openpete_prep_step_finish(t->step, &t->out);
        t->step = NULL;
    }
    if (t->step && t->cancelled && SDL_GetTicks() >= t->stop_at) task_abandon(t); /* clock-guard: wall */
    return !t->lookup && !t->step;
}

void openpete_prep_task_cancel(openpete_prep_task_t* t) {
    if (t->cancelled || openpete_prep_task_poll(t)) return;
    t->cancelled = 1;
    t->stop_at = SDL_GetTicks() + OPENPETE_PREP_STOP_MS; /* clock-guard: wall */
    if (t->lookup) openpete_prep_lookup_finish(t->lookup, NULL);
    else if (!openpete_prep_step_drop(t->step)) return;
    t->lookup = NULL;
    t->step = NULL;
    task_end(t, OPENPETE_PREP_CANCELLED, "cancelled");
}

int openpete_prep_task_cancelled(const openpete_prep_task_t* t) { return t->cancelled; }

void openpete_prep_task_progress(openpete_prep_task_t* t, openpete_prep_progress_t* out) {
    memset(out, 0, sizeof *out);
    if (t->lookup) {
        (void)openpete_prep_lookup_done(t->lookup, &out->done, &out->total);
    } else if (!t->step) {
        out->phase = OPENPETE_PREP_ENDED;
    } else if (!openpete_prep_step_begun(t->step)) {
        out->phase = OPENPETE_PREP_WAITING;
        mod_prep_running(MOD_PREP_CONVERSIONS, out->label, sizeof out->label);
    } else {
        out->phase = t->cancelled ? OPENPETE_PREP_STOPPING : OPENPETE_PREP_RUNNING;
        openpete_prep_step_progress(t->step, &out->done, &out->total, out->label, sizeof out->label);
    }
}

void openpete_prep_task_finish(openpete_prep_task_t* t, openpete_prep_found_t* out) {
    *out = t->out;
    openpete_prep_inputs_free(t->in);
    openpete_mod_config_free(t->config);
    openpete_mod_edits_clear(&t->edits);
    SDL_free(t->object);
    free(t);
}
