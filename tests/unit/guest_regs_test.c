/* tests/unit/guest_regs_test.c - the registers and the stack of a guest
 * callback run for an interrupt.
 *
 * A stand-in for the guest's memory holds a data table and an interrupt
 * stack. The callback is what a compiled one does on entry: it takes a frame
 * below sp and stores ra in it. */
#include "openpete_guest_regs.h"

#include <stdio.h>
#include <string.h>

#define TOP   0x8006B2E0u
#define FLOOR (TOP - OPENPETE_INTERRUPT_STACK_BYTES)
#define TABLE 0x801DD14Cu

static uint32_t s_low[0x200000 / 4]; /* main RAM, by word */
static uint32_t s_seen_sp;           /* sp on the last callback's entry */
static int      s_fail = 0;

/** @brief Print a failed check and mark the test failed.
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    s_fail = 1;
}

/** @brief Run a callback for an interrupt as the thunk layer does: save, switch, call, restore.
 * @param cpu Guest CPU state.
 * @param top The interrupt stack's initial sp.
 * @param depth Callbacks still to run inside this one. */
static void interrupt(CPUState* cpu, uint32_t top, int depth) {
    openpete_guest_regs_t saved;
    openpete_guest_regs_save(cpu, &saved);
    openpete_guest_regs_interrupt_sp(cpu, top);
    s_seen_sp = cpu->sp;
    cpu->ra = 0xDEADBEEFu + (uint32_t)depth;
    cpu->sp -= 24u;
    const uint32_t slot = ((cpu->sp + 16u) & 0x1FFFFFu) / 4u;
    s_low[slot] = cpu->ra;
    if (depth) interrupt(cpu, top, depth - 1);
    check(s_low[slot] == 0xDEADBEEFu + (uint32_t)depth, "an inner callback leaves the outer one's frame alone");
    openpete_guest_regs_restore(cpu, &saved);
}

/** @brief Run every case.
 * @return 0 when all hold. */
int main(void) {
    static uint32_t before[0x200000 / 4];
    static CPUState cpu;
    for (uint32_t i = 0; i < 0x200000 / 4; i++) s_low[i] = i * 0x01000193u;
    memcpy(before, s_low, sizeof(before));

    cpu.sp = TABLE;
    cpu.ra = 0x80021EF0u;
    interrupt(&cpu, TOP, 0);
    check(cpu.sp == TABLE && cpu.ra == 0x80021EF0u, "the interrupted code has its registers back");
    check(s_seen_sp == TOP, "the callback starts at the stack's top");
    for (uint32_t i = 0; i < 0x200000 / 4; i++) {
        const uint32_t at = 0x80000000u + i * 4u;
        if (s_low[i] != before[i]) check(at >= FLOOR && at < TOP, "nothing outside the interrupt stack is written");
    }
    check(s_low[((TABLE - 8u) & 0x1FFFFFu) / 4u] == before[((TABLE - 8u) & 0x1FFFFFu) / 4u], "the word below the table is the table's");

    interrupt(&cpu, TOP, 3);
    check(s_seen_sp == TOP - 3u * 24u, "a callback inside a callback goes on below it");

    const struct { const char* what; uint32_t sp, seen; } edges[] = {
        {"sp at the top stays", TOP, TOP},
        {"sp just above the top is switched", TOP + 4u, TOP},
        {"the stack's last word stays", FLOOR + 4u, FLOOR + 4u},
        {"sp at the stack's floor is switched", FLOOR, TOP},
        {"sp 0 is switched", 0u, TOP},
        {"sp in the scratchpad is switched", 0x1F800100u, TOP},
        {"the game's own stack is switched", 0x801FFFE0u, TOP},
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        cpu.sp = edges[i].sp;
        openpete_guest_regs_interrupt_sp(&cpu, TOP);
        check(cpu.sp == edges[i].seen, edges[i].what);
        cpu.sp = edges[i].sp;
        openpete_guest_regs_interrupt_sp(&cpu, 0u);
        check(cpu.sp == edges[i].sp, "a game that names no stack keeps sp");
    }
    if (!s_fail) printf("guest_regs_test: PASS\n");
    return s_fail;
}
