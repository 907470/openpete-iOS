#ifndef PSX_RUNTIME_SITES_H
#define PSX_RUNTIME_SITES_H

/**
 * @file psx_runtime_sites.h
 * @brief Functions the recompiler calls at the sites a game's channel_sites.txt names.
 *
 * Only a game with such a table has generated code that calls them: its
 * module is compiled with `-include psx_runtime_sites.h`, and the header is
 * staged with that game's first-boot manifest, so a change here recompiles
 * no other game.
 */
#include "psx_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @name Moby vertex-stream address hooks
 * Replace the final shift of the game's frame-word field decode: the `srl`
 * of `sll r,r,11 ; srl r,r,11|10`, whose source holds the frame word
 * shifted left by 11, or the `sll` of `and r,w,0x1FFFFF ; sll r,r,1`,
 * whose source holds the masked field. The hook recovers the 21-bit field
 * and maps it through the vertex-stream handle table.
 * A field below the handle bound that names no bound handle yields 0;
 * a field at or above the bound is a plain guest address and passes
 * through with the value the `srl` produces.
 * @{ */

/** @brief Return the vertex-stream address the game's `srl rd, rt, 11` decode yields.
 *
 * @param rt The `srl` source register value.
 * @return The bound handle's guest address, 0 for an unbound handle, or `rt >> 11` for a plain address. */
uint32_t psx_runtime_vstream_moby(uint32_t rt);

/** @brief Return the vertex-stream address the game's `srl rd, rt, 10` decode yields.
 *
 * @param rt The `srl` source register value.
 * @return The bound handle's guest address, 0 for an unbound handle, or `rt >> 10` for a plain address. */
uint32_t psx_runtime_vstream_halved(uint32_t rt);

/** @brief Return the vertex-stream address the game's `and rd, w, 0x1FFFFF ; sll rd, rd, 1` decode yields.
 *
 * Replaces the `sll` of the mask-and form of Spyro's halved field decode
 * (func_80048D10, which builds the mask with `lui`/`ori`).
 * @param rt The `sll` source register value: the frame word masked to 21 bits.
 * @return The bound handle's guest address, 0 for an unbound handle, or `rt << 1` for a plain address. */
uint32_t psx_runtime_vstream_halved_field(uint32_t rt);
/** @} */

/**
 * @name Sparkle cull hook
 * A call the recompiler inserts into the Spyro 1 sparkle renderer. It
 * gives the sparkle clip test the unsaturated screen X of the latest
 * projected vertex (the canonical-SX values below).
 * @{ */

/** @brief Return the latest vertex's 4:3 screen X, shifted left by 16, for the sparkle clip test.
 *
 * Replaces the value the game shifts into `a1`, so the sparkle kill
 * decision and the g_Sparkles slot use do not depend on the display
 * aspect.
 * @return `(openpete_canonical_sx2_q16 >> 16) << 16`. */
int32_t psx_runtime_sparkle_canon_sx(void);
/** @} */

/** @brief Append one terrain vertex's world position and the camera to the file named by OPENPETE_ENVVERT_LOG.
 *
 * The recompiler inserts the call into the terrain vertex transform of
 * Spyro 1 (after the `lw $a0, 4($s1)` that loads a vertex's second
 * world word in func_800258F0). Each call writes one 48-byte record: the
 * host yield counter, the vertex pointer, the two packed world words, the
 * camera position and the nine shorts of g_Camera's view matrix. OPENPETE_ENVVERT_LOG_SKIP sets the first counter
 * value logged and OPENPETE_ENVVERT_LOG_FRAMES the count of counter values
 * (default 80) before the file closes. Reads guest RAM, writes none, and
 * returns at once when OPENPETE_ENVVERT_LOG is unset.
 * @param cpu The guest CPU state.
 * @param w0 First packed world word (`v0`).
 * @param w1 Second packed world word (`a0`).
 * @param s1 Guest address of the vertex.
 * @param s7 Camera X from +0x28 of the camera block, shifted right by 4.
 * @param t8 Camera Y from +0x2C, shifted right by 4.
 * @param t9 Camera Z from +0x30, shifted right by 4. */
void openpete_envvert_probe(void* cpu, uint32_t w0, uint32_t w1,
                            uint32_t s1, uint32_t s7, uint32_t t8,
                            uint32_t t9);

#ifdef __cplusplus
}
#endif

#endif /* PSX_RUNTIME_SITES_H */
