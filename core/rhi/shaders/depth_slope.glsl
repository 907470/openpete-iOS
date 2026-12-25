/* depth_slope.glsl - the world normal of the surface at one texel of an
 * opaque depth image, for the stages that read a surface's orientation from
 * it (shadow_decal.frag, shadow_decal_tex.frag, openpete_psx_decal.glsl).
 *
 * The image holds 1 - 1/vz, which is linear in screen position on a plane, so
 * a surface's slope along an axis is one difference of neighbouring texels -
 * provided both lie on it. A neighbour on another surface (a sparkle one pixel
 * wide, an edge, the sky behind a ridge) gives the step between the two, which
 * no single difference tells from a steep face. Each axis is therefore read
 * toward both sides, and a reading's cost is its bend: how far the line
 * through the neighbour and the texel behind it misses this texel. That also
 * tells the sides of a fold apart (ground at a wall's foot, where the depth is
 * continuous): the wall's line misses the ground texel. The bend counts as at
 * most the difference, so a step two texels away does not reject a good
 * neighbour, and the difference joins at OP_SLOPE_DIFF, against two steps that
 * happen to line up.
 *
 * Two readings whose costs differ by less than the depth's precision both
 * stand: the texel lies on the fold itself, on both surfaces. The normal
 * returned is then the flatter one's.
 *
 * A texel between two sparkles has no neighbour of its own surface in its row.
 * Each axis is therefore read once more along the next row (column), on the
 * side the other axis chose, and that reading stands where it is cheaper even
 * with the other axis's cost added. A texel blocked there too keeps a step's
 * slope. */

#ifndef OPENPETE_DEPTH_SLOPE_GLSL
#define OPENPETE_DEPTH_SLOPE_GLSL

/* The weight of a reading's difference against its bend. */
#define OP_SLOPE_DIFF (1.0 / 64.0)
/* Costs closer than this are equal: 4 steps of a depth just under 1, in 32-bit
 * float and in 24-bit fixed point alike. A bend sums four rounded depths. */
#define OP_SLOPE_TIE (1.0 / 4194304.0)

/* The reading at texel t (depth d) toward its neighbour t + a: the depth
 * difference and its cost. hi is the image's last texel; a neighbour outside
 * the image costs more than any depth difference. */
vec2 op_slope_toward(sampler2D img, ivec2 t, float d, ivec2 a, ivec2 hi)
{
    ivec2 n = t + a;
    if (any(lessThan(n, ivec2(0))) || any(greaterThan(n, hi))) return vec2(0.0, 1e9);
    float d1   = texelFetch(img, n, 0).r;
    float d2   = texelFetch(img, clamp(n + a, ivec2(0), hi), 0).r;
    float diff = abs(d1 - d);
    return vec2(d1 - d, min(abs(2.0 * d1 - d2 - d), diff) + OP_SLOPE_DIFF * diff);
}

/* The two readings at t along the unit step a: x the cheaper one's slope per
 * texel in the direction of a, y the other's where it ties and x again where
 * it does not, z the cheaper one's cost, w its side (1 or -1). */
vec4 op_slope_axis(sampler2D img, ivec2 t, ivec2 a, ivec2 hi)
{
    float d = texelFetch(img, t, 0).r;
    vec2  f = op_slope_toward(img, t, d,  a, hi);
    vec2  b = op_slope_toward(img, t, d, -a, hi);
    b.x = -b.x;
    bool  back = b.y < f.y;
    vec2  best = back ? b : f, other = back ? f : b;
    return vec4(best.x, other.y < best.y + OP_SLOPE_TIE ? other.x : best.x, best.y,
                back ? -1.0 : 1.0);
}

/* The unit world normal (z up, sign free) of the surface at texel t.
 *   s      the texel centre's PSX screen position less the projection centre
 *   texel  the PSX screen size of a texel, signed as the image's axes
 *   h      the projection distance
 *   r0..r2 the rows that take (x * vz / h, y * vz / h, vz) to world x, y, z,
 *          at any common scale
 * On a plane 1/vz = A x + B y + C, so (A h, B h, C) is its normal in the
 * rows' input space, and the rows' cofactors carry it to world space. */
vec3 op_surface_normal(sampler2D img, ivec2 t, ivec2 hi, vec2 s, vec2 texel, float h,
                       vec3 r0, vec3 r1, vec3 r2)
{
    const ivec2 ax = ivec2(1, 0), ay = ivec2(0, 1);
    vec4 x  = op_slope_axis(img, t, ax, hi);
    vec4 y  = op_slope_axis(img, t, ay, hi);
    vec4 xn = op_slope_axis(img, t + int(y.w) * ay, ax, hi);
    vec4 yn = op_slope_axis(img, t + int(x.w) * ax, ay, hi);
    vec2 sx = xn.z + y.z + OP_SLOPE_TIE < x.z ? xn.xy : x.xy;
    vec2 sy = yn.z + x.z + OP_SLOPE_TIE < y.z ? yn.xy : y.xy;

    float inv = 1.0 - texelFetch(img, t, 0).r;
    vec3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
    vec3 best = vec3(0.0);
    for (int i = 0; i < 4; i++) {
        vec2 ab = -vec2(sx[i & 1], sy[i >> 1]) / texel;
        vec3 m  = vec3(ab * h, inv - dot(ab, s));
        vec3 n  = vec3(dot(c0, m), dot(c1, m), dot(c2, m));
        float l = length(n);
        n = l > 0.0 ? n / l : vec3(0.0, 0.0, 1.0);
        if (abs(n.z) > abs(best.z) || i == 0) best = n;
    }
    return best;
}

#endif
