/* terrain_cover.glsl - blended coverage of a filtered fragment.
 * Included by terrain_shade.glsl for terrain and by psx_filter_scene.glsl for
 * every other blended face, with OP_TER_COVER_OFF; not a mod-facing interface.
 *
 * A blended face draws in the colour stage alone: it writes no
 * depth, no pre-pass colour and no key, so which fragments it paints, and how
 * strongly, can follow the texel filter. Its four bilinear taps split into
 * three weights: ws, solid texels of the drawn STP class; wt, transparent
 * texels (the PSX sentinel); wx, solid texels of the other class. The drawn
 * class is that of the solid tap of greatest weight. Under half-integer
 * centres the nearest texel is the tap of greatest weight, so where it is
 * solid the drawn class is its class; the two part only at an exact tie,
 * inside op_texel's snap, and where the nearest texel is no tap (past a
 * tile's drawn texels, ter_one_shade). A tie between the classes draws the
 * STP-set one. It lies on the line where the drawn class changes, the
 * nearest texel's own border where both are solid, so a tie draws what one
 * side of that line draws, and equal inputs draw equal pictures. Coverage is
 * ws / (ws + wt): wx is left out of both, so a border between the classes
 * does not fade, and the coverage is the same on both sides of it where the
 * two greatest taps are the only solid ones. A fragment without a solid tap
 * is dropped, and one whose nearest texel is transparent beside a solid one
 * is drawn.
 *
 * Coverage scales the fragment after fog and modulation, since fog adds
 * colour: the alpha under ABR 0, whose blend reads it, and the colour under
 * the other blends, whose source factor is constant. Every blend is linear in
 * its source, so with one class under the taps the target then holds the
 * bilinear mean of what a nearest fragment of each of the four texels would
 * have left there, wherever no term clamps. */
#ifndef OPENPETE_TERRAIN_COVER_GLSL
#define OPENPETE_TERRAIN_COVER_GLSL

/* Whether blended faces take filtered coverage: under filter value 2 alone.
 * Off, value 6's rule, a blended fragment is drawn at full strength where
 * its nearest texel is solid. A stage that reports the nearest texel's class
 * defines OP_TER_COVER_OFF. */
#ifndef OP_TER_COVER_OFF
const bool TER_COVER = OP_TEX_FILTER == OP_TEX_FILTER_BILINEAR_HALF_ART;
#else
const bool TER_COVER = false;
#endif

/* Reduce the four bilinear weights w to the taps that draw (solid, of the
 * drawn class; the rest 0) and return the fragment's coverage, negative
 * where the drawn class is STP-set and 0 where no tap is solid. e holds the
 * taps' colour words in bits 0-15. With no transparent tap the coverage is 1
 * exactly. */
float ter_cover(inout vec4 w, uvec4 e)
{
    const vec4 solid = vec4(notEqual(e & 0xFFFFu, uvec4(0u)));
    const float wt = dot(w, 1.0 - solid);
    w *= solid;
    const vec4 wset = w * vec4((e >> 15) & 1u);
    const vec2 m = max(w.xy, w.zw), n = max(wset.xy, wset.zw);
    const bool stp = max(n.x, n.y) == max(m.x, m.y);
    w = stp ? wset : w - wset;
    const float ws = w.x + w.y + w.z + w.w;
    const float cov = ws > 0.0 ? 1.0 - wt / (ws + wt) : 0.0;
    return stp ? -cov : cov;
}

/* The output of a blended fragment of blend class cls (vMat.x bits 21-22: 1
 * ABR 0, else a blend whose source factor is constant), its colour rgb after
 * fog and modulation and its coverage cov as ter_cover returns it. */
vec4 ter_cover_out(vec3 rgb, float cov, uint cls)
{
    const float a = cov < 0.0 ? 0.5 : 1.0;   /* the alpha of a texel of the drawn class */
    return cls == 1u ? vec4(rgb, a * abs(cov)) : vec4(rgb * abs(cov), a);
}

#endif /* OPENPETE_TERRAIN_COVER_GLSL */
