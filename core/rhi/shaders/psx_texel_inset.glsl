/* psx_texel_inset.glsl - the step that moves a ground tile's texture corners into the tile.
 *
 * Neighbouring tiles share an edge, and an edge that runs through pixel centres
 * gives each centre to one of them, with a texel coordinate exactly on the border
 * of that tile's art. The interpolated coordinate carries a rounding error, so
 * half of such pixels would read the texel past the border, which belongs to
 * another tile's art: a dotted line along the edge. With the corners a little
 * inside, the coordinate on the edge is inside by more than the error, whichever
 * way the tile is turned or mirrored.
 *
 * core/renderer/nr/nr_uv_corners.h takes the same step for the faces the CPU
 * packs. */
#ifndef OPENPETE_PSX_TEXEL_INSET_GLSL
#define OPENPETE_PSX_TEXEL_INSET_GLSL

/* Texels a corner moves: above the interpolated coordinate's error, and too
 * little to move an edge between two texels by a pixel until a texel covers a
 * thousand of them. nr_uv_corners.h NR_UV_INSET is the same number. */
const float OP_TEXEL_INSET = 1.0 / 2048.0;

/* The step of a coordinate t texels past the lowest corner of its 32-texel block,
 * whose corners stand at 0 and 31. Linear in t: a cut inside the tile moves alike
 * on both of its sides. */
vec2 op_texel_inset(vec2 t)
{
    return OP_TEXEL_INSET - t * (2.0 * OP_TEXEL_INSET / 31.0);
}

#endif /* OPENPETE_PSX_TEXEL_INSET_GLSL */
