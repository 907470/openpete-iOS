/**
 * @file fog.frag
 * @brief Write one of six colours that measure the engine's fog on a moby.
 *
 * mode.x selects: 0 base unchanged; 1 op_psx_modulate() of the texel at
 * op_uv() and op_color() (op_color() on an untextured draw); 2 the flat
 * colour mode.yzw; 3 op_color(); 4 as 1 with the texel at op_uv_exact(), the
 * same one in every run of a texture filter; 5 the flat colour where the
 * texel's colour passes 1 in either row of the moby fog band between two ticks,
 * black elsewhere. Each keeps base.a, so a transparent texel stays a hole. The engine fades the result after this
 * function returns.
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

/** @brief The [[material]] row's params, as std140. */
layout(set = 3, binding = 1, std140) uniform op_instance {
    vec4 mode;     /**< x = what to write, yzw = the flat colour */
};

#ifndef OP_PROFILE_TERRAIN
/** @brief Whether the texel at op_uv() passes 1 in a row of the fog band (op_clut_fog_mix); false outside the band. */
bool band_over()
{
    vec4 col = op_color();
    uint code = uint(round(clamp(col.a, 0.0, 1.0) * 255.0));
    if (op_pc.bpp == 0 || op_pc.bpp == 16 || (code >> 4) == 15u || (code & 15u) == 0u) return false;
    ivec2 ti = ivec2(op_uv());
    uint next = op_texel_word(op_vram, ivec2(op_pc.tpage_x, op_pc.tpage_y),
                              ivec2(op_pc.clut_x, op_pc.clut_y + int(code >> 4) - 7), op_pc.bpp, ti.x, ti.y);
    vec3 top = max(op_psx_texel(ti).rgb, op_decode555(next).rgb) * col.rgb * (255.0 / 128.0);
    return max(max(top.r, top.g), top.b) > 1.0;
}
#endif

vec4 op_material(vec4 base)
{
    int m = int(mode.x + 0.5);
    if (m == 0) return base;
    if (m == 1 || m == 4) {
#ifdef OP_PROFILE_TERRAIN
        return base;
#else
        if (op_pc.bpp == 0) return vec4(op_color().rgb, base.a);
        vec4 t = op_psx_texel(ivec2(m == 4 ? op_uv_exact() : op_uv()));
        return vec4(op_psx_modulate(t.rgb, op_color().rgb), base.a);
#endif
    }
#ifndef OP_PROFILE_TERRAIN
    if (m == 5) return vec4(band_over() ? mode.yzw : vec3(0.0), base.a);
#endif
    return vec4(m == 2 ? mode.yzw : op_color().rgb, base.a);
}
