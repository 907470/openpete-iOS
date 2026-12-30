/**
 * @file own.vert
 * @brief A vertex stage of the mod's own for moby shadows, drawing what the engine's draws.
 *
 * It includes nothing of the engine's. The position is the true view-Z's
 * perspective with the depth of the ordering view-Z, in the engine's depth
 * convention (constant 0).
 */
#version 450

layout(constant_id = 0) const bool reversed = false;

layout(location = 0) in vec3 in_pos;      /**< xy = clip-space screen, z = ordering view-Z */
layout(location = 1) in vec2 in_uv;       /**< texel in the page */
layout(location = 2) in vec4 in_color;    /**< the shadow's grey, 128/255 = unscaled */
layout(location = 4) in float in_w;       /**< true view-Z */
layout(location = 5) in float in_key;     /**< the slot key; below 0 asks for the circle */

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;
layout(location = 2) flat out float out_key;

/** @brief Place the corner and hand its texel, grey and slot key on. */
void main()
{
    float z = clamp(in_pos.z, 1.0, 40949108.0);
    float w = max(in_w, 1.0);
    gl_Position = vec4(in_pos.xy * w, (reversed ? 1.0 : z - 1.0) / z * w, w);
    out_uv = in_uv;
    out_color = vec4(round(in_color.rgb * 255.0) / 255.0, in_color.a);
    out_key = in_key;
}
