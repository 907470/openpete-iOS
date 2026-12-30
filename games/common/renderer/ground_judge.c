/* ground_judge.c - the ground's tiles joined over a few ticks; see
 * ground_judge.h. */
#include "ground_judge.h"

#include <stdlib.h>
#include <string.h>

#define JUDGE_READ_RECS  16    /* records read a slice */
#define JUDGE_LINK_FACES 2048  /* quads linked a slice */
#define JUDGE_KEY_FACES  1024  /* quads keyed a slice */
#define JUDGE_KEY_GROUPS 256u  /* new groups a slice */
#define JUDGE_REST_GROUPS 512u /* the groups that may owe blocks before the rest is left to slices */
#define JUDGE_LOOK_RECS  2     /* records looked at a slice for a write to their texels, once all is done */
#define JUDGE_MOVES      2u    /* the changes that close a record */

/* A scene's first slices go on over the phases until their work reaches a count.
 * Its unit is a quad linked, some 450 instructions; the other costs are measured
 * against it, a group's with the making of its blocks. A count and not a time:
 * a scene takes the same slices in every run. */
#define JUDGE_FIRST_SLICES 12u    /* the most such slices a scene gets */
#define JUDGE_FIRST_WORK   36000u /* one's work */
#define JUDGE_COST_REC     850u   /* a record's edge texels read */
#define JUDGE_COST_LINK    1u     /* a quad linked, or a record passed over */
#define JUDGE_COST_KEY     2u     /* a quad keyed */
#define JUDGE_COST_GROUP   30u    /* a new group and its blocks */

int ground_groups_alloc(ground_groups_t* G) {
    if (G->K) return 1;
    const size_t hash = (size_t)1 << GROUND_GROUP_BITS;
    G->K = malloc(GROUND_GROUPS * sizeof *G->K);
    G->names = malloc(GROUND_GROUPS * sizeof *G->names);
    G->at = malloc(hash * sizeof *G->at);
    G->idle = malloc(GROUND_GROUPS * sizeof *G->idle);
    if (!G->K || !G->names || !G->at || !G->idle) { ground_groups_free(G); return 0; }
    /* Not 0: a compiler may join an allocation and a clear into calloc, which maps nothing. */
    memset(G->K, 0xFF, GROUND_GROUPS * sizeof *G->K);
    memset(G->names, 0xFF, GROUND_GROUPS * sizeof *G->names);
    memset(G->at, 0xFF, hash * sizeof *G->at);
    memset(G->idle, 0xFF, GROUND_GROUPS * sizeof *G->idle);
    return 1;
}

void ground_groups_free(ground_groups_t* G) {
    free(G->K); free(G->names); free(G->at); free(G->idle);
    memset(G, 0, sizeof *G);
}

/** @brief Write the bits of the records a group's key names.
 * @param G The groups.
 * @param g The group. */
static void group_names(ground_groups_t* G, uint32_t g) {
    const ground_key_t* K = &G->K[g];
    uint64_t m[2] = { 0u, 0u };
    m[K->rec >> 6 & 1u] |= 1ull << (K->rec & 63u);
    for (int k = 0; k < 8; k++) {
        const uint16_t l = k < 4 ? K->side[k] : K->past[k - 4];
        if (l) m[GROUND_LINK_REC(l) >> 6] |= 1ull << (GROUND_LINK_REC(l) & 63u);
    }
    memcpy(G->names[g], m, sizeof m);
}

uint32_t ground_group(ground_groups_t* G, const ground_key_t* key) {
    const uint32_t next = G->nidle ? G->idle[G->nidle - 1u] : G->n;
    const uint32_t g = ground_key_number(G->at, GROUND_GROUP_BITS, G->K, next, GROUND_GROUPS, key);
    if (g != next || g >= GROUND_GROUPS) return g;
    if (G->nidle) G->nidle--;
    else G->n++;
    group_names(G, g);
    G->owed[g >> 6] |= 1ull << (g & 63u);
    G->nowed++;
    return g;
}

void ground_key_plain(uint32_t rec, uint32_t edges, ground_key_t* K) {
    const uint16_t self = GROUND_LINK(rec, 0u);
    K->rec = (uint16_t)rec;
    for (uint32_t c = 0; c < 4u; c++) {
        const uint32_t on = edges >> c & 1u;
        K->side[c] = on ? self : 0u;
        K->past[c] = on & (edges >> ((c + 3u) & 3u)) & 1u ? self : 0u;
    }
}

void ground_groups_reset(ground_groups_t* G, uint32_t nrec) {
    G->n = G->nidle = G->nowed = 0;
    memset(G->owed, 0, sizeof G->owed);
    if (!G->K) return;
    memset(G->at, 0, ((size_t)1 << GROUND_GROUP_BITS) * sizeof *G->at);
    for (uint32_t r = 0; r < nrec; r++) {
        ground_key_t K;
        ground_key_plain(r, 0u, &K);
        (void)ground_group(G, &K);
    }
}

uint32_t ground_groups_drop(ground_groups_t* G, const uint64_t named[GROUND_GROUPS / 64u]) {
    uint32_t given = 0;
    for (uint32_t g = 0; g < G->n; g++) given += !(named[g >> 6] >> (g & 63u) & 1u) && (G->names[g][0] | G->names[g][1]);
    if (!given) return 0;
    memset(G->at, 0, ((size_t)1 << GROUND_GROUP_BITS) * sizeof *G->at);
    G->nidle = 0;
    for (uint32_t g = G->n; g-- > 0;) {
        if (named[g >> 6] >> (g & 63u) & 1u) {
            const ground_key_t K = G->K[g];
            (void)ground_key_number(G->at, GROUND_GROUP_BITS, G->K, g, GROUND_GROUPS, &K);
            continue;
        }
        G->names[g][0] = G->names[g][1] = 0u;
        G->idle[G->nidle++] = (uint16_t)g;
        G->nowed -= (uint32_t)(G->owed[g >> 6] >> (g & 63u) & 1u);
        G->owed[g >> 6] &= ~(1ull << (g & 63u));
    }
    return given;
}

void ground_judge_free(ground_judge_t* J) {
    if (!J) return;
    free(J->F); free(J->grp);
    free(J);
}

/** @brief Take the first record at or past a place out of a set, else the lowest.
 * @param set A bit per record.
 * @param from The place.
 * @return The record, or -1 when the set is empty. */
static int judge_take(uint64_t set[2], uint32_t from) {
    const uint32_t w = from >> 6 & 1u;
    const uint64_t past = ~0ull << (from & 63u);
    const uint64_t in[3] = { set[w] & past, set[w ^ 1u], set[w] & ~past };
    for (uint32_t k = 0; k < 3u; k++) {
        if (!in[k]) continue;
        const uint32_t r = (w ^ (k & 1u)) * 64u + (uint32_t)__builtin_ctzll(in[k]);
        set[r >> 6] &= ~(1ull << (r & 63u));
        return (int)r;
    }
    return -1;
}

void ground_judge_scene(ground_judge_t* J, uint32_t nrec) {
    memset(J->seen, 0, sizeof J->seen);
    memset(J->moves, 0, sizeof J->moves);
    memset(J->closed, 0, sizeof J->closed);
    J->nrec = nrec < GROUND_RECS ? nrec : GROUND_RECS;
    J->phase = GROUND_JUDGE_LIST;
    J->at = J->n = J->again = 0;
    J->turn = 0u;
    memset(J->unread, 0, sizeof J->unread);
    memset(J->look, 0, sizeof J->look);
    for (uint32_t r = 0; r < J->nrec; r++) J->unread[r >> 6] |= 1ull << (r & 63u);
    J->first = JUDGE_FIRST_SLICES;
}

int ground_judge_list(ground_judge_t* J, int n) {
    if ((size_t)n > J->cap) {
        free(J->F); free(J->grp);
        J->F = malloc((size_t)n * sizeof *J->F);
        J->grp = malloc((size_t)n * sizeof *J->grp);
        J->cap = J->F && J->grp ? (size_t)n : 0u;
    }
    J->n = (size_t)n <= J->cap ? n : 0;
    J->phase = J->n != n ? GROUND_JUDGE_DONE : J->unread[0] | J->unread[1] ? GROUND_JUDGE_READ : GROUND_JUDGE_LINK;
    J->at = 0;
    if (J->n && J->F && J->grp) {
        memset(J->F, 0, (size_t)J->n * sizeof *J->F);
        memset(J->grp, 0, (size_t)J->n * sizeof *J->grp);
    }
    return J->n == n;
}

/** @brief Go back to an earlier phase, or to the start of the one the judge is in.
 * @param J The judge.
 * @param phase The phase; a judge before it stays where it is. */
static void judge_back(ground_judge_t* J, int phase) {
    if (J->phase < phase || !J->n) return;
    J->phase = phase;
    J->at = 0;
}

/** @brief Count a record's change and close it at the last one it is allowed.
 * @param J The judge.
 * @param rec The record, not closed.
 * @param scrolls Whether it scrolls.
 * @return Whether it is closed now. */
static int judge_count(ground_judge_t* J, uint32_t rec, int scrolls) {
    J->closed[rec] = ++J->moves[rec] >= JUDGE_MOVES || scrolls;
    return J->closed[rec];
}

void ground_judge_moved(ground_judge_t* J, uint32_t rec, int scrolls) {
    if (J->closed[rec]) return;
    J->seen[rec] = 0u;   /* the colours at the new place are no second change */
    const int shut = judge_count(J, rec, scrolls);
    J->look[rec >> 6] &= ~(1ull << (rec & 63u));
    if (!shut) J->unread[rec >> 6] |= 1ull << (rec & 63u);
    judge_back(J, shut ? GROUND_JUDGE_LINK : GROUND_JUDGE_READ);
}

void ground_judge_written(ground_judge_t* J, uint32_t rec) {
    const uint64_t bit = 1ull << (rec & 63u);
    if (!J->closed[rec] && !(J->unread[rec >> 6] & bit)) J->look[rec >> 6] |= bit;
}

/** @brief Read a record's edge texels and hash them.
 * @param rec The record.
 * @param read Reads them.
 * @param ctx Passed to read.
 * @param w Receives them, 0 throughout for a record whose texels name no such edge.
 * @param ok Receives whether they name one.
 * @return The hash, never 0. */
static uint64_t judge_texels(uint32_t rec, ground_read_fn read, void* ctx, uint16_t w[4][2][GROUND_SIDE_TEXELS], int* ok) {
    enum { SIZE = 4 * 2 * GROUND_SIDE_TEXELS * (int)sizeof(uint16_t) };
    uint64_t h = 1469598103934665603ull, v;
    *ok = read(ctx, rec, w);
    if (!*ok) memset(w, 0, SIZE);
    for (int at = 0; at < SIZE; at += (int)sizeof v) {
        memcpy(&v, (const char*)w + at, sizeof v);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    return h | 1u;
}

/** @brief Read one record's edges, unless it is closed or they are what they were.
 * @param J The judge.
 * @param rec The record.
 * @param read Reads them.
 * @param ctx Passed to read.
 * @return 1 when its colours changed since they were read last, -1 at the first reading, else 0. */
static int judge_read(ground_judge_t* J, uint32_t rec, ground_read_fn read, void* ctx) {
    uint16_t w[4][2][GROUND_SIDE_TEXELS];
    const uint64_t last = J->seen[rec];
    int ok;
    J->work += JUDGE_COST_LINK;
    if (J->closed[rec]) return 0;
    const uint64_t h = judge_texels(rec, read, ctx, w, &ok);
    if (ok) J->work += JUDGE_COST_REC;
    if (h == last) return 0;
    J->seen[rec] = h;
    if (last) (void)judge_count(J, rec, 0);
    for (int e = 0; e < 4; e++) ground_side_make((const uint16_t (*)[GROUND_SIDE_TEXELS])w[e], &J->S.side[rec * 4u + (uint32_t)e]);
    return last ? 1 : -1;
}
_Static_assert(sizeof(uint16_t[4][2][GROUND_SIDE_TEXELS]) % sizeof(uint64_t) == 0, "a record's edge texels are whole 8-byte words");

/** @brief Whether the slice goes on.
 * @param J The judge.
 * @param large Whether it ends by its work alone.
 * @param done The items of its phase done.
 * @param most The most of them in a small slice.
 * @return 1 while it does. */
static int judge_room(const ground_judge_t* J, int large, int done, int most) { return large ? J->work < JUDGE_FIRST_WORK : done < most; }

/** @brief Read a slice of the records still to be read, then link.
 * @param J The judge.
 * @param large Whether the slice ends by its work alone.
 * @param read Reads a record's edges.
 * @param ctx Passed to read.
 * @return The records taken anew. */
static int judge_read_slice(ground_judge_t* J, int large, ground_read_fn read, void* ctx) {
    int made = 0;
    for (int k = 0, r; judge_room(J, large, k, JUDGE_READ_RECS) && (r = judge_take(J->unread, 0u)) >= 0; k++) made += judge_read(J, (uint32_t)r, read, ctx) != 0;
    if (made) memset(J->S.known, 0, sizeof J->S.known);
    if (!(J->unread[0] | J->unread[1])) { J->phase = GROUND_JUDGE_LINK; J->at = 0; }
    return made;
}

/** @brief Look at the next records whose texels were written; once one's colours changed the others are read too, and the quads linked again.
 *
 * The records take turns, so one written at every tick to the texels it had
 * keeps no other from being looked at.
 * @param J The judge.
 * @param read Reads a record's edges.
 * @param ctx Passed to read.
 * @return The records taken anew. */
static int judge_look_again(ground_judge_t* J, ground_read_fn read, void* ctx) {
    int made = 0;
    for (int k = 0, r; k < JUDGE_LOOK_RECS && (r = judge_take(J->look, J->turn)) >= 0; k++) {
        made += judge_read(J, (uint32_t)r, read, ctx) != 0;
        J->turn = (uint32_t)r + 1u;
    }
    if (!made) return 0;
    memset(J->S.known, 0, sizeof J->S.known);
    for (int k = 0; k < 2; k++) { J->unread[k] |= J->look[k]; J->look[k] = 0u; }
    judge_back(J, J->unread[0] | J->unread[1] ? GROUND_JUDGE_READ : GROUND_JUDGE_LINK);
    return made;
}

/** @brief Find the next quads' partners, then key.
 * @param J The judge.
 * @param large Whether the slice ends by its work alone. */
static void judge_link_slice(ground_judge_t* J, int large) {
    for (int k = 0; judge_room(J, large, k, JUDGE_LINK_FACES) && J->at < J->n; k++, J->at++) {
        ground_face_links(&J->S, J->closed, J->F, J->at);
        J->work += JUDGE_COST_LINK;
    }
    if (J->at >= J->n) { J->phase = GROUND_JUDGE_KEY; J->at = 0; }
}

/** @brief Name what the next quads read, until the slice is full.
 * @param J The judge.
 * @param large Whether the slice ends by its work alone.
 * @param G The groups. */
static void judge_key_slice(ground_judge_t* J, int large, ground_groups_t* G) {
    const uint32_t had = G->nowed;
    for (int k = 0; judge_room(J, large, k, JUDGE_KEY_FACES) && J->at < J->n && (large || G->nowed - had < JUDGE_KEY_GROUPS); k++, J->at++) {
        ground_key_t K;
        const ground_face_t* A = &J->F[J->at];
        J->grp[J->at] = 0u;
        J->work += JUDGE_COST_KEY;
        if (!(A->link[0] | A->link[1] | A->link[2] | A->link[3])) continue;
        ground_face_key(J->F, J->at, &K);
        const uint32_t owed = G->nowed, g = ground_group(G, &K);
        J->work += (G->nowed - owed) * JUDGE_COST_GROUP;
        if (g < GROUND_GROUPS) J->grp[J->at] = (uint16_t)g;
    }
    if (J->at >= J->n) J->phase = GROUND_JUDGE_FLIP;
}

/** @brief Do a slice of the phase the judge is in.
 * @param J The judge.
 * @param large Whether the slice ends by its work alone.
 * @param G The groups.
 * @param read Reads a record's edges.
 * @param ctx Passed to read.
 * @return The records taken anew. */
static int judge_slice(ground_judge_t* J, int large, ground_groups_t* G, ground_read_fn read, void* ctx) {
    switch (J->phase) {
    case GROUND_JUDGE_READ: return judge_read_slice(J, large, read, ctx);
    case GROUND_JUDGE_LINK: judge_link_slice(J, large); return 0;
    case GROUND_JUDGE_KEY: judge_key_slice(J, large, G); return 0;
    case GROUND_JUDGE_DONE: return judge_look_again(J, read, ctx);
    default: return 0;
    }
}

/** @brief Whether the judge is in a phase that ground_judge_step goes on with.
 * @param J The judge.
 * @return 1 while it reads, links or keys. */
static int judge_busy(const ground_judge_t* J) { return J->phase >= GROUND_JUDGE_READ && J->phase <= GROUND_JUDGE_KEY; }

int ground_judge_step(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx) {
    int made = 0;
    J->work = 0u;
    J->again = 0;
    if (!J->first || !judge_busy(J)) return judge_slice(J, 0, G, read, ctx);
    while (judge_busy(J) && J->work < JUDGE_FIRST_WORK) made += judge_slice(J, 1, G, read, ctx);
    J->first = judge_busy(J) ? J->first - 1u : 0u;
    return made;
}

void ground_judge_rest(ground_judge_t* J, ground_groups_t* G) {
    if (J->first) return;
    while ((J->phase == GROUND_JUDGE_LINK || J->phase == GROUND_JUDGE_KEY) && G->nowed < JUDGE_REST_GROUPS) (void)judge_slice(J, 0, G, NULL, NULL);
}

void ground_judge_listed(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx) {
    if (J->phase == GROUND_JUDGE_LINK) ground_judge_rest(J, G);
    if (J->again && judge_busy(J)) (void)ground_judge_step(J, G, read, ctx);
    J->again = 1;
}

void ground_judge_finish(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx) {
    while (judge_busy(J)) {
        J->work = 0u;
        (void)judge_slice(J, 1, G, read, ctx);
    }
    J->first = 0u;
}

int ground_judge_missed(const ground_judge_t* J, ground_read_fn read, void* ctx) {
    uint16_t w[4][2][GROUND_SIDE_TEXELS];
    int missed = 0, ok;
    for (uint32_t r = 0; r < J->nrec; r++) {
        if (J->closed[r] || ((J->unread[r >> 6] | J->look[r >> 6]) >> (r & 63u) & 1u)) continue;
        missed += judge_texels(r, read, ctx, w, &ok) != J->seen[r];
    }
    return missed;
}
