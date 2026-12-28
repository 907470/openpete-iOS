/* psx_tap_form_ground.glsl - what psx_tap_form.glsl asks its includer for, for the
 * retained ground (terrain_shade.glsl): its texels across a tile's edges, palette
 * rows, fog and light, and the call of the filter.
 *
 * Included after psx_tap_run.glsl, terrain_shade.glsl (with OP_TER_COVER_APART)
 * and psx_tap_form.glsl by the ground's half of openpete_psx_material.glsl and by
 * terrain.frag. Where a material runs on the texels, the includer has
 * op_ter_tap_set_() and op_tap_at_(). */
#ifndef OPENPETE_PSX_TAP_FORM_GROUND_GLSL
#define OPENPETE_PSX_TAP_FORM_GROUND_GLSL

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

#if !OP_FORM_STOCK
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
#endif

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
/* The face's colour from the texture's words (OP_FORM_WORDS_), cov its coverage. */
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

#endif /* OPENPETE_PSX_TAP_FORM_GROUND_GLSL */
