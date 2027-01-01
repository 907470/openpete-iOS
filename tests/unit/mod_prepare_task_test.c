/* tests/unit/mod_prepare_task_test.c - a prepare task from its lookup to its
 * outcome (core/mods/mod_prepare_task.c) over the real store and lanes, with
 * steps of this file in place of a mod's object: a run, a hit, a rebuild,
 * settings that are not written yet, a cancel in each phase, a step that does
 * not stop and the task that waits behind it. The argument names the
 * directory to work in. */
#include "mod_prepare.h"
#include "mod_prepare_task.h"
#include "openpete_crash.h"
#include "openpete_disc_image.h"
#include "openpete_mod_prepare.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int  s_fail;
static char s_dir[600], s_root[640], s_mod[640], s_object[700], s_config[700];
static _Atomic int s_calls, s_ended, s_hold, s_stubborn;

/* The steps here read no disc and end in no crash. */
/** @brief Stand-in: no image opens. */
disc_image_t* disc_image_open(const char* path, int mode, int tag) { (void)path; (void)mode; (void)tag; return NULL; }
/** @brief Stand-in: nothing to close. */
void disc_image_close(disc_image_t* img) { (void)img; }
/** @brief Stand-in: every read fails. */
int disc_image_read_bytes(disc_image_t* img, uint64_t offset, void* dst, size_t n, int tag) {
    (void)img; (void)offset; (void)dst; (void)n; (void)tag;
    return -1;
}
/** @brief Stand-in. */
void openpete_crash_crumb_set(const char* text) { (void)text; }
/** @brief Stand-in. */
void openpete_crash_thread_attach(void) {}
/** @brief Stand-in. */
void openpete_crash_crumb_clear(void) {}

/** @brief Count a condition that does not hold. */
static void check(int ok, const char* what) {
    if (ok) return;
    fprintf(stderr, "FAIL: %s\n", what);
    s_fail++;
}

/** @brief Write a small file. */
static void put(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

/** @brief The mod's step: write the setting it sees; wait while held, and past a cancel when it is stubborn. */
static int step(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    atomic_fetch_add(&s_calls, 1);
    char text[32];
    const int n = snprintf(text, sizeof text, "%lld", (long long)api->config_int(self, "n", 0));
    while (atomic_load(&s_hold) && (atomic_load(&s_stubborn) || !api->cancelled(self))) SDL_Delay(1);
    const int rc = api->output_write(self, "n.txt", text, (uint64_t)n);
    atomic_fetch_add(&s_ended, 1);
    return rc == 0 ? OPENPETE_MOD_PREPARE_DONE : 1;
}

/** @brief An openpete_prep_open_fn that finds this file's step. */
static openpete_prep_step_fn open_step(const char* id, const char* path, int kind, char* why) {
    (void)id; (void)path; (void)kind; (void)why;
    return step;
}

/** @brief Start a task for the mod's present files.
 * @param id The mod's id.
 * @param edits Settings not written yet, or NULL.
 * @param again Run the step in any case. */
static openpete_prep_task_t* start(const char* id, const openpete_mod_edits_t* edits, int again) {
    openpete_prep_setting_t row = { "n", NULL };
    openpete_mod_config_t* cfg = openpete_mod_config_read_edited(s_mod, "test", edits ? edits->n : 0, edits ? edits->rows : NULL);
    openpete_prep_settings_fill(cfg, &row, 1);
    const openpete_prep_inputs_t in = {
        .root = s_root, .mod_id = id, .game = "spyro-1", .mod_dir = s_mod, .engine = "test", .version = 1,
        .settings = &row, .setting_count = 1,
    };
    const openpete_prep_task_desc_t desc = {
        .step = { .in = &in, .config = cfg, .edits = edits, .log_tag = "test", .object = s_object, .open = open_step },
        .again = again,
    };
    openpete_prep_task_t* t = openpete_prep_task_start(&desc);
    openpete_prep_settings_drop(&row, 1);
    if (!t) exit(2);
    return t;
}

/** @brief Poll a task to its end, at most 20 s, and take its outcome. */
static openpete_prep_state_t finish(openpete_prep_task_t* t, openpete_prep_found_t* f) {
    for (int ms = 0; !openpete_prep_task_poll(t); ms++) {
        if (ms > 20000) { fprintf(stderr, "FAIL: a task does not end\n"); exit(1); }
        SDL_Delay(1);
    }
    openpete_prep_task_finish(t, f);
    return f->state;
}

/** @brief Poll a task until it is in a phase, at most 20 s. */
static void reach(openpete_prep_task_t* t, openpete_prep_phase_t phase, const char* label) {
    openpete_prep_progress_t at;
    for (int ms = 0; ms < 20000; ms++) {
        (void)openpete_prep_task_poll(t);
        openpete_prep_task_progress(t, &at);
        if (at.phase == phase && (!label || strcmp(at.label, label) == 0)) return;
        SDL_Delay(1);
    }
    fprintf(stderr, "FAIL: phase %d is not reached (at %d, \"%s\")\n", (int)phase, (int)at.phase, at.label);
    exit(1);
}

/** @brief Poll a task until the mod's code runs: the lane takes a step up a little before that. */
static void inside(openpete_prep_task_t* t) {
    const int seen = atomic_load(&s_ended);
    for (int ms = 0; atomic_load(&s_calls) == seen && ms < 20000; ms++) {
        (void)openpete_prep_task_poll(t);
        SDL_Delay(1);
    }
    reach(t, OPENPETE_PREP_RUNNING, NULL);
}

/** @brief Report whether an outcome is a hit whose file holds a text. */
static int holds(const openpete_prep_found_t* f, const char* want) {
    char path[OPENPETE_PATH_MAX + 16], got[32] = "";
    snprintf(path, sizeof path, "%s/n.txt", f->dir);
    FILE* fp = f->state == OPENPETE_PREP_HIT ? fopen(path, "rb") : NULL;
    if (!fp) return 0;
    got[fread(got, 1, sizeof got - 1, fp)] = 0;
    fclose(fp);
    return strcmp(got, want) == 0;
}

/** @brief Run, hit, rebuild, and a run for a setting that is not in the file. */
static void check_results(void) {
    openpete_prep_found_t f;
    (void)finish(start("a", NULL, 0), &f);
    check(holds(&f, "1") && s_calls == 1, "a missing result is made");
    openpete_prep_found_free(&f);
    (void)finish(start("a", NULL, 0), &f);
    check(holds(&f, "1") && s_calls == 1, "a stored result is found");
    char dir[OPENPETE_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", f.dir);
    openpete_prep_found_free(&f);
    (void)finish(start("a", NULL, 1), &f);
    check(holds(&f, "1") && s_calls == 2 && strcmp(dir, f.dir) != 0, "a rebuild makes another");
    openpete_prep_found_free(&f);

    openpete_mod_edits_t e = { 0 };
    const openpete_mods_cfg_edit_t two = { .key = "n", .type = 'i', .ival = 2 };
    check(openpete_mod_edits_set(&e, &two) == 1 && openpete_mod_edits_set(&e, &two) == 0, "an edit counts once");
    (void)finish(start("a", &e, 0), &f);
    check(holds(&f, "2"), "a run sees a setting that is not written yet, and its result stands");
    openpete_prep_found_free(&f);
    check(openpete_mod_edits_drop(&e, "n") == 1 && e.n == 0, "an edit goes");
    openpete_mod_edits_clear(&e);

    atomic_store(&s_hold, 1);
    openpete_prep_task_t* t = start("a", NULL, 1);
    inside(t);
    put(s_config, "n = 5\n");
    atomic_store(&s_hold, 0);
    check(finish(t, &f) == OPENPETE_PREP_CHANGED, "a setting written during the run ends it as changed");
    openpete_prep_found_free(&f);
    put(s_config, "n = 1\n");
}

/** @brief A float setting is another one exactly when config.toml would hold another value. */
static void check_floats(void) {
    static const struct { double a, b; int same; } k[] = {
        { 1000000.0, 1000001.0, 0 }, { 0.1234567, 0.1234568, 0 }, { 0.1, (double)0.1f, 1 }, { 2.0, 2.0, 1 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        const openpete_mods_cfg_edit_t a = { .key = "f", .type = 'd', .fval = k[i].a }, b = { .key = "f", .type = 'd', .fval = k[i].b };
        char what[96];
        snprintf(what, sizeof what, "%.9g and %.9g are %s", k[i].a, k[i].b, k[i].same ? "one value" : "two values");
        check(openpete_mod_edit_same(&a, &b) == k[i].same, what);
    }
}

/** @brief Cancel in the lookup, behind another step and in a step; then a step that does not stop. */
static void check_cancel(void) {
    openpete_prep_found_t f;
    openpete_prep_counts_t n;
    const int before = s_calls;
    openpete_prep_task_t* t = start("b", NULL, 0);
    openpete_prep_task_cancel(t);
    check(openpete_prep_task_poll(t) == 1, "a lookup ends with its cancel");
    check(finish(t, &f) == OPENPETE_PREP_CANCELLED && s_calls == before, "and nothing ran");
    openpete_prep_found_free(&f);

    atomic_store(&s_hold, 1);
    t = start("b", NULL, 0);
    inside(t);
    openpete_prep_task_t* behind = start("c", NULL, 0);
    reach(behind, OPENPETE_PREP_WAITING, "b");
    openpete_prep_task_cancel(behind);
    check(openpete_prep_task_poll(behind) == 1, "a task that waits for the lane ends with its cancel");
    (void)finish(behind, &f);
    openpete_prep_found_free(&f);
    openpete_prep_task_cancel(t);
    check(finish(t, &f) == OPENPETE_PREP_CANCELLED, "a step that asks ends");
    openpete_prep_found_free(&f);
    openpete_prep_counts(&n);
    check(n.abandoned == 0 && !openpete_prep_lane_blocked(), "none of them was abandoned");

    atomic_store(&s_stubborn, 1);
    t = start("b", NULL, 0);
    inside(t);
    openpete_prep_task_cancel(t);
    reach(t, OPENPETE_PREP_STOPPING, NULL);
    const Uint64 t0 = SDL_GetTicks();
    check(finish(t, &f) == OPENPETE_PREP_CANCELLED, "a step that does not stop is abandoned");
    check(SDL_GetTicks() - t0 >= OPENPETE_PREP_STOP_MS - 200, "after its time");
    openpete_prep_found_free(&f);
    openpete_prep_counts(&n);
    check(n.abandoned == 1 && openpete_prep_lane_blocked(), "and holds the lane");
    const int held = s_calls;
    t = start("a", NULL, 0);
    (void)finish(t, &f);
    check(holds(&f, "1") && s_calls == held, "a stored result needs no lane");
    openpete_prep_found_free(&f);
    t = start("c", NULL, 0);
    reach(t, OPENPETE_PREP_WAITING, "b");
    check(s_calls == held, "a run waits behind it");
    openpete_prep_task_cancel(t);
    (void)finish(t, &f);
    openpete_prep_found_free(&f);
    openpete_prep_counts(&n);
    check(n.active_max == 1, "one step at a time");
}

/** @brief The cases, in an empty directory of this run below the argument. */
int main(int argc, char** argv) {
    snprintf(s_dir, sizeof s_dir, "%s/run-%llu", argc > 1 ? argv[1] : ".", (unsigned long long)SDL_GetPerformanceCounter());
    snprintf(s_root, sizeof s_root, "%s/store", s_dir);
    snprintf(s_mod, sizeof s_mod, "%s/mod", s_dir);
    snprintf(s_object, sizeof s_object, "%s/mod.so", s_dir);
    snprintf(s_config, sizeof s_config, "%s/config.toml", s_mod);
    char src[700];
    snprintf(src, sizeof src, "%s/src", s_mod);
    if (!SDL_CreateDirectory(s_root) || !SDL_CreateDirectory(src)) return 2;
    snprintf(src, sizeof src, "%s/src/main.c", s_mod);
    put(src, "1");
    put(s_object, "object");
    put(s_config, "n = 1\n");
    check_results();
    check_floats();
    check_cancel();
    printf("mod_prepare_task_test: %s\n", s_fail ? "FAILED" : "OK");
    fflush(NULL);
    _Exit(s_fail != 0);   /* the abandoned step's thread still runs */
}
