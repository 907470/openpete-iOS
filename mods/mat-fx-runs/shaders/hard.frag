/**
 * @file hard.frag
 * @brief Draw every face from the texel at the pixel's own position, as the Modding pages' example does.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< x = where the texel is read: 0 at the pixel's own position, 1 at the run's */
};

/** @brief Return that texel under the stock modulation. */
vec4 op_material(vec4 base)
{
    vec4 t = op_psx_texel(ivec2(look.x < 0.5 ? op_uv_exact() : op_uv()));
    return vec4(op_psx_modulate(t.rgb, op_color().rgb), t.a);
}
