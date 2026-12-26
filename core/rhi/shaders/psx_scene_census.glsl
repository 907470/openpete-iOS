/* psx_scene_census.glsl - the hole census of the textured scene stages.
 *
 * Compiled into the filtered twins of psx_scene.frag and psx_scene_key.frag
 * after psx_filter_scene.glsl under OP_SCENE_CENSUS alone
 * (psx_scene*_census_filt.frag.spv, OPENPETE_SCENE_HOLECENSUS, rhi_vulkan.c
 * job_twin_stages); no shipped stage includes a word of it.
 *
 * The vertex colour carries the face's class (red) and whether it blends
 * (green) in place of a colour (native_render.c hc_pack_run). The census drops
 * blended faces and draws, for every opaque textured fragment, a code of the
 * four taps bilinear filtering at half-integer centres reads.
 *
 * On a face with a texel bound the taps are those the filter counts
 * (op_sf_counts); every other face keeps all four. A fragment whose nearest
 * texel is transparent is drawn when a tap that counts, of weight above 0, is
 * solid: filtering could put it on screen. The coverage stages leave it out of
 * the depth, key and rank images, so what it hides is what a nearer surface
 * would.
 *
 * Code: R bits 0-3 the class, bit 4 the taps that count hold a transparent and
 * a solid texel, bit 5 the nearest texel is transparent, bit 6 the same as bit
 * 4 over all four taps, bit 7 the solid weight is under one half of the weight
 * that counts. G is 0xC5 and B (R * 53 + 17) & 255. Under OP_SCENE_CENSUS_CTL,
 * the control, every fragment counts a transparent tap. */
#ifndef OPENPETE_PSX_SCENE_CENSUS_GLSL
#define OPENPETE_PSX_SCENE_CENSUS_GLSL

/* The census colour of a fragment at texel coordinate uv whose nearest texel is
 * ti, through the CLUT row at clut; cls is the interpolated vertex colour. */
vec4 op_scene_census(vec2 uv, ivec2 ti, ivec2 clut, vec4 cls)
{
    const uint id = uint(round(cls.r * 255.0)) & 15u;
    if (cls.g > 0.5 || id == 0u) discard;
    const ivec2 page = ivec2(pc.tpage_x, pc.tpage_y);
    const vec2 g = uv - 0.5, f = fract(g);
    ivec2 t = ivec2(floor(g));
    const ivec2 d = clamp(ti - t, ivec2(0), ivec2(1));
    OP_SF_WRAP(t);
    const vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    const vec4 k = ((vTf.y >> 19) & 3u) != 0u ? op_sf_counts(t, d.x + 2 * d.y) : vec4(1.0);
    const bool near_hole = op_texel_word(u_vram, page, clut, pc.bpp, ti.x, ti.y) == 0u;
    bool hole = near_hole, solid = !near_hole, hole_all = hole, solid_all = solid;
    float kept = 0.0, full = 0.0;
    for (int i = 0; i < 4; i++) {
        if (w[i] <= 0.0) continue;
        const bool h = op_texel_word(u_vram, page, clut, pc.bpp, t.x + (i & 1), t.y + (i >> 1)) == 0u;
        if (h) hole_all = true; else solid_all = true;
        if (k[i] == 0.0) continue;
        if (h) hole = true; else solid = true;
        kept += w[i];
        if (!h) full += w[i];
    }
    if (near_hole && !solid) discard;
#ifdef OP_SCENE_CENSUS_CTL
    hole = true;
#endif
    const uint r = id | (hole && solid ? 16u : 0u) | (near_hole ? 32u : 0u) | (hole_all && solid_all ? 64u : 0u) |
                   (2.0 * full < kept ? 128u : 0u);
    return vec4(float(r), 197.0, float((r * 53u + 17u) & 255u), 255.0) / 255.0;
}

#endif /* OPENPETE_PSX_SCENE_CENSUS_GLSL */
