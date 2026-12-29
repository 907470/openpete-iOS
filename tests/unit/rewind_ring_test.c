/* rewind_ring_test - the keyframe cadence of the rewind ring across a rewind:
 * the first keyframe after a held rewind is due with the frame the timeline
 * landed on, and the window keeps every older keyframe.
 *
 * A snapshot is the frame it was saved at; the arena page store is stubbed. */

#include "openpete_rewind.h"
#include "openpete_discontinuity.h"
#include "openpete_input_log.h"
#include "openpete_mods.h"
#include "openpete_rewind_pages.h"
#include "openpete_thread_roles.h"
#include "openpete.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned s_frame;   /* the frame the timeline is at */
static int s_saves;        /* snapshots taken */
static int s_fail;

openpete_state_mem_t* openpete_state_mem_new(void) { return (openpete_state_mem_t*)malloc(1); }
void openpete_state_mem_free(openpete_state_mem_t* m) { free(m); }
int openpete_state_mem_save(openpete_state_mem_t* m, const CPUState* cpu, unsigned frame) {
    (void)m; (void)cpu; (void)frame;
    s_saves++;
    return 0;
}
int openpete_state_mem_load(const openpete_state_mem_t* m, CPUState* cpu, unsigned* frame, int quiet) OP_REQUIRES(sim) {
    (void)m; (void)cpu; (void)frame; (void)quiet;
    return 0;
}
void openpete_state_mem_arena_external(openpete_state_mem_t* m) { (void)m; }
openpete_park_site_t openpete_state_mem_site(const openpete_state_mem_t* m) {
    (void)m;
    return (openpete_park_site_t){ 0u, 0u };
}
void openpete_mods_arena_immutable_check(const char* when) { (void)when; }
int input_log_count(void) { return (int)s_frame; }
int openpete_on_guest_discontinuity(openpete_discontinuity_fn fn) { (void)fn; return 0; }
void openpete_rewind_window_set(int seconds) { (void)seconds; }

int rwp_capture(rwp_table_t* t) { (void)t; return 0; }
void rwp_compare_begin(rwp_table_t* k, const rwp_table_t* target) { (void)k; (void)target; }
uint32_t rwp_compare_remaining(void) { return 0; }
uint32_t rwp_compare_step(uint32_t max_pages) { (void)max_pages; return 0; }
void rwp_release(rwp_table_t* t) { (void)t; }
void rwp_table_free(rwp_table_t* t) { (void)t; }
void rwp_restore(const rwp_table_t* t) { (void)t; }
uint32_t rwp_store_trim(void) { return 0; }
rwp_stats_t rwp_stats(void) { return (rwp_stats_t){0}; }

static void check(const char* what, long got, long lo, long hi) {
    if (got >= lo && got <= hi) return;
    s_fail++;
    printf("FAIL %s: got %ld, want %ld to %ld\n", what, got, lo, hi);
}

static long newest(void) {
    const openpete_rewind_kf_t* kf = openpete_rewind_pick(s_frame, NULL);
    return kf ? (long)kf->frame : -1;
}
static long oldest(void) {
    for (unsigned f = 0; f <= s_frame; f++)
        if (openpete_rewind_pick(f, NULL)) return (long)f;
    return -1;
}
/* Ticks of two VBLs up to a frame, as the host loop calls the ring. */
static void play_to(unsigned frame) {
    while (s_frame < frame) { openpete_rewind_on_iter(NULL, s_frame, 1); s_frame += 2; }
}
/* A held rewind down to a frame, a tick per iteration. */
static void rewind_to(unsigned frame) {
    while (s_frame > frame) {
        openpete_rewind_on_iter(NULL, s_frame, 1);
        s_frame -= 2;
        openpete_rewind_drop_after(s_frame);
    }
}

int main(void) {
    openpete_rewind_configure(10);
    s_frame = 0;
    play_to(1000);
    check("newest keyframe after 1000 VBLs", newest(), 960, 960);
    check("oldest keyframe of a 10 s window", oldest(), 360, 360);

    const int before = s_saves;
    rewind_to(700);
    check("snapshots taken while the key was held", s_saves - before, 0, 0);
    check("keyframe under the landing", newest(), 660, 660);
    play_to(780);
    check("newest keyframe 80 VBLs after the rewind", newest(), 720, 760);
    play_to(1000);
    check("newest keyframe where the rewind began", newest(), 941, 998);
    check("oldest keyframe, none given up for the rewound span", oldest(), 360, 420);

    /* A second rewind lands within a keyframe interval of the first's end. */
    rewind_to(970);
    play_to(972);
    check("the keyframe a short rewind keeps", newest(), 912, 972);

    if (s_fail) { printf("rewind_ring_test: %d failure(s)\n", s_fail); return 1; }
    printf("rewind_ring_test: PASS\n");
    return 0;
}
