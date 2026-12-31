/* ground_texels.h - where the texels of a ground record's four quadrants lie
 * in VRAM, and the ones along its edges. */
#ifndef OPENPETE_GROUND_TEXELS_H
#define OPENPETE_GROUND_TEXELS_H

#include "ground_join.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One HQ quadrant of a record as the source words need it: valid (textured,
 * its corner UVs an axis-aligned 31-texel square), the block origin lo, the
 * unit steps ex and ey along TL->TR and TL->BL in texels, the first texel of
 * the block in the VRAM image (column in units of the depth, row), the depth
 * class, the material bits of the drawn face's word 0 and the packed CLUT. */
typedef struct {
    int      ok;
    int      lo[2], ex[2], ey[2], at[2];
    uint32_t bp, mat, clut;
} ground_quad_t;

/** @brief Decode one record entry of the neighbour table (OPTC_NBR_MAGIC) into a quadrant.
 * @param e The entry's four words.
 * @param Q Receives the quadrant; only ok is meaningful when it is 0. */
void ground_quad_make(const uint32_t* e, ground_quad_t* Q);

/* What the edges are read from: the table's record words, and 1024 by 512
 * texels, or NULL for the CPU's VRAM as it is. */
typedef struct {
    const uint32_t* rec;
    const uint16_t* vram;
} ground_texels_t;

/** @brief Read the drawn texels a record's face has along its four edges (ground_read_fn).
 * @param ctx What to read from, a ground_texels_t.
 * @param r The record.
 * @param w Receives per edge its outermost row and the one inside it, in the edge's direction.
 * @return 0 for a record with a quadrant that names no texels. */
int ground_texels_read(void* ctx, uint32_t r, uint16_t w[4][2][GROUND_SIDE_TEXELS]);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GROUND_TEXELS_H */
