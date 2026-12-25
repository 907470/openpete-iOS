#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_TERRAIN_ACTOR_KEY 1
#include "terrain_shade.glsl"
#include "psx_src_tint.glsl"

/* Terrain sector-mesh fragment stage. Everything it does lives in
 * terrain_shade.glsl, shared with the material tier's terrain engine half so
 * the two cannot drift; this file is the stock assembly of those pieces. */

layout(location = 0) out vec4 outColor;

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
    ter_key_plane_init();
    if (OP_TEX_FILTER == OP_TEX_FILTER_NEAREST) ter_key_fetch();
    vec4 c;
    if (ter_debug_shade(c)) { outColor = c; return; }
    if (ter_portal_discards()) discard;   /* portal plane-cover rule */
    op_key_blend_frag = ((vMat.x >> 21) & 3u) != 0u;   /* blended (census) */
    /* Shaded before the contest: a fragment either drops is dropped. The key
     * texels arrive while the face's own are read, or are read after them
     * under a texel filter (ter_key_fetch). */
    c = ter_stock_shade();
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
