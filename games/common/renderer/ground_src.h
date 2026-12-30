/* ground_src.h - the neighbour table's source blocks (OPTC_NBR_SRC_WORDS):
 * where the taps past one ground tile's edge are read. */
#ifndef OPENPETE_GROUND_SRC_H
#define OPENPETE_GROUND_SRC_H

#include "ground_texels.h"
#include "openpete_terrain_cache.h"   /* OPTC_NBR_* */

#ifdef __cplusplus
extern "C" {
#endif

/* What a source block is made from: every record's decoded quadrants, the
 * group's key and whether its record scrolls. */
typedef struct {
    const ground_quad_t (*rec)[4];
    const ground_key_t* K;
    int                 scr;
} ground_src_from_t;

/** @brief Write one source block: the 8 words of a quadrant under a group's key, and in the high halves of words 1 and 3 the drawn face the block holds for.
 *
 * That identity (OPTC_NBR_SRC_ID) is 0, which no face has, on a quadrant
 * that is not valid or not on a 32-texel block.
 * @param S What the block is made from.
 * @param q The quadrant.
 * @param w Receives the block's 16 words. */
void ground_src_block(const ground_src_from_t* S, int q, uint32_t* w);

/** @brief Write the source blocks of the flat tiles: block 0 zero, block n the sides n names (1 U min, 2 U max, 4 V min, 8 V max) continuing the tile (terrain_shade.glsl op_nbr_flat).
 * @param w Receives OPTC_NBR_SRC_FLAT blocks. */
void ground_src_flat(uint32_t* w);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GROUND_SRC_H */
