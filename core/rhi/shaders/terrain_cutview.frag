#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_TERRAIN_ACTOR_KEY 1
/* The view reports the nearest texel's class, not the filtered coverage. */
#define OP_TER_COVER_OFF 1
#include "terrain_shade.glsl"

/* Coverage view of the retained terrain cache's colour pipelines
 * (OPENPETE_TERRAIN_TEXCENSUS=4, native_terrain_cache.c tc_pipe), drawn
 * with blending off so blended faces are read like opaque ones. It keeps
 * terrain.frag's portal and key-contest discards and shades through
 * ter_stock_shade, but a fragment whose texel the stock stage discards
 * (alpha 0: the PSX transparent sentinel, or a pack texel under the
 * pack's threshold) paints its code instead of dropping, so the colour
 * target holds, per pixel, the top terrain fragment and the class of its
 * nearest texel.
 *
 * R is the code: bits 0-1 the texel class by the stock alpha (0 cut out,
 * 1 alpha one half: an STP texel, drawn blended on a blended face, 2
 * opaque, 3 any other alpha: a pack file's own alpha on a blended face);
 * bits 2-3 the face's blend class (vMat.x bits 21-22, 0 opaque); bit 4 a
 * texture-pack or mod-texture entry replaced the VRAM fetch; bit 5 an
 * untextured face. G is 0xC3 and B the check byte (R * 37 + 90) & 255, so
 * a reader separates code pixels from every other draw. */

layout(location = 0) out vec4 outColor;

void main()
{
    ter_texel_grad_init();
    ter_key_plane_init();
    ter_key_fetch();
    if (ter_portal_discards()) discard;
    const vec4 c = ter_stock_shade();
    if (ter_key_loses()) discard;
    if (ter_key_order() == 1) discard;
    const uint m = vMat.x;
    const bool textured = (m & (1u << 23)) != 0u;
    const bool pack = textured && (vHd & 0xFFFFu) != 0u && float(vHd & 0xFFFFu) <= g.hd_lad.z;
    const uint cls = c.a == 0.0 ? 0u : (abs(c.a - 0.5) < 0.002 ? 1u : (c.a == 1.0 ? 2u : 3u));
    const uint r = cls | (((m >> 21) & 3u) << 2) | (pack ? 16u : 0u) | (textured ? 0u : 32u);
    outColor = vec4(float(r), 195.0, float((r * 37u + 90u) & 255u), 255.0) / 255.0;
}
