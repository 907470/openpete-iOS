/**
 * @file ids.frag
 * @brief Draw magenta where a specialization constant of the material's own lost its default, else the stock picture.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief The row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 look;     /**< x = 1 draws magenta everywhere, the control */
};

/* Ids the material contract does not declare, though engine stages do. */
layout(constant_id = 1) const int own_1 = 77;
layout(constant_id = 5) const int own_5 = 77;
layout(constant_id = 10) const int own_10 = 77;
layout(constant_id = 100) const int own_100 = 77;

/** @brief Return the stock colour, or magenta. */
vec4 op_material(vec4 base)
{
    bool kept = own_1 == 77 && own_5 == 77 && own_10 == 77 && own_100 == 77;
    return kept && look.x < 0.5 ? base : vec4(1.0, 0.0, 1.0, base.a);
}
