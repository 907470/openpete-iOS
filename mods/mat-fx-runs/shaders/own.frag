/**
 * @file own.frag
 * @brief Draw stripes four texels wide at the texel coordinate the row picks.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< x = the coordinate: 0 the global at, 1 op_uv(), 2 op_uv_exact() */
};

/* Initialised before op_material() runs, so it holds the pixel's own position. */
vec2 at = op_uv();

/** @brief Return base, red on every other stripe. */
vec4 op_material(vec4 base)
{
    if (base.a == 0.0) return base;
    vec2 uv = look.x < 0.5 ? at : look.x < 1.5 ? op_uv() : op_uv_exact();
    return vec4(mix(base.rgb, vec3(1.0, 0.0, 0.0), step(0.5, fract(uv.x / 8.0))), base.a);
}
