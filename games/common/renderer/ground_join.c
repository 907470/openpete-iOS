/* ground_join.c - which ground tiles a texel filter reads across; see
 * ground_join.h. */
#include "ground_join.h"

#include <math.h>
#include <string.h>

/* The linear light of a 5-bit channel widened to 8 bits (c << 3 | c >> 2), sRGB. */
static const float k_linear[32] = {
    0.0f, 0.00242821587f, 0.0051815167f, 0.0091340587f, 0.0152085144f, 0.0221738848f, 0.0307134437f, 0.0409151969f,
    0.0544802764f, 0.0684781698f, 0.0843762115f, 0.102241733f, 0.124771818f, 0.147027266f, 0.171441101f, 0.19806932f,
    0.230740049f, 0.262250658f, 0.296138271f, 0.332451536f, 0.376262123f, 0.417885071f, 0.462077f, 0.508881321f,
    0.564711506f, 0.617206562f, 0.672443157f, 0.73046074f, 0.799102738f, 0.863157213f, 0.930110858f, 1.0f
};

/** @brief Add the CIE Lab colour (D65) of a colour word to a sum.
 * @param w The word, 5 bits a channel, red lowest.
 * @param sum The sum. */
static void lab_add(uint16_t w, float sum[3]) {
    const float r = k_linear[w & 31u], g = k_linear[w >> 5 & 31u], b = k_linear[w >> 10 & 31u];
    float f[3] = { (.4124f * r + .3576f * g + .1805f * b) / .9505f, .2126f * r + .7152f * g + .0722f * b,
                   (.0193f * r + .1192f * g + .9505f * b) / 1.089f };
    for (int k = 0; k < 3; k++) f[k] = f[k] > .008856f ? cbrtf(f[k]) : 7.787f * f[k] + 16.f / 116.f;
    sum[0] += 116.f * f[1] - 16.f;
    sum[1] += 500.f * (f[0] - f[1]);
    sum[2] += 200.f * (f[1] - f[2]);
}

/** @brief Make the mean colour of one run of an edge.
 * @param lab The edge's texels, the drawn ones of both rows summed.
 * @param n How many were drawn at each.
 * @param d The direction the edge is read in.
 * @param at The run's first texel from the end that direction starts at.
 * @param len Its texels.
 * @param mean Receives the colour, 0 where nothing is drawn.
 * @return Whether anything is. */
static int side_run(const float lab[GROUND_SIDE_TEXELS][3], const uint8_t n[GROUND_SIDE_TEXELS], int d, int at, int len, float mean[3]) {
    int count = 0;
    for (int t = at; t < at + len; t++) {
        const int i = d ? GROUND_SIDE_TEXELS - 1 - t : t;
        count += n[i];
        for (int c = 0; c < 3; c++) mean[c] += lab[i][c];
    }
    for (int c = 0; c < 3 && count; c++) mean[c] /= (float)count;
    return count != 0;
}

void ground_side_make(const uint16_t w[2][GROUND_SIDE_TEXELS], ground_side_t* S) {
    float lab[GROUND_SIDE_TEXELS][3];
    uint8_t n[GROUND_SIDE_TEXELS];
    memset(lab, 0, sizeof lab);
    memset(S, 0, sizeof *S);
    for (int i = 0; i < GROUND_SIDE_TEXELS; i++) {
        n[i] = (uint8_t)((w[0][i] != 0u) + (w[1][i] != 0u));
        for (int r = 0; r < 2; r++)
            if (w[r][i]) lab_add(w[r][i], lab[i]);
        if (!w[0][i]) continue;
        S->opaque[0] |= 1ull << i;
        S->opaque[1] |= 1ull << (GROUND_SIDE_TEXELS - 1 - i);
    }
    /* Six runs of eight texels, then two of seven, from the end each direction starts at. */
    for (int d = 0; d < 2; d++)
        for (int k = 0, at = 0; k < GROUND_SIDE_RUNS; k++) {
            const int len = k < 6 ? 8 : 7;
            S->runs[d] |= (uint8_t)(side_run((const float (*)[3])lab, n, d, at, len, S->lab[d][k]) << k);
            at += len;
        }
}

int ground_side_joins(const ground_side_t* a, const ground_side_t* b, int turned, float* e) {
    const int d = turned != 0;
    const uint32_t both = a->runs[0] & b->runs[d];
    float sum = 0.f;
    const int samples = __builtin_popcountll(a->opaque[0] & b->opaque[d]);
    int runs = 0;
    for (int k = 0; k < GROUND_SIDE_RUNS; k++) {
        if (!(both >> k & 1u)) continue;
        for (int c = 0; c < 3; c++) {
            const float s = a->lab[0][k][c] - b->lab[d][k][c];
            sum += s * s;
        }
        runs++;
    }
    const float rms = runs ? sqrtf(sum / (float)runs) : 0.f;
    if (e) *e = rms;
    return runs && samples >= GROUND_JOIN_OPAQUE && rms <= GROUND_JOIN_LIMIT;
}

void ground_turn_dir(uint32_t turn, const int v[2], int out[2]) {
    const int x = v[turn & 1u], y = v[~turn & 1u];
    out[0] = turn & 2u ? -x : x;
    out[1] = turn & 4u ? -y : y;
}

/** @brief The turn whose images of the x and the y direction are given.
 * @param x The image of (1, 0).
 * @param y The image of (0, 1).
 * @return The turn. */
static uint32_t turn_of(const int x[2], const int y[2]) {
    const uint32_t swap = x[0] == 0;
    return swap | (uint32_t)(x[0] + y[0] < 0) << 1 | (uint32_t)(x[1] + y[1] < 0) << 2;
}

uint32_t ground_turn_over(int ea, int eb, int turned) {
    /* An edge's direction; the way out of the quad across it is the direction of the edge before it. */
    static const int8_t dir[4][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
    const int8_t *along = dir[eb], *in = dir[(eb + 1) & 3];
    const int8_t *a = dir[ea], *out = dir[(ea + 3) & 3];
    int m[2][2];   /* the images of A's x and y: along maps to along, or against it, and out to in */
    for (int v = 0; v < 2; v++)
        for (int c = 0; c < 2; c++) m[v][c] = a[v] * (turned ? -along[c] : along[c]) + out[v] * in[c];
    return turn_of(m[0], m[1]);
}

uint32_t ground_turn_then(uint32_t first, uint32_t then) {
    static const int unit[2][2] = { { 1, 0 }, { 0, 1 } };
    int m[2][2];
    for (int v = 0; v < 2; v++) {
        int mid[2];
        ground_turn_dir(first, unit[v], mid);
        ground_turn_dir(then, mid, m[v]);
    }
    return turn_of(m[0], m[1]);
}

int ground_turn_quadrant(uint32_t turn, int q) {
    const int v[2] = { (q & 1) * 2 - 1, (q >> 1) * 2 - 1 };
    int out[2];
    ground_turn_dir(turn, v, out);
    return (out[0] > 0) | (out[1] > 0) << 1;
}

/** @brief Whether the art goes on between two records' edges, asked of the kept answers first.
 * @param S The edges.
 * @param a One side.
 * @param b The other.
 * @param turned Whether the two tiles run the edge in opposite directions.
 * @return 1 when it does. */
static int sides_join(ground_sides_t* S, uint32_t a, uint32_t b, uint32_t turned) {
    const uint32_t lo = a < b ? a : b, hi = a < b ? b : a, at = turned << 18 | lo << 9 | hi, bit = 1u << (at & 31u);
    if (!(S->known[at >> 5] & bit)) {
        S->known[at >> 5] |= bit;
        S->joins[at >> 5] &= ~bit;
        if (ground_side_joins(&S->side[lo], &S->side[hi], (int)turned, NULL)) S->joins[at >> 5] |= bit;
    }
    return (S->joins[at >> 5] & bit) != 0u;
}

void ground_face_links(ground_sides_t* S, const uint8_t* closed, ground_face_t* F, int f) {
    ground_face_t* A = &F[f];
    for (int e = 0; e < 4; e++) {
        A->link[e] = 0u;
        if (A->plain >> e & 1u) { A->link[e] = GROUND_LINK(A->rec, 0u); continue; }
        if (!A->to[e]) continue;
        const uint32_t t = A->to[e] - 1u, eb = t >> 1 & 3u;
        const uint32_t rec = F[t >> 3].rec;
        if (closed[A->rec] || closed[rec]) continue;
        if (sides_join(S, A->rec * 4u + (uint32_t)e, rec * 4u + eb, t & 1u))
            A->link[e] = GROUND_LINK(rec, ground_turn_over(e, (int)eb, (int)(t & 1u)));
    }
}

/** @brief Go round a quad's corner over one of its edges: across the edge, and across the next edge of the quad there that meets the corner.
 * @param F The quads.
 * @param f The quad.
 * @param e The edge, which joins.
 * @param end Whether the corner is the edge's end, else its start.
 * @param turn Receives the turn from f to the quad reached.
 * @return The quad's number plus 1, or 0 where the second edge joins none. */
static uint32_t round_corner(const ground_face_t* F, int f, int e, int end, uint32_t* turn) {
    const uint32_t t = F[f].to[e] - 1u, eb = t >> 1 & 3u;
    const ground_face_t* B = &F[t >> 3];
    const int at_end = (int)(t & 1u) != end;              /* the corner is the end of B's edge */
    const uint32_t next = (eb + (at_end ? 1u : 3u)) & 3u;  /* B's other edge at the corner */
    if (!B->link[next] || !B->to[next]) return 0u;
    *turn = ground_turn_then(GROUND_LINK_TURN(F[f].link[e]), GROUND_LINK_TURN(B->link[next]));
    return ((B->to[next] - 1u) >> 3) + 1u;
}

void ground_face_key(const ground_face_t* F, int f, ground_key_t* K) {
    const ground_face_t* A = &F[f];
    K->rec = A->rec;
    for (int c = 0; c < 4; c++) {
        const int before = (c + 3) & 3;
        const uint16_t self = GROUND_LINK(A->rec, 0u);
        K->side[c] = A->link[c];
        K->past[c] = 0u;
        if (!A->link[c] || !A->link[before]) continue;
        uint32_t t[2] = { 0u, 0u };
        const uint32_t d = A->to[c] ? round_corner(F, f, c, 0, &t[0]) : 0u;
        if (d && A->to[before] && round_corner(F, f, before, 1, &t[1]) == d && t[0] == t[1])
            K->past[c] = GROUND_LINK(F[d - 1u].rec, t[0]);
        else if (A->link[c] == self && A->link[before] == self)
            K->past[c] = self;
    }
}

uint32_t ground_key_number(uint32_t* at, uint32_t bits, ground_key_t* K, uint32_t next, uint32_t cap, const ground_key_t* key) {
    const uint32_t mask = (1u << bits) - 1u;
    uint64_t h = key->rec;
    for (int k = 0; k < 4; k++) h = (h ^ (key->side[k] | (uint64_t)key->past[k] << 16)) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
    uint32_t i = (uint32_t)(h >> 32) & mask;
    for (; at[i]; i = (i + 1u) & mask)
        if (memcmp(&K[at[i] - 1u], key, sizeof *key) == 0) return at[i] - 1u;
    if (next >= cap) return cap;
    K[next] = *key;
    at[i] = next + 1u;
    return next;
}
