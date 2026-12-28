/* psx_tap_form_scene.glsl - what psx_tap_form.glsl asks its includer for, for a
 * face that carries a texel bound (psx_filter_scene.glsl): its texels, palette
 * rows, fog and light, and the call of the filter.
 *
 * Included after psx_filter_scene.glsl, psx_tap_run.glsl, psx_tap_form.glsl and
 * psx_filter_counts_n.glsl, once for each stage that draws such faces: the walked
 * half of openpete_psx_material.glsl, openpete_psx_decal.glsl, and the engine's
 * own stages through psx_tap_form_stage.glsl. The includer has u_vram, op_run_uv_, the fog band's
 * factors op_band_own_, op_band_next_ and op_band_run_, the macros of
 * psx_filter_scene.glsl, and
 *   OP_FS_ON     whether the draw reads a texel of the game's texture
 *   OP_FS_UV     the pixel's texture coordinate, OP_FS_TEXEL its nearest texel
 *   OP_FS_RGB    the vertex colour with the distance fade, OP_FS_ALPHA its alpha
 *   OP_FS_FOG_A, OP_FS_FOG_B, OP_FS_RAMP  the fade words and their ramp
 *   OP_FS_VZ     the pixel's view-Z
 *   OP_FS_CLUT_X, OP_FS_CLUT_Y  the palette's place in VRAM */
#ifndef OPENPETE_PSX_TAP_FORM_SCENE_GLSL
#define OPENPETE_PSX_TAP_FORM_SCENE_GLSL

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
    const ivec2 page = OP_SF_PAGE;
    if (OP_SF_BPP == 16) return texelFetch(u_vram, page + t, 0).r;
    const int cx = OP_FS_CLUT_X + int(op_clut_index(u_vram, page, OP_SF_BPP, t.x, t.y));
    uint e = texelFetch(u_vram, ivec2(cx, op_frow_), 0).r;
    if (op_fband_) e |= texelFetch(u_vram, ivec2(cx, op_frow2_), 0).r << 16;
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

vec3 op_form_light_() { return OP_FS_RGB * (255.0 / 128.0); }

/* The stock stage's shading of words already read: the lit colour a of the face's own
 * row, and in the moby fog band b, that of the second one. */
void op_form_rows_(uint e, out vec3 a, out vec3 b)
{
    vec3 c = op_decode555(e & 0xFFFFu).rgb;
    const vec3 c2 = op_decode555(e >> 16).rgb, cf = OP_FS_RGB;    /* multiplied in the stock stage's order, for its last bit */
    const bool two = (e >> 16) != 0u;
    if (op_flad_ && two) c = mix(c, c2, op_flf_);
    c = op_hq_fog(c, OP_FS_FOG_A, OP_FS_FOG_B, OP_FS_VZ, OP_FS_RAMP.x, OP_FS_RAMP.y);
    a = clamp(c * cf * (255.0 / 128.0), 0.0, op_tap_hi_);
    b = two ? clamp(c2 * cf * (255.0 / 128.0), 0.0, op_tap_hi_) : a;
}
bool op_form_banded_() { return op_fband_ && !op_flad_; }
/* Two filtered rows as the stock stage joins them (op_sf_band), each bounded from
 * 0 to 1: a row can lie under 0 where a filter's weight is negative. */
vec3 op_form_join_(vec3 a, vec3 b) { return op_form_banded_() ? mix(clamp(a, 0.0, 1.0), clamp(b, 0.0, 1.0), op_flf_) : a; }
/* A texel's stock colour as a run takes it, each row by its factor (psx_tap_form.glsl). */
vec4 op_form_base_(uint e)
{
    if ((e & 0xFFFFu) == 0u) return vec4(0.0);
    vec3 a, b;
    op_form_rows_(e, a, b);
    if (op_form_banded_()) a = mix(a * op_band_own_, b * op_band_next_, op_flf_);
    return vec4(OP_TAP_UNFADE(a), op_form_alpha_(e));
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
    c = op_hq_fog(c, OP_FS_FOG_A, OP_FS_FOG_B, OP_FS_VZ, OP_FS_RAMP.x, OP_FS_RAMP.y);
    const vec3 cf = OP_FS_RGB;
    return OP_TAP_UNFADE(op_form_join_(clamp(c * cf * (255.0 / 128.0), 0.0, op_tap_hi_), c2 * cf * (255.0 / 128.0)));
}

#if OP_FORM_WORDS_
/* The face's colour from the texture's words (OP_FORM_WORDS_), cov its coverage. */
vec4 op_scene_form_(out float cov)
{
    cov = 1.0;
    op_flad_ = OP_SF_BPP != 16 && op_hq_ladder_on(OP_FS_FOG_A, OP_FS_FOG_B);
    const bool filt = OP_FS_ON && op_sf_on(op_flad_);
    const vec2 uv = OP_FS_UV, px = op_form_px_;
    const ivec2 ti = OP_FS_TEXEL;
    if (op_flad_) {
        const float lpos = op_hq_ladder_pos(OP_FS_FOG_A, OP_FS_VZ, OP_FS_RAMP.x, OP_FS_RAMP.y);
        const int r = int(floor(lpos));
        op_flf_ = lpos - float(r);
        op_fband_ = op_flf_ > 0.0;
        op_frow_ = op_hq_ladder_row(OP_FS_CLUT_Y, r);
        op_frow2_ = op_hq_ladder_row(OP_FS_CLUT_Y, r + 1);
    } else {
        const uint code = uint(round(clamp(OP_FS_ALPHA, 0.0, 1.0) * 255.0));
        op_fband_ = OP_SF_BPP != 16 && (code >> 4) != 15u && (code & 15u) != 0u;
        op_flf_ = float(code & 15u) / 30.0;
        op_frow_ = OP_FS_CLUT_Y;
        op_frow2_ = OP_FS_CLUT_Y + int(code >> 4) - 7;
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
    op_band_run_ = filt && op_form_banded_();   /* a material that shades its texel itself mixes the two rows as its base does */
    return op_form_runs_(filt, counts, f, px, near, false, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
}
#endif

#endif /* OPENPETE_PSX_TAP_FORM_SCENE_GLSL */
