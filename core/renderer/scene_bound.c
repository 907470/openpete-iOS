/* scene_bound.c - builds and keeps the texel bounds of model triangles
 * (openpete_scene_bound.h). Display-only: reads decoded faces, writes host
 * state. */
#include "openpete_scene_bound.h"

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openpete_env_rows.h"
#include "openpete_thread_roles.h"
#include "rhi.h"

/* Corner slots of the two halves of a face. */
static const uint8_t k_half[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };
/* 1 + the edge each half shares with the other: v1-v2. */
static const uint32_t k_diag[2] = { 2u, 3u };

/* One edge of one half in the build's table: the packed corners (vertex
 * index, U, V) in ascending order, the half and edge it belongs to, whether
 * the edge runs from hi to lo, on which side of the edge from lo to hi its
 * third corner lies in UV space, and the next edge of its bucket (index + 1). */
typedef struct {
    uint32_t lo, hi, next;
    int32_t  face;
    uint8_t  half, e, rev;
    int8_t   side;
} bound_edge;

/** @brief Return corner k of a face packed for comparison: index, U and V.
 * @param f The face.
 * @param k The corner.
 * @return The packed corner. */
static uint32_t corner_word(const openpete_bound_face *f, int k)
{
    return (uint32_t)f->i[k] | (uint32_t)f->u[k] << 16 | (uint32_t)f->v[k] << 24;
}

/** @brief Return on which side of the UV line from a to b point c lies.
 * @param a Packed corner.
 * @param b Packed corner.
 * @param c Packed corner.
 * @return The sign of the edge function, 0 on the line. */
static int8_t uv_side(uint32_t a, uint32_t b, uint32_t c)
{
    const int ax = (int)(a >> 16 & 255u), ay = (int)(a >> 24);
    const int d = ((int)(b >> 16 & 255u) - ax) * ((int)(c >> 24) - ay)
                - ((int)(b >> 24) - ay) * ((int)(c >> 16 & 255u) - ax);
    return (int8_t)((d > 0) - (d < 0));
}

/** @brief Return whether two faces draw from one page, CLUT and depth.
 * @param a First face.
 * @param b Second face.
 * @return Nonzero when they do. */
static int same_material(const openpete_bound_face *a, const openpete_bound_face *b)
{
    return a->tpx == b->tpx && a->tpy == b->tpy && a->clx == b->clx && a->cly == b->cly && a->bpp == b->bpp;
}

/* The halves the texture reaches round one corner of a half: every half that a
 * chain of continuous edges, all of them holding that corner, leads to. Each
 * corner of each half is an entry; the entries of one group form a tree by
 * their parents, and its root holds the UV box of the group's halves. */
typedef struct {
    uint32_t up;        /* the parent entry, itself at a root */
    uint32_t next;      /* the group's entries in a ring */
    uint8_t  lo[2], hi[2];
} corner_group;

/** @brief Return the entry of a half's corner.
 * @param face The face.
 * @param half The half.
 * @param k The corner.
 * @return The entry's index. */
static uint32_t corner_entry(int face, int half, int k) { return (uint32_t)(face * 6 + half * 3 + k); }

/** @brief Return the root of an entry's group, shortening the path to it.
 * @param g The entries.
 * @param i The entry.
 * @return The root. */
static uint32_t group_root(corner_group *g, uint32_t i)
{
    while (g[i].up != i) i = g[i].up = g[g[i].up].up;
    return i;
}

/** @brief Grow box a by box b.
 * @param a The box, updated.
 * @param b The other. */
static void box_grow(corner_group *a, const corner_group *b)
{
    for (int t = 0; t < 2; t++) {
        if (b->lo[t] < a->lo[t]) a->lo[t] = b->lo[t];
        if (b->hi[t] > a->hi[t]) a->hi[t] = b->hi[t];
    }
}

/** @brief Join the groups of two entries.
 * @param g The entries.
 * @param a One entry.
 * @param b The other. */
static void group_join(corner_group *g, uint32_t a, uint32_t b)
{
    a = group_root(g, a); b = group_root(g, b);
    if (a == b) return;
    g[b].up = a;
    const uint32_t n = g[a].next;
    g[a].next = g[b].next;
    g[b].next = n;
    box_grow(&g[a], &g[b]);
}

/** @brief Return the UV box of one half.
 * @param f The face.
 * @param half The half.
 * @return A box; its links are 0. */
static corner_group half_box(const openpete_bound_face *f, int half)
{
    const uint8_t *o = k_half[half];
    corner_group b = { 0u, 0u, { f->u[o[0]], f->v[o[0]] }, { f->u[o[0]], f->v[o[0]] } };
    for (int k = 1; k < 3; k++)
        box_grow(&b, &(corner_group){ 0u, 0u, { f->u[o[k]], f->v[o[k]] }, { f->u[o[k]], f->v[o[k]] } });
    return b;
}

/** @brief Set the mask bits of two edges that continue each other, and join the groups of the two corners they share.
 * @param f The faces.
 * @param a The edge being entered.
 * @param b An edge of its bucket.
 * @param g The corner groups, updated.
 * @param out The pairs, updated. */
static void join_edges(const openpete_bound_face *f, const bound_edge *a, const bound_edge *b, corner_group *g,
                       openpete_bound_pair *out)
{
    if (a->lo != b->lo || a->hi != b->hi || a->side * b->side >= 0 || !same_material(&f[a->face], &f[b->face])) return;
    const uint32_t own = a->face == b->face ? OPENPETE_BOUND_DIAG_RUNS : 0u;
    out[a->face].h[a->half].w[1] |= 1u << (OPENPETE_BOUND_MASK_SHIFT + a->e) | own;
    out[b->face].h[b->half].w[1] |= 1u << (OPENPETE_BOUND_MASK_SHIFT + b->e) | own;
    for (int hi = 0; hi < 2; hi++)
        group_join(g, corner_entry(a->face, a->half, (a->e + (a->rev ^ hi)) % 3),
                   corner_entry(b->face, b->half, (b->e + (b->rev ^ hi)) % 3));
}

/** @brief Return the sides of a half's UV box past which the groups of its three corners reach, as OPENPETE_BOUND_PAST_SHIFT orders them.
 * @param f The half's face.
 * @param face The face's index.
 * @param half The half.
 * @param g The corner groups, all joined.
 * @return The four bits. */
static uint32_t sides_past(const openpete_bound_face *f, int face, int half, corner_group *g)
{
    const corner_group own = half_box(f, half);
    corner_group all = own;
    for (int k = 0; k < 3; k++) box_grow(&all, &g[group_root(g, corner_entry(face, half, k))]);
    return (uint32_t)(all.lo[0] < own.lo[0]) | (uint32_t)(all.hi[0] > own.hi[0]) << 1
         | (uint32_t)(all.lo[1] < own.lo[1]) << 2 | (uint32_t)(all.hi[1] > own.hi[1]) << 3;
}

/** @brief Fill a half's words with its UVs, kind and shared edge, its mask clear.
 * @param f The face.
 * @param half The half.
 * @param h Receives the words. */
static void half_words(const openpete_bound_face *f, int half, openpete_bound_half *h)
{
    const uint8_t *o = k_half[half];
    memset(h, 0, sizeof *h);
    if (!f->textured || (half && !f->quad)) return;
    h->w[0] = (uint32_t)f->u[o[0]] | (uint32_t)f->v[o[0]] << 8 | (uint32_t)f->u[o[1]] << 16 | (uint32_t)f->v[o[1]] << 24;
    h->w[1] = (uint32_t)f->u[o[2]] | (uint32_t)f->v[o[2]] << 8 | OPENPETE_BOUND_KIND_TRI << OPENPETE_BOUND_KIND_SHIFT
            | (f->quad ? k_diag[half] : 0u) << OPENPETE_BOUND_DIAG_SHIFT;
}

/* ---- a reach of two texels --------------------------------------------------
 *
 * A filter of 4x4 texels, or of 5x5 without the corners, names texels up to
 * two past a half. Past an open edge and in the joint box two texels wider
 * lie texels of the halves round the corners, and beside a thin or pointed one
 * also texels no half there draws, which hold another picture. A half where
 * there is none of these, or none that the bilinear filter does not read as
 * well, has OPENPETE_BOUND_FAR.
 *
 * All of it is exact, in whole numbers, a row of texels at a time: what a
 * triangle draws of a row, and what a rule lets through, is one run. */

/* The texels lo to hi of a row, none where hi < lo. */
typedef struct { int lo, hi; } texel_run;
/* What a bound lets through of a row at a reach of two texels and at one. */
typedef struct { texel_run wide, tight; } bound_runs;

/* A half with area in UV space: its box, and per edge the normal that points
 * inside and its product with a point of the edge. */
typedef struct { int u0, u1, v0, v1, nx[3], ny[3], off[3]; } uv_tri;

/* The half itself and those round its corners, a half as often as it meets a
 * corner; last is the one that drew the texel asked for last. A half with more
 * round it than fit stays without OPENPETE_BOUND_FAR, which bounds the work a
 * half takes whatever the model. */
enum { FAN_HALVES = 48 };
typedef struct { int n, last[2]; uv_tri t[FAN_HALVES]; } half_fan;

static _Atomic uint32_t s_far_tested;   /* halves asked, for the unit test */

uint32_t openpete_bound_far_tested(void) { return atomic_load(&s_far_tested); }

/** @brief Read a half as a triangle of UV space.
 * @param f The half's face.
 * @param half The half.
 * @param t Receives it.
 * @return Nonzero when it has area. */
static int uv_tri_read(const openpete_bound_face *f, int half, uv_tri *t)
{
    const uint8_t *o = k_half[half];
    const int u[3] = { f->u[o[0]], f->u[o[1]], f->u[o[2]] }, v[3] = { f->v[o[0]], f->v[o[1]], f->v[o[2]] };
    const int area = (u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]), s = area < 0 ? -1 : 1;
    const corner_group b = half_box(f, half);
    t->u0 = b.lo[0]; t->u1 = b.hi[0]; t->v0 = b.lo[1]; t->v1 = b.hi[1];
    for (int e = 0; e < 3; e++) {
        const int n = (e + 1) % 3;
        t->nx[e] = (v[e] - v[n]) * s;
        t->ny[e] = (u[n] - u[e]) * s;
        t->off[e] = t->nx[e] * u[e] + t->ny[e] * v[e];
    }
    return area != 0;
}

/** @brief Return a / b rounded down.
 * @param a The dividend.
 * @param b The divisor, above 0.
 * @return The quotient. */
static inline int floor_div(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }

/** @brief Keep of a run the texels x with n * x + c at least 0.
 * @param r The run, updated.
 * @param n The factor.
 * @param c The rest. */
static inline void run_clip(texel_run *r, int n, int c)
{
    if (n > 0) {
        const int x = -floor_div(c, n);
        if (x > r->lo) r->lo = x;
    } else if (n < 0) {
        const int x = floor_div(c, -n);
        if (x < r->hi) r->hi = x;
    } else if (c < 0) {
        r->hi = r->lo - 1;
    }
}

/** @brief Return the texels of a row whose square, grown by some half texels on every side, meets a triangle's inside.
 * @param t The triangle.
 * @param y The row.
 * @param grow How many: 0 for the texels it draws, 3 for those a 4x4 filter names from a point in it.
 * @return The run. */
static inline texel_run tri_row(const uv_tri *t, int y, int grow)
{
    const int g = (grow + 1) / 2;
    texel_run r = { t->u0 - g, t->u1 + g - 1 };
    if (y < t->v0 - g || y > t->v1 + g - 1) return (texel_run){ 0, -1 };
    for (int e = 0; e < 3; e++) {
        const int nx = t->nx[e], ny = t->ny[e];
        run_clip(&r, 2 * nx, nx * (nx > 0 ? 2 + grow : -grow) + ny * (2 * y + (ny > 0 ? 2 + grow : -grow)) - 2 * t->off[e] - 1);
    }
    return r;
}

/** @brief Read a half and the halves round its three corners.
 * @param f The faces.
 * @param s The half, twice its face's index plus which half.
 * @param g The corner groups, all joined.
 * @param q Receives them, the half itself first.
 * @return 0 when the half has no area or more lie round it than q holds. */
static int fan_read(const openpete_bound_face *f, int s, const corner_group *g, half_fan *q)
{
    q->n = 1; q->last[0] = q->last[1] = 0;
    if (!uv_tri_read(&f[s / 2], s % 2, &q->t[0])) return 0;
    for (int k = 0; k < 3; k++) {
        const uint32_t own = corner_entry(s / 2, s % 2, k);
        for (uint32_t i = g[own].next; i != own; i = g[i].next) {
            if (q->n == FAN_HALVES) return 0;
            q->n += uv_tri_read(&f[i / 6], (int)(i / 3 % 2), &q->t[q->n]);
        }
    }
    return 1;
}

/** @brief Return whether every texel of a run lies in a second run or is drawn by a half of the fan.
 * @param r The run.
 * @param tight The second run.
 * @param y Their row.
 * @param q The fan; its last is updated.
 * @return Nonzero when it is. */
static inline int run_drawn(texel_run r, texel_run tight, int y, half_fan *q)
{
    for (int miss = 0; r.lo <= r.hi && miss < q->n;) {
        if (r.lo >= tight.lo && r.lo <= tight.hi) {
            r.lo = tight.hi + 1;
            continue;
        }
        int *last = &q->last[r.lo > tight.hi];
        const uv_tri *t = &q->t[*last];
        if (r.lo >= t->u0 && r.lo < t->u1 && y >= t->v0 && y < t->v1) {
            const texel_run d = tri_row(t, y, 0);
            if (r.lo >= d.lo && r.lo <= d.hi) {
                r.lo = d.hi + 1;
                miss = 0;
                continue;
            }
        }
        miss++;
        *last = *last + 1 < q->n ? *last + 1 : 0;
    }
    return r.lo > r.hi;
}

/** @brief Return the texels of a row a half's bound lets through at a reach of two texels and at one, those the half draws itself aside.
 *
 * At one a texel past an open edge counts where the square of two texels
 * round its centre still meets the edge's inside: these are the texels a
 * bilinear tap can name. At two an open edge asks nothing.
 * @param t The half.
 * @param w1 Word 1 of its bound.
 * @param y The row.
 * @return The two runs; the narrow one lies in the wide one. */
static inline bound_runs bound_row(const uv_tri *t, uint32_t w1, int y)
{
    const uint32_t past = w1 >> OPENPETE_BOUND_PAST_SHIFT;
    const int u0 = past & 1u, u1 = past >> 1 & 1u, v0 = past >> 2 & 1u, v1 = past >> 3 & 1u;
    bound_runs r = { { t->u0 - 2 * u0, t->u1 + 2 * u1 - 1 }, { t->u0 - u0, t->u1 + u1 - 1 } };
    if (y < t->v0 - 2 * v0 || y > t->v1 + 2 * v1 - 1) return (bound_runs){ { 0, -1 }, { 0, -1 } };
    for (int e = 0; e < 3; e++) {
        const int nx = t->nx[e], ny = t->ny[e], centre = nx + ny * (2 * y + 1) - 2 * t->off[e];
        if (w1 >> (OPENPETE_BOUND_MASK_SHIFT + (unsigned)e) & 1u) {
            run_clip(&r.tight, 2 * nx, centre + 2 * (abs(nx) + abs(ny)) - 1);
        } else {
            run_clip(&r.wide, 2 * nx, centre);
            run_clip(&r.tight, 2 * nx, centre);
        }
    }
    if (y < t->v0 - v0 || y > t->v1 + v1 - 1) r.tight = (texel_run){ 0, -1 };
    return r;
}

/** @brief Cut a run to the texels a 5x5 filter without its corners names from points inside a half.
 * @param r The run.
 * @param t The half.
 * @param y The row.
 * @return What is left. */
static texel_run run_named_5x5(texel_run r, const uv_tri *t, int y)
{
    texel_run n = { INT_MAX, INT_MIN };
    for (int d = -2; d <= 2; d++) {
        const texel_run o = tri_row(t, y + d, 0);
        const int side = d == -2 || d == 2 ? 1 : 2;
        if (o.lo > o.hi) continue;
        if (o.lo - side < n.lo) n.lo = o.lo - side;
        if (o.hi + side > n.hi) n.hi = o.hi + side;
    }
    return (texel_run){ n.lo > r.lo ? n.lo : r.lo, n.hi < r.hi ? n.hi : r.hi };
}

/** @brief Return whether a filter that reaches two texels may go its full way on a half.
 * @param f The faces.
 * @param s The half, twice its face's index plus which half.
 * @param w1 Word 1 of its bound, edges and sides set.
 * @param g The corner groups, all joined.
 * @return OPENPETE_BOUND_FAR when each texel it can then read is one the half
 *         draws, one a half round its corners draws, or one it reads at the
 *         reach of one texel; else 0. */
static uint32_t half_far(const openpete_bound_face *f, int s, uint32_t w1, const corner_group *g)
{
    half_fan q;
    atomic_fetch_add_explicit(&s_far_tested, 1u, memory_order_relaxed);
    if ((w1 >> OPENPETE_BOUND_MASK_SHIFT & 7u) == 0u) return OPENPETE_BOUND_FAR;
    if (!fan_read(f, s, g, &q)) return 0u;
    const uv_tri *t = &q.t[0];
    for (int y = t->v0 - 2; y < t->v1 + 2; y++) {
        const bound_runs r = bound_row(t, w1, y);
        if (run_drawn(r.wide, r.tight, y, &q)) continue;
        /* Some of the row is nobody's: does a filter name it from inside the half? */
        const texel_run n = tri_row(t, y, 3);
        const texel_run named = { n.lo > r.wide.lo ? n.lo : r.wide.lo, n.hi < r.wide.hi ? n.hi : r.wide.hi };
        if (!run_drawn(named, r.tight, y, &q) || !run_drawn(run_named_5x5(r.wide, t, y), r.tight, y, &q)) return 0u;
    }
    return OPENPETE_BOUND_FAR;
}

static void dump_register(const openpete_bound_face *f, int n, openpete_bound_pair *out);

int openpete_bound_build(const openpete_bound_face *f, int n, int reach, openpete_bound_pair *out)
{
    for (int s = 0; s < n * 2; s++) half_words(&f[s / 2], s % 2, &out[s / 2].h[s % 2]);
    if (openpete_bound_dump_armed()) dump_register(f, n, out);
    uint32_t size = 64;
    while (size < (uint32_t)n * 6u) size *= 2u;
    uint32_t *head = calloc(size, sizeof *head);
    bound_edge *ed = calloc((size_t)n * 6u + 1u, sizeof *ed);
    corner_group *g = calloc((size_t)n * 6u + 1u, sizeof *g);
    if (!head || !ed || !g) { free(head); free(ed); free(g); return 0; }
    for (int s = 0; s < n * 6; s++) { g[s] = half_box(&f[s / 6], s / 3 % 2); g[s].up = g[s].next = (uint32_t)s; }
    uint32_t ne = 0;
    for (int s = 0; s < n * 6; s++) {
        const int i = s / 6, h = s / 3 % 2, e = s % 3;
        if (!out[i].h[h].w[1]) continue;
        const uint8_t *o = k_half[h];
        const uint32_t a = corner_word(&f[i], o[e]), b = corner_word(&f[i], o[(e + 1) % 3]);
        bound_edge *x = &ed[ne];
        x->lo = a < b ? a : b; x->hi = a < b ? b : a; x->rev = a > b;
        x->side = uv_side(x->lo, x->hi, corner_word(&f[i], o[(e + 2) % 3]));
        if (!x->side) continue;   /* no area, so nothing lies across it */
        x->face = i; x->half = (uint8_t)h; x->e = (uint8_t)e;
        uint32_t *b0 = &head[((x->lo * 2654435761u ^ x->hi) * 2246822519u) >> 7 & (size - 1u)];
        for (uint32_t j = *b0; j; j = ed[j - 1u].next) join_edges(f, x, &ed[j - 1u], g, out);
        x->next = *b0;
        *b0 = ++ne;
    }
    for (int s = 0; s < n * 2; s++) {
        uint32_t *w = &out[s / 2].h[s % 2].w[1];
        if (!*w) continue;
        *w |= sides_past(&f[s / 2], s / 2, s % 2, g) << OPENPETE_BOUND_PAST_SHIFT;
        if (reach > 1) *w |= half_far(f, s, *w, g);
    }
    free(head);
    free(ed);
    free(g);
    return 1;
}

/* ---- the module's lock ----------------------------------------------------- */

/* Guards the store and the dump's registry: the builds run on the sim thread,
 * and a present may be composed, and so dumped, on another. */
static const op_lock_cap_t s_sb_lock;
static _Atomic int s_sb_held;

/** @brief Take the module's lock. */
static void sb_lock(void) OP_ACQUIRE_CAP(s_sb_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    while (atomic_exchange(&s_sb_held, 1)) { }
}

/** @brief Release the module's lock. */
static void sb_unlock(void) OP_RELEASE_CAP(s_sb_lock) OP_NO_THREAD_SAFETY_ANALYSIS { s_sb_held = 0; }

/* ---- the keyed store ------------------------------------------------------ */

typedef struct bound_entry {
    struct bound_entry *next;
    uint32_t addr, pass;  /* the model, and the last pass that returned it */
    int      reach;       /* what the pairs were built for; 0 when the build ran out of memory, and no search returns them */
    size_t   len;
    const uint8_t *key;   /* past the pairs, in this allocation */
    openpete_bound_pair pair[];
} bound_entry;

enum { STORE_BUCKETS = 256 };
static struct { bound_entry *bucket[STORE_BUCKETS]; int n; uint32_t pass; } s_store OP_GUARDED_BY_CAP(s_sb_lock);

/** @brief Free the entries of one bucket no recent pass returned, of one address or of any.
 * @param b The bucket.
 * @param any Nonzero for every address.
 * @param addr The address otherwise. */
static void store_drop(int b, int any, uint32_t addr) OP_REQUIRES_CAP(s_sb_lock)
{
    for (bound_entry **p = &s_store.bucket[b]; *p;) {
        bound_entry *e = *p;
        if ((!any && e->addr != addr) || s_store.pass - e->pass < OPENPETE_BOUND_KEEP) { p = &e->next; continue; }
        *p = e->next;
        free(e);
        s_store.n--;
    }
}

/** @brief Return the bucket of an address. */
static int store_bucket(uint32_t addr) { return (int)((addr >> 2) * 2654435761u >> 24); }

void openpete_bound_store_pass(void)
{
    sb_lock();
    for (int b = 0; s_store.n > 2048 && b < STORE_BUCKETS; b++) store_drop(b, 1, 0u);
    s_store.pass++;
    sb_unlock();
}

const openpete_bound_pair *openpete_bound_store_find(uint32_t addr, const void *key, size_t len, int reach)
{
    sb_lock();
    bound_entry *e = s_store.bucket[store_bucket(addr)];
    while (e && (e->addr != addr || e->len != len || e->reach < reach || memcmp(e->key, key, len) != 0)) e = e->next;
    if (e) e->pass = s_store.pass;
    sb_unlock();
    return e ? e->pair : NULL;
}

const openpete_bound_pair *openpete_bound_store_add(uint32_t addr, const void *key, size_t len,
                                                    const openpete_bound_face *f, int n, int reach)
{
    const size_t pairs = sizeof(openpete_bound_pair) * (size_t)(n > 0 ? n : 1);
    bound_entry *e = malloc(sizeof *e + pairs + len);
    if (!e) return NULL;
    e->addr = addr; e->len = len;
    e->key = memcpy((uint8_t *)e->pair + pairs, key, len);
    e->reach = openpete_bound_build(f, n, reach, e->pair) ? reach : 0;
    const int b = store_bucket(addr);
    sb_lock();
    store_drop(b, 0, addr);
    e->pass = s_store.pass;
    e->next = s_store.bucket[b];
    s_store.bucket[b] = e;
    s_store.n++;
    sb_unlock();
    return e->pair;
}

int openpete_bound_store_count(void)
{
    sb_lock();
    const int n = s_store.n;
    sb_unlock();
    return n;
}

int openpete_bound_wanted(void)
{
    const int reach = rhi_tex_filter_models_wanted();
    if (reach > 0) return reach;
    return openpete_kept_world_draw() || openpete_bound_dump_armed();
}

/* ---- the bound dump ------------------------------------------------------- */

/* One registered half: what its M row prints. */
typedef struct {
    uint32_t model;
    int32_t  face;
    uint8_t  half;
    openpete_bound_face f;
} dump_half;
/* Every half built since the dump was armed, by id - 1. */
static dump_half *s_reg OP_GUARDED_BY_CAP(s_sb_lock);
static uint32_t   s_reg_n OP_GUARDED_BY_CAP(s_sb_lock);
static uint32_t   s_reg_room OP_GUARDED_BY_CAP(s_sb_lock);
static uint32_t   s_reg_models OP_GUARDED_BY_CAP(s_sb_lock);

int openpete_bound_dump_armed(void)
{
    static OP_ONCE_INT s_on = -1;
    const int v = op_once_int_get(&s_on);
    if (v >= 0) return v;
    const char *d = op_envrow_get("OPENPETE_BOUND_DUMP"), *k = op_envrow_get("OPENPETE_BOUND_DUMP_KEYS");
    return op_once_int_fill(&s_on, d && *d && k && *k);
}

int openpete_bound_dump_wants(unsigned key)
{
    const char *k = op_envrow_get("OPENPETE_BOUND_DUMP_KEYS");
    if (!k || strcmp(k, "all") == 0) return k != NULL;
    while (*k) {
        char *end;
        const unsigned long v = strtoul(k, &end, 10);
        if (end == k) return 0;
        if (v == key) return 1;
        k = *end == ',' ? end + 1 : end;
    }
    return 0;
}

/** @brief Give every half of a model an id and keep what its M row prints.
 * @param f The faces.
 * @param n Their count.
 * @param out The pairs; their ids are written. */
static void dump_register(const openpete_bound_face *f, int n, openpete_bound_pair *out)
{
    sb_lock();
    if (s_reg_n + 2u * (uint32_t)n > s_reg_room) {
        const uint32_t room = 2u * (s_reg_n + 2u * (uint32_t)n);
        dump_half *p = realloc(s_reg, sizeof *p * room);
        if (p) { s_reg = p; s_reg_room = room; }
    }
    if (s_reg_n + 2u * (uint32_t)n <= s_reg_room) {
        s_reg_models++;
        for (int i = 0; i < n; i++)
            for (int h = 0; h < 1 + (f[i].quad != 0); h++) {
                s_reg[s_reg_n++] = (dump_half){ s_reg_models, i, (uint8_t)h, f[i] };
                out[i].h[h].id = s_reg_n;
            }
    }
    sb_unlock();
}

/** @brief Print the M row of a registered half.
 * @param o The file.
 * @param d The half. */
static void dump_model_row(FILE *o, const dump_half *d)
{
    const openpete_bound_face *f = &d->f;
    const uint8_t *k = k_half[d->half];
    fprintf(o, "M\t%x\t%d\t%d\t%d\t%d\t%d\t%d", d->model, d->face, d->half, f->textured != 0, f->i[k[0]], f->i[k[1]], f->i[k[2]]);
    if (!f->textured) { fputs("\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\n", o); return; }
    for (int c = 0; c < 3; c++) fprintf(o, "\t%d\t%d", f->u[k[c]], f->v[k[c]]);
    fprintf(o, "\t%d\t%d\t%d\t%d\t%d\n", f->tpx, f->tpy, f->clx, f->cly, f->bpp);
}

/** @brief Print the T row of a drawn triangle; its last field is the word's four side bits.
 * @param o The file.
 * @param d The half it was emitted from.
 * @param r The triangle. */
static void dump_drawn_row(FILE *o, const dump_half *d, const openpete_bound_row *r)
{
    const uint32_t a = r->w[0], b = r->w[1];
    static const char *const k_kind[4] = { "none", "tri", "rect", "none" };
    fprintf(o, "T\t%s\t%x\t%d\t%d\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%d\t%d\t%d\t%d", r->cls, d->model, d->face, d->half,
            k_kind[b >> OPENPETE_BOUND_KIND_SHIFT & 3u], b >> OPENPETE_BOUND_MASK_SHIFT & 7u, a & 255u, a >> 8 & 255u, a >> 16 & 255u, a >> 24,
            b & 255u, b >> 8 & 255u, r->tpx, r->tpy, r->clx, r->cly, r->bpp, r->blend);
    for (int k = 0; k < 3; k++) fprintf(o, "\t%.9g\t%.9g", (double)r->q[k][0], (double)r->q[k][1]);
    const float ax = r->s[1][0] - r->s[0][0], ay = r->s[1][1] - r->s[0][1];
    const float bx = r->s[2][0] - r->s[0][0], by = r->s[2][1] - r->s[0][1];
    fprintf(o, "\t%.0f\t%u\n", (double)(fabsf(ax * by - ay * bx) * 0.5f), b >> OPENPETE_BOUND_PAST_SHIFT & 15u);
}

void openpete_bound_dump_write(const char *game, unsigned key, const openpete_bound_row *rows, int n)
{
    char path[600];
    const char *dir = op_envrow_get("OPENPETE_BOUND_DUMP");
    if (!dir) return;
    snprintf(path, sizeof path, "%s/sb-%u.tsv", dir, key);
    FILE *o = fopen(path, "w");
    if (!o) { fprintf(stderr, "[bound-dump] cannot write %s\n", path); return; }
    sb_lock();
    uint8_t *used = calloc((size_t)s_reg_models + 1u, 1u);
    uint32_t models = 0, tri = 0;
    fprintf(o, "sbdump\t1\t%s\t%u\tmask\n", game, key);
    for (int i = 0; used && i < n; i++) {
        const dump_half *d = &s_reg[rows[i].id - 1u];
        dump_drawn_row(o, d, &rows[i]);
        tri += (rows[i].w[1] >> OPENPETE_BOUND_KIND_SHIFT & 3u) != OPENPETE_BOUND_KIND_NONE;
        models += !used[d->model];
        used[d->model] = 1;
    }
    for (uint32_t i = 0; used && i < s_reg_n; i++) if (used[s_reg[i].model]) dump_model_row(o, &s_reg[i]);
    sb_unlock();
    free(used);
    fclose(o);
    fprintf(stderr, "[bound-dump] key=%u triangles=%d bounded=%u models=%u\n", key, n, tri, models);
}
