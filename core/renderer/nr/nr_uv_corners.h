/* nr_uv_corners.h - the texture coordinates of a face the CPU packs, moved off
 * the borders between texels.
 *
 * psx_texel_inset.glsl says why; it takes the step for the ground the terrain
 * cache draws, whose tiles run along both axes, this one for every other textured
 * face. */
#ifndef OPENPETE_NR_UV_CORNERS_H
#define OPENPETE_NR_UV_CORNERS_H

#include <stdbool.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define NR_UV_SSE2 1
#endif

/* Texels a corner moves: psx_texel_inset.glsl OP_TEXEL_INSET. */
#define NR_UV_INSET (1.0f / 2048.0f)
/* Texels a constant axis on a whole number moves up: psx_texel.glsl OP_TEXEL_SNAP.
 * It has no edge between two texels that the larger step could shift. */
#define NR_UV_SNAP (1.0f / 256.0f)

/** @brief Move one axis of a triangle's texture coordinates off the borders between texels.
 *
 * An axis that runs: the lowest and the highest coordinate move in by
 * NR_UV_INSET, what lies between them linearly. The span is the triangle's own:
 * where a face was cut into triangles, the two sides of a cut move apart by at
 * most twice the inset, which shifts the edge between two texels and opens
 * nothing. A constant axis on a whole number moves up by NR_UV_SNAP, so that its
 * rounding error does not drop it to the texel below, also where the texel is
 * picked without op_texel's snap, as a mod's ivec2(op_uv()) does. Off a whole
 * number it needs no step, and with op_texel's own a second one could carry it
 * into the next texel. A piece cut from a constant axis varies by its rounding
 * error, below the inset. Any other span under one texel is a piece of an axis
 * that runs and stays as it is: which of its ends is the tile's is not known here.
 * @param a First corner's coordinate.
 * @param b Second corner's.
 * @param c Third corner's.
 * @param out Receives the three. */
static inline void nr_uv_axis(float a, float b, float c, float out[3])
{
    float lo = a < b ? a : b, hi = a < b ? b : a;
    lo = c < lo ? c : lo;
    hi = c > hi ? c : hi;
    const float span = hi - lo;
    const bool whole = span < NR_UV_INSET && lo - (float)(int)(lo + NR_UV_SNAP) < NR_UV_SNAP;
    const float in = span >= 1.0f ? NR_UV_INSET : whole ? NR_UV_SNAP : 0.0f;
    const float k = span >= 1.0f ? 2.0f * NR_UV_INSET / span : 0.0f;
    out[0] = a + (in - (a - lo) * k);
    out[1] = b + (in - (b - lo) * k);
    out[2] = c + (in - (c - lo) * k);
}

/** @brief Move a triangle's texture coordinates off the borders between texels, both axes by nr_uv_axis' rule.
 *
 * Every textured face of every present comes through here, and nearly all run
 * along both axes, so with SSE2 those take the two axes at once, with the bits
 * nr_uv_axis gives.
 * @param a First corner's u and v.
 * @param b Second corner's.
 * @param c Third corner's.
 * @param oa Receives the first corner's.
 * @param ob Receives the second's.
 * @param oc Receives the third's. */
static inline void nr_uv_face(const float a[2], const float b[2], const float c[2], float oa[2], float ob[2], float oc[2])
{
#ifdef NR_UV_SSE2
    const __m128 zero = _mm_setzero_ps();
    const __m128 pa = _mm_loadl_pi(zero, (const __m64 *)a), pb = _mm_loadl_pi(zero, (const __m64 *)b),
                 pc = _mm_loadl_pi(zero, (const __m64 *)c);
    const __m128 lo = _mm_min_ps(_mm_min_ps(pa, pb), pc);
    const __m128 span = _mm_sub_ps(_mm_max_ps(_mm_max_ps(pa, pb), pc), lo);
    if ((_mm_movemask_ps(_mm_cmpge_ps(span, _mm_set1_ps(1.0f))) & 3) == 3) {
        const __m128 in = _mm_set1_ps(NR_UV_INSET);
        const __m128 k = _mm_div_ps(_mm_set1_ps(2.0f * NR_UV_INSET), _mm_movelh_ps(span, span));
        _mm_storel_pi((__m64 *)oa, _mm_add_ps(pa, _mm_sub_ps(in, _mm_mul_ps(_mm_sub_ps(pa, lo), k))));
        _mm_storel_pi((__m64 *)ob, _mm_add_ps(pb, _mm_sub_ps(in, _mm_mul_ps(_mm_sub_ps(pb, lo), k))));
        _mm_storel_pi((__m64 *)oc, _mm_add_ps(pc, _mm_sub_ps(in, _mm_mul_ps(_mm_sub_ps(pc, lo), k))));
        return;
    }
#endif
    float u[3], v[3];
    nr_uv_axis(a[0], b[0], c[0], u);
    nr_uv_axis(a[1], b[1], c[1], v);
    oa[0] = u[0]; oa[1] = v[0];
    ob[0] = u[1]; ob[1] = v[1];
    oc[0] = u[2]; oc[1] = v[2];
}

#endif /* OPENPETE_NR_UV_CORNERS_H */
