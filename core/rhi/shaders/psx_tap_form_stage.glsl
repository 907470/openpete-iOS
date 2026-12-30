/* psx_tap_form_stage.glsl - a mod's texture filter (psx_tap_form.glsl) in one of
 * the engine's own stages: psx_scene.frag, psx_scene_key.frag and their variants,
 * and the drop shadow's shadow_decal_tex.frag.
 *
 * Such a stage draws faces no material stands on. It keeps its inputs, its
 * descriptor sets and everything it decides about a fragment; the filter gives
 * the texel, its light and its coverage where the bilinear filter's op_sf_shade
 * would. Included after psx_filter_scene.glsl, whose three macros it defines in
 * its own way: OP_SF_QUAD, OP_SF_TEXEL and OP_SF_LIT. A filter in place
 * (psx_filter_mix.glsl) gives op_sf_shade its weights instead, and the three stay
 * those of psx_filter_scene.glsl. The stage defines the
 * OP_FS_* macros of psx_tap_form_scene.glsl but OP_FS_ON, OP_FS_UV and
 * OP_FS_TEXEL, and includes psx_tap_form_text.glsl at its end. */
#ifndef OPENPETE_PSX_TAP_FORM_STAGE_GLSL
#define OPENPETE_PSX_TAP_FORM_STAGE_GLSL

#ifndef OP_FORM_STOCK
#define OP_FORM_STOCK 1
#endif
#if !OP_FORM_STOCK
#error "a stage of the engine draws no material: OP_FORM_STOCK is 1"
#endif

/* The vertex colour holds the distance fade already. */
#define OP_TAP_MAX 4
#define OP_TAP_FADE(c) (c)
#define OP_TAP_UNFADE(c) (c)
#include "psx_tap_run.glsl"
/* The colour of a face without a filter, which the stage draws itself. */
vec4 op_tap_base_() { return vec4(0.0); }

vec2 op_run_uv_;
bool op_band_run_ = false;
vec3 op_band_own_ = vec3(1.0), op_band_next_ = vec3(1.0);
#define OP_FORM_SHARE_ 1
#include "psx_tap_form.glsl"
#if !OP_FORM_IN_PLACE_      /* else op_sf_shade draws with it (psx_filter_mix.glsl) */
#include "psx_filter_counts_n.glsl"

/* The coordinate and the nearest texel, as the stage has computed them. */
vec2 op_fs_uv_;
ivec2 op_fs_ti_;
#define OP_FS_ON true
#define OP_FS_UV op_fs_uv_
#define OP_FS_TEXEL op_fs_ti_
#include "psx_tap_form_scene.glsl"

/* op_sf_shade with the filter of the mod: c holds the lit colour, bounded, both
 * rows of the fog band in it. */
OpSceneTexel op_form_stage_(vec2 uv, ivec2 ti)
{
    OpSceneTexel o;
    op_fs_uv_ = uv;
    op_fs_ti_ = ti;
    o.c = OP_SCENE_FILTER == OP_SF_BEHIND && OP_SCENE_BLEND != 0 ? vec4(0.0) : op_scene_form_(o.cov);
    o.c2 = o.c.rgb;
    /* op_sf_out reads the drawn class from the sign. */
    if (o.c.a == 0.5) o.cov = -o.cov;
    return o;
}
#define OP_SF_QUAD(uv) op_form_px_init_(uv)
#define OP_SF_TEXEL(uv, ti, alpha) op_form_stage_(uv, ti)
#define OP_SF_LIT(rgb, sf, col) sf.c.rgb
#endif

#endif /* OPENPETE_PSX_TAP_FORM_STAGE_GLSL */
