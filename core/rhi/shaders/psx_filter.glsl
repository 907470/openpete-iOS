/* psx_filter.glsl - the texel filter of a VRAM-textured 3D fragment and the
 * one texel fetch its filters are written against.
 *
 * OP_TEX_FILTER (specialization constant 10, rhi_pipe_variant.filter) names
 * how a fragment's texel colour is built from the VRAM texels around its
 * texel coordinate. A pipeline's key mixes the constant only when one of its
 * stages declares it (rhi_pipe_census.c pc_key). Values (rhi.h
 * RHI_TEX_FILTER_*):
 *
 *   0  nearest: the one texel op_texel (psx_texel.glsl) selects; the stage's
 *      own fetch, which op_filter_tap reproduces at that texel.
 *
 * op_filter_tap is the engine's texel decode, internal to the engine and
 * not an interface a mod filter calls: the bit depth unpack, the CLUT
 * lookup, and the CLUT-ladder row with its lerp toward the next row, for any
 * page texel. The includer names its 15-bit word decoder in
 * OP_FILTER_DECODE before the include (terrain_shade.glsl: ter_decode555),
 * so the decode is the stage's own and this file needs no second one.
 *
 * A coverage stage that includes a colour stage's code defines
 * OP_TEX_FILTER_OFF before the include: the constant is then not declared,
 * so the stage's key and its pipelines' do not depend on the filter. */
#ifndef OPENPETE_PSX_FILTER_GLSL
#define OPENPETE_PSX_FILTER_GLSL

#ifndef OP_FILTER_DECODE
#error "psx_filter.glsl: define OP_FILTER_DECODE (the includer's 15-bit word decoder) first"
#endif

#ifndef OP_TEX_FILTER_OFF
layout(constant_id = 10) const int OP_TEX_FILTER = 0;
#else
const int OP_TEX_FILTER = 0;
#endif

/* RHI_TEX_FILTER_NEAREST. */
const int OP_TEX_FILTER_NEAREST = 0;

/* Engine-internal. The colour of page texel t of a VRAM texture: page is
 * the page origin in VRAM texels (the auxiliary bank's rows included), clut
 * the CLUT origin, bppc the depth class (0 4 bpp, 1 8 bpp, 2 16 bpp
 * direct). With lad set the CLUT row is lrow rows below clut inside the
 * CLUT's 512-row bank, and for lfrac above 0 the colour lerps by lfrac toward
 * the next row's colour of the same index unless that row's word is the
 * transparent sentinel. a is the decoder's: 0 for the sentinel, 0.5 for an
 * STP-set texel, else 1. */
vec4 op_filter_tap(usampler2D vram, ivec2 page, ivec2 clut, uint bppc, ivec2 t, bool lad,
                   int lrow, float lfrac)
{
    uint p;
    int idx = 0;
    if (bppc == 2u) {
        p = texelFetch(vram, page + t, 0).r;
    } else {
        if (bppc == 1u) {
            uint word = texelFetch(vram, ivec2(page.x + (t.x >> 1), page.y + t.y), 0).r;
            idx = int((word >> (8 * (t.x & 1))) & 0xFFu);
        } else {
            uint word = texelFetch(vram, ivec2(page.x + (t.x >> 2), page.y + t.y), 0).r;
            idx = int((word >> (4 * (t.x & 3))) & 0xFu);
        }
        p = texelFetch(vram, ivec2(clut.x + idx,
                                   lad ? ((clut.y & 512) | ((clut.y + lrow) & 511)) : clut.y), 0).r;
    }
    vec4 c = OP_FILTER_DECODE(p);
    if (c.a == 0.0 || !lad || !(lfrac > 0.0) || bppc == 2u) return c;
    uint p1 = texelFetch(vram, ivec2(clut.x + idx, (clut.y & 512) | ((clut.y + lrow + 1) & 511)), 0).r;
    if (p1 != 0u) c.rgb = mix(c.rgb, OP_FILTER_DECODE(p1).rgb, lfrac);
    return c;
}

#endif /* OPENPETE_PSX_FILTER_GLSL */
