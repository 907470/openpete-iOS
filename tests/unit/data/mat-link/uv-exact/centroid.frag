/* A member whose interpolateAtCentroid() takes the texel coordinate, which GLSL
 * allows of an interpolated input alone. */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

vec4 op_material(vec4 base)
{
    return vec4(base.rgb * fract(interpolateAtCentroid(vUV).x), base.a);
}
