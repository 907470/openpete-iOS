/* terrain_shade.glsl - fragment shading for the retained terrain mesh.
 * Included by the material contract's terrain half; not a mod-facing
 * interface.
 *
 * The retained mesh carries its material per face as flat varyings from
 * the vertex stage (the CLUT-ladder fog row and the near-tile select are
 * camera-dependent face verdicts computed there) instead of the per-draw
 * push constants of the walked scene stages. The stock terrain stage and
 * the material tier both include this file, so they run the same decode,
 * the same key contest and the same debug tints.
 *
 * Contest scope: terrain is never ranked and never an actor, and the moby
 * true-scope is always on for the retained path, so only the terrain-key
 * and prop-key rules apply. */

#ifndef OPENPETE_TERRAIN_SHADE_GLSL
#define OPENPETE_TERRAIN_SHADE_GLSL

#extension GL_GOOGLE_include_directive : require
#include "psx_key_contest.glsl"
#include "psx_texel.glsl"
#include "psx_hq_fog.glsl"
#include "hd_bilinear.glsl"

layout(set = 0, binding = 0) uniform usampler2D u_vram; /* R16_UINT 1024x512 */
layout(set = 1, binding = 0) uniform sampler2D u_hpkey;   /* terrain key image */
/* The terrain key owner's true view-Z and class (op_key_attr_store), the
 * key image's colour attachment. */
layout(set = 1, binding = 1) uniform sampler2D u_hpattr;
layout(set = 2, binding = 0) uniform sampler2D u_mobykey; /* prop true-depth image */
layout(set = 4, binding = 0) uniform sampler2D u_hdatlas; /* HD-fold atlas (NEAREST) */
/* The HD-fold entry table beside the atlas: 4 vec4 per entry (page rect,
 * atlas rect, fog affine A with the filter class in w, fog affine B with the
 * mod-texture mark in w), entry id - 1 times 4. The live count is
 * g.hd_lad.z; an id past it names no entry. */
layout(std430, set = 4, binding = 1) readonly buffer TerrainHdFold { vec4 hd_ent[]; };

/* terrain.vert's component-packed output layout. vQ divides vKfl and vKd
 * as it divides vUV. */
layout(location = 0, component = 0)      in vec2  vUV;    /* x vQ (divide by vQ)            */
layout(location = 0, component = 2)      in vec2  vKfl;   /* drain face-local coordinate x vQ */
layout(location = 1)                     in vec4  vColor; /* x vQ (divide by vQ)            */
layout(location = 2)                flat in uvec4 vMat;   /* x: tpx|tpy<<10|bppc<<19|textured<<23,
                                                           * y: clx | cly<<16, zw: HQ ladder-fade
                                                           * words (psx_hq_fog.glsl) */
layout(location = 3, component = 0) flat in float vKoff;  /* OT key (0 = out of contest) */
layout(location = 3, component = 1) flat in float vKcls;  /* the face's terrain class byte */
layout(location = 4, component = 0) flat in uint  vHd;    /* HD-fold entry id | flags */
/* The fold data is absent under TERRAIN_NOFOLD, the stage of the draws that
 * hold no folded drain quadrant. */
#ifndef TERRAIN_NOFOLD
layout(location = 5, component = 0)      in vec3  vKd;    /* fold position D x vQ */
#endif
layout(location = 5, component = 3)      in float vQ;
layout(location = 6)                flat in uvec4 vKc0;   /* drain sub-cell key table */
layout(location = 7)                flat in uvec4 vKc1;
#ifndef TERRAIN_NOFOLD
layout(location = 8)                flat in vec4  vKn0;   /* fold corners (psx_key_contest.glsl) */
layout(location = 9)                flat in vec4  vKn1;
layout(location = 10)               flat in vec4  vKn2;
#endif

/* Prefix mirror of the vertex stage's TerrainGlobals block. Only the fields
 * this stage reads are named, but every field before them is declared so
 * the layout matches; a field added to the vertex stage's block ahead of
 * `fog`, `hd_lad` or the cover planes must be mirrored here. */
layout(std140, set = 5, binding = 0) uniform TerrainGlobals {
    vec4  mrow0; vec4 mrow1; vec4 mrow2;
    vec4  cam_pad_[2];   /* the camera split (vertex-stage state)          */
    vec4  ofH;           /* xy: the GTE screen offset, z: H                */
    vec4  aux_;          /* vertex-stage state                             */
    ivec4 fog;
    vec4  pad_[264];     /* scroll_dv and the float rim frames (vertex-stage state) */
    vec4  hd_lad;        /* HD fold: continuous-fog ramp ts, tb; count; enable */
    ivec4 cov_cnt;       /* portal cover planes (portal_cover.glsl)       */
    vec4  cov_margin;
    vec4  cov_abc[6];
    vec4  cov_bbox[6];
    vec4  cov_poly[96];
} g;

/* gl_FragCoord.z convention, matching the vertex stage's selection. */
layout(constant_id = 0) const bool DEPTH_REVERSED = false;
/* The earlier name of DEPTH_REVERSED, kept for mod materials written
 * against it; it reads the pipeline's own depth convention. */
#define DEPTH_AFFINE DEPTH_REVERSED

/* The fragment-visible part of terrain.vert's TerrainPC: the fields up to
 * `snap` are the vertex stage's; `cover` turns on the blended cover discard
 * and `fc` maps gl_FragCoord to PSX screen space for both portal discards.
 * The vertex stage's block continues past `fc` with the material pass's
 * class mask and the depth convention word. */
layout(push_constant) uniform TerrainPC {
    vec4 cbase;
    vec4 cdims;
    int  pass_sel;
    int  full_extent;
    int  mat_pass;
    int  snap;
    int  cover;          /* 1: discard what a portal preview covers        */
    int  pad0;
    uint kflags;         /* OPTC_KEYS_*: 1 the prop key image is all clear,
                          * 2 no actor key owner texel is key-order marked */
    int  pad2;
    vec4 fc;             /* gl_FragCoord -> PSX screen: x = fc.x * fx + fc.y, y = fc.z * fy + fc.w (the portal discards and ter_key_plane_init) */
} ter_pc;

/* Bits 0-7: 1 + the plane index on a face the vertex stage accepted as a
 * portal's inner rim under a plane that discards its rim per fragment
 * (rim_classified); 0 on every other face. Bits 8-29: the face identity
 * word under debug tint mode 7 (terrain.vert attr_word), else 0. */
layout(location = 4, component = 1) flat in uint vRim;
/* The face's texture block word (terrain.vert tex_block_word), carrier of
 * the texel filter's tile bound: bits 0-2 and 3-5 the U and V index of the
 * 32-texel block holding the face's unscrolled tile, bits 6-11 the
 * whole-texel V scroll base, bits 12-13 the span class (0 the 32 by 32
 * block, 1 a scrolled tile's 32-row V ring, 2 its 64-row V ring), bit 15
 * set on every textured face, bits 16-31 the fractional V scroll offset
 * times 256 as an int16. 0 on an untextured face. Written only under a
 * filter or by a census twin (terrain.vert TER_TEX_CARRIER); under nearest
 * the stock vertex stage leaves it unwritten and no nearest fragment stage
 * reads it. Read by ter_tex_block. */
layout(location = 4, component = 2) flat in uint vTexBlock;

#define OP_COVER_SRC g
#include "portal_cover.glsl"

/* The portal plane-cover rule (portal_cover.glsl) for this fragment: in a
 * blended pass with the cover on, discard at or behind plane - M inside an
 * opening; on an inner-rim face, discard inside the accepting plane's
 * opening at any depth (OP_PORTAL_RIM_MARGIN), where its preview paints. */
bool ter_portal_discards()
{
    const uint rim = vRim & 0xFFu;   /* bits 8-29: tint mode 7's identity */
    if (!((ter_pc.cover != 0 && g.cov_cnt.y != 0) || rim != 0u)) return false;
    const vec2 p = vec2(ter_pc.fc.x * gl_FragCoord.x + ter_pc.fc.y,
                        ter_pc.fc.z * gl_FragCoord.y + ter_pc.fc.w);
    const float m = rim != 0u ? OP_PORTAL_RIM_MARGIN : float(g.cov_margin.x);
    return op_portal_covered(p, op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED), m,
                             int(rim) - 1);
}
/* Fragment spec-constant 4 (`SLOT_CONTEST`): the key contest compares
 * 128-world ordering-table slot indices for terrain against terrain, an
 * equal slot keeping the fragment, and leaves terrain against an actor face
 * to true depth. Set per game from game_layout.terrain.slot_ot_contest. */
layout(constant_id = 4) const bool SLOT_CONTEST = false;
/* Fragment spec-constant 2 (`NOTEX`): the untextured lighting view (and the
 * wireframe view, which bakes it on): a textured face's texel colour is
 * replaced by the modulation-neutral grey, so the output is the gouraud
 * vertex colour; transparent texels still cut out. */
layout(constant_id = 2) const bool NOTEX = false;


uint ter_vram_at(int x, int y) { return texelFetch(u_vram, ivec2(x, y), 0).r; }

float ter_expand5(uint v) { return float((v << 3) | (v >> 2)) / 255.0; }

vec4 ter_decode555(uint p)
{
    if (p == 0u) return vec4(0.0);            /* PSX transparent sentinel */
    return vec4(ter_expand5( p        & 31u),
                ter_expand5((p >> 5)  & 31u),
                ter_expand5((p >> 10) & 31u),
                1.0 - 0.5 * float((p >> 15) & 1u));
}

#define OP_FILTER_DECODE ter_decode555
#define OP_FILTER_VRAM u_vram
#include "psx_filter.glsl"

/* The tile bound vTexBlock carries: lo the page-relative origin of the
 * 32-texel block holding the face's unscrolled tile; ring 0 for an
 * unscrolled tile, whose art is the block lo to lo + 31, else the height of
 * the V ring a scrolled tile's art repeats over from lo.y (32 or 64); sbase
 * and dv the whole-texel and fractional V scroll the vertex stage added.
 * Returns whether the word is set: on every textured face. Called only
 * where the vertex stage writes the word (terrain.vert TER_TEX_CARRIER:
 * under a filter or a census). */
bool ter_tex_block(out ivec2 lo, out int ring, out int sbase, out float dv)
{
    const uint w = vTexBlock;
    lo = ivec2(int(w & 7u) << 5, int((w >> 3) & 7u) << 5);
    const uint cls = (w >> 12) & 3u;
    ring = cls == 1u ? 32 : (cls == 2u ? 64 : 0);
    sbase = int((w >> 6) & 63u);
    dv = float(int(w) >> 16) * (1.0 / 256.0);
    return (w & 0x8000u) != 0u;
}

/* The debug tint word, specialization constant 9 (rhi_terrain_gpu_tint,
 * OPENPETE_TERRAIN_GPU_TINT; terrain.vert declares the same constant): bit
 * 29 on, mode in bits 26-28. 0 in every shipped configuration, so the driver
 * drops ter_debug_shade's and ter_attr's work from the stage. */
layout(constant_id = 9) const int TER_TINT = 0;

/* Debug tints (TER_TINT bit 29, mode in bits 26-28): 0 and 1 the
 * CLUT-ladder verdict, 2, 4 and 5 the raw vertex colour (4 and 5 substitute
 * the baked near or far colour in the vertex stage), 3 a UV visualiser, 6
 * the exact ladder t0k readout. These modes replace the colour before the
 * portal and key-contest discards, so every rasterised fragment that passes
 * the depth test paints. Mode 7 (face attribution) is not answered here:
 * the fragment runs the stock discards and ter_attr replaces the colour of
 * a fragment that survives them. Returns true when a mode answered: the
 * caller writes `c` and stops. */
bool ter_debug_shade(out vec4 c)
{
    c = vec4(0.0);
    if ((TER_TINT & (1 << 29)) == 0) return false;
    const int mode = (TER_TINT >> 26) & 7;
    if (mode == 7) return false;
    if (mode == 6) {                        /* exact ladder t0k readout */
        if ((vMat.y & (1u << 16)) == 0u) {  /* ladder never ran here */
            c = vec4(0.0, 0.0, 1.0, 1.0);
        } else {
            uint enc = (vMat.y >> 18) & 0x1FFFu;   /* t0k + 4096 */
            c = vec4(float((enc >> 8) & 255u) / 255.0,
                     float(enc & 255u) / 255.0,
                     float(((vMat.y >> 17) & 1u) * 128u
                           + ((vMat.y >> 9) & 0x7Fu)) / 255.0, 1.0);
        }
        return true;
    }
    if (mode == 2 || mode == 4 || mode == 5) {  /* raw (or substituted) colour */
        c = vec4((vColor / vQ).rgb, 1.0);
    } else if (mode == 3) {                 /* UV visualiser (texel/256) */
        vec2 uvq = vUV / vQ;
        c = vec4(fract(uvq.x / 256.0), fract(uvq.y / 256.0), 0.0, 1.0);
    } else {                                /* ladder verdict */
        uint half_ = (vMat.y >> 30) & 1u;
        uint dlt   = (vMat.y >> 25) & 31u;
        c = vec4(float(half_), float(dlt) / 15.0,
                 (vMat.x & (1u << 23)) != 0u ? 0.0 : 1.0, 1.0);
    }
    return true;
}

/* Debug tint mode 7: the colour of a fragment that survived the stock
 * discards, encoding the 24-bit word R | G << 8 | B << 16 = the face
 * identity (terrain.vert attr_word, bits 0-21) | the draw pass << 22
 * (pass_sel: 0 WORLD, 1 FILL; 3 for a material pass). Exact in an 8-bit
 * target; a blended arena's draw mixes it with the destination. Returns
 * false outside mode 7. */
bool ter_attr(out vec4 c)
{
    c = vec4(0.0);
    if ((TER_TINT & (1 << 29)) == 0 || ((TER_TINT >> 26) & 7) != 7) return false;
    uint pass = ter_pc.mat_pass > 0 ? 3u : uint(ter_pc.pass_sel) & 3u;
    uint w = ((vRim >> 8) & 0x3FFFFFu) | (pass << 22);
    c = vec4(float(w & 255u), float((w >> 8) & 255u), float((w >> 16) & 255u), 255.0) / 255.0;
    return true;
}

/* The distance from the eye to this fragment's triangle plane (the terrain
 * override's D_F, psx_key_contest.glsl op_key_override_holds), set by
 * ter_key_plane_init at the top of main(), before any discard. */
float ter_key_plane;

/* Set ter_key_plane from the screen derivatives of the fragment's
 * camera-space position: the PSX screen point (ter_pc.fc) placed at its
 * view-Z, x = (sx - ofx) z / H, y = (sy - ofy) z / H. The cross product of
 * the two derivatives is the plane's normal n, and D_F = |n . P| / |n|.
 * A screen derivative needs every lane of the 2x2 quad live. */
void ter_key_plane_init()
{
    const float z = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
    const vec2 s = vec2(ter_pc.fc.x * gl_FragCoord.x + ter_pc.fc.y,
                        ter_pc.fc.z * gl_FragCoord.y + ter_pc.fc.w);
    const vec3 P = vec3((s - g.ofH.xy) * (z / g.ofH.z), z);
    const vec3 n = cross(dFdx(P), dFdy(P));
    const float nl = length(n);
    ter_key_plane = nl > 0.0 ? abs(dot(n, P)) / nl : 0.0;
}

/* The terrain key image's texels at this fragment, set by ter_key_fetch. */
float ter_key_texel;
vec4  ter_key_owner;

/* Read the key image's depth and owner texels for ter_key_loses. Called at
 * the top of main(), so that the reads are under way while the face is
 * shaded. */
void ter_key_fetch()
{
    ter_key_texel = texelFetch(u_hpkey,  ivec2(gl_FragCoord.xy), 0).r;
    ter_key_owner = texelFetch(u_hpattr, ivec2(gl_FragCoord.xy), 0);
}

/* The fragment's key channel, its drain sub-cell's key included
 * (psx_key_contest.glsl op_drain_koff_pf, op_drain_koff_nofold). */
float ter_drain_koff()
{
#ifdef TERRAIN_NOFOLD
    return op_drain_koff_nofold(vKoff, vKfl / vQ, vKc0, vKc1);
#else
    return op_drain_koff_pf(vKoff, vKfl / vQ, vKc0, vKc1, vKd / vQ, vKn0.xyz,
                            vec3(vKn0.w, vKn1.xy), vec3(vKn1.zw, vKn2.x), vKn2.yzw);
#endif
}

/* The key contest (psx_key_contest.glsl), terrain subset: never ranked,
 * never an actor or a prop, true-scope on, so the actor-key arm receives the
 * never-wins sentinel. A face with a drain sub-cell table contests at the
 * key of the sub-cell under the fragment (ter_drain_koff) and loses a
 * fragment in a sub-cell the drain skips. */
bool ter_key_loses()
{
    if (abs(vKoff) <= 0.25) return false;
    float koff = ter_drain_koff();
    if (op_drain_discards(koff)) return true;
    return op_key_loses(
        op_key_from_stored(ter_key_texel), ter_key_owner,
        OP_KEY_NONE, OP_KEY_NONE,
        (ter_pc.kflags & 1u) != 0u
            ? OP_KEY_NONE
            : op_key_from_stored(texelFetch(u_mobykey, ivec2(gl_FragCoord.xy), 0).r),
        op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED),
        koff, 0.0, vec2(vKcls, ter_key_plane),
        false, false, true, SLOT_CONTEST);
}

#ifdef OP_TERRAIN_ACTOR_KEY
/* The actor key image and its owner colour (set 7, stock terrain pipelines
 * only: rhi_pipeline_desc.pair_set7). */
layout(set = 7, binding = 0) uniform sampler2D u_actorkey;
layout(set = 7, binding = 1) uniform sampler2D u_actorown;

/* The key-order verdict for this fragment (op_key_order_yields): 0 keep,
 * 1 discard, 2 paint. The owner texel is read first: at an unmarked texel
 * (op_key_order_mark 0, the clear value included) the verdict is 0 whatever
 * the key and the drain sub-cell, so the actor key texel and the drain key
 * are read only at a marked one. A drain sub-cell the face skips never
 * reaches here: ter_key_loses discards it first. */
int ter_key_order()
{
    if (vKoff <= 0.25 || (ter_pc.kflags & 2u) != 0u) return 0;
    vec4 owner = texelFetch(u_actorown, ivec2(gl_FragCoord.xy), 0);
    if (op_key_order_mark(owner) == 0) return 0;
    float koff = ter_drain_koff();
    return op_key_order_yields(texelFetch(u_actorkey, ivec2(gl_FragCoord.xy), 0).r,
                               owner, koff, SLOT_CONTEST);
}
#endif

/* The texel coordinate's screen gradient (op_texel_grad) for ter_stock_shade,
 * set by ter_texel_grad_init at the top of main(), before any discard. */
vec2 ter_texel_grad;

/* Set ter_texel_grad from this fragment's texel coordinate. Called first in
 * main(): a screen derivative needs every lane of the 2x2 quad live. */
void ter_texel_grad_init()
{
    ter_texel_grad = op_texel_grad(vUV / vQ);
}

#ifndef OP_TEX_FILTER_OFF
/* Write op_tap_ctx's art and bound for this face from vTexBlock: the art
 * is the block (or a scrolled tile's V ring); bound is OP_TAP_BOUND_*. The
 * drawn texels are the block's 0 to 30 per axis (a tile's UV span is 31 from
 * its block origin), and on a scrolled tile in V the rows its drawn V range
 * (the block origin plus the scroll base sbase and the fraction dv)
 * touches, floor(v0) to ceil(v0 + 31) - 1. The art bound clamps U to the
 * block and V to the block or, on a scrolled tile, wraps V over the ring,
 * whose rows above it are a periodic copy. A face whose word is unset is
 * left unbounded. */
void ter_tap_bound_set(int bound)
{
    ivec2 lo;
    int ring, sbase;
    float dv;
    op_tap_ctx.art = ter_tex_block(lo, ring, sbase, dv);
    op_tap_ctx.blk = lo;
    op_tap_ctx.ring = ring;
    op_tap_ctx.bound = op_tap_ctx.art ? bound : OP_TAP_BOUND_NONE;
    op_tap_ctx.lo = lo;
    op_tap_ctx.hi = lo + ivec2(31);
    op_tap_ctx.wrap = 0;
    if (bound == OP_TAP_BOUND_ART) {
        op_tap_ctx.wrap = ring;
    } else if (bound == OP_TAP_BOUND_DRAWN) {
        op_tap_ctx.hi = lo + ivec2(30);
        if (ring != 0) {
            const float v0 = float((lo.y + sbase) & 255) + dv;
            op_tap_ctx.lo.y = int(floor(v0));
            op_tap_ctx.hi.y = int(ceil(v0 + 31.0)) - 1;
        }
    }
}

/* The filtered texel colour of this stock VRAM-textured fragment
 * (psx_filter.glsl op_filter_run): uvq its texel coordinate, cn the stock
 * fetch's colour after the ladder lerp, the face's page, CLUT and depth
 * class, and the ladder state the stock fetch used. On a blended face
 * (mat0 bits 21-22) only taps of the nearest texel's STP class contribute;
 * on an opaque face, which draws both classes opaque, every class does. */
vec3 ter_filter_shade(vec2 uvq, vec4 cn, ivec2 page, ivec2 clut, uint bppc, bool lad, int lrow,
                      float lfrac)
{
    op_tap_ctx.page = page;
    op_tap_ctx.clut = clut;
    op_tap_ctx.bppc = bppc;
    op_tap_ctx.lad = lad;
    op_tap_ctx.lrow = lrow;
    op_tap_ctx.lfrac = lfrac;
    op_tap_ctx.stp = ((vMat.x >> 21) & 3u) != 0u ? (cn.a < 1.0 ? 1 : 0) : -1;
    ter_tap_bound_set(op_tex_filter_bound());
    return op_filter_run(uvq, ter_texel_grad, cn.rgb);
}
#endif

#ifdef OP_TEX_CENSUS
/* Census code of this fragment (OPENPETE_TERRAIN_TEXCENSUS, terrain.frag
 * compiled with OP_TEX_CENSUS), written R, G, B with B = (R * 37 + G * 11 +
 * 90) & 255 as the check byte. R: 0x80 a fragment that never reached the
 * VRAM fetch (untextured, or a texture-pack or mod-texture face); else 1 |
 * 2 the block word is unset | 4 the nearest texel's U lies outside the
 * word's block | 8 its unscrolled V lies outside the block | 16
 * op_filter_tap at the nearest texel differs from the stock colour | 32 a
 * scrolled tile | 64 a 64-row V ring | 128 the filtered colour differs by
 * at least one 8-bit level from the colour the same convention gives under
 * the partner bound (an unbounded arm's partner is the art bound, a bounded
 * arm's is no bound). G: under OP_TEX_CENSUS_OOB the
 * out-of-block detail: 0 when the nearest texel is in the block, else 128 |
 * 64 when an axis leaves the block on its max side | the distance of the
 * texel coordinate outside the tile's UV range (block origin to origin +
 * 31, unscrolled) in screen pixels times 8, capped at 63; otherwise the
 * filter census: 1 the filter ran | the contributing taps << 1 (0 to 4) |
 * 16 a tap was moved by the bound | 32 a tap after the bound lies outside
 * the art | 64 the filter fell back to the nearest colour | 128 a tap was
 * excluded for its STP class. Under OP_TEX_CENSUS_CTL, the positive
 * control, the word is read with bit 15 cleared and the U block flipped and
 * the tap one texel to the right, so flags 2, 4 and 16 are set at almost
 * every fragment. */
uvec3 ter_census = uvec3(0x80u, 0u, (0x80u * 37u + 90u) & 255u);

/* The out-of-block detail byte (ter_census G under OP_TEX_CENSUS_OOB) of a
 * fragment at texel coordinate uvq whose unscrolled V coordinate is vq, for
 * block origin lo; uout and vout name the axes whose nearest texel left
 * the block. */
uint ter_census_oob(vec2 uvq, float vq, ivec2 lo, bool uout, bool vout)
{
    if (!uout && !vout) return 0u;
    const vec2 c = vec2(uvq.x, vq);
    const vec2 lo2 = vec2(lo), hi2 = vec2(lo) + 31.0;
    const vec2 out2 = max(lo2 - c, c - hi2);
    const vec2 g = max(ter_texel_grad, vec2(1e-6));
    float px = 0.0;
    if (uout) px = max(px, out2.x / g.x);
    if (vout) px = max(px, out2.y / g.y);
    const bool maxside = (uout && c.x > hi2.x) || (vout && c.y > hi2.y);
    return 128u | (maxside ? 64u : 0u) | uint(min(63.0, round(max(px, 0.0) * 8.0)));
}

/* Set ter_census for a fragment the stock fetch shaded: ti its nearest
 * texel, uvq its texel coordinate, c the stock colour after the ladder
 * lerp, cf the filtered colour (c's under nearest), the face's page, CLUT
 * and depth class, and the ladder state the stock fetch used. Reads the
 * op_tap counters ter_filter_shade left, then reruns the filter under the
 * partner bound. */
void ter_tex_census(ivec2 ti, vec2 uvq, vec4 c, vec3 cf, ivec2 page, ivec2 clut, uint bppc, bool lad,
                    int lrow, float lpos)
{
    ivec2 lo;
    int ring, sbase;
    float dv;
    bool set = ter_tex_block(lo, ring, sbase, dv);
    ivec2 tt = ti;
#ifdef OP_TEX_CENSUS_CTL
    set = false;
    lo.x ^= 32;
    tt.x += 1;
#endif
    /* The unscrolled V row: the vertex stage drew ((stored + sbase) & 255)
     * + dv, so the stored row is floor(v - dv) - sbase modulo 256. */
    const float vq = ring == 0 ? uvq.y
                               : float(lo.y) + mod(uvq.y - dv - float(sbase + lo.y) + 128.0, 256.0) - 128.0;
    const int vu = ring == 0 ? ti.y : ((int(floor(uvq.y - dv)) - sbase) & 255);
    const vec4 t = op_filter_tap(u_vram, page, clut, bppc, tt, lad, lrow, lpos - float(lrow));
    const bool uout = ti.x < lo.x || ti.x > lo.x + 31;
    const bool vout = vu < lo.y || vu > lo.y + 31;
    uint f = 1u;
    f |= set ? 0u : 2u;
    f |= uout ? 4u : 0u;
    f |= vout ? 8u : 0u;
    f |= all(equal(t, c)) ? 0u : 16u;
    f |= ring != 0 ? 32u : 0u;
    f |= ring == 64 ? 64u : 0u;
#ifdef OP_TEX_CENSUS_OOB
    const uint gb = ter_census_oob(uvq, vq, lo, uout, vout);
#else
    uint gb = 0u;
    if (OP_TEX_FILTER != OP_TEX_FILTER_NEAREST) {
        gb = 1u | (min(op_tap_n_contrib, 4u) << 1) | (op_tap_moved ? 16u : 0u)
           | (op_tap_outside ? 32u : 0u) | (op_filter_fell_back ? 64u : 0u)
           | (op_tap_stp_excluded ? 128u : 0u);
        ter_tap_bound_set(op_tex_filter_bound() == OP_TAP_BOUND_NONE ? OP_TAP_BOUND_ART
                                                                      : OP_TAP_BOUND_NONE);
        const vec3 cp = op_filter_run(uvq, ter_texel_grad, c.rgb);
        f |= any(notEqual(round(cf * 255.0), round(cp * 255.0))) ? 128u : 0u;
    }
#endif
    ter_census = uvec3(f, gb, (f * 37u + gb * 11u + 90u) & 255u);
}
#endif

/* A mod-textured face's colour from its fold entry's sampled texel hc (entry
 * payload w: 1 a registered image, 2 an id with no registration, which draws
 * nothing). Texel alpha below 0.5 is transparent; below 0.75 it is the PSX
 * STP texel (alpha 0.5: semi-transparent on a blended face, opaque on an
 * opaque one); above, opaque. The texel fades toward the modulation-neutral
 * 128/255: by the face's texel fade words where it carries them (the heavy-
 * fog and clear forms as they stand, the per-pixel ladder as the continuous
 * neutral fade on the same ramp), else by the entry's continuous affine on a
 * face the ladder reaches (vHd bit 16). Then the PSX modulation. */
vec4 ter_modtex_shade(vec4 hc, vec4 col, vec4 fogA, vec4 fogB)
{
    if (fogB.w > 1.5 || hc.a < 0.5) return vec4(0.0);
    float a = hc.a < 0.75 ? 0.5 : 1.0;
    if (NOTEX) return vec4(clamp(col.rgb, 0.0, 1.0), a);
    uint wa = vMat.z, wb = vMat.w;
    if (op_hq_ladder_on(wa, wb)) {
        wa = 0x80000000u | (wa & 0x40000000u);
        wb = 0x80u | (0x80u << 10) | (0x80u << 20);
    }
    float w = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
    if ((wa & 0x80000000u) != 0u || (wb & 0x80000000u) != 0u) {
        hc.rgb = op_hq_fog(hc.rgb, wa, wb, w, g.hd_lad.x, g.hd_lad.y);
    } else if ((vHd & 0x10000u) != 0u && g.hd_lad.x != 0.0) {
        float tt = clamp(w * g.hd_lad.x +
                         (g.hd_lad.y - ((vHd & 0x20000u) != 0u ? 8192.0 / 3840.0 : 0.0)),
                         0.0, 1.0);
        hc.rgb = clamp(hc.rgb * mix(vec3(1.0), fogA.rgb, tt) + fogB.rgb * tt, 0.0, 1.0);
    }
    return vec4(clamp(hc.rgb * col.rgb * (255.0 / 128.0), 0.0, 1.0), a);
}

/* The stock colour for this fragment. a == 0 marks a texel the PSX treats
 * as transparent (the sentinel, or an HD replacement's cut-out); the
 * caller discards it. Untextured faces (LP, flat-gouraud HP) are the
 * vertex colour at alpha 1, except blend class 1 (mat0 bits 21-22, PSX
 * ABR 0), which takes alpha 128/255 so the alpha arena's SRC_ALPHA blend
 * draws (B+F)/2, the vertex alpha the scene intake stores for the same
 * face on the CPU walk. */
vec4 ter_stock_shade()
{
    uint mat0 = vMat.x;
    vec4 col = vColor / vQ;
    if ((mat0 & (1u << 23)) == 0u)            /* untextured: plain gouraud */
        return vec4(col.rgb, ((mat0 >> 21) & 3u) == 1u ? 128.0 / 255.0 : 1.0);
    /* HD-fold replacement: a baked entry replaces the VRAM fetch (file-box
     * mapping, alpha, the continuous pack-fog ramp), then the same PSX
     * modulation. A pack entry on an opaque face cuts out below alpha 0.5
     * and draws opaque; on a blended face ((B+F)/2 or B+F, the classes the
     * bake folds) it keeps the file's alpha and drops only a texel below
     * 1/255, the walked replacement draw's rule (hd_tex.frag): the dump
     * writes an STP texel at alpha 128, which the alpha arena's SRC_ALPHA
     * blend draws as (B+F)/2. A mod-texture entry (payload w > 0) may sit
     * on any face (ter_modtex_shade). */
    if ((vHd & 0xFFFFu) != 0u && float(vHd & 0xFFFFu) <= g.hd_lad.z) {
        uint ei = ((vHd & 0xFFFFu) - 1u) * 4u;
        vec4 rect  = hd_ent[ei];
        vec4 arect = hd_ent[ei + 1u];
        vec4 fogA  = hd_ent[ei + 2u];
        vec4 fogB  = hd_ent[ei + 3u];
        vec2 uvh = vUV / vQ;
        vec2 t = clamp((uvh - rect.xy) / rect.zw, 0.0, 1.0);
        vec4 hc;
        if (fogA.w > 0.5) {   /* linear-class file: manual bilinear (atlas is NEAREST) */
            hc = op_hd_bilinear(u_hdatlas, ivec2(arect.xy), arect.zw, t);
        } else {              /* exact-multiple file: stock-identical fetch */
            /* Half a texel inside the file's atlas rect: clamp-to-edge
             * without bleeding across the atlas gutter. */
            vec2 ht = 0.5 / arect.zw;
            t = clamp(t, ht, 1.0 - ht);
            hc = texelFetch(u_hdatlas, ivec2(arect.xy + t * arect.zw), 0);
        }
        if (fogB.w > 0.5) return ter_modtex_shade(hc, col, fogA, fogB);
        bool blended = ((mat0 >> 21) & 3u) != 0u;
        if (hc.a < (blended ? 0.004 : 0.5)) return vec4(0.0);
        float a = blended ? hc.a : 1.0;
        if (NOTEX) return vec4(clamp(col.rgb, 0.0, 1.0), a);
        if ((vHd & 0x10000u) != 0u && g.hd_lad.x != 0.0) {
            float w = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
            float tt = clamp(w * g.hd_lad.x +
                             (g.hd_lad.y - ((vHd & 0x20000u) != 0u ? 8192.0 / 3840.0 : 0.0)),
                             0.0, 1.0);
            hc.rgb = clamp(hc.rgb * mix(vec3(1.0), fogA.rgb, tt) + fogB.rgb * tt, 0.0, 1.0);
        }
        return vec4(clamp(hc.rgb * col.rgb * (255.0 / 128.0), 0.0, 1.0), a);
    }
    int tpx  = int(mat0 & 0x3FFu);
    int tpy  = int((mat0 >> 10) & 0x1FFu) + int(mat0 >> 31) * 512;   /* bit 31: auxiliary bank */
    uint bppc = (mat0 >> 19) & 3u;
    int clx  = int(vMat.y & 0xFFFFu);
    int cly  = int(vMat.y >> 16);

    vec2 uvq = vUV / vQ;
    ivec2 ti = op_texel(uvq, ter_texel_grad);
    int u = ti.x, v = ti.y;
    float vz = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
    /* Per-pixel CLUT ladder (psx_hq_fog.glsl): the row at this fragment's
     * depth, lerped toward the next one, inside the CLUT's VRAM bank (a
     * borrowed face's rows sit 512 below). */
    bool lad = !NOTEX && bppc != 2u && op_hq_ladder_on(vMat.z, vMat.w);
    float lpos = lad ? op_hq_ladder_pos(vMat.z, vz, g.hd_lad.x, g.hd_lad.y) : 0.0;
    int lrow = int(floor(lpos));
    uint p;
    int idx = 0;
    if (bppc == 2u) {          /* 16bpp direct */
        p = ter_vram_at(tpx + u, tpy + v);
    } else {
        if (bppc == 1u) {      /* 8bpp CLUT */
            uint word = ter_vram_at(tpx + (u >> 1), tpy + v);
            idx = int((word >> (8 * (u & 1))) & 0xFFu);
        } else {               /* 4bpp CLUT */
            uint word = ter_vram_at(tpx + (u >> 2), tpy + v);
            idx = int((word >> (4 * (u & 3))) & 0xFu);
        }
        p = ter_vram_at(clx + idx, lad ? ((cly & 512) | ((cly + lrow) & 511)) : cly);
    }
    vec4 c = ter_decode555(p);
    if (c.a == 0.0) return vec4(0.0);
    if (lad && lpos > float(lrow)) {
        uint p1 = ter_vram_at(clx + idx, (cly & 512) | ((cly + lrow + 1) & 511));
        if (p1 != 0u) c.rgb = mix(c.rgb, ter_decode555(p1).rgb, lpos - float(lrow));
    }
#ifdef OP_TEX_CENSUS
    const vec4 cn = c;
#endif
#ifndef OP_TEX_FILTER_OFF
    if (OP_TEX_FILTER != OP_TEX_FILTER_NEAREST)
        c.rgb = ter_filter_shade(uvq, c, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow,
                                 lpos - float(lrow));
#endif
#ifdef OP_TEX_CENSUS
    ter_tex_census(ti, uvq, cn, c.rgb, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow, lpos);
#endif
    if (NOTEX) c.rgb = vec3(128.0 / 255.0);
    else c.rgb = op_hq_fog(c.rgb, vMat.z, vMat.w, vz, g.hd_lad.x, g.hd_lad.y);
    /* PSX texture modulation: texel * vertexColour / 128 (clamped). */
    return vec4(clamp(c.rgb * col.rgb * (255.0 / 128.0), 0.0, 1.0), c.a);
}

#endif /* OPENPETE_TERRAIN_SHADE_GLSL */
