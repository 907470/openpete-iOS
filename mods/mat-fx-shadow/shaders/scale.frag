/**
 * @file scale.frag
 * @brief Scale the stock shadow colour by one factor.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_decal.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< r = the factor: 1 gives base itself, 0 darkens nothing */
};

/** @brief Return base with its colour times look.r; alpha passes through. */
vec4 op_material(vec4 base)
{
    return vec4(base.rgb * look.r, base.a);
}
