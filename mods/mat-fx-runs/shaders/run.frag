/**
 * @file run.frag
 * @brief Draw every face from the texel at the pixel's position in the page of the run's texel.
 *
 * Past a tile's edge a run has the neighbouring tile's page and CLUT, so there
 * this reads a texel the pixel does not show.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief Return that texel under the stock modulation. */
vec4 op_material(vec4 base)
{
    vec4 t = op_psx_texel(ivec2(op_uv_exact()));
    return vec4(op_psx_modulate(t.rgb, op_color().rgb), t.a);
}
