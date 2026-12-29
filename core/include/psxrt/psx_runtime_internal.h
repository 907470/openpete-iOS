#ifndef PSX_RUNTIME_INTERNAL_H
#define PSX_RUNTIME_INTERNAL_H

/**
 * @file psx_runtime_internal.h
 * @brief Functions and data the recompiled code of every game calls or reads in the engine, beyond ::CPUState.
 *
 * Every generated C file includes this header. The engine sources that
 * define these symbols or call into the generated code include it too.
 * It is staged with the first-boot module source kit, which every game's
 * module is keyed by, so a declaration belongs here only when every game's
 * generated code may use it: what one game's call sites name is declared in
 * psx_runtime_sites.h, what the engine alone uses in psx_runtime_host.h.
 * It is not shipped in the mod SDK, which carries psx_runtime.h alone. Like
 * psx_runtime.h it includes only `<stdint.h>`.
 */
#include "psx_runtime.h"

/**
 * @brief Storage-class prefix for an engine data symbol the recompiled module reads or writes.
 *
 * A Windows module build (`OPENPETE_RECOMP_MODULE_BUILD` defined) marks
 * the symbol `__declspec(dllimport)` so the module reaches it through the
 * executable's import table; every other build expands it to nothing.
 */
#if defined(_WIN32) && defined(OPENPETE_RECOMP_MODULE_BUILD)
#  define OPENPETE_ABI_DATA __declspec(dllimport)
#else
#  define OPENPETE_ABI_DATA
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Call the guest function at a computed address: a `jr`/`jalr` target or a BIOS vector.
 *
 * The generated code calls it where the target is a register value. The
 * address resolves through the loaded recompiled module's dispatch, then
 * the BIOS service tables at 0xA0, 0xB0 and 0xC0. An address that resolves
 * nowhere is logged, `v0` and `v1` are set to 0, and the game fiber yields
 * to the host without counting a VBL.
 * @param cpu The caller's CPU state.
 * @param addr The guest address called. */
void call_by_address(CPUState* cpu, uint32_t addr);

/** @brief Entry check the generated code runs at the start of every recompiled function.
 *
 * Runs the engine's per-entry hooks (hang watchdog, pad-read probe,
 * halt-at-PC dump, oracle anchors, the oracle's clock replay) and then the
 * registered game's override (psx_set_override_dispatch_game), when it has one.
 * @param cpu The CPU state at function entry.
 * @param addr The guest address of the function entered.
 * @return Nonzero when a hook handled the call and the recompiled body must not run. */
int psx_override_dispatch(CPUState* cpu, uint32_t addr);

/** @brief Handle a recompiled `syscall` instruction.
 *
 * `a0` = 1 (EnterCriticalSection) masks interrupts and returns in `v0` 1
 * when they were enabled, else 0; `a0` = 2 (ExitCriticalSection) unmasks
 * them and delivers a VBLANK latched while they were masked. Any other
 * function is logged and changes no state.
 * @param cpu The caller's CPU state.
 * @param code Bits 6 to 25 of the instruction word. */
void psx_syscall(CPUState* cpu, uint32_t code);

/** @brief Count one iteration of a polling loop and, once a VBL's worth of guest instructions has accumulated, offer a VBL.
 *
 * The recompiler emits the call on the back-edge of a loop whose body
 * stores nothing, calls only pure leaves and loads, on the back-edge of
 * a device-status poll: a store-free body whose one call returns the v0 the
 * branch tests, into a call closure that reaches a device-status thunk and
 * never VSync, and on the back-edge of a call-carrying spin: a store-free
 * body that carries no register across iterations and calls only
 * functions whose call closure never reaches VSync (kernel calls allowed),
 * at least one of which makes a kernel call.
 * A call-carrying spin's iteration adds its count only when the previous
 * poll was its own and no VBL arrived since; any other iteration adds
 * nothing. Each call adds the body's static instruction count; at one
 * VBL of instructions at one instruction per cycle (33868800 x 37609 /
 * 2250000) a quantum is reached. Under the oracle's schedule the quantum
 * delivers only a VBLANK the reference shows taken before its next row; off
 * it, a pure spin and a device-status poll receive a VBL, a counted poll
 * none. Every register is preserved. The count restarts at every VBL.
 * @param cpu The looping function's CPU state.
 * @param header The loop's header address.
 * @param insns The body's instruction count, its pure leaves' included; a
 *        device-status poll counts its body alone.
 * @param pure The site kind: 1 for a pure spin (no register carries a value
 *        across iterations except through a load), 2 for a device-status
 *        poll, 3 for a call-carrying spin, 4 for a deferred call-carrying
 *        spin the resident overlay answered, 5 for one it did not (counted
 *        in the census, adds nothing), 0 for a counted poll. */
void psx_loop_poll(CPUState* cpu, uint32_t header, uint32_t insns, uint32_t pure);

/** @brief Poll a call-carrying spin whose callee lies in the overlay window, deciding its closure against the resident overlay.
 *
 * The main EXE is translated before any overlay, so a loop calling an
 * overlay function by constant address carries the callee here. The
 * resident overlay's quiet table (psx_quiet_<name>) answers whether the
 * callee's call closure is quiet, VSync-free and makes a kernel call, and
 * its cheapest return cost; an answered poll is psx_loop_poll kind 4 with that cost added, any
 * other kind 5.
 * @param cpu The looping function's CPU state.
 * @param header The loop's header address.
 * @param insns The body's instruction count without the deferred callee.
 * @param callee The overlay function the body calls. */
void psx_loop_poll_deferred(CPUState* cpu, uint32_t header, uint32_t insns, uint32_t callee);

/** @brief Execute one GTE command against the GTE register banks in @p cpu.
 *
 * Every recompiled `cop2` command instruction calls it; core/psx/gte.c
 * defines it.
 * @param cpu CPU state whose gte_data and gte_ctrl the command reads and writes.
 * @param cmd The instruction's low 25 bits: the command number and its sf, lm, mx, v and cv fields. */
void gte_execute(CPUState* cpu, uint32_t cmd);

/**
 * @brief Guest address of the `cop2` instruction that issued the latest gte_execute call; 0 when unknown.
 *
 * The generated code stores the address immediately before each
 * gte_execute call; the GTE instruments attribute commands with it.
 */
OPENPETE_ABI_DATA extern uint32_t openpete_gte_caller_pc;

/**
 * @brief Guest base address of Spyro 1's g_SonyImage scratch pool.
 *
 * Core defines it once; openpete_game_runtime_register sets it to the
 * registered descriptor's sony_image_base, the pool's address in that
 * game's executable, before any recompiled code runs. The recompiler
 * replaces every `lui`/`addiu` address pair that lands inside the window
 * the game's recomp.conf SONY_IMAGE_WINDOW names with this base plus the
 * pair's offset into it; a game with no window never reads it.
 */
OPENPETE_ABI_DATA extern uint32_t psx_runtime_g_sony_image_base;

#ifdef __cplusplus
}
#endif

#endif /* PSX_RUNTIME_INTERNAL_H */
