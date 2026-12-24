/**
 * @file solid_decal.frag
 * @brief Write a colour of its own on every face, over its transparent texels or around them.
 *
 * The colour is look.rgb in a brightness that runs through its range about
 * ten times each time the depth doubles, so that a see-through face and what
 * lies behind it differ, and an averaged face shows its coverage. It comes in
 * steps of 8/255, which a few averages halve without a remainder, and does
 * not depend on the texel. A run whose op_uv() lies clearly below 0 returns no
 * number, as a root or a logarithm of it can: that spoils the pixel whatever the
 * run weighs. Rounding alone puts the pixel's own coordinate a hair below 0.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_decal.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< rgb = the colour; a = 0 paints every texel, above 0 leaves transparent ones open */
};

/** @brief Return the colour of this depth at every texel, or nothing at a transparent one when look.a is above 0; the alpha is 1 and 0.5 in turn over columns of 16 pixels. */
vec4 op_material(vec4 base)
{
    if (look.a > 0.0 && base.a == 0.0) return vec4(0.0);
    float t = 0.25 + 0.75 * fract(-10.0 * log2(gl_FragCoord.w));
    float below = any(lessThan(op_uv(), vec2(-0.25))) ? uintBitsToFloat(0x7FC00000u) : 0.0;
    return vec4(round(look.rgb * t * 31.875) / 31.875 + below, (int(gl_FragCoord.x) & 16) == 0 ? 1.0 : 0.5);
}
