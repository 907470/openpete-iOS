#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_TERRAIN_ACTOR_KEY 1
#ifdef OP_FILTER_FORM
/* The texture filter of a mod (psx_tap_form.glsl) in the bilinear one's place. */
#if !OP_FORM_STOCK
#error "a stage of the engine draws no material: OP_FORM_STOCK is 1"
#endif
#include "psx_filter_mix.glsl"
#if !OP_FORM_IN_PLACE_
#define OP_TER_COVER_APART 1
#endif
#define OP_TAP_MAX 5
#define OP_TAP_FADE(c) (c)
#define OP_TAP_UNFADE(c) (c)
#include "psx_tap_run.glsl"
#endif
#include "terrain_shade.glsl"
#include "psx_src_tint.glsl"

/* Terrain sector-mesh fragment stage. Everything it does lives in
 * terrain_shade.glsl, shared with the material tier's terrain engine half so
 * the two cannot drift; this file is the stock assembly of those pieces. */

layout(location = 0) out vec4 outColor;

#ifdef OP_FILTER_FORM
/* The colour of a face without a filter. */
vec4 op_tap_base_() { return ter_stock_shade(); }
#include "psx_tap_form.glsl"
#define TER_FORM_QUAD() op_form_px_init_(vUV / vQ)
#if OP_FORM_IN_PLACE_
/* ter_one_shade draws with the filter (psx_filter_mix.glsl). */
#define TER_FORM_SHADE() ter_stock_shade()
#else
#include "psx_tap_form_ground.glsl"

/* ter_stock_shade with the filter of the mod. */
vec4 ter_form_shade()
{
    float cov;
    vec4 c = op_ter_form_(cov);
    if (TER_COVER) c = ((vMat.x >> 21) & 3u) == 1u ? vec4(c.rgb, c.a * cov) : vec4(c.rgb * cov, c.a);
    return c;
}
#define TER_FORM_SHADE() ter_form_shade()
#endif
#else
#define TER_FORM_QUAD()
#define TER_FORM_SHADE() ter_stock_shade()
#endif

void main()
{
#ifdef OP_TER_NO_BLENDED
    /* The picture behind the blended terrain (OPENPETE_TERRAIN_TEXCENSUS=11). */
    if (((vMat.x >> 21) & 3u) != 0u) discard;
#endif
#if defined(OP_TEX_CENSUS) && (OP_TEX_CENSUS + 0) >= 9
    ter_census = ter_cover_unfetched();
#endif
    ter_texel_grad_init();
    TER_FORM_QUAD();
    ter_key_plane_init();
    if (OP_TEX_FILTER == OP_TEX_FILTER_NEAREST) ter_key_fetch();
    vec4 c;
    if (ter_debug_shade(c)) { outColor = c; return; }
    if (ter_portal_discards()) discard;   /* portal plane-cover rule */
    op_key_blend_frag = ((vMat.x >> 21) & 3u) != 0u;   /* blended (census) */
    /* Shaded before the contest: a fragment either drops is dropped. The key
     * texels arrive while the face's own are read, or are read after them
     * under a texel filter (ter_key_fetch). */
    c = TER_FORM_SHADE();
    if (c.a == 0.0) discard;              /* PSX transparent-texel sentinel */
    if (OP_TEX_FILTER != OP_TEX_FILTER_NEAREST) ter_key_fetch();
    if (ter_key_loses()) discard;
    int ko = ter_key_order();             /* key-order moby in front by key */
    if (ko == 1) discard;
    outColor = ko == 2 ? vec4(0.0, 1.0, 1.0, 1.0) : c;
    if (op_key_tier_hit >= 0.0) outColor = op_key_tier_mark(op_key_tier_hit);
    outColor = op_src_tint_cache(outColor);
    outColor = op_key_blend_paint(outColor);
    if (ter_attr(c)) outColor = c;        /* debug tint mode 7 */
#ifdef OP_TEX_CENSUS
    /* Census code (terrain_shade.glsl ter_census), B its check byte; the
     * census pipelines draw blending off. */
    outColor = vec4(vec3(ter_census), 255.0) / 255.0;
#endif
}

#ifdef OP_FILTER_FORM
#include "psx_tap_form_text.glsl"
#endif
