/**
 * @file below.frag
 * @brief Mark the pixels one of whose runs lies at a texel coordinate below 0.
 *
 * Such a run weighs nothing, so its own colour would show nowhere: a global
 * carries the finding to the pixel's later runs, which paint the mark. This
 * rests on the material's globals passing from run to run. With look.x = 1 a
 * run on texel 0 counts as one below 0, which shows that a finding reaches the
 * picture; were the globals reset between the runs, that would find nothing.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< x = what is marked: 0 a run below 0, 1 a run on texel 0 too, 2 the pixel itself in the first half texel, where a tap can lie below 0 */
};

/** @brief Whether an earlier run of this pixel is to be marked. */
bool found = false;

/** @brief Return base, or magenta where look.x finds its case; rounding alone puts a coordinate a hair below 0, hence the margin. */
vec4 op_material(vec4 base)
{
    bool mark = look.x < 1.5 ? found : any(lessThan(op_uv_exact(), vec2(0.5)));
    found = found || any(lessThan(op_uv(), vec2(look.x == 1.0 ? 0.75 : -0.25)));
    return mark ? vec4(1.0, 0.0, 1.0, 1.0) : base;
}
