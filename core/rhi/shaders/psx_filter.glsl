/* psx_filter.glsl - the texel filter of a VRAM-textured 3D fragment and the
 * tap contract its filter bodies are written against.
 *
 * OP_TEX_FILTER (specialization constant 10, rhi_pipe_variant.filter) names
 * how a fragment's texel colour is built from the VRAM texels around its
 * texel coordinate: the filter body, the texel-centre convention the engine
 * applies to the sample position, and the tap bound. A pipeline's key mixes
 * the constant only when one of its stages declares it (rhi_pipe_census.c
 * pc_key). Values (rhi.h RHI_TEX_FILTER_*):
 *
 *   0  nearest: the stage's own fetch of the one texel op_texel
 *      (psx_texel.glsl) selects; no code of this file runs.
 *   1  bilinear, half-integer centres, taps bounded to the face's drawn
 *      texels (the 32-texel block's 0 to 30 per axis; a scrolled tile's
 *      drawn V rows).
 *   2  bilinear, half-integer centres, taps bounded to the tile's art (the
 *      block's 0 to 31 per axis; a scrolled tile's V ring, wrapped). The
 *      terrain colour stages draw it by a form of their own that reads each
 *      texel once (terrain_shade.glsl ter_one_shade), with this body's
 *      colour, and with filtered coverage on blended faces
 *      (terrain_cover.glsl); this file's body serves their censuses.
 *   3  bilinear, integer centres, taps unbounded.
 *   4  bilinear, integer centres, taps bounded to the tile's art (value 3's
 *      reference: the two differ only where an integer tap leaves the art).
 *   5  bilinear, half-integer centres, taps unbounded (the bound's control).
 *   6  value 2 with nearest coverage on blended faces too (the coverage's
 *      control).
 *
 * The contract. A filter body is a function vec4 f(vec2 p, vec2 grad) that
 * returns straight colour (rgb) and coverage (a). p is the sample position in
 * texel units with texel k centred at k + 0.5 under every convention (the
 * engine passes the texel coordinate plus 0.5 under integer centres); grad
 * is fwidth(p), taken by the engine before any discard. A body reads texels
 * only through op_tap, at most OP_TAP_CALLS calls at most OP_TAP_RADIUS
 * texels from the texel under p, and is a pure function of the op_tap
 * results, p and grad: it calls no derivative, reads no gl_FragCoord, depth
 * or uniform, and no texture except through op_tap. It reads OpTap by field
 * name and never constructs one. It owns its weight sum: the engine does not
 * renormalise. op_filter selects the body by OP_TEX_FILTER.
 *
 * The engine owns everything around the body. op_tap applies the bound of
 * the face the includer names in op_tap_ctx, the bit-depth unpack, the CLUT
 * lookup, the CLUT-ladder row with its lerp, and the per-tap exclusions
 * (transparent sentinel; on a blended face a tap of the other STP class).
 * op_filter_run places p by the convention, runs the body, and returns the
 * nearest colour when the coverage is not positive or the colour is not
 * finite, else the colour clamped to 0 to 1; the caller keeps the nearest
 * texel's alpha and discard (coverage stays nearest), then fades and
 * modulates the result.
 *
 * The includer names, before the include, its 15-bit word decoder in
 * OP_FILTER_DECODE (terrain_shade.glsl: ter_decode555) and its VRAM image in
 * OP_FILTER_VRAM (u_vram), so the decode is the stage's own; the per-face and
 * per-fragment values op_tap reads (page, CLUT, depth, ladder row, STP class,
 * bound) it writes into op_tap_ctx before op_filter_run, and it defines
 * op_tap_resolve, the neighbour resolve op_tap tries before the bound.
 *
 * A coverage stage that includes a colour stage's code defines
 * OP_TEX_FILTER_OFF before the include: the constant is then not declared,
 * so the stage's key and its pipelines' do not depend on the filter. */
#ifndef OPENPETE_PSX_FILTER_GLSL
#define OPENPETE_PSX_FILTER_GLSL

#ifndef OP_FILTER_DECODE
#error "psx_filter.glsl: define OP_FILTER_DECODE (the includer's 15-bit word decoder) first"
#endif
#ifndef OP_FILTER_VRAM
#error "psx_filter.glsl: define OP_FILTER_VRAM (the includer's R16_UINT VRAM image) first"
#endif

#ifndef OP_TEX_FILTER_OFF
layout(constant_id = 10) const int OP_TEX_FILTER = 0;
#else
const int OP_TEX_FILTER = 0;
#endif

/* RHI_TEX_FILTER_* (rhi.h). */
const int OP_TEX_FILTER_NEAREST = 0;

/* Engine-internal, not part of the mod contract: the colour of page texel t
 * of a VRAM texture and its key (OpTap.key). page, clut, bppc, lad, lrow and
 * lfrac as in OpTapCtx. a is the decoder's: 0 for the transparent sentinel,
 * 0.5 for an STP-set texel, else 1. The lerp toward the next ladder row is
 * skipped where that row's word is the sentinel. */
vec4 op_filter_texel(usampler2D vram, ivec2 page, ivec2 clut, uint bppc, ivec2 t, bool lad,
                     int lrow, float lfrac, out uint key)
{
    uint p;
    int idx = 0;
    if (bppc == 2u) {
        p = texelFetch(vram, page + t, 0).r;
        key = p & 0x7FFFu;
    } else {
        if (bppc == 1u) {
            uint word = texelFetch(vram, ivec2(page.x + (t.x >> 1), page.y + t.y), 0).r;
            idx = int((word >> (8 * (t.x & 1))) & 0xFFu);
        } else {
            uint word = texelFetch(vram, ivec2(page.x + (t.x >> 2), page.y + t.y), 0).r;
            idx = int((word >> (4 * (t.x & 3))) & 0xFu);
        }
        key = uint(idx);
        p = texelFetch(vram, ivec2(clut.x + idx,
                                   lad ? ((clut.y & 512) | ((clut.y + lrow) & 511)) : clut.y), 0).r;
    }
    vec4 c = OP_FILTER_DECODE(p);
    if (c.a == 0.0 || !lad || !(lfrac > 0.0) || bppc == 2u) return c;
    uint p1 = texelFetch(vram, ivec2(clut.x + idx, (clut.y & 512) | ((clut.y + lrow + 1) & 511)), 0).r;
    if (p1 != 0u) c.rgb = mix(c.rgb, OP_FILTER_DECODE(p1).rgb, lfrac);
    return c;
}

/* Engine-internal, not part of the mod contract (a filter reads op_tap):
 * op_filter_texel without the key, the decode layer beneath op_tap. */
vec4 op_filter_tap(usampler2D vram, ivec2 page, ivec2 clut, uint bppc, ivec2 t, bool lad,
                   int lrow, float lfrac)
{
    uint key;
    return op_filter_texel(vram, page, clut, bppc, t, lad, lrow, lfrac, key);
}

/* Everything below is absent from a coverage stage (OP_TEX_FILTER_OFF), whose
 * SPIR-V then carries none of it. */
#ifndef OP_TEX_FILTER_OFF
const int OP_TEX_FILTER_BILINEAR_HALF_DRAWN = 1;
const int OP_TEX_FILTER_BILINEAR_HALF_ART = 2;
const int OP_TEX_FILTER_BILINEAR_INT = 3;
const int OP_TEX_FILTER_BILINEAR_INT_ART = 4;
const int OP_TEX_FILTER_BILINEAR_HALF_FREE = 5;
const int OP_TEX_FILTER_BILINEAR_HALF_ART_CUT = 6;

/* The contract's limits: op_tap calls per fragment, and the reach in texels
 * from the texel under p (an op_tap beyond it returns an excluded tap). */
const int OP_TAP_CALLS = 36;
const int OP_TAP_RADIUS = 3;

/* Tap bounds (op_tap_ctx.bound): none, the face's drawn texels, the art. */
const int OP_TAP_BOUND_NONE = 0;
const int OP_TAP_BOUND_DRAWN = 1;
const int OP_TAP_BOUND_ART = 2;

/* One texel as a filter body sees it. a is 1 for a contributing tap and 0
 * for one the engine excludes (transparent sentinel, other STP class on a
 * blended face, beyond OP_TAP_RADIUS), whose rgb and key are 0. key is the
 * CLUT index of a paletted texel and the 15-bit colour word of a direct one;
 * it does not change with the ladder row. rgb is the texel's colour after
 * the ladder lerp. */
struct OpTap {
    vec3  rgb;
    float a;
    uint  key;
};

/* What op_tap reads for the fragment being filtered, written by the
 * includer before op_filter_run. page: the page origin in VRAM texels (the
 * auxiliary bank's rows included); clut: the CLUT origin; bppc: 0 4 bpp, 1
 * 8 bpp, 2 16 bpp direct; lad, lrow, lfrac: the CLUT-ladder state (row lrow
 * below clut inside its 512-row bank, lerped by lfrac toward the next row);
 * stp: -1 every STP class contributes, else the class (0 clear, 1 set) a tap
 * must have; art: whether blk and ring name the tile's art, blk its
 * page-relative 32-texel block origin, ring 0 for the 32 by 32 block, else
 * the height of the V ring a scrolled tile's art repeats over from blk.y;
 * bound: OP_TAP_BOUND_*, lo and hi the inclusive rectangle a tap is clamped
 * to, and wrap, when above 0, the ring height V wraps over from lo.y instead
 * of clamping; centre: the texel under p (op_filter_run sets it). */
struct OpTapCtx {
    ivec2 page;
    ivec2 clut;
    uint  bppc;
    bool  lad;
    int   lrow;
    float lfrac;
    int   stp;
    bool  art;
    ivec2 blk;
    int   ring;
    int   bound;
    ivec2 lo;
    ivec2 hi;
    int   wrap;
    ivec2 centre;
};
OpTapCtx op_tap_ctx;

#ifdef OP_TEX_CENSUS
/* Census counters of the fragment's op_tap calls (terrain_shade.glsl
 * ter_tex_census): taps that contribute, taps the bound clamped, taps left
 * outside the art after the bound, taps excluded for their STP class, and
 * whether op_filter_run fell back to the nearest colour. */
uint op_tap_n_contrib = 0u;
bool op_tap_moved = false;
bool op_tap_outside = false;
bool op_tap_stp_excluded = false;
bool op_filter_fell_back = false;
#endif

/* Texel t moved by op_tap_ctx's bound: clamped into lo to hi, V wrapped over
 * the ring from lo.y where wrap is above 0 (a power of two). */
ivec2 op_tap_bound(ivec2 t)
{
    if (op_tap_ctx.bound == OP_TAP_BOUND_NONE) return t;
    const int u = clamp(t.x, op_tap_ctx.lo.x, op_tap_ctx.hi.x);
    const int w = op_tap_ctx.wrap;
    const int v = w > 0 ? op_tap_ctx.lo.y + ((t.y - op_tap_ctx.lo.y) & (w - 1))
                        : clamp(t.y, op_tap_ctx.lo.y, op_tap_ctx.hi.y);
    return ivec2(u, v);
}

#ifdef OP_TEX_CENSUS
/* Whether page texel t lies in the art op_tap_ctx names: the block's 32
 * texels per axis, or on a scrolled tile in V the ring and the 31 rows of
 * its periodic copy above it. */
bool op_tap_in_art(ivec2 t)
{
    if (t.x < op_tap_ctx.blk.x || t.x > op_tap_ctx.blk.x + 31) return false;
    if (op_tap_ctx.ring == 0) return t.y >= op_tap_ctx.blk.y && t.y <= op_tap_ctx.blk.y + 31;
    return ((t.y - op_tap_ctx.blk.y) & 255) <= op_tap_ctx.ring + 31;
}
#endif

/* The includer's neighbour resolve, defined by the includer
 * (terrain_shade.glsl): whether page texel t, outside the texels the face
 * draws, is read from the texture the neighbouring face draws there; page,
 * clut and bppc are replaced by the neighbour's and tt receives its texel.
 * A false return leaves the face's own bound to apply. */
bool op_tap_resolve(ivec2 t, inout ivec2 page, inout ivec2 clut, inout uint bppc, out ivec2 tt);

/* The tap of texel t (page-relative) for the fragment op_tap_ctx describes:
 * t resolved into a neighbour's texture where the includer's op_tap_resolve
 * resolves it, else moved by the bound, decoded through the depth, CLUT and
 * ladder row; excluded (a = 0, rgb and key 0) when t lies beyond
 * OP_TAP_RADIUS of the texel under p, when the texel is the transparent
 * sentinel, or, on a blended face, when its STP class is not the
 * fragment's. */
OpTap op_tap(ivec2 t)
{
    OpTap r = OpTap(vec3(0.0), 0.0, 0u);
    const ivec2 d = abs(t - op_tap_ctx.centre);
    if (max(d.x, d.y) > OP_TAP_RADIUS) return r;
    ivec2 page = op_tap_ctx.page, clut = op_tap_ctx.clut;
    uint bppc = op_tap_ctx.bppc;
    ivec2 b;
    const bool nb = op_tap_resolve(t, page, clut, bppc, b);
    if (!nb) b = op_tap_bound(t);
    uint key;
    const vec4 c = op_filter_texel(OP_FILTER_VRAM, page, clut, bppc,
                                   b, op_tap_ctx.lad, op_tap_ctx.lrow, op_tap_ctx.lfrac, key);
#ifdef OP_TEX_CENSUS
    /* A V wrap over a scrolled tile's ring lands on a periodic copy of the
     * same row, so only a clamp counts as a move; a resolved tap is the
     * neighbour's own texel. */
    op_tap_moved = op_tap_moved || (!nb && (b.x != t.x || (op_tap_ctx.wrap == 0 && b.y != t.y)));
    op_tap_outside = op_tap_outside || (!nb && op_tap_ctx.art && !op_tap_in_art(b));
#endif
    if (c.a == 0.0) return r;
    if (op_tap_ctx.stp >= 0 && (c.a < 1.0 ? 1 : 0) != op_tap_ctx.stp) {
#ifdef OP_TEX_CENSUS
        op_tap_stp_excluded = true;
#endif
        return r;
    }
#ifdef OP_TEX_CENSUS
    op_tap_n_contrib++;
#endif
    r.rgb = c.rgb;
    r.a = 1.0;
    r.key = key;
    return r;
}

/* ---- filter bodies: pure functions of op_tap, p and grad ------------- */

/* Bilinear: the four texels whose centres surround p, weighted by p's
 * distance to each; coverage is the weight of the contributing taps, and
 * the colour their weighted mean. */
vec4 op_filter_bilinear(vec2 p, vec2 grad)
{
    const vec2 q = p - 0.5;
    const vec2 f = fract(q);
    const ivec2 t = ivec2(floor(q));
    const OpTap t00 = op_tap(t);
    const OpTap t10 = op_tap(t + ivec2(1, 0));
    const OpTap t01 = op_tap(t + ivec2(0, 1));
    const OpTap t11 = op_tap(t + ivec2(1, 1));
    const vec4 w = vec4((1.0 - f.x) * (1.0 - f.y) * t00.a, f.x * (1.0 - f.y) * t10.a,
                        (1.0 - f.x) * f.y * t01.a, f.x * f.y * t11.a);
    const float ws = w.x + w.y + w.z + w.w;
    if (!(ws > 0.0)) return vec4(0.0);
    return vec4((t00.rgb * w.x + t10.rgb * w.y + t01.rgb * w.z + t11.rgb * w.w) / ws, ws);
}

/* The body OP_TEX_FILTER selects, at sample position p with gradient grad
 * (the contract above). */
vec4 op_filter(vec2 p, vec2 grad)
{
    if (OP_TEX_FILTER >= OP_TEX_FILTER_BILINEAR_HALF_DRAWN && OP_TEX_FILTER <= OP_TEX_FILTER_BILINEAR_HALF_ART_CUT)
        return op_filter_bilinear(p, grad);
    return vec4(0.0);
}

/* ---- engine side ------------------------------------------------------ */

/* Whether OP_TEX_FILTER places texel centres at integer texel coordinates. */
bool op_tex_filter_int()
{
    return OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_INT || OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_INT_ART;
}

/* The tap bound OP_TEX_FILTER selects (OP_TAP_BOUND_*). */
int op_tex_filter_bound()
{
    if (OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_DRAWN) return OP_TAP_BOUND_DRAWN;
    if (OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_ART || OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_ART_CUT
        || OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_INT_ART)
        return OP_TAP_BOUND_ART;
    return OP_TAP_BOUND_NONE;
}

/* The filtered texel colour at texel coordinate uv (page-relative, texel k
 * covering k to k + 1), grad its fwidth, nearest the stock fetch's colour:
 * p is uv under half-integer centres and uv + 0.5 under integer centres;
 * op_tap_ctx (all but centre) is written by the caller. Returns nearest
 * when the body's coverage is not positive or its colour not finite, else
 * the colour clamped to 0 to 1. */
vec3 op_filter_run(vec2 uv, vec2 grad, vec3 nearest)
{
    const vec2 p = op_tex_filter_int() ? uv + 0.5 : uv;
    op_tap_ctx.centre = ivec2(floor(p));
    const vec4 f = op_filter(p, grad);
    const bool bad = !(f.a > 0.0) || any(isnan(f.rgb)) || any(isinf(f.rgb));
#ifdef OP_TEX_CENSUS
    op_filter_fell_back = bad;
#endif
    return bad ? nearest : clamp(f.rgb, 0.0, 1.0);
}

#endif /* !OP_TEX_FILTER_OFF */

#endif /* OPENPETE_PSX_FILTER_GLSL */
