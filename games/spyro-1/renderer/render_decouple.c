// games/spyro-1/renderer/render_decouple.c - the sparkle clip hook the
// recompiler calls at r_particles.s 0x80058648 (generated from
// games/spyro-1/manifest/render_channels.toml, channel
// sparkle_alloc_state). It reads the canonical-SX FIFO the GTE fills
// (openpete_canonical_sx*_q16, core/renderer/widescreen.c). No Spyro
// addresses here: the address anchoring lives in the recompiler and the
// manifest.

#include "psx_runtime_host.h"
#include "psx_runtime_sites.h"

#include <stdint.h>

/* Sparkle render-cull left/right clip: substitute $a1 with the canonical SX
 * (q16, re-shifted) in place of the game's `sll $a1, $a3, 16` of SXY2. */
int32_t psx_runtime_sparkle_canon_sx(void) {
    return (int32_t)((uint32_t)(openpete_canonical_sx2_q16 >> 16) << 16);
}
