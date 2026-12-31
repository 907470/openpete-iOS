/* shadow_circle.glsl - a moby shadow as a smooth circle in place of its sprite,
 * for the stages that shade one (shadow_decal_tex.frag, openpete_psx_decal.glsl).
 *
 * A moby shadow is four triangles round a ground anchor. Each carries the same
 * three texel coordinates: the anchor the sprite's (u, v), and two corners that
 * lie 31 texels from it along u and along v where the game's corners are. A
 * circle's triangles reach a little further, on the ground and in texels alike
 * (shadow.c, SHADOW_CIRCLE_REACH), so that they hold the whole circle. The corners
 * lie at right angles and at one distance from the anchor, so the interpolated
 * coordinate less the anchor's, over 31, is the place in the shadow's own plane in
 * the game's corner distances, and its length the distance from the centre.
 *
 * The feed asks for the circle by the triangle's slot key: below 0 it is
 * -(1 + u + 256 v), which no slot gives (shadow.c, shadow_circle_mark). */

#ifndef OPENPETE_SHADOW_CIRCLE_GLSL
#define OPENPETE_SHADOW_CIRCLE_GLSL

/* The rim, in the game's corner distances: 0.93 of the radius of a disc with the
 * area of the sprite's painted texels. The smooth shadow is darker than the ring it
 * crosses and fades on past the rim; at this size its total darkness is the
 * sprite's and the fade ends at the sprite's outermost texels. */
const float OP_CIRCLE_RIM = 0.627;
/* Where the outer fade ends, in rims: at the largest circle inside the triangles
 * as the feed enlarges them, 1.03 times the game's. */
const float OP_CIRCLE_REACH = 0.70710678 * 1.03 / OP_CIRCLE_RIM;
/* The colour taken from the ground, as the vertex grey 128 gives it. The sprite is
 * ten rings of one colour each, about equally wide and equally far apart in colour.
 * The smooth shadow, at its own size, has each ring's colour at that ring's outer
 * edge, within 2/255, and blends towards the next from there, which makes a
 * straight line: CENTRE out to FLAT, near the first ring's outer edge, and EDGE, the
 * last ring's colour, at the rim. Outside the rim EDGE fades to nothing at REACH.
 * Every level of the three games holds the same sprite. */
const vec3 OP_CIRCLE_CENTRE = vec3(82.0, 82.0, 75.0) / 255.0;
const vec3 OP_CIRCLE_EDGE = vec3(8.0, 8.0, 7.3) / 255.0;
const float OP_CIRCLE_FLAT = 0.14;

/* Whether the triangle with this slot key is drawn as a circle. */
bool op_circle_on(float koff) { return koff < 0.0; }

/* The circle's colour at texel coordinate uv, as the sprite's texel would give
 * it: alpha 0 outside. */
vec4 op_circle_texel(vec2 uv, float koff)
{
    const int at = int(-koff) - 1;
    const float q = length(uv - vec2(float(at & 255), float(at >> 8))) / (31.0 * OP_CIRCLE_RIM);
    if (q >= OP_CIRCLE_REACH) return vec4(0.0);
    if (q >= 1.0) return vec4(OP_CIRCLE_EDGE * (1.0 - smoothstep(1.0, OP_CIRCLE_REACH, q)), 1.0);
    return vec4(mix(OP_CIRCLE_CENTRE, OP_CIRCLE_EDGE, max(q - OP_CIRCLE_FLAT, 0.0) / (1.0 - OP_CIRCLE_FLAT)), 1.0);
}

#endif
