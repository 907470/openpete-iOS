/* runahead_arm_test - the requested runahead depth outlives the mod that holds
 * runahead off.
 *
 * Links the arming half of runahead.c alone (the linker drops the per-tick
 * half), with the mod gate as a switch. */

#include "runahead.h"
#include "openpete_discontinuity.h"
#include "openpete_interp.h"
#include "openpete_interp_objs.h"
#include "openpete_mods.h"
#include "openpete_state.h"

#include <stdio.h>
#include <string.h>
#include "openpete_thread_roles.h"

static int s_mod_on;   /* a mod that declares no runahead posture is enabled */
static int s_snaps;    /* snapshots allocated and not freed */
static int s_snap_mem;
static int s_fail;

int openpete_mods_runahead_capable(const char** offender) {
    *offender = s_mod_on ? "undeclared" : NULL;
    return !s_mod_on;
}
openpete_state_mem_t* openpete_state_mem_new(void) { s_snaps++; return (openpete_state_mem_t*)&s_snap_mem; }
void openpete_state_mem_free(openpete_state_mem_t* m) { (void)m; s_snaps--; }
int openpete_on_guest_discontinuity(openpete_discontinuity_fn fn) { (void)fn; return 0; }
void openpete_interp_reset(void) {}
void openpete_interp_objs_reset(void) {}

static void expect(const char* what, int requested, int applied) {
    const int r = openpete_runahead_requested(), a = openpete_runahead_get();
    if (r == requested && a == applied && s_snaps == (applied > 0)) return;
    s_fail++;
    printf("FAIL %s: requested %d, applied %d, %d snapshot(s); want %d, %d\n", what, r, a, s_snaps,
           requested, applied);
}

/* The host loop's order when the enabled mod set changes. */
static void mod_set(int on) OP_REQUIRES(sim) {
    s_mod_on = on;
    runahead_disarm();
    runahead_apply_live();
}

/* Stands in for the sim thread. */
static void run_cases(void) {
    OP_ROLE_BIND(sim);
    static openpete_options_t opts;
    opts.runahead = 2;
    host_runahead_seed(&opts);
    expect("seeded, not armed yet", 2, 0);
    runahead_apply_live();
    expect("armed", 2, 2);
    mod_set(1);
    expect("the mod on", 2, 0);
    mod_set(0);
    expect("the mod off again", 2, 2);
    mod_set(1);
    runahead_request(1);
    runahead_apply_live();
    expect("changed while the mod is on", 1, 0);
    mod_set(0);
    expect("the changed depth after the mod", 1, 1);
    mod_set(1);
    runahead_request(0);
    runahead_apply_live();
    mod_set(0);
    if (openpete_runahead_requested() != 0 || openpete_runahead_get() != 0) {
        s_fail++;
        printf("FAIL turned off while the mod is on: came back\n");
    }

    /* The mod is on at the launch. */
    s_mod_on = 1;
    host_runahead_seed(&opts);
    runahead_apply_live();
    expect("the mod on at the launch", 2, 0);
    mod_set(0);
    expect("the mod on at the launch, then off", 2, 2);
}

int main(void) {
    run_cases();
    if (s_fail) { printf("runahead_arm_test: %d failure(s)\n", s_fail); return 1; }
    printf("runahead_arm_test: PASS\n");
    return 0;
}
