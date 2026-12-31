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
    int  cword;          /* the word census 9 writes (terrain_cover_census.glsl) */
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
 * set on every textured face with a bound, bits 16-31 the fractional V scroll offset
 * times 256 as an int16. 0 on an untextured face. Written only under a
 * filter or by a census twin (terrain.vert TER_TEX_CARRIER); under nearest
 * the stock vertex stage leaves it unwritten and no nearest fragment stage
 * reads it. Read by ter_tex_block. */
layout(location = 4, component = 2) flat in uint vTexBlock;
#ifndef OP_TEX_FILTER_OFF
/* The face's neighbour word (terrain.vert nbr_word), read by op_nbr_setup
 * and, its source block in bits 16-31, by ter_one_shade: written only under
 * a filter or by a census twin, like vTexBlock. */
layout(location = 4, component = 3) flat in uint op_nbr_word;
#endif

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
#include "psx_filter_mix.glsl"

/* The tile bound vTexBlock carries: lo the page-relative origin of the
 * 32-texel block holding the face's unscrolled tile; ring 0 for an
 * unscrolled tile, whose art is the block lo to lo + 31, else the height of
 * the V ring a scrolled tile's art repeats over from lo.y (32 or 64); sbase
 * and dv the whole-texel and fractional V scroll the vertex stage added.
 * Returns whether the word is set: on every textured face but one whose
 * tile breaks that layout (terrain.vert oddTile). Called only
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
 * the top of main() where the texel filter is nearest, so that the reads are
 * under way while the face is shaded, and after the shade under a filter, so
 * that their results are not held across its reads. */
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
 * set by ter_texel_grad_init at the top of main(), before any discard. The
 * material contract's stage sets it before the material's globals too, without
 * a call: a table a material holds in a global that is not const moves to a
 * buffer only when nothing is called before it is filled (mod_spv_cdata.c). */
#ifndef OP_TER_COVER_APART
vec2 ter_texel_grad;
#else
vec2 ter_texel_grad = fwidth(vUV / vQ);
#endif

/* The texel coordinate, its gradient and the material words ter_stock_shade
 * reads, and the upper bound of a modulated colour. In the material contract's
 * stage they are globals that a filter run (psx_tap_run.glsl) points at its
 * own texel; their initialisers, and the gradient's above, give them the
 * pixel's own values before those of the material's globals, which follow in
 * the source. */
#ifdef OP_TER_COVER_APART
vec2  op_run_uv_   = vUV / vQ;
vec2  op_run_grad_ = ter_texel_grad;
uvec4 op_run_mat_  = vMat;
#define TER_RUN_UV   op_run_uv_
#define TER_RUN_GRAD op_run_grad_
#define TER_RUN_MAT  op_run_mat_
#define TER_HI op_tap_hi_
#else
#define TER_RUN_UV   (vUV / vQ)
#define TER_RUN_GRAD ter_texel_grad
#define TER_RUN_MAT  vMat
#define TER_HI 1.0
#endif

/* Set ter_texel_grad from this fragment's texel coordinate. Called first in
 * main(): a screen derivative needs every lane of the 2x2 quad live. */
void ter_texel_grad_init()
{
    ter_texel_grad = op_texel_grad(vUV / vQ);
}

#ifndef OP_TEX_FILTER_OFF
/* The texel filter's neighbour table at set 4 binding 2
 * (openpete_terrain_cache.h OPTC_NBR_*), in uvec4 entries: 2 header entries
 * (OPTC_NBR_MAGIC 0x4E425232, mode, record count, magic inverted; face slot
 * count, probe bound), then 512 entries, per HQ record (128) and quadrant
 * one (material page and depth bits with bit 31 on a textured entry, raw
 * CLUT, TL and TR corner UV bytes, BL and BR), then the source blocks
 * ter_one_shade reads, then the face slots the vertex stage reads. */
layout(std430, set = 4, binding = 2) readonly buffer op_nbr_table { uvec4 w[]; } op_nbr_t;

/* The fragment's neighbour state, set by op_nbr_setup. form: 0 the filter
 * did not run, 1 no neighbour form or no table, 2 an HQ quadrant the table
 * names, 3 an HQ quadrant the table refused, 4 a flat tile with a face
 * slot. on: a tap may resolve. rec, sub: the HQ record and quadrant. tl,
 * ex, ey: the quadrant's TL corner UV and its texel-space unit steps along
 * the face's TL->TR and TL->BL edges. dclut: the drawn CLUT minus the
 * entry's. edges: the face edges (quadrant: top, right, bottom, left) or
 * tile sides (flat: U min, U max, V min, V max) whose neighbour continues
 * the texture, gated by the table's mode. lo: the tile's block. ring: 0, or
 * a scrolled tile's V ring, over which V wraps and across which no tap
 * resolves in V. */
struct op_nbr_ctx {
    int   form;
    bool  on;
    int   rec;
    int   sub;
    ivec2 tl;
    ivec2 ex;
    ivec2 ey;
    ivec2 dclut;
    uint  edges;
    ivec2 lo;
    int   ring;
};
op_nbr_ctx op_nbr;
#ifdef OP_TEX_CENSUS
/* Neighbour taps of this fragment: 1 a tap read a sibling quadrant whose
 * art continues the face's in VRAM, 2 one whose art does not, 4 a tap read
 * across a face edge. */
uint op_nbr_hits = 0u;
#endif

/* Entry q of record rec in the neighbour table. */
uvec4 op_nbr_rec(int rec, int q)
{
    return op_nbr_t.w[2 + rec * 4 + q];
}

/* Whether entry e of the neighbour table names a textured quadrant whose
 * corner UVs are an axis-aligned 31-texel square; tl, ex and ey its TL
 * corner and unit steps along TL->TR and TL->BL. */
bool op_nbr_frame(uvec4 e, out ivec2 tl, out ivec2 ex, out ivec2 ey)
{
    tl = ivec2(int(e.z & 255u), int((e.z >> 8) & 255u));
    const ivec2 dx = ivec2(int((e.z >> 16) & 255u), int(e.z >> 24)) - tl;
    const ivec2 dy = ivec2(int(e.w & 255u), int((e.w >> 8) & 255u)) - tl;
    ex = dx / 31;
    ey = dy / 31;
    return (e.x >> 31) != 0u && ex * 31 == dx && ey * 31 == dy && abs(ex.x) + abs(ex.y) == 1
        && abs(ey.x) + abs(ey.y) == 1 && ex.x * ey.x + ex.y * ey.y == 0;
}

/* Set op_nbr for this fragment from its neighbour word (op_nbr_word,
 * terrain.vert nbr_word) and the table; lo and ring are the tile's block
 * and V ring (ter_tex_block). Off without a table and on a quadrant whose
 * table entry disagrees with the drawn material or block. Returns
 * op_nbr.form. */
int op_nbr_setup(ivec2 lo, int ring)
{
    op_nbr.on = false;
    op_nbr.edges = 0u;
    op_nbr.lo = lo;
    op_nbr.ring = ring;
    const uint w = op_nbr_word;
    const uint f = w & 3u;
    if (f == 0u) return 1;
    if (op_nbr_t.w.length() < 2 + 512) return f == 2u ? 3 : 1;
    const uvec4 h = op_nbr_t.w[0];
    if (h.x != 0x4E425232u || h.w != ~0x4E425232u) return f == 2u ? 3 : 1;
    op_nbr.edges = (h.y & 2u) != 0u ? (w >> 11) & 15u : 0u;
    if (f == 1u) {
        op_nbr.on = op_nbr.edges != 0u;
        return (w & (1u << 15)) != 0u ? 4 : 1;
    }
    const int rec = int((w >> 2) & 127u);
    if (rec >= int(min(h.z, 128u))) return 3;
    op_nbr.rec = rec;
    op_nbr.sub = int((w >> 9) & 3u);
    const uvec4 e = op_nbr_rec(rec, op_nbr.sub);
    if (!op_nbr_frame(e, op_nbr.tl, op_nbr.ex, op_nbr.ey)) return 3;
    if ((e.x & 0x1FFFFFu) != (vMat.x & 0x1FFFFFu)) return 3;
    if (min(op_nbr.tl, op_nbr.tl + 31 * (op_nbr.ex + op_nbr.ey)) != lo) return 3;
    op_nbr.dclut = ivec2(int(vMat.y & 0xFFFFu) - int(e.y & 0x3Fu) * 16,
                         int(vMat.y >> 16) - int((e.y >> 6) & 0x1FFu));
    op_nbr.on = (h.y & 3u) != 0u;
    return 2;
}

/* Row v of a scrolled tile's ring that starts at block row b: the art
 * bound's V wrap (op_tap_bound). */
int op_nbr_wrap(int v, int b)
{
    return b + ((v - b) & (op_nbr.ring - 1));
}

/* The flat-tile resolve of page texel t (op_tap_resolve): l = t - lo, drawn
 * texels 0 to 30 per axis. An axis past a tile side whose neighbour
 * continues the tile wraps by 31 (the neighbour's texel j at virtual
 * texel 31 + j); the other axis is clamped to the drawn texels. On a
 * scrolled tile only U sides resolve, and V wraps over the ring as the art
 * bound wraps it: the neighbour draws the same tile at the same phase. */
bool op_nbr_flat(ivec2 t, out ivec2 tt)
{
    ivec2 l = t - op_nbr.lo;
    tt = t;
    const int cu = l.x > 30 ? 1 : (l.x < 0 ? -1 : 0);
    const int cv = op_nbr.ring != 0 ? 0 : (l.y > 30 ? 1 : (l.y < 0 ? -1 : 0));
    const uint su = cu < 0 ? 1u : (cu > 0 ? 2u : 0u);
    const uint sv = cv < 0 ? 4u : (cv > 0 ? 8u : 0u);
    const bool oku = (op_nbr.edges & su) != 0u;
    const bool okv = (op_nbr.edges & sv) != 0u;
    if (!oku && !okv) return false;
    l.x = oku ? l.x - 31 * cu : clamp(l.x, 0, 30);
    l.y = okv ? l.y - 31 * cv : clamp(l.y, 0, 30);
    tt = op_nbr.lo + l;
    if (op_nbr.ring != 0) tt.y = op_nbr_wrap(t.y, op_nbr.lo.y);
#ifdef OP_TEX_CENSUS
    op_nbr_hits |= 4u;
#endif
    return true;
}

/* The tap of page texel t resolved into the texture the face's neighbour
 * draws there: the resolve op_tap calls (psx_filter.glsl). A quadrant places
 * the tap's texel centre in its frame, g = (c - tl) . (ex, ey), drawn
 * texels 0 to 30; a centre past 31 or below 0 moves by 31 into the sibling
 * quadrant on that side, inside the face or, where the face edge's bit says
 * the face across continues the record in the same frame, in that face
 * (the sibling column or row wrapped); it is placed by that quadrant's own
 * corners, page, depth and CLUT (the drawn CLUT's ladder offset kept). An
 * axis that cannot cross is clamped to the drawn texels when the other one
 * crosses. On a scrolled tile only a crossing along the face's TL->TR axis
 * resolves, where that axis runs along U, into a quadrant of the same
 * orientation: the quadrant across lies in the same quadrant row, so it
 * scrolls at the same phase, and the tap keeps its row, wrapped over that
 * quadrant's ring. A flat tile resolves through op_nbr_flat. Returns
 * false, tt = t, where nothing resolves: the caller's bound applies.
 * Quadrant coordinates are doubled so texel centres stay integers. */
bool op_tap_resolve(ivec2 t, inout ivec2 page, inout ivec2 clut, inout uint bppc, out ivec2 tt)
{
    tt = t;
    if (!op_nbr.on) return false;
    if (op_nbr.form != 2) return op_nbr_flat(t, tt);
    const bool scr = op_nbr.ring != 0;
    if (scr && op_nbr.ex.y != 0) return false;
    const ivec2 d = 2 * t + ivec2(1) - 2 * op_nbr.tl;
    int gx = d.x * op_nbr.ex.x + d.y * op_nbr.ex.y;
    int gy = d.x * op_nbr.ey.x + d.y * op_nbr.ey.y;
    int cx = gx > 62 ? 1 : (gx < 0 ? -1 : 0);
    int cy = scr ? 0 : (gy > 62 ? 1 : (gy < 0 ? -1 : 0));
    if (cx == 0 && cy == 0) return false;
    int col = (op_nbr.sub & 1) + cx, row = (op_nbr.sub >> 1) + cy;
    const bool facex = col < 0 ? (op_nbr.edges & 8u) != 0u : (col > 1 && (op_nbr.edges & 2u) != 0u);
    const bool facey = row < 0 ? (op_nbr.edges & 1u) != 0u : (row > 1 && (op_nbr.edges & 4u) != 0u);
    const bool okx = cx != 0 && ((col >= 0 && col <= 1) || facex);
    const bool oky = cy != 0 && ((row >= 0 && row <= 1) || facey);
    if (!okx && !oky) return false;
    if (!okx) { gx = clamp(gx, 1, 61); cx = 0; col = op_nbr.sub & 1; }
    if (!oky) { gy = scr ? gy : clamp(gy, 1, 61); cy = 0; row = op_nbr.sub >> 1; }
    const int q = (col & 1) | ((row & 1) << 1);
    const uvec4 e = op_nbr_rec(op_nbr.rec, q);
    ivec2 tl, ex, ey;
    if (!op_nbr_frame(e, tl, ex, ey) || (scr && ey != op_nbr.ey)) return false;
    gx -= cx * 62;
    gy -= cy * 62;
    tt = (2 * tl + gx * ex + gy * ey - ivec2(1)) >> 1;
    if (scr) tt.y = op_nbr_wrap(t.y - op_nbr.tl.y + tl.y, min(tl.y, tl.y + 31 * ey.y) & ~31);
    const ivec2 pg = ivec2(int(e.x & 0x3FFu), int((e.x >> 10) & 0x1FFu));
    const ivec2 cl = ivec2(int(e.y & 0x3Fu) * 16, int((e.y >> 6) & 0x1FFu)) + op_nbr.dclut;
    const uint bp = (e.x >> 19) & 3u;
#ifdef OP_TEX_CENSUS
    if ((okx && facex) || (oky && facey)) {
        op_nbr_hits |= 4u;
    } else {
        const ivec2 dt = abs(tt - t);
        op_nbr_hits |= (pg == page && cl == clut && bp == bppc && (scr ? dt.x <= 1 && dt.y == 0 : dt.x + dt.y <= 1))
                        ? 1u : 2u;
    }
#endif
    page = pg;
    clut = cl;
    bppc = bp;
    return true;
}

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
    ivec2 lo;
    int ring, sbase;
    float dv;
    op_nbr.on = false;
    op_nbr.form = ter_tex_block(lo, ring, sbase, dv) ? op_nbr_setup(lo, ring) : 0;
    return op_filter_run(uvq, ter_texel_grad, cn.rgb);
}
#endif

#ifndef OP_TEX_FILTER_OFF
#include "terrain_cover.glsl"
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
/* OP_TEX_CENSUS 5 to 8 select the neighbour censuses
 * (OPENPETE_TERRAIN_TEXCENSUS of the same value): 5 the neighbour word
 * (op_nbr_census_word), 6 the same with blended faces discarded, 7 the
 * coverage word (op_nbr_why_word), 8 the neighbour word with fragments no
 * tap of which read a neighbour discarded. 9 and 10 are the coverage
 * censuses (terrain_cover_census.glsl). */
#if (OP_TEX_CENSUS + 0) >= 5
uvec3 ter_census = uvec3(0u);
#else
uvec3 ter_census = uvec3(0x80u, 0u, (0x80u * 37u + 90u) & 255u);
#endif

#if (OP_TEX_CENSUS + 0) >= 9
#include "terrain_cover_census.glsl"
#endif

#if (OP_TEX_CENSUS + 0) >= 5
/* Whether quadrant q2 of the fragment's record continues its quadrant's
 * art in VRAM across their shared edge: same page, depth and CLUT, same
 * orientation, and its TL corner 31 texels (contiguous) or 32 texels (the
 * next 32-texel block) along the step from this quadrant to it. Called
 * only where op_nbr_setup returned 2. */
bool op_nbr_cont(int q2)
{
    const uvec4 a = op_nbr_rec(op_nbr.rec, op_nbr.sub);
    const uvec4 b = op_nbr_rec(op_nbr.rec, q2);
    ivec2 tlb, exb, eyb;
    if (!op_nbr_frame(b, tlb, exb, eyb)) return false;
    if ((a.x & 0x1FFFFFu) != (b.x & 0x1FFFFFu) || (a.y & 0xFFFFu) != (b.y & 0xFFFFu)
        || exb != op_nbr.ex || eyb != op_nbr.ey) return false;
    const ivec2 dq = ivec2((q2 & 1) - (op_nbr.sub & 1), (q2 >> 1) - (op_nbr.sub >> 1));
    const ivec2 step = dq.x * op_nbr.ex + dq.y * op_nbr.ey;
    const ivec2 off = tlb - op_nbr.tl;
    return off == 31 * step || off == 32 * step;
}

/* The neighbour census word of this fragment (OPENPETE_TERRAIN_TEXCENSUS=5),
 * 24 bits written R, G, B low byte first: bits 0-1 the form (0 no VRAM
 * fetch, 1 a face with no quadrant form, 2 an HQ quadrant the table names,
 * 3 an HQ quadrant the table refused or lacks); bits 2-8 on a quadrant the
 * HQ record, on a flat face the side bits (2-5), 0 (6-7) and a found face
 * slot (8); 9-10 the quadrant (flat: bit 9 the near half); 11-13
 * op_nbr_hits bits 0-2; 14 a scrolled tile; 15 the border to the
 * horizontal sibling quadrant continues in VRAM (op_nbr_cont), 16 the
 * border to the vertical sibling does; 17-23 seven bits of the census
 * vertex stage's corner fold (terrain.vert nbr_word's word, bits 24-30).
 * At nearest the filter does not run, so the form is taken here. */
uvec3 op_nbr_census_word()
{
    const uint w = op_nbr_word;
    ivec2 lo;
    int ring, sbase;
    float dv;
    const bool set = ter_tex_block(lo, ring, sbase, dv);
    if (OP_TEX_FILTER == OP_TEX_FILTER_NEAREST) op_nbr.form = set ? op_nbr_setup(lo, ring) : 1;
    const int fm = op_nbr.form;
    const uint form = fm == 4 ? 1u : uint(max(fm, 1));
    uint cls = 0u;
    if (form == 2u) cls = (op_nbr_cont(op_nbr.sub ^ 1) ? 1u : 0u) | (op_nbr_cont(op_nbr.sub ^ 2) ? 2u : 0u);
    const uint mid = form == 1u ? (((w >> 11) & 15u) | (((w >> 15) & 1u) << 6)) : ((w >> 2) & 127u);
    const uint fold = (w >> 24) & 127u;
    const uint word = form | (mid << 2) | (((w >> 9) & 3u) << 9) | ((op_nbr_hits & 7u) << 11)
                    | ((set && ring != 0) ? 1u << 14 : 0u) | (cls << 15) | (fold << 17);
    return uvec3(word & 255u, (word >> 8) & 255u, (word >> 16) & 255u);
}

/* The coverage census word of this fragment (OPENPETE_TERRAIN_TEXCENSUS=7),
 * written R, G low byte first: bits 0-1 the form as op_nbr_census_word;
 * 2-4 why the vertex stage gave no neighbour form (terrain.vert census
 * twin: 1 low-poly, 2 cell or sub-triangle record, 3 borrowed, 4
 * untextured, 5 no tile id, 6 HQ triangle; 0 a form was given); 5 the
 * animated-vertex stage drew it; 6 a scrolled tile; 7 a face slot was
 * found; 8 a tap read neighbour data; 9 a blended face; 15 set on every
 * fetched fragment. */
uvec3 op_nbr_why_word()
{
    const uvec3 cw = op_nbr_census_word();
    const uint c = cw.x | (cw.y << 8) | (cw.z << 16);
    const uint w = op_nbr_word;
    const uint why = (w & 3u) == 0u ? (w >> 16) & 7u : 0u;
    const uint word = (c & 3u) | (why << 2) | ((w >> 31) << 5) | (((c >> 14) & 1u) << 6)
                    | (((w >> 15) & 1u) << 7) | (((c >> 11) & 7u) != 0u ? 1u << 8 : 0u)
                    | (((vMat.x >> 21) & 3u) != 0u ? 1u << 9 : 0u) | 0x8000u;
    return uvec3(word & 255u, (word >> 8) & 255u, 0u);
}
#endif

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
#if (OP_TEX_CENSUS + 0) == 6
    if (((vMat.x >> 21) & 3u) != 0u) discard;
#endif
#if (OP_TEX_CENSUS + 0) == 7
    ter_census = op_nbr_why_word();
    return;
#elif (OP_TEX_CENSUS + 0) >= 5
    ter_census = op_nbr_census_word();
#if (OP_TEX_CENSUS + 0) == 8
    if (op_nbr_hits == 0u) discard;
#endif
    return;
#endif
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

#if !defined(OP_TEX_FILTER_OFF) && !defined(OP_TEX_CENSUS)
/* The one-read form of filter values 2 and 6 (bilinear, half-integer centres,
 * art bound, neighbour resolve): the picture of op_filter_run over op_tap,
 * with the nearest texel taken from the same reads; under value 2 a blended
 * face takes filtered coverage (terrain_cover.glsl). */
const bool TER_ONE = OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_ART
                  || OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_ART_CUT;

/* The first source block of the neighbour table, in its uvec4 entries
 * (openpete_terrain_cache.h OPTC_NBR_SRC_WORDS). A block holds 8 source
 * words of 8 bytes for the taps past a tile's sides and corners
 * (ter_one_src). A source word maps the tap's block-relative texel l to the
 * texel it reads, relative to the first texel of the face's own block: x
 * bits 0-13 the U offset in texels, 14-24 the V offset in rows, both signed,
 * 25-26 the depth class xor the face's, 27 the axes swapped, 28 U and 29 V
 * running backwards, 30 and 31 l clamped to -1 to 31 in U and V first; y
 * bits 0-15 the packed CLUT word minus the face's. The word 0 is the face's
 * own art. */
const int TER_SRC_BASE = 2 + 512;

/* The four words of the VRAM image at texel v and its right, lower and
 * diagonal neighbours, in components w, z, x, y; a coordinate past the image
 * reads its border texel. The image is 1024 by 1024, the scene's: the
 * launcher preview's is 512 rows, and its pipelines take the nearest filter
 * (openpete_tercache_preview_jobs). */
uvec4 ter_vram_quad(ivec2 v)
{
    return textureGather(u_vram, (vec2(v) + 1.0) * (1.0 / 1024.0));
}

/* The neighbour table (op_nbr_table) in units of a source word. */
layout(std430, set = 4, binding = 2) readonly buffer op_nbr_src { uvec2 s[]; } op_nbr_s;

/* Which side of the tile a block-relative texel lies past, per axis: 0 none
 * (0 to 30), 1 the min side, 2 the max side. */
ivec2 ter_one_side(ivec2 l)
{
    return ivec2(lessThan(l, ivec2(0))) + 2 * ivec2(greaterThan(l, ivec2(30)));
}

/* The source word of block b for a tap past the sides k (U plus 3 times V,
 * ter_one_side); past none, the face's own, which block 0 holds. */
uvec2 ter_one_src(int b, int k)
{
    return op_nbr_s.s[2 * TER_SRC_BASE + (k != 0 ? b * 8 + k - 1 : 0)];
}

/* Block-relative texel l held to one past the tile on the axes its source word
 * w clamps. */
ivec2 ter_one_held(uvec2 w, ivec2 l)
{
    if ((w.x & (1u << 30)) != 0u) l.x = clamp(l.x, -1, 31);
    if ((w.x & (1u << 31)) != 0u) l.y = clamp(l.y, -1, 31);
    return l;
}

/* The four taps of a fragment: t the first texel of the page, l the same
 * relative to the art's block, q their coordinate (texel k centred at k); at
 * the block's first texel in the VRAM image (column in texels of the face's
 * depth class, row) and cw the face's packed CLUT word (column over 16 in
 * bits 0-5, row above); rowm the mask V wraps by (-1 none), ring as
 * ter_tex_block returns it; n the nearest texel in the block, d its place
 * among the taps; art whether the face has a bound; past whether the nearest
 * texel is no tap, or lies in the art's 32nd column or row or in the copy
 * above a scrolled tile's ring. */
struct TerOneTaps {
    vec2 q;
    ivec2 t, l, at, n, d;
    uint cw;
    int ring, rowm;
    bool art, past;
};

/* The taps at texel coordinate uvq, whose nearest texel is ti, of a face with
 * page, clut and depth class bppc. */
TerOneTaps ter_one_taps(vec2 uvq, ivec2 ti, ivec2 page, ivec2 clut, uint bppc)
{
    TerOneTaps o;
    ivec2 lo;
    int sbase;
    float dv;
    o.art = ter_tex_block(lo, o.ring, sbase, dv);
    /* Without a bound the fragment sits on its nearest texel's centre. */
    o.q = o.art ? uvq - 0.5 : vec2(ti);
    o.t = ivec2(floor(o.q));
    o.l = o.t - lo;
    o.at = ivec2((page.x << (2 - int(bppc))) + lo.x, page.y + lo.y);
    o.cw = (uint(clut.x) >> 4) | (uint(clut.y) << 6);
    o.rowm = o.ring != 0 ? o.ring - 1 : -1;
    o.n = ti - lo;
    o.d = ti - o.t;
    const int vend = o.ring != 0 ? o.ring - 1 : 30;
    o.past = uint(o.d.x) > 1u || uint(o.d.y) > 1u || (o.art && (uint(o.n.x) > 30u || uint(o.n.y) > uint(vend)));
    return o;
}

/* The bilinear weights of the taps in the order (0,0), (1,0), (0,1), (1,1). */
vec4 ter_one_weights(vec2 q)
{
    const vec2 f = fract(q);
    return vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
}

/* The taps' source words, in the order of ter_one_weights, and the texels of
 * the block they read: the face's source block names them, or without one the
 * art's own texels, clamped to it. */
void ter_one_sources(TerOneTaps o, out uvec2 s0, out uvec2 s1, out uvec2 s2, out uvec2 s3,
                     out ivec2 l0, out ivec2 l1, out ivec2 l2, out ivec2 l3)
{
    const int b = int(op_nbr_word >> 16);
    ivec2 first = o.l, last = o.l + 1;
    s0 = s1 = s2 = s3 = uvec2(0u);
    /* A scrolled tile's V stays in its ring: past no V side. */
    const bool scr = o.ring != 0;
    if (b != 0) {
        const ivec2 v3 = ivec2(1, scr ? 0 : 3), k0 = ter_one_side(first) * v3, k1 = ter_one_side(last) * v3;
        s0 = ter_one_src(b, k0.x + k0.y);
        s1 = ter_one_src(b, k1.x + k0.y);
        s2 = ter_one_src(b, k0.x + k1.y);
        s3 = ter_one_src(b, k1.x + k1.y);
    } else if (o.art) {
        first.x = clamp(first.x, 0, 31);
        last.x = clamp(last.x, 0, 31);
        if (!scr) {
            first.y = clamp(first.y, 0, 31);
            last.y = clamp(last.y, 0, 31);
        }
    }
    l0 = first;
    l1 = ivec2(last.x, first.y);
    l2 = ivec2(first.x, last.y);
    l3 = last;
    /* More than one texel past the tile, an axis a tap's own word clamps stays
     * one past: a side's word and the corner's beside it can differ in it. */
    if (b != 0 && (uint(o.l.x + 1) > 31u || (!scr && uint(o.l.y + 1) > 31u))) {
        l0 = ter_one_held(s0, l0);
        l1 = ter_one_held(s1, l1);
        l2 = ter_one_held(s2, l2);
        l3 = ter_one_held(s3, l3);
    }
}

/* Where a tap lies: v its column, in texels of its own depth class bp, and
 * row in the VRAM image, cw its packed CLUT word. */
struct TerOneAt { ivec2 v; int bp; uint cw; };

/* The place of the tap at block-relative texel l under source word w, of a
 * face with block place at, depth class bppc, packed CLUT word cw and V mask
 * rowm (TerOneTaps). */
TerOneAt ter_one_at(uvec2 w, ivec2 l, ivec2 at, uint bppc, uint cw, int rowm)
{
    const int wx = int(w.x);
    if ((wx & (1 << 27)) != 0) l = l.yx;
    const ivec2 neg = ivec2(bitfieldExtract(wx, 28, 1), bitfieldExtract(wx, 29, 1));
    TerOneAt o;
    o.v.x = at.x + bitfieldExtract(wx, 0, 14) + ((l.x ^ neg.x) - neg.x);
    o.v.y = at.y + bitfieldExtract(wx, 14, 11) + (((l.y & rowm) ^ neg.y) - neg.y);
    o.bp = int(bppc) ^ ((wx >> 25) & 3);
    o.cw = cw + w.y;
    return o;
}

/* One tap's palette index (or direct colour word) in bits 0-15 and its
 * packed CLUT word in 16-31, read at its place (ter_one_at). */
uint ter_one_index(uvec2 w, ivec2 l, ivec2 at, uint bppc, uint cw, int rowm)
{
    const TerOneAt o = ter_one_at(w, l, at, bppc, cw, rowm);
    const int sh = 2 - o.bp;
    const uint word = texelFetch(u_vram, ivec2(o.v.x >> sh, o.v.y), 0).r;
    return bitfieldExtract(word, (o.v.x & ((1 << sh) - 1)) << (2 + o.bp), 4 << o.bp) | (o.cw << 16);
}

/* A tap's CLUT entry in bits 0-15 and the entry one row below it in 16-31:
 * a from ter_one_index, lrow the ladder row, lad whether it counts. */
uint ter_one_entry(uint a, bool lad, int lrow)
{
    const int y = int(a >> 22);
    const uvec4 g = ter_vram_quad(ivec2(int((a >> 12) & 0x3F0u) + int(a & 0xFFFFu),
                                        lad ? (y & 512) | ((y + lrow) & 511) : y));
    return g.w | (g.x << 16);
}

/* The colour of CLUT entry e (ter_one_entry) lerped by lfrac toward the next
 * ladder row's, which is skipped where it is the transparent sentinel. */
vec3 ter_one_colour(uint e, float lfrac)
{
    const vec3 c = ter_decode555(e & 0xFFFFu).rgb;
    return lfrac > 0.0 && (e >> 16) != 0u ? mix(c, ter_decode555(e >> 16).rgb, lfrac) : c;
}

/* Whether a tap contributes: not the sentinel and, under a class stp of 0 or
 * 1, of that STP class. */
float ter_one_counts(uint e, int stp)
{
    return (e & 0xFFFFu) != 0u && (stp < 0 || (int(e >> 15) & 1) == stp) ? 1.0 : 0.0;
}

/* The bilinear colour (rgb) of texel coordinate uvq under half-integer
 * centres. a is the nearest texel's alpha, 0 where that texel is the
 * sentinel, or, on a blended face under TER_COVER, the coverage ter_cover
 * returns, 0 where no tap is solid; the caller discards at 0. ti is the
 * nearest texel (op_texel), the rest the values the stock fetch uses.
 *
 * A fragment whose four taps lie in the tile (0 to 30 per axis; a scrolled
 * tile's V in its ring) reads their index words in one gather. Any other
 * reads each tap by itself, at the texel the face's source block names, or,
 * without a block, clamped to the art. Both then read each tap's CLUT entry
 * in one gather that also holds the next ladder row's: a ladder's 16 rows
 * lie inside its 512-row bank and the last is read at a fraction of 0, so
 * the row after them is never used. The nearest texel is one of the four
 * taps, except in three cases, where it is read by itself: a texel
 * coordinate reaches the tile's end, where it is the art's 32nd column or
 * row and the tap may read a neighbour; it lies in the copy above a scrolled
 * tile's ring, where the taps wrap into the ring; or the coordinate is under
 * -0.5, on a tile at column or row 0 of the page, where op_texel truncates
 * to texel 0 and the taps are both before it.
 *
 * On a blended face only taps of the drawn STP class count: under TER_COVER
 * the class ter_cover picks from the taps, for which the nearest texel is
 * not read by itself, else the nearest texel's. The nearest texel, when it is a tap, weighs about a quarter or more, so the
 * weights sum to 0 only where it is not one; the colour is then its own. A
 * gather repeats the image's last column where a tap lies past it, and the
 * stock path's fetch does not, so a quad that reaches past it is fetched.
 *
 * The weights of a mod's filter in place (psx_filter_mix.glsl) stand in the sum
 * alone: class, coverage and which taps count stay the bilinear ones'. A face
 * without a bound has its nearest texel alone, and the filter is not asked. */
vec4 ter_one_shade(vec2 uvq, ivec2 ti, ivec2 page, ivec2 clut, uint bppc, bool lad, int lrow,
                   float lfrac, bool blended)
{
    const bool cover = TER_COVER && blended;
    const TerOneTaps o = ter_one_taps(uvq, ti, page, clut, bppc);
    const ivec2 d = o.d;
    const uint cw = o.cw;
    const int sh = 2 - int(bppc), row = o.l.y & o.rowm, u = o.at.x + o.l.x, vend = o.ring != 0 ? o.ring - 1 : 30;
    uvec4 a;
    uint own = 0u;
    if (o.art && !o.past && uint(o.l.x) <= 29u && uint(row) < uint(vend) && (u >> sh) < 1023) {
        const uvec4 g = ter_vram_quad(ivec2(u >> sh, o.at.y + row));
        const int m = (1 << sh) - 1, s0 = (u & m) << (2 + int(bppc)), s1 = ((u + 1) & m) << (2 + int(bppc));
        const uvec2 r = s1 == 0 ? g.zy : g.wx;
        a = uvec4(bitfieldExtract(g.w, s0, 4 << int(bppc)), bitfieldExtract(r.x, s1, 4 << int(bppc)),
                  bitfieldExtract(g.x, s0, 4 << int(bppc)), bitfieldExtract(r.y, s1, 4 << int(bppc))) | (cw << 16);
    } else {
        if (o.past && !cover) {
            own = ter_one_index(uvec2(0u), o.n, o.at, bppc, cw, -1);
            own = bppc == 2u ? own & 0xFFFFu : ter_one_entry(own, lad, lrow);
        }
        uvec2 s0, s1, s2, s3;
        ivec2 l0, l1, l2, l3;
        ter_one_sources(o, s0, s1, s2, s3, l0, l1, l2, l3);
        a.x = ter_one_index(s0, l0, o.at, bppc, cw, o.rowm);
        a.y = ter_one_index(s1, l1, o.at, bppc, cw, o.rowm);
        a.z = ter_one_index(s2, l2, o.at, bppc, cw, o.rowm);
        a.w = ter_one_index(s3, l3, o.at, bppc, cw, o.rowm);
    }
    if (bppc != 2u) {
        a = uvec4(ter_one_entry(a.x, lad, lrow), ter_one_entry(a.y, lad, lrow),
                  ter_one_entry(a.z, lad, lrow), ter_one_entry(a.w, lad, lrow));
    } else {
        a &= 0xFFFFu;
    }
    uint en = d.y == 0 ? (d.x == 0 ? a.x : a.y) : (d.x == 0 ? a.z : a.w);
    if (o.past) en = own;
    const float lf = lad ? lfrac : 0.0;
    vec4 w = ter_one_weights(o.q);
    float alpha;
    if (cover) {
        alpha = ter_cover(w, a);
        if (alpha == 0.0) return vec4(0.0);
    } else {
        if ((en & 0xFFFFu) == 0u) return vec4(0.0);
        const int stp = blended ? int(en >> 15) & 1 : -1;
        w *= vec4(ter_one_counts(a.x, stp), ter_one_counts(a.y, stp), ter_one_counts(a.z, stp), ter_one_counts(a.w, stp));
        alpha = 1.0 - 0.5 * float((en >> 15) & 1u);
    }
#if OP_FORM_IN_PLACE_
    const bool alone = !(w.x + w.y + w.z + w.w > 0.0);
    if (o.art && !alone) {
        const int cl = blended ? int(cover ? alpha < 0.0 : alpha == 0.5) : -1;
        w = op_form_mix_(w, vec4(ter_one_counts(a.x, cl), ter_one_counts(a.y, cl), ter_one_counts(a.z, cl), ter_one_counts(a.w, cl)), fract(o.q));
    }
#endif
    const float ws = w.x + w.y + w.z + w.w;
    vec3 c = (ter_one_colour(a.x, lf) * w.x + ter_one_colour(a.y, lf) * w.y + ter_one_colour(a.z, lf) * w.z
              + ter_one_colour(a.w, lf) * w.w) / ws;
#if OP_FORM_IN_PLACE_
    /* Not bounded here: under a negative weight the sum can pass 1, and light
     * under 1 brings it back. ter_stock_shade bounds the lit colour. */
    if (alone) c = ter_one_colour(en, lf);
#else
    c = ws > 0.0 ? clamp(c, 0.0, 1.0) : ter_one_colour(en, lf);
#endif
    return vec4(c, alpha);
}
#endif

/* The stock colour for this fragment. a == 0 marks a texel the PSX treats
 * as transparent (the sentinel, or an HD replacement's cut-out); the
 * caller discards it. On a blended face under TER_COVER the coverage is
 * already in the alpha (ABR 0) or the colour (ter_cover_out), except under
 * OP_TER_COVER_APART. Untextured faces (LP, flat-gouraud HP) are the
 * vertex colour at alpha 1, except blend class 1 (mat0 bits 21-22, PSX
 * ABR 0), which takes alpha 128/255 so the alpha arena's SRC_ALPHA blend
 * draws (B+F)/2, the vertex alpha the scene intake stores for the same
 * face on the CPU walk. */
vec4 ter_stock_shade()
{
    uint mat0 = TER_RUN_MAT.x;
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
        vec2 uvh = TER_RUN_UV;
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
    int clx  = int(TER_RUN_MAT.y & 0xFFFFu);
    int cly  = int(TER_RUN_MAT.y >> 16);

    vec2 uvq = TER_RUN_UV;
    ivec2 ti = op_texel(uvq, TER_RUN_GRAD);
    int u = ti.x, v = ti.y;
    float vz = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
    /* Per-pixel CLUT ladder (psx_hq_fog.glsl): the row at this fragment's
     * depth, lerped toward the next one, inside the CLUT's VRAM bank (a
     * borrowed face's rows sit 512 below). */
    bool lad = !NOTEX && bppc != 2u && op_hq_ladder_on(TER_RUN_MAT.z, TER_RUN_MAT.w);
    float lpos = lad ? op_hq_ladder_pos(TER_RUN_MAT.z, vz, g.hd_lad.x, g.hd_lad.y) : 0.0;
    int lrow = int(floor(lpos));
#if !defined(OP_TEX_FILTER_OFF) && !defined(OP_TEX_CENSUS) && !defined(OP_TER_COVER_APART)
    if (TER_ONE) {
        const uint cls = (mat0 >> 21) & 3u;
        vec4 cf = ter_one_shade(uvq, ti, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow, lpos - float(lrow),
                                cls != 0u);
        if (cf.a == 0.0) return vec4(0.0);
        cf.rgb = NOTEX ? vec3(128.0 / 255.0) : op_hq_fog(cf.rgb, TER_RUN_MAT.z, TER_RUN_MAT.w, vz, g.hd_lad.x, g.hd_lad.y);
        cf.rgb = clamp(cf.rgb * col.rgb * (255.0 / 128.0), 0.0, 1.0);
        return TER_COVER && cls != 0u ? ter_cover_out(cf.rgb, cf.a, cls) : cf;
    }
#endif
#if defined(OP_TEX_CENSUS) && (OP_TEX_CENSUS + 0) >= 9
    return vec4(vec3(0.0), ter_cover_census(ti, uvq, col.rgb, vz, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow,
                                            lpos - float(lrow)));
#endif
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
#ifdef OP_TER_COVER_APART
    if (OP_TEX_FILTER != OP_TEX_FILTER_NEAREST && !TER_ONE)   /* TER_ONE's values filter the material's result */
#else
    if (OP_TEX_FILTER != OP_TEX_FILTER_NEAREST)
#endif
        c.rgb = ter_filter_shade(uvq, c, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow,
                                 lpos - float(lrow));
#endif
#ifdef OP_TEX_CENSUS
    ter_tex_census(ti, uvq, cn, c.rgb, ivec2(tpx, tpy), ivec2(clx, cly), bppc, lad, lrow, lpos);
#endif
    if (NOTEX) c.rgb = vec3(128.0 / 255.0);
    else c.rgb = op_hq_fog(c.rgb, TER_RUN_MAT.z, TER_RUN_MAT.w, vz, g.hd_lad.x, g.hd_lad.y);
    /* PSX texture modulation: texel * vertexColour / 128 (clamped). */
    return vec4(clamp(c.rgb * col.rgb * (255.0 / 128.0), 0.0, TER_HI), c.a);
}

#endif /* OPENPETE_TERRAIN_SHADE_GLSL */
