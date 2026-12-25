/* Paints from the texel itself: its colour passes 1 in a filter run, where the
 * dispatcher bounds it for the next member. */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

vec4 op_material(vec4 base)
{
    vec4 t = op_psx_texel(ivec2(op_uv()));
    return vec4(op_psx_modulate(t.rgb, op_color().rgb), t.a);
}
