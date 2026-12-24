/**
 * @file hard.frag
 * @brief Draw every face from the pixel's own texel, as the Modding pages' example does.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief Return the pixel's own texel under the stock modulation. */
vec4 op_material(vec4 base)
{
    vec4 t = op_psx_texel_exact();                           // the same texel in every run
    return vec4(op_psx_modulate(t.rgb, op_color().rgb), t.a);
}
