/* psx_filter_counts_n.glsl - op_sf_counts (psx_filter_scene.glsl) for the
 * footprint of psx_tap_form.glsl. Included after both by whoever includes
 * psx_tap_form_scene.glsl. */
#ifndef OPENPETE_PSX_FILTER_COUNTS_N_GLSL
#define OPENPETE_PSX_FILTER_COUNTS_N_GLSL

/* A texel's row inside a scrolled tile's ring; the first row of the copy above
 * it stays, as it does under the bilinear filter: a material sees its
 * coordinate. */
#ifdef OP_SF_WALK
#define OP_FORM_WRAP_(t) if (op_sf_ring() < 0 || (t).y != op_sf_ring() + 1) (t).y &= op_sf_ring()
#else
#define OP_FORM_WRAP_(t)
#endif

/* op_sf_counts for the texels of a filter function's footprint, a bit for each,
 * the joint box as many texels wider on a marked side as the footprint reaches.
 * A footprint that reaches two does so where OPENPETE_BOUND_FAR is set
 * (openpete_scene_bound.h); on another face the texels past the triangle are
 * those a bilinear tap can name: the box is one texel wider, and past an open
 * edge the two texels wide square round a texel's centre meets the edge's
 * inside. t is texel (0, 0). */
uint op_sf_counts_n(ivec2 t, int near)
{
    const vec4 uv01 = vec4((uvec4(vTf.x) >> uvec4(0u, 8u, 16u, 24u)) & 255u);
    const vec2 q = vec2(t);
    uint mask = (vTf.y >> 16) & 7u;
    const uint diag = (vTf.y >> 21) & 3u;
    if (OP_SCENE_FILTER == OP_SF_CLEAR) mask = 0u;
    if (OP_SCENE_FILTER == OP_SF_DIAG && diag != 0u) mask |= 1u << (diag - 1u);
    const vec2 p0 = uv01.xy, p1 = uv01.zw;
    const vec2 p2 = vec2((uvec2(vTf.y) >> uvec2(0u, 8u)) & 255u);
    /* The UV box, one texel wide where the UVs share a coordinate; a
     * rectangle's corners name its first and last texel, so its box ends one
     * past the last. */
    const vec2 lo = min(min(p0, p1), p2), hi = max(max(max(p0, p1), p2) + float((vTf.y >> 20) & 1u), lo + 1.0);
    const vec4 past = vec4((uvec4(vTf.y) >> uvec4(25u, 27u, 26u, 28u)) & 1u);
#if OP_FORM_REACH_ > 1
    const bool wide = (vTf.y >> 31) != 0u;
    const float reach = wide ? float(OP_FORM_REACH_) : 1.0;
#define OP_CN_OPEN_ (wide ? vec3(1e9) : abs(nx) + abs(ny) - 0.5)   /* the edge functions are whole or half numbers */
#else
    const float reach = 1.0;
#define OP_CN_OPEN_ 1e9
#endif
    const vec4 own = vec4(lo, hi), joint = vec4(lo - past.xy * reach, hi + past.zw * reach);
    const vec2 a = p1 - p0, b = p2 - p0;
    const float area = a.x * b.y - a.y * b.x;
    /* Per edge, the edge function at the first tap's low corner, positive
     * inside: its greatest value over the texel's square is at + the positive
     * parts of the normal, its value at the centre at + half the normal's
     * sum. A triangle without area has no inside: its texels are its box's,
     * and nothing runs on past it. */
    const float s = area < 0.0 ? -1.0 : 1.0;
    const vec2 d0 = s * a, d1 = s * (p2 - p1), d2 = s * -b;
    const vec3 nx = -vec3(d0.y, d1.y, d2.y), ny = vec3(d0.x, d1.x, d2.x);
    const vec3 at = nx * (q.x - vec3(p0.x, p1.x, p2.x)) + ny * (q.y - vec3(p0.y, p1.y, p2.y));
    const vec3 inside = at + max(nx, 0.0) + max(ny, 0.0) + (area == 0.0 ? 1e9 : 0.0);
    const vec3 centre = at + 0.5 * (nx + ny) + vec3(notEqual(uvec3(mask) & uvec3(1u, 2u, 4u), uvec3(0u))) * OP_CN_OPEN_
                      - (area == 0.0 ? 4e9 : 0.0);
#undef OP_CN_OPEN_
    uint r = 0u;
#define OP_M_(i, dx, dy) { \
        const vec3 e = nx * float(dx) + ny * float(dy); \
        const vec3 c = inside + e, m = centre + e; \
        ivec2 xi = t + ivec2(dx, dy); \
        OP_FORM_WRAP_(xi); \
        const vec2 x = vec2(xi); \
        const bool drawn = op_sf_in(x, own) && min(min(c.x, c.y), c.z) > 0.0; \
        const bool runs = (OP_SCENE_FILTER == OP_SF_REACH || op_sf_in(x, joint)) && min(min(m.x, m.y), m.z) >= 0.0; \
        r |= drawn || runs || OP_SF_NEAR(i == near) ? 1u << i : 0u; }
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    return r;
}

#endif /* OPENPETE_PSX_FILTER_COUNTS_N_GLSL */
