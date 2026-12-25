/* A line drawn at the fragment's own position in its own texel's colour; a
 * member's text must see the macro that says op_uv_exact() exists. */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

#ifndef OP_HAS_UV_EXACT
#error OP_HAS_UV_EXACT is not defined
#endif

vec4 op_material(vec4 base)
{
    vec2 d = abs(fract(op_uv_exact()) - 0.5);
    vec4 own = op_psx_texel(ivec2(op_uv_exact()));
    return max(d.x, d.y) > 0.4 ? vec4(own.rgb * 0.5, base.a) : base;
}
