/* tests/unit/scene_bound_test.c - the texel bound of a model's faces
 * (core/renderer/scene_bound.c): which edges the texture continues across,
 * and the store that keeps the bounds while the face bytes stay the same.
 *
 * Each case is a pair of halves joined along an edge with one property of a
 * continuation taken away: the vertex, the UVs, the material, the opposite
 * side. The bit must be set with all of them and clear without any one. */
#include "openpete_scene_bound.h"

#include <stdio.h>
#include <string.h>

/* What scene_bound.c reads of the renderer: no filter. */
int rhi_tex_filter_models_wanted(void);
/** @brief The session's filter: nearest. */
int rhi_tex_filter_models_wanted(void) { return 0; }
/** @brief The session's game: no draw whose picture is kept. */
int openpete_kept_world_draw(void) { return 0; }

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
    openpete_bound_build(f, 2, out);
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
    openpete_bound_build(&f, 1, &p);
    expect(mask(&p.h[0]) == 2u && mask(&p.h[1]) == 4u, "the halves of a flat quad open onto each other");
    expect(p.h[0].w[0] == (16u << 16) && (p.h[0].w[1] & 0xFFFFu) == (16u << 8), "the first half carries v0 v1 v2");
    expect(p.h[1].w[0] == (16u | 16u << 16 | 16u << 24) && (p.h[1].w[1] & 0xFFFFu) == (16u << 8),
           "the second half carries v1 v3 v2");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_MASK_SHIFT & 7u) == 2u, "alone keeps the diagonal");
    expect((p.h[0].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 0u, "the halves of an upright quad share one box");
    f.u[3] = 20;
    openpete_bound_build(&f, 1, &p);
    expect((p.h[0].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 2u && (p.h[1].w[1] >> OPENPETE_BOUND_PAST_SHIFT) == 0u,
           "the first half's box is passed above in U, the second's is not");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_PAST_SHIFT) == 0u, "alone keeps to its own box");
    f.u[3] = 4; f.v[3] = 4;
    openpete_bound_build(&f, 1, &p);
    expect(mask(&p.h[0]) == 0u && mask(&p.h[1]) == 0u, "halves that overlap in the texture stay closed");
    expect((openpete_bound_alone(p.h[0].w[1]) >> OPENPETE_BOUND_MASK_SHIFT & 7u) == 0u, "alone invents no diagonal");
    f = k_quad; f.quad = 0;
    openpete_bound_build(&f, 1, &p);
    expect(p.h[1].w[1] == 0u && mask(&p.h[0]) == 0u, "a triangle has one half and no diagonal");
    f = k_quad; f.textured = 0;
    openpete_bound_build(&f, 1, &p);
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
    openpete_bound_build(f, 4, p);
    expect(mask(&p[0].h[0]) == 4u && mask(&p[1].h[0]) == 5u && mask(&p[2].h[0]) == 5u && mask(&p[3].h[0]) == 1u,
           "the fan's inner edges are open");
    expect(past(&p[0].h[0]) == 5u, "the first face reaches left through the second and up through the third");
    expect(past(&p[3].h[0]) == 9u, "the last reaches left and down");
    f[2].cly = 481;
    openpete_bound_build(f, 4, p);
    expect(past(&p[0].h[0]) == 1u && past(&p[1].h[0]) == 2u, "a closed edge ends the fan at the second face");
    expect(past(&p[2].h[0]) == 0u && past(&p[3].h[0]) == 0u, "and leaves the faces past it to themselves");
    /* Across the second face's rim, which holds the first face's corner 2; then across an edge that holds none. */
    f[2] = fan_face((openpete_bound_face){ .u = { 40, 30, 10 }, .v = { 50, 40, 60 } }, 2, 3, 7);
    f[3] = fan_face((openpete_bound_face){ .u = { 30, 10, 5 }, .v = { 40, 60, 20 } }, 3, 7, 8);
    openpete_bound_build(f, 4, p);
    expect(mask(&p[1].h[0]) == 3u && mask(&p[2].h[0]) == 3u, "the chain of four is open");
    expect(past(&p[1].h[0]) == 15u, "the second face reaches all three others");
    expect(past(&p[0].h[0]) == 9u, "the first does not reach the last: that chain leaves every corner of it");
}

/** @brief Open n passes of the store. */
static void passes(unsigned n) { while (n--) openpete_bound_store_pass(); }

/** @brief The keyed store: hits, a changed key, and how long a returned entry stays. */
static void store(void)
{
    const uint32_t at = 0x80010000u;
    const char a[4] = "abc", b[4] = "abd", d[4] = "abe";
    passes(1);
    expect(!openpete_bound_store_find(at, a, 4), "an empty store misses");
    const openpete_bound_pair *p = openpete_bound_store_add(at, a, 4, &k_quad, 1);
    expect(p && openpete_bound_store_find(at, a, 4) == p, "the same bytes hit");
    if (!p) return;
    expect(!openpete_bound_store_find(at, b, 4), "changed bytes miss");
    passes(OPENPETE_BOUND_KEEP - 1u);
    openpete_bound_store_add(at, b, 4, &k_tri, 1);
    expect(openpete_bound_store_count() == 2 && mask(&p->h[0]) == 2u, "a recently returned entry stays");
    passes(1);
    openpete_bound_store_add(at, d, 4, &k_tri, 1);
    expect(openpete_bound_store_count() == 2 && !openpete_bound_store_find(at, a, 4), "an older one of the address goes");
    expect(openpete_bound_store_find(at, b, 4) != NULL, "and the recent one is there");
    for (uint32_t i = 1; i <= 3000u; i++) openpete_bound_store_add(at + 4u * i, a, 4, &k_tri, 1);
    passes(OPENPETE_BOUND_KEEP);
    expect(openpete_bound_store_count() == 3002 && openpete_bound_store_find(at + 4u, a, 4), "nothing recent is dropped");
    passes(1);
    expect(openpete_bound_store_count() < 3002 && openpete_bound_store_find(at + 4u, a, 4), "a full store drops the rest");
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
    store();
    tiles();
    if (!s_failed) puts("scene_bound_test: PASS");
    return s_failed != 0;
}
