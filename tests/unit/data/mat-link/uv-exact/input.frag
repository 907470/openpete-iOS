/* A member that names the interpolated texel coordinate itself and gives its
 * globals their values before op_material() runs. */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

vec2 at = op_uv();
vec2 own = vUV / vQ;

vec4 op_material(vec4 base)
{
    return vec4(base.rgb * fract(own.x + at.y), base.a);
}
