// games/common/features/pad_reread.c - the pad data a VBLANK inside the
// tick's work leaves for the game's raw read of the pad buffer.
//
// Spyro 2 and 3 play a recorded demo by copying each recorded pad into the
// buffer libpad fills, and end that step by storing a rest pad there. Later
// in the same tick, behind the scene build, a second function reads the
// buffer raw for a pressed button (game_layout.pad_reread.reader). On the
// console the work between the two is mostly longer than the time to the next
// VBLANK, whose handler puts the controller's data back into the buffer, and
// the function sees the player's press. Here the work takes no guest time
// and every VBLANK falls in a VSync wait, after the read, which would find
// the rest pad on every tick.
//
// The hook makes the buffer half of that VBLANK at the function's entry:
// libpad's last pad data goes into the buffer (psyq_pad_rewrite_last). It
// delivers no VBLANK and moves no counter. The data is what the tick's last
// VBLANK read, so of a tick's two samples the second is the one seen, as in
// Spyro 1, whose check reads the buffer at the tick's start. The console
// also has ticks whose work ends before the VBLANK, where the press is seen a
// tick or more later; without a guest CPU clock they cannot be told apart.
//
// Under the clock replay the schedule delivers each VBLANK where the
// reference took it, inside the work included, and the hook does nothing.
// The bytes stored come from the latch pack, so a tick run again by a rewind
// or a runahead speculation stores the same ones.

#include "feature_registry.h"
#include "game_layout.h"
#include "openpete_fiber.h"          /* openpete_speculative */
#include "openpete_log.h"
#include "openpete_psxtrace.h"       /* openpete_sched_clock_replay */
#include "openpete_thread_roles.h"
#include "psx_runtime_internal.h"    /* CPUState + its read callbacks */
#include "psyq/psyq_game_hooks.h"    /* psyq_pad_rewrite_last */

#include <stdint.h>

#define PR (game_layout.pad_reread)

/* Committed ticks the hook wrote the buffer on, and those of them whose data
 * held a pressed button. */
static uint64_t s_writes OP_GUARDED_BY(sim) = 0;
static uint64_t s_pressed OP_GUARDED_BY(sim) = 0;

/** @brief Store libpad's last pad data into the pad buffer at the reader's entry, while its gate word holds the gate value.
 *
 * @param cpu The guest CPU state.
 * @param addr The reader's entry, unused.
 * @return 0 always; the stock body runs after the hook. */
static int pad_reread_on_entry(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim);
    (void)addr;
    if (cpu->read_word(PR.gate_word) != PR.gate_value) return 0;
    if (openpete_sched_clock_replay()) return 0;
    const uint8_t* pad = psyq_pad_rewrite_last(cpu);
    if (!pad || openpete_speculative) return 0;
    s_writes++;
    s_pressed += pad[0] == 0u && (pad[2] & pad[3]) != 0xFFu;
    return 0;
}

static feature_dispatch_entry_t s_dispatch[] OP_GUARDED_BY(sim) = {
    { 0u, pad_reread_on_entry, 0u },
    { 0u, NULL, 0u },
};

/** @brief Bind the hook to the reader the game's layout names.
 *
 * @param opts Unused. */
static void pad_reread_apply_options(const openpete_options_t* opts) {
    OP_ROLE_ASSERT(sim);
    (void)opts;
    s_dispatch[0].addr = PR.reader;
}

/** @brief Log how many ticks the hook wrote the buffer on; nothing when it never did. */
static void pad_reread_shutdown(void) {
    OP_ROLE_ASSERT(sim);
    if (s_writes)
        OPL_INFO_F("pad-reread", "%llu tick(s) given the last pad data, %llu with a button pressed",
                   (unsigned long long)s_writes, (unsigned long long)s_pressed);
}

const feature_module_t pad_reread_module = {
    .name           = "pad-reread",
    .apply_options  = pad_reread_apply_options,
    .shutdown       = pad_reread_shutdown,
    .dispatch_table = s_dispatch,
};
