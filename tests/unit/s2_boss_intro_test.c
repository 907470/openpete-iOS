/* tests/unit/s2_boss_intro_test.c - which boss intro Spyro 2's level warp
 * skips (the func_80019230 entry hook of games/spyro-2/features/levelwarp.c),
 * with no warp in flight in this process, as after the load of a state saved
 * during one: the guest's words alone decide. */
#include "feature_registry.h"
#include "features/levelwarp_ui.h"
#include "openpete_log.h"
#include "openpete_thread_roles.h"
#include "psx_runtime_internal.h"
#include "spyro-2/skip_to_level.h"

#include <stdint.h>
#include <stdio.h>

extern const feature_module_t spyro2_levelwarp_module;

#define STORY        0x80019230u   /* func_80019230 */
#define GAME_STATE   0x800681C8u
#define DESTINATION  0x8006715Cu

/* What the linked module names and the hook does not reach. */
const game_level_table_t spyro2_levels;
const knob_desc_t levelwarp_level_rows[2];
int openpete_speculative;
/** @brief Stub: the test's one thread is the sim thread. */
void op_role__assert_sim(op_role_site_t* site) { (void)site; }
/** @brief Stub. */
void levelwarp_called(levelwarp_t* w) { (void)w; }
/** @brief Stub. */
void levelwarp_on_tick(levelwarp_t* w, CPUState* cpu) { (void)w; (void)cpu; }
/** @brief Stub. */
void levelwarp_register(levelwarp_t* w) { (void)w; }
/** @brief Stub. */
void levelwarp_reset(levelwarp_t* w) { (void)w; }
/** @brief Stub. */
void openpete_logf(openpete_log_level_t level, const char* subsystem, const char* fmt, ...) { (void)level; (void)subsystem; (void)fmt; }
/** @brief Stub. */
void openpete_psxtrace_gate_host_enter(void) {}
/** @brief Stub. */
void openpete_psxtrace_gate_host_leave(void) {}
/** @brief Stub. */
void call_by_address(CPUState* cpu, uint32_t addr) { (void)cpu; (void)addr; }
/** @brief Stub. */
int spyro2_skip_gameplay_live(CPUState* cpu) { (void)cpu; return 0; }
/** @brief Stub. */
void spyro2_skip_set(int number) { (void)number; }
/** @brief Stub. */
int spyro2_skip_target(void) { return 0; }

static uint32_t s_state, s_destination;
static int      s_stores;

/** @brief Read one of the two words the hook asks for; any other reads 0. */
static uint32_t read_word(uint32_t addr) {
    return addr == GAME_STATE ? s_state : addr == DESTINATION ? s_destination : 0u;
}

/** @brief Count a store. */
static void write_word(uint32_t addr, uint32_t value) { (void)addr; (void)value; s_stores++; }

int main(void) {
    static const struct { uint32_t state, k, destination; int skipped; } k_case[] = {
        { 8, 6, 46, 1 },    /* a warp to Gulp out of Summer Forest: not Crush's intro */
        { 8, 10, 26, 1 },   /* a warp to Crush out of Autumn Plains: not Gulp's */
        { 8, 6, 66, 1 },
        { 8, 6, 26, 0 },    /* the game's own entries */
        { 8, 10, 46, 0 },
        { 8, 14, 66, 0 },   /* Ripto's */
        { 8, 6, 11, 0 },    /* no boss */
        { 5, 6, 46, 0 },    /* another state */
    };
    const feature_dispatch_entry_t* hook = spyro2_levelwarp_module.dispatch_table;
    while (hook->addr && hook->addr != STORY) hook++;
    int bad = !hook->addr;
    for (size_t i = 0; !bad && i < sizeof k_case / sizeof k_case[0]; i++) {
        CPUState cpu = { .read_word = read_word, .write_word = write_word };
        cpu.a0 = k_case[i].k;
        s_state = k_case[i].state;
        s_destination = k_case[i].destination;
        s_stores = 0;
        const int got = hook->fn(&cpu, STORY);
        if (got != k_case[i].skipped || s_stores != (got ? 3 : 0)) {
            printf("FAIL case %zu: skipped %d, %d stores\n", i, got, s_stores);
            bad = 1;
        }
    }
    printf("s2_boss_intro_test: %s\n", bad ? "FAIL" : "PASS");
    return bad;
}
