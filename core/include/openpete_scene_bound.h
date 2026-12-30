/* openpete_scene_bound.h - the texel bound of a scene triangle: which texels
 * around a fragment the bilinear filter may read.
 *
 * A model face samples a triangle of a texture page it shares with other
 * art, so a tap past one of its edges reads a texel of another picture
 * unless the model's texture runs on across that edge. The bound names the
 * triangle's three texel UVs and the edges the texture continues across; the
 * filter (psx_filter_scene.glsl) leaves every other tap out.
 *
 * Both are properties of the model, not of a present: they are built once per
 * decode of a face block and carried by every triangle the face emits, the
 * parts of a face cut at the near plane included.
 *
 * A face whose UVs a present computes over one picture (an environment map)
 * has neither; its bound is that picture's rectangle (openpete_bound_rect).
 * A sprite's, a flame strand's and a drop shadow's is the rectangle of their
 * art, whose corners name its first and last texel.
 *
 * A walked terrain tile's is the rectangle of its 32-texel block, and a
 * scrolled tile's the ring its rows repeat in (openpete_bound_ring). */
#ifndef OPENPETE_SCENE_BOUND_H
#define OPENPETE_SCENE_BOUND_H

#include <stddef.h>
#include <stdint.h>

/* The two words of a bound, as the scene vertex carries them
 * (rhi_vertex.tfa, tfb).
 *   word 0: u0 | v0 << 8 | u1 << 16 | v1 << 24
 *   word 1: u2 | v2 << 8, then
 *     bits 16-18  bit e: the texture continues across the edge from corner e
 *                 to corner (e + 1) % 3
 *     bits 19-20  the kind, OPENPETE_BOUND_KIND_*; of the rectangle kind word
 *                 0 is the first and the last texel, u0 | v0 << 8 |
 *                 u1 << 16 | v1 << 24, and word 1 holds the first
 *                 again as its third corner, so that the filter reads a
 *                 triangle without area, whose box ends one texel later
 *     bits 21-22  1 + the edge a quad's halves share, 0 on a triangle
 *     bit 23      OPENPETE_BOUND_ODD, set under every filter; read by the
 *                 packing of a face's texture coordinates and the census
 *                 (native_render.c walk_bound_census): the filter goes by the
 *                 kind
 *     bit 24      the texture continues across that shared edge into the
 *                 face's own other half
 *     bits 25-28  the texture runs on past the triangle's own UV box: below it
 *                 in U, above in U, below in V, above in V. It does where the
 *                 box of a half reaches out that a chain of continuous edges
 *                 leads to, all of them holding one corner of the triangle:
 *                 a tap beside a corner may lie in such a half, not only in
 *                 the three across the edges. One bit a side is the whole
 *                 joint box: the
 *                 UVs are integers and a tap's centre lies within one texel of
 *                 the coordinate, so a coordinate in the triangle taps no
 *                 column under its box's first less one and none past its
 *                 last plus one
 *     bits 29-30  of the rectangle kind, a scroll ring: the rows repeat every
 *                 16 << value from row 0 of the page, and a tap's row wraps
 *                 inside the first copy; 0 none
 *     bit 31      OPENPETE_BOUND_FAR, read by a filter whose reach is two
 *                 texels alone: 1 it may go its full way, past the open edges
 *                 and two texels past the sides above; every texel it then
 *                 reads is drawn by the triangle or by a half round one of
 *                 its corners, or is one the bilinear filter reads too. 0 it
 *                 keeps to the texels a bilinear tap can name: there is
 *                 another picture within its reach, or nobody has asked. So a
 *                 bound built for a reach of one, or changed since, is right
 *                 for every filter */
#define OPENPETE_BOUND_MASK_SHIFT  16u
#define OPENPETE_BOUND_KIND_SHIFT  19u
#define OPENPETE_BOUND_DIAG_SHIFT  21u
#define OPENPETE_BOUND_DIAG_RUNS   (1u << 24)
#define OPENPETE_BOUND_PAST_SHIFT  25u
#define OPENPETE_BOUND_RING_SHIFT  29u
#define OPENPETE_BOUND_FAR         (1u << 31)
#define OPENPETE_BOUND_ODD         (1u << 23)   /* on kind none: a terrain tile off the 32-texel layout */
#define OPENPETE_BOUND_KIND_NONE   0u   /* no bound: the triangle draws nearest */
#define OPENPETE_BOUND_KIND_TRI    1u   /* the triangle and its mask */
#define OPENPETE_BOUND_KIND_RECT   2u   /* a rectangle of texels, its first and last included */

/* One decoded face of a model, as the builder reads it. A quad's halves are
 * (v0, v1, v2) and (v1, v3, v2); a triangle has the first alone. */
typedef struct {
    uint16_t i[4];                 /* vertex indices, one index space a model */
    uint8_t  u[4], v[4];           /* texel UVs */
    int16_t  tpx, tpy, clx, cly;   /* page and CLUT, VRAM pixels */
    uint8_t  bpp;                  /* 4, 8 or 16 */
    uint8_t  textured;             /* 0: the face takes no bound */
    uint8_t  quad;
} openpete_bound_face;

/* The bound of one half: its words, and the half's identity in the bound
 * dump (0 unless the dump is armed). */
typedef struct {
    uint32_t w[2];
    uint32_t id;
} openpete_bound_half;

typedef struct { openpete_bound_half h[2]; } openpete_bound_pair;

/** @brief Build the bounds of a model's faces.
 *
 * Bit e of a half's mask is set when another half of the model joins both
 * corners of edge e at the same UVs, on the same page, CLUT and depth, and
 * its third corner lies strictly on the other side of the edge in UV space.
 * The other half of a quad counts as another half. The sides past which the
 * halves round each of the three corners reach are marked too. Two halves folded over a
 * shared UV edge fail the last test: a tap past it reads a texel neither
 * draws.
 *
 * At a reach of two OPENPETE_BOUND_FAR is worked out besides, which takes
 * several times as long as all the rest. The other bits do not depend on the
 * reach.
 * @param f The faces.
 * @param n Their count.
 * @param reach How far the filter that reads the bounds goes, in texels: 1, or 2.
 * @param out Receives a pair a face; the second half of a triangle and both
 *        halves of an untextured face get kind none.
 * @return 1, or 0 when the edge table could not be allocated (every half then
 *         has a clear mask). */
int openpete_bound_build(const openpete_bound_face *f, int n, int reach, openpete_bound_pair *out);
/** @brief Return how many halves the process has worked OPENPETE_BOUND_FAR out for.
 * @return The count. */
uint32_t openpete_bound_far_tested(void);

/** @brief Return the words a triangle drawn from a substitute page carries: its own UVs, with only the edge into its own other half open.
 *
 * The neighbouring faces may draw from their own page, so no other edge
 * continues; the joint box shrinks to the triangle's own, which holds the
 * other half of a face mapped to an upright rectangle. OPENPETE_BOUND_FAR goes,
 * since it was worked out with the neighbours.
 * @param w1 Word 1 of the half's bound.
 * @return The word 1 to carry. */
static inline uint32_t openpete_bound_alone(uint32_t w1)
{
    const uint32_t d = (w1 >> OPENPETE_BOUND_DIAG_SHIFT) & 3u;
    const uint32_t open = (w1 & OPENPETE_BOUND_DIAG_RUNS) && d ? 1u << (d - 1u) : 0u;
    return (w1 & ~(7u << OPENPETE_BOUND_MASK_SHIFT | 15u << OPENPETE_BOUND_PAST_SHIFT | OPENPETE_BOUND_FAR)) | open << OPENPETE_BOUND_MASK_SHIFT;
}

/** @brief Write the bound of a rectangle of texels, its corner texels included.
 * @param w Receives the two words.
 * @param u0 The first column, 0 to 255.
 * @param v0 The first row, 0 to 255.
 * @param u1 The last column, u0 to 255.
 * @param v1 The last row, v0 to 255. */
static inline void openpete_bound_rect(uint32_t w[2], int u0, int v0, int u1, int v1)
{
    w[0] = (uint32_t)u0 | (uint32_t)v0 << 8 | (uint32_t)u1 << 16 | (uint32_t)v1 << 24;
    w[1] = (uint32_t)u0 | (uint32_t)v0 << 8 | OPENPETE_BOUND_KIND_RECT << OPENPETE_BOUND_KIND_SHIFT;
}

/** @brief Write the bound of a tile whose rows scroll through a ring at row 0 of its page.
 *
 * The rectangle's last row is the ring's height: the second row of a tap pair
 * that starts at the ring's last row, which holds the ring's first row again,
 * as the page does wherever a scrolled tile draws past it.
 * @param w Receives the two words.
 * @param u0 The first column, 0 to 255.
 * @param u1 The last column, u0 to 255.
 * @param ring The ring's height, 32 or 64. */
static inline void openpete_bound_ring(uint32_t w[2], int u0, int u1, int ring)
{
    openpete_bound_rect(w, u0, 0, u1, ring);
    w[1] |= (uint32_t)(ring >> 5) << OPENPETE_BOUND_RING_SHIFT;
}

/* The store: bounds kept for models whose decode is not itself cached, keyed
 * on the bytes their faces were decoded from. Pairs it returned stay valid
 * for OPENPETE_BOUND_KEEP passes, one opened by each producer's build. */
#define OPENPETE_BOUND_KEEP 16u

/** @brief Open a pass of the store.
 *
 * While the store holds more than 2048 models, those no pass within
 * OPENPETE_BOUND_KEEP returned are dropped. */
void openpete_bound_store_pass(void);
/** @brief Return the bounds stored for a model under these key bytes, or NULL; also when they were built for a smaller reach.
 * @param addr The model's address.
 * @param key The bytes its faces are decoded from.
 * @param len Their count.
 * @param reach The reach wanted (openpete_bound_wanted).
 * @return The pairs. */
const openpete_bound_pair *openpete_bound_store_find(uint32_t addr, const void *key, size_t len, int reach);
/** @brief Build and store a model's bounds, dropping the entries of its address no pass within OPENPETE_BOUND_KEEP returned.
 * @param addr The model's address.
 * @param key The bytes its faces are decoded from.
 * @param len Their count.
 * @param f The faces.
 * @param n Their count.
 * @param reach The reach to build them for.
 * @return The pairs; NULL when there is no memory for them. Without memory for
 *         the build they have every edge shut, and the next search misses them. */
const openpete_bound_pair *openpete_bound_store_add(uint32_t addr, const void *key, size_t len,
                                                    const openpete_bound_face *f, int n, int reach);
/** @brief Return the number of models the store holds.
 * @return The count. */
int openpete_bound_store_count(void);

/** @brief Return whether the game is at a draw of the world whose picture it keeps behind a screen (game_layout.kept_world).
 *
 * A filter chosen behind that screen draws the kept scene again, and no
 * producer runs until the game goes on, so what the filter reads is built in
 * that draw whatever filter is on. Reads the game's state words, through the
 * sub-tick view while it is open; writes nothing. The update of the same tick
 * sets the words, after the settings' latch ahead of the guest's resume, so
 * they are read as a build starts. Sim thread.
 * @return Nonzero at such a draw and until the game's next update. */
int openpete_kept_world_draw(void);

/** @brief Return the reach the producers must build bounds for, 0 for none.
 *
 * It is how many texels past the picked one the filter in effect on model faces
 * reads, or the one announced (rhi_tex_filter_models_wanted): 1 for bilinear.
 * A draw whose picture the game keeps (openpete_kept_world_draw), and the bound
 * dump while it is armed, want 1 whatever filter is on. A filter of a wider
 * reach chosen behind such a picture draws it as OPENPETE_BOUND_FAR says of a
 * bound nobody asked.
 *
 * A producer asks once as its build starts; what is fed a triangle at a time
 * asks the open scene (openpete_native_scene_bounded).
 * @return 0, 1 or 2. */
int openpete_bound_wanted(void);

/* ---- the bound dump (OPENPETE_BOUND_DUMP, OPENPETE_BOUND_DUMP_KEYS) ------
 * A harness instrument: one file a listed present, sb-<feed key>.tsv under
 * the directory OPENPETE_BOUND_DUMP names, with every half of each model the
 * present draws (M rows) and every textured model triangle it draws (T rows),
 * the input of the seam and smoothness tool. */

/* One drawn triangle of the dump. */
typedef struct {
    const char *cls;                       /* the surface class */
    uint32_t id;                           /* openpete_bound_half.id */
    uint32_t w[2];                         /* the words its vertices carry */
    int      tpx, tpy, clx, cly, bpp, blend;
    float    q[3][2];                      /* the UVs it interpolates */
    float    s[3][2];                      /* its screen position, PSX pixels */
} openpete_bound_row;

/** @brief Return whether the bound dump is armed: both variables set and non-empty, read at the first call.
 * @return Nonzero when armed. */
int openpete_bound_dump_armed(void);
/** @brief Return whether OPENPETE_BOUND_DUMP_KEYS lists a feed key (a comma list, or `all`).
 * @param key The feed key.
 * @return Nonzero when the present is dumped. */
int openpete_bound_dump_wants(unsigned key);
/** @brief Write one present's file; a later call at the same feed key rewrites it.
 * @param game The game's name.
 * @param key The feed key.
 * @param rows The drawn triangles.
 * @param n Their count. */
void openpete_bound_dump_write(const char *game, unsigned key, const openpete_bound_row *rows, int n);

#endif /* OPENPETE_SCENE_BOUND_H */
