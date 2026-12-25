/**
 * @file nan.frag
 * @brief Draw the hue of what lies above a floor, which divides 0 by 0 at a dark texel.
 *
 * No component it returns passes 0.6 of full brightness, except where the
 * division gives no number.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief Return the hue of base at 0.6 of full brightness. */
vec4 op_material(vec4 base)
{
    vec3 b = max(base.rgb - 0.25, 0.0);
    float m = max(b.r, max(b.g, b.b));
    return vec4(b / m * 0.6, base.a);
}
