/* openpete_psx_material.glsl - the material shader contract.
 *
 * A material replaces the colour of geometry the engine has already decided
 * to draw. The engine owns main(); the mod supplies one function:
 *
 *     #version 450
 *     #extension GL_GOOGLE_include_directive : require
 *     #include "openpete_psx_material.glsl"
 *
 *     layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint; };
 *
 *     vec4 op_material(vec4 base)      // base = stock shading
 *     {
 *         return vec4(base.rgb * tint.rgb, base.a);
 *     }
 *
 * No main(), no output variable, no discard. The engine writes the output
 * and discards the PSX transparent-texel sentinel (base.a == 0); return it
 * unchanged and the hole stays a hole.
 *
 * The engine keeps main() because the stock fragment stage does more than
 * colour maths: the perspective divide and the per-pixel painter verdicts
 * that decide which surface exists at a pixel. A material cannot lose an
 * engine rule it never knew about.
 *
 * base carries: the perspective divide, the 4/8/16bpp VRAM decode through
 * the CLUT, the texel * vertexColour / 128 modulation, and the active HD
 * texture-pack replacement with its fog. Untextured draws arrive as the
 * interpolated vertex colour, so one op_material serves both paths.
 *
 * Texture filter. A material needs nothing to be filtered. Where the channel
 * being drawn has a filter, op_material() runs once per filter tap, on that
 * tap's texel, and the engine blends the results. In a run op_uv() lies in
 * that texel; base, op_psx_texel(ivec2(op_uv())) and op_psx_shade() are its
 * own. op_uv_exact() is the pixel's own position, the same in every run: a
 * curve or a pattern the material draws itself reads it, and off the terrain a
 * texel that shall stay hard, op_psx_texel(ivec2(op_uv_exact())). On terrain
 * op_psx_texel() reads the page and CLUT of the run's texel, which past a
 * tile's edge are the neighbouring tile's, so a texel read that way is not
 * the same in every run there. What one test decides reads one of the two. A
 * discard ends its own run. The material's globals are initialised once a
 * pixel, before the runs, with the pixel's own values.
 *
 * base is bounded by 1 in every run. Beside a texel whose colour that bound
 * cuts it can be a little brighter or darker than without the filter, so that the
 * taps' bases blend to the stock picture. op_psx_modulate(), op_psx_shade() and
 * op_pack_shade() may pass 1 in a run; the engine bounds the blended result.
 *
 * A blended face fades out towards the transparent texels under it: the
 * engine scales the blended result by the share of the runs that drew, the
 * alpha of a (B+F)/2 draw and the colour of an additive or subtractive one,
 * after the distance fade. A run that returns alpha 0 did not draw; a
 * material that returns a colour of its own there is drawn whole.
 *
 * A draw that shows an HD texture-pack image or a mod's texture, a face
 * without a texture and every draw without a filter run the material once.
 *
 * Distance fade. On a heavy-fog level under extended LOD the engine fades
 * each world moby triangle into the fog: toward the level's fog colour, or
 * toward black on an additive or subtractive draw, by a weight that grows
 * with view depth. The engine applies that fade to op_material()'s result,
 * so a material does nothing about it: op_color() and base arrive without
 * it, and a material returning base draws exactly what the engine draws.
 * The retained-terrain half and every draw the engine does not fade see no
 * change.
 *
 * Fixed by the engine: blend equation, depth test and write, stencil,
 * painter slot, and the occlusion verdicts. A tint on an additive draw
 * therefore reads as added light, and mixing with base is usually the
 * intended result.
 *
 * Not for postfx shaders: set 0 binding 0 is the VRAM texture here and the
 * previous-pass image in openpete_shader_api.glsl. A shader includes one
 * contract or the other.
 *
 * Reserved for the engine: push constants, every descriptor set except
 * set 3 binding 1, and the input locations. The material's own uniform
 * block is set 3 binding 1 (std140).
 *
 * Two engine halves, one mod half. Retained terrain is drawn from GPU
 * arenas with its per-face material in flat varyings and its HD texture
 * pack folded through an atlas, so the engine compiles a material's source
 * twice, once with OP_PROFILE_TERRAIN defined, and this file supplies a
 * matching main() and helpers for each. The mod's source is identical in
 * both, and its colour must be a function of the face alone.
 *
 * The walked scene half is compiled a second time with OP_PROFILE_PORTAL
 * defined, for terrain that must yield to a portal preview (blended terrain
 * behind an opening, a portal's inner rim): its main() discards what the
 * preview covers before the painter verdicts, exactly as the engine's own
 * stages do. The retained-terrain half always runs that rule.
 *
 * The walked scene half is compiled a third time with OP_PROFILE_ACTOR
 * defined, for the opaque moby (ACTOR) group: its main() writes the
 * fragment's depth through op_actor_tie_depth (psx_key_contest.glsl) and
 * op_snap_depth (psx_moby_snap.glsl, its table at set 7), as the engine's
 * own actor stages do, so a moby face whose stored depth carries the tie
 * pull writes its true depth where the terrain key is in a strictly nearer
 * ordering-table slot, and a pickup sunk into the terrain it rests on
 * writes a depth in front of it. No profile adds anything the mod's source
 * sees or writes.
 *
 * Each of the three walked compiles is made once more with OP_SCENE_FILT
 * defined while a texture filter covers model faces: that module
 * holds the filter (psx_filter_scene.glsl) and draws in place of the plain
 * one, which names no part of it. The retained-terrain half holds its filter
 * behind a specialization constant instead.
 *
 * With OP_FILTER_FORM defined the filter is one a mod supplies
 * (psx_tap_form.glsl), in either half, the walked one with OP_SCENE_FILT
 * besides. Its text is included at the end of this file, so it stands behind the
 * engine's names and ahead of the material. */

#ifndef OPENPETE_PSX_MATERIAL_GLSL
#define OPENPETE_PSX_MATERIAL_GLSL

/* Defined where op_uv_exact() exists, for a source that also compiles against
 * an SDK without it. */
#define OP_HAS_UV_EXACT 1

/* c as the blend reads it at coverage cov: the alpha where the blend reads the
 * source's alpha (by_alpha, PSX ABR 0), else the colour, whose source factor is
 * constant. */
vec4 op_cover_scale_(vec4 c, float cov, bool by_alpha)
{
    return by_alpha ? vec4(c.rgb, c.a * cov) : vec4(c.rgb * cov, c.a);
}

/* The terrain source tint diagnostic (psx_src_tint.glsl), applied by the
 * engine half after op_material(). */
#include "psx_src_tint.glsl"

#ifdef OP_PROFILE_TERRAIN
/* ---- engine half: the retained terrain pipelines --------------------- */

/* A run on each of the four taps and, on an opaque face whose nearest texel is
 * none of them, one on that. The retained terrain has no distance fade. */
#define OP_TAP_MAX 5
#define OP_TAP_FADE(c) (c)
#define OP_TAP_UNFADE(c) (c)
#include "psx_tap_run.glsl"

#define OP_TER_COVER_APART 1
#include "terrain_shade.glsl"

layout(location = 0) out vec4 op_out_color;

/* Perspective-correct texel coords within the texture page; in a filter run
 * the run's texel. */
vec2 op_uv()    { return op_run_uv_; }
/* The same of the pixel itself, in every run. */
vec2 op_uv_exact() { return vUV / vQ; }
/* Perspective-correct per-vertex modulate colour (R8G8B8A8 -> 0..1). */
vec4 op_color() { return vColor / vQ; }

uint op_vram_at(int x, int y)  { return ter_vram_at(x, y); }
float op_expand5(uint v)       { return ter_expand5(v); }
vec4 op_decode555(uint p)      { return ter_decode555(p); }

/* PSX texture modulation: texel * vertexColour / 128 (128 = unchanged). */
vec3 op_psx_modulate(vec3 texel, vec3 vcol)
{
    return clamp(texel * vcol * (255.0 / 128.0), 0.0, op_tap_hi_);
}

/* Raw texel at page-relative texel coords through this face's page and
 * CLUT, in a filter run those of the run's texel. An untextured face has no
 * page and returns the transparent sentinel. */
vec4 op_psx_texel(ivec2 uv)
{
    uvec2 mat = op_run_mat_.xy;
    uint mat0 = mat.x;
    if ((mat0 & (1u << 23)) == 0u) return vec4(0.0);
    int  tpx  = int(mat0 & 0x3FFu);
    int  tpy  = int((mat0 >> 10) & 0x1FFu) + int(mat0 >> 31) * 512;   /* bit 31: auxiliary bank */
    uint bppc = (mat0 >> 19) & 3u;
    int  clx  = int(mat.y & 0xFFFFu);
    int  cly  = int(mat.y >> 16);
    uint p;
    if (bppc == 2u) {          /* 16bpp direct */
        p = ter_vram_at(tpx + uv.x, tpy + uv.y);
    } else if (bppc == 1u) {   /* 8bpp CLUT */
        uint w   = ter_vram_at(tpx + (uv.x >> 1), tpy + uv.y);
        uint idx = (w >> (8 * (uv.x & 1))) & 0xFFu;
        p = ter_vram_at(clx + int(idx), cly);
    } else {                   /* 4bpp CLUT */
        uint w   = ter_vram_at(tpx + (uv.x >> 2), tpy + uv.y);
        uint nib = (w >> (4 * (uv.x & 3))) & 0xFu;
        p = ter_vram_at(clx + int(nib), cly);
    }
    return ter_decode555(p);
}

/* The stock result for this fragment from VRAM alone, without the texture
 * pack. Untextured faces are the vertex colour. */
vec4 op_psx_shade()
{
    vec4 col = op_color();
    if ((op_run_mat_.x & (1u << 23)) == 0u) return vec4(col.rgb, 1.0);
    vec4 c = op_psx_texel(ivec2(op_uv()));
    return vec4(op_psx_modulate(c.rgb, col.rgb), c.a);
}

/* True when the active texture pack replaces this face's texture. */
bool op_pack_active() { return (vHd & 0xFFFFu) != 0u; }

/* Raw replacement texel at page-texel coords (op_uv() space), at the pack
 * file's own resolution and filter, with its per-texel alpha and no fog
 * or modulation. Transparent when no replacement covers the face. */
vec4 op_pack_texel(vec2 page_uv)
{
    if ((vHd & 0xFFFFu) == 0u || float(vHd & 0xFFFFu) > g.hd_lad.z) return vec4(0.0);
    uint ei = ((vHd & 0xFFFFu) - 1u) * 4u;
    vec4 rect  = hd_ent[ei];
    vec4 arect = hd_ent[ei + 1u];
    vec2 t  = clamp((page_uv - rect.xy) / rect.zw, 0.0, 1.0);
    vec2 ht = 0.5 / arect.zw;      /* clamp-to-edge inside the atlas gutter */
    t = clamp(t, ht, 1.0 - ht);
    return texelFetch(u_hdatlas, ivec2(arect.xy + t * arect.zw), 0);
}

/* The stock result with the active texture pack: what the player sees
 * without this material, and the value passed to op_material(). */
vec4 op_pack_shade() { return ter_stock_shade(); }

/* ---- the mod's half -------------------------------------------------- */
vec4 op_material(vec4 base);

/* Per run, the material words x and y a face drawing that texel itself would
 * carry (vMat), and the texel within that page. */
uvec2 op_ter_mat_[OP_TAP_MAX];
ivec2 op_ter_ti_[OP_TAP_MAX];

/* Set run i to the tap at place o. A tap that lies in the face's own page
 * keeps it; any other is placed in the page column that starts at a multiple
 * of 64. */
void op_ter_tap_set_(int i, TerOneAt o, uint bppc, uvec2 mat)
{
    const int sh = 2 - o.bp;
    int tpx = int(mat.x & 0x3FFu);
    if (o.bp != int(bppc) || o.v.x < (tpx << sh) || o.v.x >= (tpx << sh) + 256) tpx = (o.v.x >> sh) & ~63;
    op_ter_mat_[i] = uvec2((mat.x & 0x7FE00000u) | uint(tpx) | (uint(o.v.y & 256) << 10) | (uint(o.bp) << 19) |
                               (uint(o.v.y & 512) << 22),
                           ((o.cw & 63u) << 4) | (((o.cw >> 6) & 0x3FFu) << 16));
    op_ter_ti_[i] = ivec2(o.v.x - (tpx << sh), o.v.y & 255);
}

void op_tap_at_(int i)
{
    op_run_mat_.xy = op_ter_mat_[i];
    op_run_uv_ = vec2(op_ter_ti_[i]) + OP_TAP_AT;
    op_run_grad_ = vec2(1.0);
}

vec4 op_tap_base_() { return op_pack_shade(); }

#ifdef OP_FILTER_FORM
#include "psx_tap_form.glsl"

/* The face's taps, the four source words its texels read (the first column's
 * side or the last one's, the same for the rows: a footprint is narrower than
 * a tile, so it meets two sides an axis at most), the sides and the first
 * texel (0, 0) of the block, and the palette ladder at this fragment. */
TerOneTaps op_fo_;
uvec2 op_fs0_, op_fs1_, op_fs2_, op_fs3_;
ivec2 op_fk_, op_fl_;
uint op_fb_;
bool op_flad_;
int op_flrow_;
float op_flf_;

void op_form_setup_(TerOneTaps o, uint bppc, ivec2 lb)
{
    op_fo_ = o;
    op_fl_ = lb;
    op_fb_ = bppc;
    op_flad_ = !NOTEX && bppc != 2u && op_hq_ladder_on(vMat.z, vMat.w);
    const float lpos = op_flad_ ? op_hq_ladder_pos(vMat.z, op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED), g.hd_lad.x, g.hd_lad.y) : 0.0;
    op_flrow_ = int(floor(lpos));
    op_flf_ = lpos - float(op_flrow_);
    const int b = int(op_nbr_word >> 16);
    op_fs0_ = op_fs1_ = op_fs2_ = op_fs3_ = uvec2(0u);
    const ivec2 v3 = ivec2(1, o.ring != 0 ? 0 : 3);
    const int lowest = OP_FORM_ODD_ != 0 ? -OP_FORM_REACH_ : 1 - OP_FORM_REACH_;
    op_fk_ = ter_one_side(lb + lowest);
    if (b != 0) {
        const ivec2 k0 = op_fk_ * v3, k1 = ter_one_side(lb + OP_FORM_REACH_) * v3;
        op_fs0_ = ter_one_src(b, k0.x + k0.y);
        op_fs1_ = ter_one_src(b, k1.x + k0.y);
        op_fs2_ = ter_one_src(b, k0.x + k1.y);
        op_fs3_ = ter_one_src(b, k1.x + k1.y);
    }
}

/* The place of texel (x, y): two texels past a side take that side's word,
 * clamped to one past it where the word says so. */
TerOneAt op_form_at_(int x, int y)
{
    ivec2 l = op_fl_ + ivec2(x, y);
    const bvec2 far = notEqual(ter_one_side(l), op_fk_);
    const uvec2 s = far.y ? (far.x ? op_fs3_ : op_fs2_) : (far.x ? op_fs1_ : op_fs0_);
    if ((op_nbr_word >> 16) != 0u) {
        if ((s.x & (1u << 30)) != 0u) l.x = clamp(l.x, -1, 31);
        if ((s.x & (1u << 31)) != 0u) l.y = clamp(l.y, -1, 31);
    } else if (op_fo_.art) {
        l.x = clamp(l.x, 0, 31);
        if (op_fo_.ring == 0) l.y = clamp(l.y, 0, 31);
    }
    return ter_one_at(s, l, op_fo_.at, op_fb_, op_fo_.cw, op_fo_.rowm);
}

uint op_form_word_(TerOneAt o)
{
    const int sh = 2 - o.bp;
    const uint word = texelFetch(u_vram, ivec2(o.v.x >> sh, o.v.y), 0).r;
    const uint a = bitfieldExtract(word, (o.v.x & ((1 << sh) - 1)) << (2 + o.bp), 4 << o.bp) | (o.cw << 16);
    /* The form's words hold the second row only where it has weight. */
    return op_fb_ == 2u ? a & 0xFFFFu : ter_one_entry(a, op_flad_, op_flrow_);
}

uint op_form_read_(int x, int y) { return op_form_word_(op_form_at_(x, y)); }
uint op_form_read_near_() { return op_form_word_(ter_one_at(uvec2(0u), op_fo_.n, op_fo_.at, op_fb_, op_fo_.cw, -1)); }

void op_form_place_(int x, int y)
{
    op_ter_tap_set_(0, op_form_at_(x, y), op_fb_, vMat.xy);
    op_tap_at_(0);
}

void op_form_place_near_()
{
    op_run_mat_.xy = vMat.xy;
    op_run_uv_ = vec2(op_fo_.n - op_fo_.l + op_fo_.t) + OP_TAP_AT;
    op_run_grad_ = vec2(1.0);
}

float op_form_alpha_(uint e) { return ter_decode555(e & 0xFFFFu).a; }

vec3 op_form_light_() { return vColor.rgb / vQ * (255.0 / 128.0); }

/* ter_stock_shade's tail on words already read. */
vec4 op_form_base_(uint e)
{
    const float a = ter_decode555(e & 0xFFFFu).a;
    vec3 c = ter_one_colour(e, op_flad_ ? op_flf_ : 0.0);
    if (NOTEX) c = vec3(128.0 / 255.0);
    else c = op_hq_fog(c, vMat.z, vMat.w, op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED), g.hd_lad.x, g.hd_lad.y);
    return a == 0.0 ? vec4(0.0) : vec4(clamp(c * (vColor.rgb / vQ) * (255.0 / 128.0), 0.0, op_tap_hi_), a);
}
/* The ground has no band over its light, so no second row. */
void op_form_rows_(uint e, out vec3 a, out vec3 b) { a = op_form_base_(e).rgb; b = vec3(0.0); }
bool op_form_banded_() { return false; }
vec3 op_form_join_(vec3 a, vec3 b) { return a; }
void op_form_band_(vec3 a, vec3 b) { }
void op_form_band_keep_(int k) { }
void op_form_band_use_(int k) { }
vec3 op_form_texel_(uint e, out vec3 c2)
{
    c2 = vec3(0.0);     /* the ground has no band over its light */
    return ter_one_colour(e, op_flad_ ? op_flf_ : 0.0);
}
vec3 op_form_shade_(vec3 c, vec3 c2)
{
    if (NOTEX) c = vec3(128.0 / 255.0);
    else c = op_hq_fog(c, vMat.z, vMat.w, op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED), g.hd_lad.x, g.hd_lad.y);
    return clamp(c * (vColor.rgb / vQ) * (255.0 / 128.0), 0.0, op_tap_hi_);
}

/* Whether the texel under the pixel lies past the taps ter_one_taps takes. */
bool op_ter_past_()
{
    if (!TER_ONE) return false;
    const uvec2 mat = vMat.xy;
    const vec2 uvq = vUV / vQ;
    return ter_one_taps(uvq, op_texel(uvq, ter_texel_grad), ivec2(int(mat.x & 0x3FFu), int((mat.x >> 10) & 0x1FFu) + int(mat.x >> 31) * 512),
                        ivec2(int(mat.y & 0xFFFFu), int(mat.y >> 16)), (mat.x >> 19) & 3u).past;
}

#if OP_FORM_WORDS_
/* op_ter_runs_ for a pixel drawn from the texture's words (OP_FORM_WORDS_). */
vec4 op_ter_form_(out float cov)
{
    cov = 1.0;
#if OP_FORM_STOCK
    if (!TER_ONE) return op_tap_base_();
#else
    if (!TER_ONE) return op_tap_once_();
#endif
    const uvec2 mat = vMat.xy;
    const vec2 uvq = vUV / vQ;
    const ivec2 ti = op_texel(uvq, ter_texel_grad);
    const uint bppc = (mat.x >> 19) & 3u;
    const TerOneTaps o = ter_one_taps(uvq, ti, ivec2(int(mat.x & 0x3FFu), int((mat.x >> 10) & 0x1FFu) + int(mat.x >> 31) * 512),
                                      ivec2(int(mat.y & 0xFFFFu), int(mat.y >> 16)), bppc);
    const bool hd = (vHd & 0xFFFFu) != 0u && float(vHd & 0xFFFFu) <= g.hd_lad.z;
    const bool on = o.art && !hd && (mat.x & (1u << 23)) != 0u;
    const bool blended = ((mat.x >> 21) & 3u) != 0u, cover = TER_COVER && blended;
#if OP_FORM_ODD_
    /* op_texel() cuts a coordinate under 0 to 0; the pixel lies on texel -1. */
    const ivec2 u = ivec2(lessThan(uvq, vec2(0.0)));
    op_form_setup_(o, bppc, o.n - u);
    const vec2 f = uvq - 0.5 - vec2(ti - u);
    const int near = op_at_(u.x, u.y);
#else
    op_form_setup_(o, bppc, o.l);
    const vec2 f = fract(o.q);
    const ivec2 d = clamp(o.d, ivec2(0), ivec2(1));
    const int near = op_at_(0, 0) + d.x + (op_at_(0, 1) - op_at_(0, 0)) * d.y;
#endif
    const bool past = o.past;
    return op_form_runs_(on, OP_FORM_ALL_, f, op_form_px_, near, past, blended, cover, cov);
}
#endif
#endif

/* The material's colour under the texture filter, cov its coverage: a run per
 * tap ter_one_shade reads, which past a tile's edge is the neighbouring
 * tile's texel under that tile's page and CLUT (ter_one_sources). */
vec4 op_ter_runs_(out float cov)
{
    /* The module serves both states: off, a pipeline's constants leave of it
     * what a module without the filter holds. */
    cov = 1.0;
    if (!TER_ONE) return op_tap_once_();
    const uvec2 mat = vMat.xy;
    const vec2 uvq = vUV / vQ;
    const ivec2 ti = op_texel(uvq, ter_texel_grad);
    const uint bppc = (mat.x >> 19) & 3u;
    const TerOneTaps o = ter_one_taps(uvq, ti, ivec2(int(mat.x & 0x3FFu), int((mat.x >> 10) & 0x1FFu) + int(mat.x >> 31) * 512),
                                      ivec2(int(mat.y & 0xFFFFu), int(mat.y >> 16)), bppc);
    const bool hd = (vHd & 0xFFFFu) != 0u && float(vHd & 0xFFFFu) <= g.hd_lad.z;
    const bool on = o.art && !hd && (mat.x & (1u << 23)) != 0u;
    const bool blended = ((mat.x >> 21) & 3u) != 0u, cover = TER_COVER && blended;
    vec4 w = vec4(1.0, 0.0, 0.0, 0.0);
    int n = 1, near = 0;
    if (on) {
        uvec2 s0, s1, s2, s3;
        ivec2 l0, l1;
        ter_one_sources(o, s0, s1, s2, s3, l0, l1);
        op_ter_tap_set_(0, ter_one_at(s0, l0, o.at, bppc, o.cw, o.rowm), bppc, mat);
        op_ter_tap_set_(1, ter_one_at(s1, ivec2(l1.x, l0.y), o.at, bppc, o.cw, o.rowm), bppc, mat);
        op_ter_tap_set_(2, ter_one_at(s2, ivec2(l0.x, l1.y), o.at, bppc, o.cw, o.rowm), bppc, mat);
        op_ter_tap_set_(3, ter_one_at(s3, l1, o.at, bppc, o.cw, o.rowm), bppc, mat);
        op_ter_mat_[4] = mat;
        op_ter_ti_[4] = ti;
        w = ter_one_weights(o.q);
        near = o.past ? 4 : o.d.x + 2 * o.d.y;
#ifdef OP_FILTER_FORM
        n = (op_form_quad_ || o.past) && !cover ? 5 : 4;
#else
        n = o.past && !cover ? 5 : 4;
#endif
    }
#if defined(OP_FILTER_FORM) && !OP_FORM_WORDS_
    const ivec2 nt = op_form_under_(fract(o.q));
    return op_form_plain_(w, on ? op_form_weights_(fract(o.q), op_form_px_) : w, n, near, nt.x + 2 * nt.y, on, blended, cover, cov);
#else
    return op_tap_runs_(w, n, near, on, blended, cover, cov);
#endif
}

void main()
{
    /* Sector debug tints take precedence over the material: they show what
     * the engine believes, not what a mod paints. */
    ter_texel_grad_init();
#ifdef OP_FILTER_FORM
    op_form_px_init_(vUV / vQ);
    op_form_quad_init_(op_ter_past_());
#endif
    ter_key_plane_init();
    ter_key_fetch();
    vec4 c;
    if (ter_debug_shade(c)) { op_out_color = c; return; }
    /* The portal plane-cover rule and the painter verdict, as the stock
     * terrain stage runs them. */
    if (ter_portal_discards()) discard;
    if (ter_key_loses()) discard;
    float op_cov_;
#if defined(OP_FILTER_FORM) && OP_FORM_WORDS_
    c = op_ter_form_(op_cov_);
#else
    c = op_ter_runs_(op_cov_);
#endif
    if (c.a == 0.0) discard;        /* PSX transparent-texel sentinel */
    if (TER_COVER) c = op_cover_scale_(c, op_cov_, ((vMat.x >> 21) & 3u) == 1u);
    op_out_color = op_src_tint_cache(c);
    if (ter_attr(c)) op_out_color = c;   /* debug tint mode 7 */
}

#define discard OP_TAP_DISCARD

#else
/* ---- engine half: the walked scene pipelines ------------------------- */

#include "psx_key_contest.glsl"
#include "psx_clut.glsl"
#include "psx_texel.glsl"
#include "psx_hq_fog.glsl"

layout(set = 0, binding = 0) uniform usampler2D op_vram; /* R16_UINT 1024x512 */

/* The HD texture-pack replacement covering this draw (RGBA8) when
 * op_pc.hd != 0; a 1x1 placeholder otherwise. Sample through op_pack_*. */
layout(set = 1, binding = 0) uniform sampler2D op_pack_tex;

/* Engine occlusion inputs. main() applies them before op_material() runs. */
layout(set = 2, binding = 0) uniform sampler2D op_key_terrain;
/* Drain sub-cell key records (psx_key_contest.glsl op_drain_record), the
 * terrain key image's set at binding 1. */
layout(set = 2, binding = 1) uniform usampler2D op_drain_records;
/* The terrain key owner's true view-Z and class (op_key_attr_store), the
 * terrain key image's colour attachment: the contest bounds the terrain
 * override by the owner's distance from the fragment's plane. */
layout(set = 2, binding = 2) uniform sampler2D op_key_terrain_attr;
layout(set = 4, binding = 0) uniform sampler2D op_key_moby;
layout(set = 5, binding = 0) uniform sampler2D op_key_actor;
/* The moby identity owning each op_key_actor texel (op_akey_id). */
layout(set = 5, binding = 1) uniform sampler2D op_key_actor_owner;
/* The per-pixel actor key image (op_actor_key) and its owner colour. */
layout(set = 5, binding = 2) uniform sampler2D op_key_actor_px;
layout(set = 5, binding = 3) uniform sampler2D op_key_actor_px_owner;
layout(set = 6, binding = 0) uniform sampler2D op_moby_rank;

/* Engine-selected depth convention, key scope and per-game contest rule
 * (ordering-table slot contest, on for Spyro 3); see psx_key_contest.glsl.
 * The engine sets all three per pipeline, as on its own scene stages. The
 * stored value of gl_FragCoord.z follows the convention and is not an
 * interface; op_vz_from_depth returns the fragment's view-Z. */
layout(constant_id = 0) const bool OP_DEPTH_REVERSED = false;
/* The earlier name of OP_DEPTH_REVERSED, kept for shaders written against
 * it; it reads the pipeline's own depth convention. */
#define OP_DEPTH_AFFINE OP_DEPTH_REVERSED
layout(constant_id = 3) const bool OP_MOBY_TRUESCOPE = true;
layout(constant_id = 4) const bool OP_SLOT_CONTEST = false;

#ifdef OP_PROFILE_PORTAL
/* The portal profile: the opening planes ride a block at set 7, above the
 * sets this half reserves (portal_cover_scene.glsl). */
#define OP_COVER_SET 7
#define OP_PORTAL_RUNTIME 1
#include "portal_cover_scene.glsl"
#endif
#ifdef OP_PROFILE_ACTOR
/* The actor profile: the sunk-pickup snap's contact-plane table rides a
 * storage block at set 7, above the sets this half reserves
 * (psx_moby_snap.glsl). */
#include "psx_moby_snap.glsl"
#endif

layout(push_constant) uniform op_psx_material {
    int tpage_x, tpage_y;   /* texture page origin (VRAM 16-bit-pixel units) */
    int clut_x,  clut_y;    /* CLUT origin (VRAM pixel units; paletted only) */
    int bpp;                /* 4, 8, or 16; 0 marks an untextured draw       */
    int hd;                 /* 1 = op_pack_tex holds this draw's replacement  */
    vec2 hd_org;            /* the pack file's texel box within the texture   */
    vec2 hd_size;           /*   page (origin / size, page texel coords)      */
    vec4 hd_fog_a;          /* CLUT-ladder fog affine for the replacement:    */
    vec4 hd_fog_b;          /*   c' = c*a + b (identity when unfogged); .rgb  */
    vec4 fade;              /* distance fade target (.rgb), .a 1 when the     */
                            /*   draw takes the fade, 0 otherwise             */
    vec2 fade_ramp;         /* the fade weight at true view-Z vz: vz * x + y  */
    uint hq_a, hq_b;        /* the draw's texel fade words (psx_hq_fog.glsl)  */
    vec2 lad;               /* the CLUT-ladder ramp the words read: ts, tb    */
} op_pc;

/* The vertex stage emits UV and colour multiplied by the perspective ratio
 * vQ, and vQ itself, so screen-linear interpolation reconstructs
 * perspective-correct values after the divide. Read them through op_uv()
 * and op_color(). */
layout(location = 0) in vec2  vUV;     /* texel coords   x vQ */
layout(location = 1) in vec4  vColor;  /* modulate 0..1  x vQ */
layout(location = 2) in float vQ;      /* perspective ratio   */
#ifdef OP_SCENE_FILT
/* The interpolants as the runs read them, the divide made once; op_run_uv_ is
 * in a filter run the coordinate of the run's texel. The initialisers give
 * them the pixel's own values before the material's, which follow in the
 * source. */
vec2 op_run_uv_ = vUV / vQ;
vec4 op_run_color_ = vColor / vQ;
#endif
layout(location = 3) flat in float vKoff;  /* this face's OT key channel     */
layout(location = 4) flat in vec2  vRank;  /* own walk rank; moby ordinal or identity */
layout(location = 5) flat in float vAkc;   /* moby-against-moby key offset (op_actor_key) */
/* 1 on a walked terrain face under the engine's terrain source tint. */
layout(location = 10) flat in float vSrcWalk;

layout(location = 0) out vec4 op_out_color;

/* ---- distance fade (see the header) -----------------------------------
 * The fade blends a colour x toward the draw's target T by the fragment's
 * weight w: op_fade_(x) = mix(x, T, w). The engine's own stages fade the
 * vertex colour per corner and the texel by the fade words, then modulate;
 * the material inputs are those stock values with the fade taken back out
 * (op_unfade_), and main() fades the material's result, so a material that
 * returns base reproduces the stock fragment. */

/* The fade weight at this fragment: the engine's depth curve at the
 * fragment's true view-Z, 0 where no fade applies. It stops 1/1024 short of
 * 1, where the fade could not be taken back out: the stock per-corner fade
 * can leave a pixel short of the target where the curve at the pixel is
 * past it, and a fully faded colour then sits within a quarter of an 8-bit
 * level of the target. */
float op_fade_weight_()
{
    if (op_pc.fade.a == 0.0) return 0.0;
    float vz = op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED) / vQ;
    return clamp(vz * op_pc.fade_ramp.x + op_pc.fade_ramp.y, 0.0, 1.0 - 1.0 / 1024.0);
}

/* x faded toward the target. */
vec3 op_fade_(vec3 x)
{
    return mix(x, op_pc.fade.rgb, op_fade_weight_());
}

/* The x whose fade is y: (y - w T) / (1 - w), unclamped, so op_fade_ of it
 * returns y. */
vec3 op_unfade_(vec3 y)
{
    float w = op_fade_weight_();
    return w <= 0.0 ? y : (y - w * op_pc.fade.rgb) / (1.0 - w);
}

/* Perspective-correct texel coords within the texture page; in a filter run
 * the run's texel. */
#ifdef OP_SCENE_FILT
vec2 op_uv()    { return op_run_uv_; }
#else
vec2 op_uv()    { return vUV / vQ; }
#endif
/* The same of the pixel itself, in every run: without a filter, op_uv(). */
vec2 op_uv_exact() { return vUV / vQ; }
/* Perspective-correct per-vertex modulate colour (R8G8B8A8 -> 0..1), without
 * the distance fade. */
#ifdef OP_SCENE_FILT
vec4 op_color() { return vec4(op_unfade_(op_run_color_.rgb), op_run_color_.a); }
#else
vec4 op_color() { vec4 c = vColor / vQ; return vec4(op_unfade_(c.rgb), c.a); }
#endif

uint op_vram_at(int x, int y) { return texelFetch(op_vram, ivec2(x, y), 0).r; }

/* op_expand5 and op_decode555 (15-bit VRAM word -> RGBA; a: 0 = the PSX
 * transparent sentinel, 0.5 = STP-set texel, 1 = opaque) come from
 * psx_clut.glsl. */

/* Raw texel at page-relative texel coords through this draw's bpp and
 * CLUT. Pass op_uv() for the fragment's own texel. */
vec4 op_psx_texel(ivec2 uv)
{
    return op_decode555(op_texel_word(op_vram, ivec2(op_pc.tpage_x, op_pc.tpage_y),
                                      ivec2(op_pc.clut_x, op_pc.clut_y), op_pc.bpp,
                                      uv.x, uv.y));
}

#ifdef OP_SCENE_FILT
/* The texel filter of a walked face, its page, CLUT and depth this draw's. */
#define u_vram op_vram
#define OP_SF_PAGE ivec2(op_pc.tpage_x, op_pc.tpage_y)
#define OP_SF_CLUT ivec2(op_pc.clut_x, op_pc.clut_y)
#define OP_SF_BPP op_pc.bpp
#ifndef OP_PROFILE_ACTOR
#define OP_SF_WALK
#endif
#include "psx_filter_scene.glsl"
#undef u_vram
#define OP_TAP_MAX 4
#define OP_TAP_FADE(c) op_fade_(c)
#define OP_TAP_UNFADE(c) op_unfade_(c)
#include "psx_tap_run.glsl"
/* The upper bound of a modulated colour. */
#define OP_HI_ op_tap_hi_
#else
#define OP_HI_ 1.0
#endif

/* The modulation of a texel the fade words already apply to, as the stock
 * stage computes it from the faded vertex colour, with the fade taken out. */
vec3 op_modulate_drawn_(vec3 texel, vec3 vcol)
{
    return op_unfade_(clamp(texel * op_fade_(vcol) * (255.0 / 128.0), 0.0, OP_HI_));
}

/* PSX texture modulation: texel * vertexColour / 128 (128 = unchanged), with
 * the draw's texel fade (psx_hq_fog.glsl) applied to the texel as the stock
 * stage applies it. */
vec3 op_psx_modulate(vec3 texel, vec3 vcol)
{
    float vz = op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED);
    return op_modulate_drawn_(op_hq_fog(texel, op_pc.hq_a, op_pc.hq_b, vz, op_pc.lad.x, op_pc.lad.y),
                              vcol);
}

#ifdef OP_SCENE_FILT
/* A filter run on a face in the moby fog band (op_clut_fog_mix). The stock stage
 * filters each of the face's two CLUT rows, bounds each filtered colour by 1 and
 * mixes the two (op_sf_band). A bound per texel, or a single one after the mix,
 * gives another colour. So a run's stock colour takes each row's own colour times
 * that row's factor, 1 over the row's filtered colour where that passes 1. The
 * runs' colours then blend to the stock one, which lies at or under 1, the target
 * op_tap_fill_ raises the bases to. op_band_run_ is set where the runs are in the
 * band (op_band_rows_); elsewhere a run takes the face's own row alone. */
bool op_band_run_ = false;
vec3 op_band_own_ = vec3(1.0), op_band_next_ = vec3(1.0);

/* Whether the colour alpha of a textured face puts it in the band, as
 * op_clut_fog_mix reads it. */
bool op_band_on_(float alpha)
{
    const uint code = uint(round(clamp(alpha, 0.0, 1.0) * 255.0));
    return op_pc.bpp != 16 && (code >> 4) != 15u && (code & 15u) != 0u;
}

/* Sets the two rows' factors for a fragment whose filtered texel is s. */
void op_band_rows_(OpSceneTexel s)
{
    const vec3 m = op_run_color_.rgb * (255.0 / 128.0);
    op_band_own_ = 1.0 / max(s.c.rgb * m, 1.0);
    op_band_next_ = 1.0 / max(s.c2 * m, 1.0);
    op_band_run_ = true;
}

/* op_clut_fog_mix of a run: rgb is texel ti's modulated colour in the face's
 * own row, col the faded vertex colour. */
vec3 op_band_mix_(vec3 rgb, vec4 col, ivec2 ti)
{
    const uint code = uint(round(clamp(col.a, 0.0, 1.0) * 255.0));
    const uint w = op_texel_word(op_vram, ivec2(op_pc.tpage_x, op_pc.tpage_y),
                                 ivec2(op_pc.clut_x, op_pc.clut_y + int(code >> 4) - 7), op_pc.bpp, ti.x, ti.y);
    const vec3 next = w == 0u ? rgb : op_decode555(w).rgb * col.rgb * (255.0 / 128.0);
    return mix(rgb * op_band_own_, next * op_band_next_, float(code & 15u) / 30.0);
}
#endif

/* The stock result for this fragment from VRAM alone, as psx_scene.frag
 * computes it, with the distance fade taken out. An untextured draw (bpp 0)
 * is the vertex colour, with no texel fetch and no modulation. A textured
 * face reads its texel through the per-pixel CLUT ladder when the fade words
 * select it, takes the texel fade, and on the moby fog band between two
 * ticks blends in its second fogged-CLUT row after the modulation
 * (op_clut_fog_mix, in a filter run op_band_mix_). */
vec4 op_psx_shade()
{
    vec4 col = op_color();
    if (op_pc.bpp == 0) return vec4(col.rgb, 1.0);
    vec2 uvf = op_uv();
    ivec2 ti = op_texel(uvf, op_texel_grad(uvf));
    float vz = op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED);
    bool lad = op_pc.bpp != 16 && op_hq_ladder_on(op_pc.hq_a, op_pc.hq_b);
    float lpos = lad ? op_hq_ladder_pos(op_pc.hq_a, vz, op_pc.lad.x, op_pc.lad.y) : 0.0;
    int lrow = int(floor(lpos));
    ivec2 page = ivec2(op_pc.tpage_x, op_pc.tpage_y);
    vec4 c = op_decode555(op_texel_word(op_vram, page, ivec2(op_pc.clut_x, op_hq_ladder_row(op_pc.clut_y, lrow)),
                                        op_pc.bpp, ti.x, ti.y));
    if (c.a == 0.0) return c;
    if (lad && lpos > float(lrow)) {
        uint w1 = op_texel_word(op_vram, page, ivec2(op_pc.clut_x, op_hq_ladder_row(op_pc.clut_y, lrow + 1)),
                                op_pc.bpp, ti.x, ti.y);
        if (w1 != 0u) c.rgb = mix(c.rgb, op_decode555(w1).rgb, lpos - float(lrow));
    }
    c.rgb = op_hq_fog(c.rgb, op_pc.hq_a, op_pc.hq_b, vz, op_pc.lad.x, op_pc.lad.y);
    vec4 cf = vec4(op_fade_(col.rgb), col.a);
    vec3 rgb = clamp(c.rgb * cf.rgb * (255.0 / 128.0), 0.0, OP_HI_);
#ifdef OP_SCENE_FILT
    if (OP_HI_ > 1.0) return vec4(op_unfade_(op_band_run_ ? op_band_mix_(rgb, cf, ti) : rgb), c.a);
#endif
    rgb = op_clut_fog_mix(op_vram, rgb, cf, page, ivec2(op_pc.clut_x, op_pc.clut_y), op_pc.bpp,
                          ti.x, ti.y);
    return vec4(op_unfade_(rgb), c.a);
}

/* ---- HD texture-pack access ------------------------------------------ */

/* True when the active texture pack replaces this draw's texture and
 * op_pack_tex holds it. False with no pack, no matching file, or a file
 * whose GPU upload has not completed (one present of stock). */
bool op_pack_active() { return op_pc.hd != 0; }

/* Raw replacement texel at page-texel coords (op_uv() space), at the pack
 * file's own resolution and filter, with its per-texel alpha and no fog
 * or modulation. */
vec4 op_pack_texel(vec2 page_uv)
{
    vec2 t = (page_uv - op_pc.hd_org) / op_pc.hd_size;
    return texture(op_pack_tex, clamp(t, 0.0, 1.0));
}

/* The stock result with the active texture pack: what the player sees
 * without this material, and the value passed to op_material(). Falls
 * back to op_psx_shade() when no replacement covers the draw. */
vec4 op_pack_shade()
{
    if (op_pc.hd == 0) return op_psx_shade();
    vec4 c = op_pack_texel(op_uv());
    if (c.a < 0.5) return vec4(0.0);
    c.rgb = clamp(c.rgb * op_pc.hd_fog_a.rgb + op_pc.hd_fog_b.rgb, 0.0, 1.0);
    return vec4(op_modulate_drawn_(c.rgb, op_color().rgb), 1.0);
}

/* ---- the mod's half --------------------------------------------------
 * Supplied by the material. base = op_pack_shade(); return the colour to
 * write, keeping base.a unless the material changes transparency. */
vec4 op_material(vec4 base);

#ifdef OP_SCENE_FILT
/* The first of the four taps. */
ivec2 op_tap_t_;

/* A tap at -1, whose weight is 0 (op_sf_indices), runs on texel 0: the
 * material sees no coordinate below 0. */
void op_tap_at_(int i) { op_run_uv_ = vec2(max(op_tap_t_ + ivec2(i & 1, i >> 1), ivec2(0))) + OP_TAP_AT; }

vec4 op_tap_base_() { return op_pack_shade(); }

#ifdef OP_FILTER_FORM
/* A half that defines it has faces in the moby fog band. */
#define OP_FORM_BAND_ 1
#define OP_FORM_SHARE_ 1
/* For a filter without t: whether the runs are in the moby fog band, the second
 * row's share there, and the current tap's lit colour in that row, a the one in
 * the face's own. */
bool op_form_tap_banded_() { return op_band_on_(op_run_color_.a) && !op_hq_ladder_on(op_pc.hq_a, op_pc.hq_b); }
float op_form_tap_part_() { return float(uint(round(clamp(op_run_color_.a, 0.0, 1.0) * 255.0)) & 15u) / 30.0; }
void op_form_tap_factors_(vec3 own, vec3 next) { op_band_own_ = own; op_band_next_ = next; op_band_run_ = true; }
vec3 op_form_tap_next_(vec3 a)
{
    const ivec2 ti = ivec2(op_run_uv_);
    const uint code = uint(round(clamp(op_run_color_.a, 0.0, 1.0) * 255.0));
    const uint w = op_texel_word(op_vram, ivec2(op_pc.tpage_x, op_pc.tpage_y), ivec2(op_pc.clut_x, op_pc.clut_y + int(code >> 4) - 7), op_pc.bpp, ti.x, ti.y);
    return w == 0u ? a : op_decode555(w).rgb * op_fade_(op_color().rgb) * (255.0 / 128.0);
}
#include "psx_tap_form.glsl"
#include "psx_filter_counts_n.glsl"

ivec2 op_ft_;                /* texel (0, 0) */
bool op_flad_, op_fband_;    /* the palette ladder, the moby fog band */
int op_frow_, op_frow2_;     /* the palette rows read; the second one where it has weight */
float op_flf_;

/* Texel t of the face's page, moved into the VRAM image (1024 words by 1024 rows,
 * the auxiliary bank the lower half) where it lies past an edge: a fetch outside
 * is not allowed without robust image access. A footprint reaches two texels past a
 * face, whose bound leaves such a texel out. */
ivec2 op_form_in_image_(ivec2 t)
{
    const int sh = OP_SF_BPP == 16 ? 0 : OP_SF_BPP == 8 ? 1 : 2;
    return clamp(t, ivec2(0), ivec2((1024 - OP_SF_PAGE.x) << sh, 1024 - OP_SF_PAGE.y) - 1);
}

uint op_form_read_(int x, int y)
{
    ivec2 t = op_ft_ + ivec2(x, y);
    OP_FORM_WRAP_(t);
    t = op_form_in_image_(t);
    const ivec2 page = ivec2(op_pc.tpage_x, op_pc.tpage_y);
    if (op_pc.bpp == 16) return texelFetch(op_vram, page + t, 0).r;
    const int cx = op_pc.clut_x + int(op_clut_index(op_vram, page, op_pc.bpp, t.x, t.y));
    uint e = texelFetch(op_vram, ivec2(cx, op_frow_), 0).r;
    if (op_fband_) e |= texelFetch(op_vram, ivec2(cx, op_frow2_), 0).r << 16;
    return e;
}
uint op_form_read_near_() { return 0u; }

void op_form_place_(int x, int y)
{
    ivec2 t = op_ft_ + ivec2(x, y);
    OP_FORM_WRAP_(t);
    op_run_uv_ = vec2(op_form_in_image_(t)) + OP_TAP_AT;
}
void op_form_place_near_() { }

float op_form_alpha_(uint e) { return op_decode555(e & 0xFFFFu).a; }

vec3 op_form_light_() { return op_fade_(op_color().rgb) * (255.0 / 128.0); }

/* op_psx_shade's tail on words already read: the lit colour a of the face's own
 * row, and in the moby fog band b, that of the second one. */
void op_form_rows_(uint e, out vec3 a, out vec3 b)
{
    vec3 c = op_decode555(e & 0xFFFFu).rgb;
    const vec3 c2 = op_decode555(e >> 16).rgb, cf = op_fade_(op_color().rgb);    /* multiplied in op_psx_shade's order, for its last bit */
    const bool two = (e >> 16) != 0u;
    if (op_flad_ && two) c = mix(c, c2, op_flf_);
    c = op_hq_fog(c, op_pc.hq_a, op_pc.hq_b, op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED), op_pc.lad.x, op_pc.lad.y);
    a = clamp(c * cf * (255.0 / 128.0), 0.0, OP_HI_);
    b = two ? clamp(c2 * cf * (255.0 / 128.0), 0.0, OP_HI_) : a;
}
bool op_form_banded_() { return op_fband_ && !op_flad_; }
/* Two filtered rows as the stock stage joins them (op_sf_band), each bounded from
 * 0 to 1: a row can lie under 0 where a filter's weight is negative. */
vec3 op_form_join_(vec3 a, vec3 b) { return op_form_banded_() ? mix(clamp(a, 0.0, 1.0), clamp(b, 0.0, 1.0), op_flf_) : a; }
/* A texel's stock colour as a run takes it, each row by its factor (op_band_rows_). */
vec4 op_form_base_(uint e)
{
    if ((e & 0xFFFFu) == 0u) return vec4(0.0);
    vec3 a, b;
    op_form_rows_(e, a, b);
    if (op_form_banded_()) a = mix(a * op_band_own_, b * op_band_next_, op_flf_);
    return vec4(op_unfade_(a), op_form_alpha_(e));
}
void op_form_band_(vec3 a, vec3 b)
{
    op_band_own_ = 1.0 / max(a, 1.0);
    op_band_next_ = 1.0 / max(b, 1.0);
}
vec3 op_band_kept_[4];
void op_form_band_keep_(int k)
{
    op_band_kept_[2 * k] = op_band_own_;
    op_band_kept_[2 * k + 1] = op_band_next_;
}
void op_form_band_use_(int k)
{
    op_band_own_ = op_band_kept_[2 * k];
    op_band_next_ = op_band_kept_[2 * k + 1];
}
vec3 op_form_texel_(uint e, out vec3 c2)
{
    const vec3 c = op_decode555(e & 0xFFFFu).rgb;
    c2 = (e >> 16) != 0u ? op_decode555(e >> 16).rgb : c;
#if OP_FORM_HOLD_
    if (op_flad_) return mix(c, c2, op_flf_);   /* hold takes its range from the texels' own colours */
#endif
    return c;
}
vec3 op_form_shade_(vec3 c, vec3 c2)
{
#if !OP_FORM_HOLD_
    if (op_flad_) c = mix(c, c2, op_flf_);      /* the ladder's two rows, each filtered */
#endif
    c = op_hq_fog(c, op_pc.hq_a, op_pc.hq_b, op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED), op_pc.lad.x, op_pc.lad.y);
    const vec3 cf = op_fade_(op_color().rgb);
    return op_unfade_(op_form_join_(clamp(c * cf * (255.0 / 128.0), 0.0, OP_HI_), c2 * cf * (255.0 / 128.0)));
}

#if OP_FORM_WORDS_
/* op_scene_runs_ for a pixel drawn from the texture's words (OP_FORM_WORDS_). */
vec4 op_scene_form_(out float cov)
{
    cov = 1.0;
    op_flad_ = op_pc.bpp != 16 && op_hq_ladder_on(op_pc.hq_a, op_pc.hq_b);
    const bool filt = op_pc.bpp != 0 && op_pc.hd == 0 && op_sf_on(op_flad_);
    const vec2 uv = op_uv(), px = op_form_px_;
    const ivec2 ti = op_texel(uv, op_texel_grad(uv));
    if (op_flad_) {
        const float lpos = op_hq_ladder_pos(op_pc.hq_a, op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED), op_pc.lad.x, op_pc.lad.y);
        const int r = int(floor(lpos));
        op_flf_ = lpos - float(r);
        op_fband_ = op_flf_ > 0.0;
        op_frow_ = op_hq_ladder_row(op_pc.clut_y, r);
        op_frow2_ = op_hq_ladder_row(op_pc.clut_y, r + 1);
    } else {
        const uint code = uint(round(clamp(op_run_color_.a, 0.0, 1.0) * 255.0));
        op_fband_ = op_pc.bpp != 16 && (code >> 4) != 15u && (code & 15u) != 0u;
        op_flf_ = float(code & 15u) / 30.0;
        op_frow_ = op_pc.clut_y;
        op_frow2_ = op_pc.clut_y + int(code >> 4) - 7;
    }
#if OP_FORM_ODD_
    /* op_texel() cuts a coordinate under 0 to 0; the pixel lies on texel -1. */
    const ivec2 u = ivec2(lessThan(uv, vec2(0.0)));
    op_ft_ = ti - u;
    const vec2 f = uv - 0.5 - vec2(op_ft_);
    const int near = op_at_(u.x, u.y);
#else
    const vec2 q = uv - 0.5, f = fract(q);
    op_ft_ = ivec2(floor(q));
    const ivec2 d = clamp(ti - op_ft_, ivec2(0), ivec2(1));
    const int near = op_at_(0, 0) + d.x + (op_at_(0, 1) - op_at_(0, 0)) * d.y;
#endif
    OP_SF_WRAP(op_ft_);
    const uint counts = OP_SCENE_FILTER != OP_SF_FREE ? op_sf_counts_n(op_ft_, near) : OP_FORM_ALL_;
    op_band_run_ = filt && op_form_banded_();   /* op_psx_shade() in a run mixes the two rows as base does */
    return op_form_runs_(filt, counts, f, px, near, false, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
}
#endif
#endif

/* The material's colour under the texture filter, cov its coverage: a run per
 * tap op_sf_shade reads (op_sf_taps). */
vec4 op_scene_runs_(out float cov)
{
    const bool lad = op_pc.bpp != 16 && op_hq_ladder_on(op_pc.hq_a, op_pc.hq_b);
    const bool on = op_pc.bpp != 0 && op_pc.hd == 0 && op_sf_on(lad);
    const vec2 uv = op_uv();
    const ivec2 ti = op_texel(uv, op_texel_grad(uv));
    int near;
    const vec4 w = op_sf_taps(uv, ti, op_tap_t_, near);
#if defined(OP_FILTER_FORM) && !OP_FORM_WORDS_
    vec4 v = vec4(1.0, 0.0, 0.0, 0.0);
    if (on) {
        v = op_form_weights_(op_sf_f_, op_form_px_);
        if (OP_SCENE_FILTER != OP_SF_FREE) v *= op_sf_counts(op_tap_t_, near);
    }
    const ivec2 nt = op_form_under_(op_sf_f_);
    return op_form_plain_(w, v, on ? 4 : 1, on ? near : 0, nt.x + 2 * nt.y, on, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
#else
    if (on && op_band_on_(op_run_color_.a)) op_band_rows_(op_sf_shade(uv, ti, op_run_color_.a));
    return op_tap_runs_(w, on ? 4 : 1, on ? near : 0, on, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
#endif
}
#endif

void main()
{
#ifdef OP_FILTER_FORM
#ifdef OP_SCENE_FILT
    op_form_px_init_(op_uv());      /* ahead of the discards: it needs every lane of the quad */
#endif
#endif
#ifdef OP_PROFILE_ACTOR
    /* The tie-pull depth export of the opaque actor group and the sunk-pickup
     * snap, written before any discard; a discarded fragment writes
     * nothing. */
    {
        float tkey = op_key_from_stored(texelFetch(op_key_terrain, ivec2(gl_FragCoord.xy), 0).r);
        float zout = op_actor_tie_depth(gl_FragCoord.z, vRank, vKoff, tkey,
                                        OP_SLOT_CONTEST, OP_DEPTH_REVERSED);
        gl_FragDepth = op_snap_depth(zout, vRank, vKoff, tkey,
            texelFetch(op_key_terrain_attr, ivec2(gl_FragCoord.xy), 0), OP_DEPTH_REVERSED);
    }
#endif
    /* The painter verdicts, as the stock stages run them: which surface
     * exists at this pixel is the engine's decision. */
#ifdef OP_PROFILE_PORTAL
    if (op_portal_cover_frag(OP_DEPTH_REVERSED)) discard;
#endif
    bool ranked = vRank.x > 0.5;
    float own = op_vz_from_depth(gl_FragCoord.z, OP_DEPTH_REVERSED);
    if (ranked &&
        op_rank_loses(texelFetch(op_moby_rank, ivec2(gl_FragCoord.xy), 0), vRank, own))
        discard;
    float koff = op_drain_koff(vKoff, vRank.y, op_uv(), op_drain_records);
    if (op_drain_discards(koff)) discard;   /* a sub-cell the drain skips */
    if (!ranked && abs(koff) > 0.25) {
        /* The additive glow fan (rank -2) runs the aura contest instead -
         * see psx_key_contest.glsl. */
        if (vRank.x < -1.5) {
            if (op_aura_loses(texelFetch(op_key_actor, ivec2(gl_FragCoord.xy), 0).r,
                              koff - 0.5))
                discard;
        } else if (op_key_loses(
                op_key_from_stored(texelFetch(op_key_terrain, ivec2(gl_FragCoord.xy), 0).r),
                texelFetch(op_key_terrain_attr, ivec2(gl_FragCoord.xy), 0),
                op_akey_contest(op_akey_select(
                    texelFetch(op_key_actor,       ivec2(gl_FragCoord.xy), 0).r,
                    texelFetch(op_key_actor_owner, ivec2(gl_FragCoord.xy), 0),
                    op_akey_owner(vRank))),
                op_akey_contest(op_akey_select(
                    texelFetch(op_key_actor_px,       ivec2(gl_FragCoord.xy), 0).r,
                    texelFetch(op_key_actor_px_owner, ivec2(gl_FragCoord.xy), 0),
                    op_akey_owner(vRank))),
                op_key_from_stored(texelFetch(op_key_moby,    ivec2(gl_FragCoord.xy), 0).r),
                own, koff, vAkc, op_key_fattr_walk(vRank.x),
                vRank.x < -0.5,     /* unranked moby faces carry rank -1 */
                op_rank_is_prop(vRank.x),
                OP_MOBY_TRUESCOPE, OP_SLOT_CONTEST))
            discard;
    }
#ifdef OP_SCENE_FILT
    float op_cov_;
#if defined(OP_FILTER_FORM) && OP_FORM_WORDS_
    vec4 c = op_scene_form_(op_cov_);
#else
    vec4 c = op_scene_runs_(op_cov_);
#endif
#else
    vec4 c = op_material(op_pack_shade());
#endif
    if (c.a == 0.0) discard;        /* PSX transparent-texel sentinel */
    c.rgb = op_fade_(c.rgb);        /* the distance fade (see the header) */
#ifdef OP_SCENE_FILT
    c = op_cover_scale_(c, op_cov_, OP_SCENE_BLEND == 1);   /* the texture filter (see the header) */
#endif
    op_out_color = op_src_tint_scene(c, vSrcWalk);
}

#ifdef OP_SCENE_FILT
#define discard OP_TAP_DISCARD
#endif

#endif /* OP_PROFILE_TERRAIN */

/* What the engine runs before each of composed materials (psx_tap_run.glsl);
 * nothing in a module without a filter. */
#ifndef OP_CHAIN_STEP
#define OP_CHAIN_STEP(last)
#endif

#ifdef OP_FILTER_FORM
#if !defined(OP_PROFILE_TERRAIN) && !defined(OP_SCENE_FILT)
#error "a walked profile draws with OP_FILTER_FORM only under OP_SCENE_FILT"
#endif
/* op_filter() and its helpers. No file of this name is staged: whoever compiles
 * the module resolves it to the text of the filter it is for. */
#include "openpete_filter_text.glsl"
#ifdef OP_FILTER_SPENT
bool op_form_spent_() { return OP_FILTER_SPENT; }
#endif
#endif

#endif /* OPENPETE_PSX_MATERIAL_GLSL */
