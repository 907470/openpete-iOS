/* core/renderer/nr/nr_pack_fog.h - the fog of a replaced terrain texture,
 * fitted from the CLUT rows the game fogs with; defined in native_render.c. */
#ifndef OPENPETE_NR_PACK_FOG_H
#define OPENPETE_NR_PACK_FOG_H

/* The terrain fog ladder is exactly 16 rows (delta 0..15); anything outside
 * that is not a ladder row and must never reach the CLUT arithmetic, which
 * would index VRAM out of bounds. */
#define TP_FOG_DELTA_MAX 15

/* Terrain fog for a REPLACED texture.
 *
 * Unreplaced terrain fogs for free: the material simply points at a greyer,
 * pre-baked palette row further down the CLUT (base_y + delta). A replacement
 * has no palette - it is host RGBA - so that mechanism cannot reach it, and a
 * replaced tile would otherwise render at full saturation while the terrain
 * around it fades into the distance.
 *
 * The two palette rows ARE the fog specification for this texture, so derive
 * the transform from them instead of assuming a global fog colour: fit
 * out = a*in + b per channel by least squares over the palette entries. The
 * ladder turns out to be very close to affine (measured over 390 ladder steps
 * on 26 base CLUTs: mean error 2.7/255, p95 3.3, versus 34.0 for applying no
 * fog at all). Fitting per channel rather than as a blend-toward-one-colour
 * matters - the blend rate varies widely between textures (t at delta 15
 * measured 0.825 +- 0.326), so a single global fog constant would be wrong
 * for most of them.
 *
 * Entries that are the 0x0000 transparency sentinel in the base row carry no
 * colour and are excluded. A base row with no spread gives the slope no
 * signal, so fall back to a pure offset, which preserves the replacement's
 * own detail rather than flattening it to a constant. */
typedef struct { float a[3], b[3]; } tp_fog_xform;

/** @brief Fit the per-channel linear transform between a CLUT row and its fogged row.
 *
 * Least-squares fit of out = a * in + b over the 5-bit channels of the entries
 * that are not the 0x0000 sentinel, in the base row against the row at (base_y
 * + delta) & 0x1FF. A base row with no spread gives an offset-only transform.
 * The output is the identity when VRAM is unavailable, delta is outside
 * 1..TP_FOG_DELTA_MAX, clut_x or base_y is out of range, or the row would run
 * past the VRAM width.
 * @param clut_x CLUT x in VRAM.
 * @param base_y CLUT row of the unfogged palette, 0 to 511.
 * @param delta Fog rung, the row offset of the fogged palette.
 * @param bpp 8 reads 256 entries, any other value 16.
 * @param out Receives a[c] and b[c] per RGB channel; b is in 0..1 colour units. */
void nr_tp_fog_affine(int clut_x, int base_y, int delta, int bpp,
                      tp_fog_xform *out);

#endif /* OPENPETE_NR_PACK_FOG_H */
