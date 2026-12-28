/* tests/unit/scene_bound_test.c - the texel bound of a model's faces
 * (core/renderer/scene_bound.c): which edges the texture continues across,
 * how far past them a filter of two texels' reach may go, and the store that
 * keeps the bounds while the face bytes stay the same.
 *
 * Each case is a pair of halves joined along an edge with one property of a
 * continuation taken away: the vertex, the UVs, the material, the opposite
 * side. The bit must be set with all of them and clear without any one. */
#include "openpete_scene_bound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What scene_bound.c reads of the renderer: the reach of the filter in effect,
 * and whether the draw is one whose picture the game keeps. */
static int s_filter_reach, s_kept;
int rhi_tex_filter_models_wanted(void);
/** @brief The session's filter, by its reach: 0 is nearest. */
int rhi_tex_filter_models_wanted(void) { return s_filter_reach; }
/** @brief The session's game. */
int openpete_kept_world_draw(void) { return s_kept; }

#ifndef _WIN32
/* The allocations left before one fails; negative: none does. The target links
 * with both wrapped (ld --wrap). */
static int s_alloc_left = -1;
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t size);
void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t n, size_t size);
/** @brief Count an allocation down. @return Nonzero when it is to fail. */
static int alloc_fails(void) { return s_alloc_left >= 0 && s_alloc_left-- == 0; }
/** @brief malloc, or its failure. */
void *__wrap_malloc(size_t n) { return alloc_fails() ? NULL : __real_malloc(n); }
/** @brief calloc, or its failure. */
void *__wrap_calloc(size_t n, size_t size) { return alloc_fails() ? NULL : __real_calloc(n, size); }
#endif

static int s_failed;

/** @brief Report one failed expectation. */
static void expect(int ok, const char *what)
{
    if (!ok) fprintf(stderr, "FAIL %s\n", what);
    s_failed += !ok;
}

/** @brief Return the mask of a half. */
static unsigned mask(const openpete_bound_half *h) { return h->w[1] >> OPENPETE_BOUND_MASK_SHIFT & 7u; }

/* A quad whose texture is one 16 by 16 square, v0 v1 above v2 v3. */
static const openpete_bound_face k_quad = { .i = { 1, 2, 3, 4 }, .u = { 0, 16, 0, 16 }, .v = { 0, 0, 16, 16 },
                                            .tpx = 640, .clx = 32, .cly = 480, .bpp = 4, .textured = 1, .quad = 1 };
/* A triangle on the quad's edge v0-v1, its texture running on above it. */
static const openpete_bound_face k_tri = { .i = { 2, 1, 9 }, .u = { 16, 0, 8 }, .v = { 0, 0, 0 },
                                           .tpx = 640, .clx = 32, .cly = 480, .bpp = 4, .textured = 1 };

/** @brief Build the quad (texture 32 rows down the page) with one neighbour and return the pair of masks' bits on the shared edge. */
static unsigned joined(openpete_bound_face n)
{
    openpete_bound_face f[2] = { k_quad, n };
    openpete_bound_pair out[2];
    for (int k = 0; k < 4; k++) f[0].v[k] = (uint8_t)(f[0].v[k] + 32);
    openpete_bound_build(f, 2, 1, out);
    return (mask(&out[0].h[0]) & 1u) | (mask(&out[1].h[0]) & 1u) << 1;
}

/** @brief The neighbour cases. */
static void neighbours(void)
{
    openpete_bound_face n = k_tri;
    n.v[0] = n.v[1] = 32; n.v[2] = 20;
    expect(joined(n) == 3u, "a neighbour across the edge opens it on both");
    openpete_bound_face m = n;
    m.v[2] = 44;
    expect(joined(m) == 0u, "a neighbour folded onto the same side leaves it closed");
    m = n; m.i[0] = 7;
    expect(joined(m) == 0u, "another vertex leaves it closed");
    m = n; m.u[0] = 15;
    expect(joined(m) == 0u, "another UV leaves it closed");
    m = n; m.cly = 481;
    expect(joined(m) == 0u, "another palette leaves it closed");
    m = n; m.tpx = 704;
    expect(joined(m) == 0u, "another page leaves it closed");
    m = n; m.textured = 0;
    expect(joined(m) == 0u, "an untextured neighbour leaves it closed");
    m = n; m.v[2] = 32;
    expect(joined(m) == 0u, "a neighbour without area leaves it closed");
}

/** @brief The shared edge of a quad's halves. */
static void diagonals(void)
{
    openpete_bound_face f = k_quad;
    openpete_bound_pair p;
    openpete_bound_build(&f, 1, 1, &p);
    expect(mask(&p.h[0]) == 2u && mask(&p.h[1]) == 4u, "the halves of a flat quad open onto each other");
    expect(p.h[0].w[0] == (16u << 16) && (p.h[0].w[1] & 0xFFFFu) == (16u << 8), "the first half carries v0 v1 v2");
    expect(p.h[1].w[0] == (16u | 16u << 16 | 16u << 24) && (p.h[1].w[1] & 0xFFFFu) == (16u << 8),
           "the second half carries v1 v3 v2");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_MASK_SHIFT & 7u) == 2u, "alone keeps the diagonal");
    expect((p.h[0].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 0u, "the halves of an upright quad share one box");
    f.u[3] = 20;
    openpete_bound_build(&f, 1, 1, &p);
    expect((p.h[0].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 2u && (p.h[1].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 0u,
           "the first half's box is passed above in U, the second's is not");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_PAST_SHIFT) == 0u, "alone keeps to its own box");
    f.u[3] = 4; f.v[3] = 4;
    openpete_bound_build(&f, 1, 1, &p);
    expect(mask(&p.h[0]) == 0u && mask(&p.h[1]) == 0u, "halves that overlap in the texture stay closed");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_MASK_SHIFT & 7u) == 0u, "alone invents no diagonal");
    f = k_quad; f.quad = 0;
    openpete_bound_build(&f, 1, 1, &p);
    expect(p.h[1].w[1] == 0u && mask(&p.h[0]) == 0u, "a triangle has one half and no diagonal");
    f = k_quad; f.textured = 0;
    openpete_bound_build(&f, 1, 1, &p);
    expect(p.h[0].w[1] == 0u && p.h[1].w[1] == 0u, "an untextured face has no bound");
}

/** @brief Return the side bits of a half. */
static unsigned past(const openpete_bound_half *h) { return h->w[1] >> OPENPETE_BOUND_PAST_SHIFT & 15u; }

/** @brief Return a textured triangle of the fan cases. */
static openpete_bound_face fan_face(openpete_bound_face uv, int a, int b, int c)
{
    uv.i[0] = (uint16_t)a; uv.i[1] = (uint16_t)b; uv.i[2] = (uint16_t)c;
    uv.tpx = 640; uv.clx = 32; uv.cly = 480; uv.bpp = 4; uv.textured = 1;
    return uv;
}

/** @brief The sides a fan of faces round one corner opens: four triangles at vertex 0, UV (40, 40), each with the next across one edge. */
static void fans(void)
{
    openpete_bound_pair p[4];
    /* Right and below the corner, left and below, left and above, right and above; the last does not meet the
     * first, since index 9 is not index 1. */
    openpete_bound_face f[4] = {
        fan_face((openpete_bound_face){ .u = { 40, 50, 40 }, .v = { 40, 40, 50 } }, 0, 1, 2),
        fan_face((openpete_bound_face){ .u = { 40, 40, 30 }, .v = { 40, 50, 40 } }, 0, 2, 3),
        fan_face((openpete_bound_face){ .u = { 40, 30, 40 }, .v = { 40, 40, 30 } }, 0, 3, 4),
        fan_face((openpete_bound_face){ .u = { 40, 40, 50 }, .v = { 40, 30, 40 } }, 0, 4, 9) };
    openpete_bound_build(f, 4, 1, p);
    expect(mask(&p[0].h[0]) == 4u && mask(&p[1].h[0]) == 5u && mask(&p[2].h[0]) == 5u && mask(&p[3].h[0]) == 1u,
           "the fan's inner edges are open");
    expect(past(&p[0].h[0]) == 5u, "the first face reaches left through the second and up through the third");
    expect(past(&p[3].h[0]) == 9u, "the last reaches left and down");
    f[2].cly = 481;
    openpete_bound_build(f, 4, 1, p);
    expect(past(&p[0].h[0]) == 1u && past(&p[1].h[0]) == 2u, "a closed edge ends the fan at the second face");
    expect(past(&p[2].h[0]) == 0u && past(&p[3].h[0]) == 0u, "and leaves the faces past it to themselves");
    /* Across the second face's rim, which holds the first face's corner 2; then across an edge that holds none. */
    f[2] = fan_face((openpete_bound_face){ .u = { 40, 30, 10 }, .v = { 50, 40, 60 } }, 2, 3, 7);
    f[3] = fan_face((openpete_bound_face){ .u = { 30, 10, 5 }, .v = { 40, 60, 20 } }, 3, 7, 8);
    openpete_bound_build(f, 4, 1, p);
    expect(mask(&p[1].h[0]) == 3u && mask(&p[2].h[0]) == 3u, "the chain of four is open");
    expect(past(&p[1].h[0]) == 15u, "the second face reaches all three others");
    expect(past(&p[0].h[0]) == 9u, "the first does not reach the last: that chain leaves every corner of it");
}

/* ---- OPENPETE_BOUND_FAR ---- */

/* Corner slots of the two halves of a face. */
static const int k_corner[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };

/* A half as the check below reads it: its corners, wound so that the inside of
 * each edge is where (b - a) x (p - a) is above 0. */
typedef struct { int u[3], v[3]; } half_uv;

/** @brief Return a half from its words. */
static half_uv half_of(const uint32_t w[2])
{
    half_uv h = { { (int)(w[0] & 255u), (int)(w[0] >> 16 & 255u), (int)(w[1] & 255u) },
                  { (int)(w[0] >> 8 & 255u), (int)(w[0] >> 24), (int)(w[1] >> 8 & 255u) } };
    if ((h.u[1] - h.u[0]) * (h.v[2] - h.v[0]) - (h.v[1] - h.v[0]) * (h.u[2] - h.u[0]) < 0) {
        const int u = h.u[1], v = h.v[1];
        h.u[1] = h.u[2]; h.v[1] = h.v[2];
        h.u[2] = u; h.v[2] = v;
    }
    return h;
}

/** @brief Whether the open square from (x0, y0) to (x1, y1), in half texels, meets a half's inside. */
static int meets(const half_uv *h, int x0, int y0, int x1, int y1)
{
    int lo[2] = { 1000, 1000 }, hi[2] = { -1000, -1000 }, in = 1;
    for (int k = 0; k < 3; k++) {
        const int a[2] = { 2 * h->u[k], 2 * h->v[k] }, b[2] = { 2 * h->u[(k + 1) % 3], 2 * h->v[(k + 1) % 3] };
        int best = -1000000;
        for (int c = 0; c < 4; c++) {
            const int d = (b[0] - a[0]) * ((c & 2 ? y1 : y0) - a[1]) - (b[1] - a[1]) * ((c & 1 ? x1 : x0) - a[0]);
            if (d > best) best = d;
        }
        in = in && best > 0;
        for (int t = 0; t < 2; t++) {
            if (a[t] < lo[t]) lo[t] = a[t];
            if (a[t] > hi[t]) hi[t] = a[t];
        }
    }
    return in && x1 > lo[0] && x0 < hi[0] && y1 > lo[1] && y0 < hi[1];
}

/** @brief Whether a filter of 4x4 texels, or of 5x5 without the corners, names texel (x, y) from a point inside a half. */
static int named(const half_uv *h, int x, int y)
{
    if (meets(h, 2 * x - 3, 2 * y - 3, 2 * x + 5, 2 * y + 5)) return 1;
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++)
            if (abs(dx) + abs(dy) < 4 && meets(h, 2 * (x + dx), 2 * (y + dy), 2 * (x + dx) + 2, 2 * (y + dy) + 2)) return 1;
    return 0;
}

/** @brief Whether the bound of a half lets texel (x, y) through at a reach, by the rule of psx_filter_counts_n.glsl. */
static int counts(const openpete_bound_face *f, int half, uint32_t w1, int x, int y, int reach)
{
    int u[3], v[3], lo[2] = { 255, 255 }, hi[2] = { 0, 0 };
    for (int c = 0; c < 3; c++) {
        u[c] = f->u[k_corner[half][c]]; v[c] = f->v[k_corner[half][c]];
        lo[0] = u[c] < lo[0] ? u[c] : lo[0]; hi[0] = u[c] > hi[0] ? u[c] : hi[0];
        lo[1] = v[c] < lo[1] ? v[c] : lo[1]; hi[1] = v[c] > hi[1] ? v[c] : hi[1];
    }
    const int s = (u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]) < 0 ? -1 : 1;
    const int side[4] = { (int)(w1 >> 25 & 1u) * reach, (int)(w1 >> 26 & 1u) * reach, (int)(w1 >> 27 & 1u) * reach, (int)(w1 >> 28 & 1u) * reach };
    int in = x >= lo[0] - side[0] && x < hi[0] + side[1] && y >= lo[1] - side[2] && y < hi[1] + side[3];
    for (int e = 0; e < 3; e++) {
        const int n = (e + 1) % 3, du = (u[n] - u[e]) * s, dv = (v[n] - v[e]) * s;
        const int centre = du * (2 * y + 1 - 2 * v[e]) - dv * (2 * x + 1 - 2 * u[e]);
        if (!(w1 >> (OPENPETE_BOUND_MASK_SHIFT + (unsigned)e) & 1u)) in = in && centre >= 0;
        else if (reach == 1) in = in && centre + 2 * (abs(du) + abs(dv)) > 0;
    }
    return in;
}

/** @brief Whether halves s and t of a model run on into each other across an edge that holds a vertex. */
static int runs_into(const openpete_bound_face *f, const openpete_bound_pair *p, int s, int t, int vertex)
{
    for (int e = 0; e < 9; e++) {
        const int a = e / 3, b = e % 3;
        const uint16_t *i = f[s / 2].i, *j = f[t / 2].i;
        const int a0 = i[k_corner[s % 2][a]], a1 = i[k_corner[s % 2][(a + 1) % 3]];
        const int b0 = j[k_corner[t % 2][b]], b1 = j[k_corner[t % 2][(b + 1) % 3]];
        if (((a0 == b0 && a1 == b1) || (a0 == b1 && a1 == b0)) && (a0 == vertex || a1 == vertex) &&
            (mask(&p[s / 2].h[s % 2]) >> a & 1u) && (mask(&p[t / 2].h[t % 2]) >> b & 1u)) return 1;
    }
    return 0;
}

/** @brief The halves round the corners of half s, a bit each, itself among them. */
static unsigned round_corners(const openpete_bound_face *f, int n, const openpete_bound_pair *p, int s)
{
    unsigned all = 1u << s;
    for (int k = 0; k < 3; k++) {
        unsigned at = 1u << s;
        for (int turn = 0; turn < 2 * n; turn++)
            for (int m = 0; m < 4 * n * n; m++) {
                const int a = m / (2 * n), b = m % (2 * n);
                if ((at >> a & 1u) && runs_into(f, p, a, b, f[s / 2].i[k_corner[s % 2][k]])) at |= 1u << b;
            }
        all |= at;
    }
    return all;
}

/** @brief Whether a half may have OPENPETE_BOUND_FAR, asked texel by texel. */
static int far_by_texel(const openpete_bound_face *f, int n, const openpete_bound_pair *p, int i, int half)
{
    const half_uv own = half_of(p[i].h[half].w);
    const uint32_t w1 = p[i].h[half].w[1];
    const unsigned about = round_corners(f, n, p, 2 * i + half);
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 100; x++) {
            if (!counts(&f[i], half, w1, x, y, 2) || counts(&f[i], half, w1, x, y, 1) || !named(&own, x, y)) continue;
            int drawn = 0;
            for (int s = 0; s < 2 * n && !drawn; s++) {
                if (!(about >> s & 1u)) continue;
                const half_uv h = half_of(p[s / 2].h[s % 2].w);
                drawn = meets(&h, 2 * x, 2 * y, 2 * x + 2, 2 * y + 2);
            }
            if (!drawn) return 0;
        }
    return 1;
}

/** @brief Return whether a half has the bit. */
static int has_far(const openpete_bound_half *h) { return (h->w[1] & OPENPETE_BOUND_FAR) != 0u; }

/** @brief Return the quad of UV (30, 30) to (46, 46) and one below it, sharing its lower edge, its far corners given. */
static void two_quads(openpete_bound_face f[2], int ul, int vl, int ur, int vr)
{
    f[0] = (openpete_bound_face){ .i = { 1, 2, 3, 4 }, .u = { 30, 46, 30, 46 }, .v = { 30, 30, 46, 46 }, .bpp = 4, .textured = 1, .quad = 1 };
    f[1] = (openpete_bound_face){ .i = { 3, 4, 5, 6 }, .u = { 30, 46, (uint8_t)ul, (uint8_t)ur },
                                  .v = { 46, 46, (uint8_t)vl, (uint8_t)vr }, .bpp = 4, .textured = 1, .quad = 1 };
}

/** @brief The bit beside neighbours of every shape: a strip of one texel, one of two, and faces with corners moved about, each half against the texel by texel answer. */
static void reaches(void)
{
    openpete_bound_face f[2];
    openpete_bound_pair p[2], q[2];
    two_quads(f, 30, 47, 46, 47);
    openpete_bound_build(f, 2, 2, p);
    expect(!has_far(&p[0].h[1]), "over a strip of one texel the filter keeps to the bilinear one's texels");
    expect(has_far(&p[1].h[0]), "the strip's half on the quad's edge goes its full way into it");
    expect(!has_far(&p[1].h[1]), "its other half does not: at the far end the quad's half round its corners is too thin");
    expect(!(openpete_bound_alone(p[1].h[0].w[1]) & OPENPETE_BOUND_FAR), "alone loses the bit");
    two_quads(f, 30, 48, 46, 48);
    openpete_bound_build(f, 2, 2, p);
    expect(has_far(&p[0].h[0]) && has_far(&p[0].h[1]), "over one of two texels it goes its full way");
    f[0] = (openpete_bound_face){ .i = { 1, 2, 3, 4 }, .u = { 32, 56, 40, 52 }, .v = { 31, 34, 57, 47 }, .bpp = 4, .textured = 1, .quad = 1 };
    f[1] = (openpete_bound_face){ .i = { 3, 4, 5, 6 }, .u = { 40, 52, 41, 47 }, .v = { 57, 47, 56, 50 }, .bpp = 4, .textured = 1, .quad = 1 };
    openpete_bound_build(f, 2, 2, p);
    expect(has_far(&p[1].h[0]) && far_by_texel(f, 2, p, 1, 0), "a texel nobody draws does not count where the bilinear filter reads it too");
    int set = 0, clear = 0, wrong = 0, words = 0;
    uint32_t seed = 1;
    for (int k = 0; k < 2000; k++) {
        two_quads(f, 30, 47, 46, 47);
        for (int c = 0; c < 6; c++) {
            openpete_bound_face *x = &f[c / 4];
            const int at = c < 4 ? c : c - 2;
            seed = seed * 1103515245u + 12345u;
            x->u[at] = (uint8_t)(x->u[at] + (seed >> 16) % 13u);
            x->v[at] = (uint8_t)(x->v[at] + (seed >> 22) % 13u);
        }
        for (int c = 0; c < 2; c++) { f[1].u[c] = f[0].u[2 + c]; f[1].v[c] = f[0].v[2 + c]; }
        f[1].quad = (uint8_t)(k & 1);
        openpete_bound_build(f, 2, 1, q);
        openpete_bound_build(f, 2, 2, p);
        for (int s = 0; s < 4; s++) {
            const openpete_bound_half *h = &p[s / 2].h[s % 2];
            const int is = has_far(h);
            if (s == 3 && !f[1].quad) continue;     /* a triangle has no second half */
            set += is; clear += !is;
            wrong += is != far_by_texel(f, 2, p, s / 2, s % 2);
            words += h->w[0] != q[s / 2].h[s % 2].w[0] || (h->w[1] & ~OPENPETE_BOUND_FAR) != q[s / 2].h[s % 2].w[1];
        }
    }
    expect(wrong == 0, "the bit is what asking every texel gives");
    expect(set > 100 && clear > 100, "both answers come up");
    expect(words == 0, "every other bit is the one a reach of one gives");
}

/** @brief Return how many of n triangles round one corner, eight filling a square once, have the bit; -1 when their inner edges are not open. */
static int wheel(int n)
{
    static openpete_bound_face f[200];
    static openpete_bound_pair p[200];
    static const uint8_t u[8] = { 90, 90, 50, 10, 10, 10, 50, 90 }, v[8] = { 50, 90, 90, 90, 50, 10, 10, 10 };
    int set = 0, runs = 0;
    for (int i = 0; i < n; i++)
        f[i] = fan_face((openpete_bound_face){ .u = { 50, u[i % 8], u[(i + 1) % 8] }, .v = { 50, v[i % 8], v[(i + 1) % 8] } },
                        0, 1 + i, 1 + (i + 1) % n);
    openpete_bound_build(f, n, 2, p);
    for (int i = 0; i < n; i++) { runs += mask(&p[i].h[0]) == 5u; set += has_far(&p[i].h[0]); }
    return runs == n ? set : -1;
}

/** @brief A corner with more halves round it than are looked at: nobody's bit is set. */
static void crowded(void)
{
    expect(wheel(8) == 8, "eight round a corner all go their full way");
    expect(wheel(200) == 0, "two hundred are not looked at, and stay with the bilinear texels");
}

/** @brief Who asks for the bit: nobody under nearest and bilinear, and not a draw whose picture is kept. */
static void wanted(void)
{
    s_filter_reach = 0; s_kept = 0;
    expect(openpete_bound_wanted() == 0, "nearest wants no bounds");
    s_kept = 1;
    expect(openpete_bound_wanted() == 1, "a kept picture wants them for a reach of one");
    s_filter_reach = 2;
    expect(openpete_bound_wanted() == 2, "a wide filter wants two there as well");
    s_filter_reach = 1; s_kept = 0;
    expect(openpete_bound_wanted() == 1, "bilinear wants one");
    s_filter_reach = 0;
}

/** @brief Return a model's bounds as a producer gets them: from the store, or built into it. */
static const openpete_bound_pair *fetched(uint32_t at, const openpete_bound_face *f, int n, int *built)
{
    const int reach = openpete_bound_wanted();
    const openpete_bound_pair *p = reach ? openpete_bound_store_find(at, "key", 4, reach) : NULL;
    if (p || !reach) return p;
    ++*built;
    return openpete_bound_store_add(at, "key", 4, f, n, reach);
}

/** @brief The orders a filter can be chosen in, the builds and the halves asked for the bit counted. */
static void orders(void)
{
    openpete_bound_face f[2];
    int built = 0;
    two_quads(f, 30, 60, 46, 60);
    const uint32_t before = openpete_bound_far_tested();
    s_filter_reach = 0;
    expect(!fetched(16u, f, 2, &built) && built == 0, "nearest builds nothing");
    s_filter_reach = 1;
    const openpete_bound_pair *one = fetched(16u, f, 2, &built);
    expect(one && fetched(16u, f, 2, &built) == one && built == 1, "bilinear builds a model once");
    expect(openpete_bound_far_tested() == before, "and asks no half for the bit");
    expect(one && !has_far(&one[0].h[0]) && !has_far(&one[1].h[1]), "so none has it");
    s_filter_reach = 2;
    const openpete_bound_pair *two = fetched(16u, f, 2, &built);
    expect(two && two != one && built == 2 && has_far(&two[0].h[0]), "a wide filter has the model built again, beside the old one");
    expect(openpete_bound_far_tested() == before + 4u, "each half asked once");
    expect(one && !has_far(&one[0].h[0]), "what a scene still holds of the old one stays as it was");
    s_filter_reach = 1;
    expect(fetched(16u, f, 2, &built) != NULL && built == 2, "back to bilinear builds nothing");
    s_filter_reach = 2;
    expect(fetched(16u, f, 2, &built) == two && built == 2, "nor does the wide filter again");
    expect(openpete_bound_far_tested() == before + 4u, "nor asks a half twice");
    s_filter_reach = 0;
}

/** @brief Allocations that fail: a wider build keeps what there was, and a build without its tables leaves every bit out. */
static void starved(void)
{
#ifndef _WIN32
    openpete_bound_face f[2];
    openpete_bound_pair p[2];
    int built = 0;
    two_quads(f, 30, 60, 46, 60);
    s_filter_reach = 1;
    const openpete_bound_pair *one = fetched(32u, f, 2, &built);
    s_filter_reach = 2; s_alloc_left = 0;
    expect(!fetched(32u, f, 2, &built), "no room for the wider build");
    s_alloc_left = -1; s_filter_reach = 1;
    expect(one && fetched(32u, f, 2, &built) == one, "the narrow one is still there");
    for (int k = 0; k < 3; k++) {
        s_alloc_left = k;
        expect(!openpete_bound_build(f, 2, 2, p), "a build without one of its tables says so");
        s_alloc_left = -1;
        expect(mask(&p[0].h[0]) == 0u && !has_far(&p[0].h[0]) && !has_far(&p[1].h[1]), "and has every edge shut and no bit");
    }
    for (int k = 1; k < 4; k++) {     /* the entry's own allocation is the first */
        const uint32_t at = 48u + 16u * (uint32_t)k;
        built = 0;
        s_filter_reach = 2; s_alloc_left = k;
        const openpete_bound_pair *shut = fetched(at, f, 2, &built);
        s_alloc_left = -1;
        expect(shut && mask(&shut[0].h[0]) == 0u, "a stored model without one of the tables has every edge shut");
        const openpete_bound_pair *whole = fetched(at, f, 2, &built);
        expect(whole && built == 2 && mask(&whole[0].h[0]) != 0u && has_far(&whole[0].h[0]), "and is built again at the next draw");
        expect(fetched(at, f, 2, &built) == whole && built == 2, "which is then kept");
    }
    s_filter_reach = 0;
#endif
}

/** @brief Open n passes of the store. */
static void passes(unsigned n) { while (n--) openpete_bound_store_pass(); }

/** @brief The keyed store: hits, a changed key, and how long a returned entry stays. */
static void store(void)
{
    const uint32_t at = 0x80010000u;
    const char a[4] = "abc", b[4] = "abd", d[4] = "abe";
    passes(1);
    expect(!openpete_bound_store_find(at, a, 4, 1), "an empty store misses");
    const openpete_bound_pair *p = openpete_bound_store_add(at, a, 4, &k_quad, 1, 1);
    expect(p && openpete_bound_store_find(at, a, 4, 1) == p, "the same bytes hit");
    if (!p) return;
    expect(!openpete_bound_store_find(at, b, 4, 1), "changed bytes miss");
    passes(OPENPETE_BOUND_KEEP - 1u);
    openpete_bound_store_add(at, b, 4, &k_tri, 1, 1);
    expect(openpete_bound_store_count() == 2 && mask(&p->h[0]) == 2u, "a recently returned entry stays");
    passes(1);
    openpete_bound_store_add(at, d, 4, &k_tri, 1, 1);
    expect(openpete_bound_store_count() == 2 && !openpete_bound_store_find(at, a, 4, 1), "an older one of the address goes");
    expect(openpete_bound_store_find(at, b, 4, 1) != NULL, "and the recent one is there");
    for (uint32_t i = 1; i <= 3000u; i++) openpete_bound_store_add(at + 4u * i, a, 4, &k_tri, 1, 1);
    passes(OPENPETE_BOUND_KEEP);
    expect(openpete_bound_store_count() == 3002 && openpete_bound_store_find(at + 4u, a, 4, 1), "nothing recent is dropped");
    passes(1);
    expect(openpete_bound_store_count() < 3002 && openpete_bound_store_find(at + 4u, a, 4, 1), "a full store drops the rest");
}

/** @brief The words of a tile's rectangle and of a scrolled tile's ring: the corners, a triangle without area, the ring's height, and no other field touched. */
static void tiles(void)
{
    uint32_t w[2] = { 0, 0 };
    openpete_bound_rect(w, 64, 96, 95, 127);
    expect(w[0] == (64u | 96u << 8 | 95u << 16 | 127u << 24), "a tile's first and last texel");
    expect(w[1] == (64u | 96u << 8 | OPENPETE_BOUND_KIND_RECT << OPENPETE_BOUND_KIND_SHIFT), "a tile has no ring, edge or side");
    for (int ring = 32; ring <= 64; ring *= 2) {
        openpete_bound_ring(w, 224, 255, ring);
        expect(w[0] == (224u | 255u << 16 | (uint32_t)ring << 24), "a ring starts at row 0 and holds the first row again");
        expect(16u << (w[1] >> OPENPETE_BOUND_RING_SHIFT & 3u) == (uint32_t)ring, "a ring's height");
        expect((w[1] & ~(3u << OPENPETE_BOUND_RING_SHIFT)) == (224u | OPENPETE_BOUND_KIND_RECT << OPENPETE_BOUND_KIND_SHIFT),
               "a ring sets no other field");
    }
}

/** @brief Run every case. */
int main(void)
{
    neighbours();
    diagonals();
    fans();
    reaches();
    crowded();
    wanted();
    store();
    orders();
    starved();
    tiles();
    if (!s_failed) puts("scene_bound_test: PASS");
    return s_failed != 0;
}
