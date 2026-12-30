/* ground_src.c - the neighbour table's source blocks; see ground_src.h. */
#include "ground_src.h"

#include <string.h>

/* The texel a tap reads, as an affine map of its block-relative texel l: m l
 * + t, relative to the block's first texel. m holds units, one per row and
 * column at most; a column of zeros is an axis the tap is clamped on. */
typedef struct {
    int m[2][2], t[2];
} src_map_t;

/** @brief Pack word x of a source word (OPTC_NBR_SRC_WORDS): on a clamped axis the consumer holds the tap at the texel next to the side, -1 or 31, which the offset takes out.
 * @param M The map.
 * @param s The U and V side the tap lies past: -1 min, 1 max, 0 none.
 * @param dep The depth class xor the face's.
 * @return The word. */
static uint32_t src_pack(const src_map_t* M, const int s[2], uint32_t dep) {
    const int swap = (M->m[0][1] | M->m[1][0]) != 0;
    uint32_t w = dep << 25 | (uint32_t)swap << 27, off[2];
    for (int a = 0; a < 2; a++) {
        const int in = swap ? 1 - a : a, step = M->m[a][in];
        off[a] = (uint32_t)(M->t[a] - (step ? 0 : s[in] < 0 ? -1 : 31));
        w |= (uint32_t)(step < 0) << (28 + a) | (uint32_t)(step == 0) << (30 + in);
    }
    return w | (off[0] & 0x3FFFu) | (off[1] & 0x7FFu) << 14;
}

/** @brief The map of a tap that stays in the face's own tile: an axis past a side that continues the tile wraps by 31, beside it the other is clamped to the drawn texels (0 to 30), and with neither both are clamped to the art's 32.
 * @param s The sides the tap lies past.
 * @param on Whether the side of each axis continues the tile.
 * @param M Receives the map. */
static void map_tile(const int s[2], const int on[2], src_map_t* M) {
    memset(M, 0, sizeof *M);
    for (int a = 0; a < 2; a++) {
        const int held = s[a] && !on[a];
        M->m[a][a] = !held;
        M->t[a] = on[a] ? -31 * s[a] : held && s[a] > 0 ? 31 - (on[0] | on[1]) : 0;
    }
}

/** @brief The map of a tap into the quadrant across: into its own quadrant's frame, 31 back along each axis that resolved, and out by the other quadrant's corners.
 *
 * In a quadrant's frame texel (j, k) runs 0 to 30 along TL->TR and TL->BL.
 * An axis that crosses and does not resolve is clamped to those texels.
 * @param A The tap's quadrant.
 * @param B The quadrant across.
 * @param out The crossing along TL->TR and TL->BL: -1, 0 or 1.
 * @param c The part of it that resolved (src_across).
 * @param M Receives the map. */
static void map_quad(const ground_quad_t* A, const ground_quad_t* B, const int out[2], const int c[2], src_map_t* M) {
    memset(M, 0, sizeof *M);
    for (int a = 0; a < 2; a++) M->t[a] = B->at[a] - A->at[a] + (B->ex[a] + B->ey[a] < 0 ? 30 : 0);
    for (int i = 0; i < 2; i++) {
        const int* from = i ? A->ey : A->ex; const int* to = i ? B->ey : B->ex;
        const int held = out[i] && !c[i];
        const int g = held ? (out[i] > 0 ? 30 : 0) : (from[0] + from[1] < 0 ? 30 : 0) - 31 * c[i];
        for (int a = 0; a < 2; a++) {
            M->t[a] += to[a] * g;
            for (int in = 0; !held && in < 2; in++) M->m[a][in] += to[a] * from[in];
        }
    }
}

/** @brief Return the tile a tap past a quadrant's side lies in, and undo the crossing of an edge that joins none.
 *
 * An axis that leaves the face takes the tile across that edge. When both do,
 * the tile is the one past the corner; where the key names none, the
 * crossing along TL->TR alone is kept.
 * @param K The group's key.
 * @param q The quadrant.
 * @param c The crossing along TL->TR and TL->BL, -1, 0 or 1 each; an axis that does not resolve becomes 0.
 * @return The tile (GROUND_LINK), the record's own where the tap stays on the face, 0 where neither axis resolves. */
static uint16_t src_tile(const ground_key_t* K, int q, int c[2]) {
    /* Per axis and way out, the edge; per horizontal and vertical way out, the corner. */
    static const uint8_t edge[2][2] = { { 3, 1 }, { 0, 2 } }, corner[2][2] = { { 0, 3 }, { 1, 2 } };
    const int at[2] = { (q & 1) + c[0], (q >> 1) + c[1] };
    uint16_t past[2] = { 0u, 0u };
    int left = 0;
    for (int a = 0; a < 2; a++) {
        if (at[a] >= 0 && at[a] <= 1) continue;
        past[a] = K->side[edge[a][at[a] > 0]];
        if (past[a]) left++;
        else c[a] = 0;
    }
    if (left == 2) {
        const uint16_t d = K->past[corner[at[0] > 0][at[1] > 0]];
        if (d) return d;
        c[1] = 0;
        return past[0];
    }
    if (!c[0] && !c[1]) return 0u;
    return left ? past[0] | past[1] : GROUND_LINK(K->rec, 0u);
}

/** @brief Find the quadrant a tap past a quadrant's side reads, in the reading face's frame.
 *
 * A crossing inside the face always resolves, one over a face edge where the
 * group's key names a tile; of two crossings one may resolve alone. A
 * scrolled quadrant resolves along its TL->TR axis alone, where that axis
 * runs along U, into a quadrant of the same TL->BL step. The consumer reads
 * every tap as the face's own kind, so a tile of another record joins none
 * where one of the two is direct colour and the other is not.
 * @param S What the block is made from.
 * @param q The quadrant.
 * @param c The crossing along TL->TR and TL->BL, -1, 0 or 1 each; an axis that does not resolve becomes 0.
 * @param B Receives the quadrant, its steps those along the reading face's axes.
 * @return 1, or 0 where the art bound applies. */
static int src_across(const ground_src_from_t* S, int q, int c[2], ground_quad_t* B) {
    const ground_quad_t* A = &S->rec[S->K->rec][q];
    if (S->scr && A->ex[1]) return 0;
    const uint16_t tile = src_tile(S->K, q, c);
    if (!tile) return 0;
    const int place = ((q & 1) ^ (c[0] & 1)) | ((q >> 1) ^ (c[1] & 1)) << 1;
    const uint32_t turn = GROUND_LINK_TURN(tile);
    const ground_quad_t* T = &S->rec[GROUND_LINK_REC(tile)][ground_turn_quadrant(turn, place)];
    if (!T->ok) return 0;
    *B = *T;
    if (tile != GROUND_LINK(S->K->rec, 0u)) {
        static const int unit[2][2] = { { 1, 0 }, { 0, 1 } };
        int along[2][2];
        if ((T->bp == 2u) != (A->bp == 2u)) return 0;
        for (int i = 0; i < 2; i++) ground_turn_dir(turn, unit[i], along[i]);
        for (int a = 0; a < 2; a++) {
            B->ex[a] = along[0][0] * T->ex[a] + along[0][1] * T->ey[a];
            B->ey[a] = along[1][0] * T->ex[a] + along[1][1] * T->ey[a];
        }
    }
    return !S->scr || (B->ey[0] == A->ey[0] && B->ey[1] == A->ey[1] && !(B->lo[1] & 31));
}

/** @brief The source word of the taps past one side or corner of a quadrant: the resolve of terrain_shade.glsl op_tap_resolve, made once.
 * @param S What the block is made from, the quadrant valid.
 * @param q The quadrant.
 * @param s The U and V side the tap lies past: -1 min, 1 max, 0 none.
 * @param w Receives the two words. */
static void src_word(const ground_src_from_t* S, int q, const int s[2], uint32_t w[2]) {
    const ground_quad_t* A = &S->rec[S->K->rec][q];
    const int out[2] = { A->ex[0] * s[0] + A->ex[1] * s[1], A->ey[0] * s[0] + A->ey[1] * s[1] }, none[2] = { 0, 0 };
    int c[2] = { out[0], out[1] };
    ground_quad_t B;
    src_map_t M;
    const int in = src_across(S, q, c, &B);
    if (in) map_quad(A, &B, out, c, &M);
    else map_tile(s, none, &M);
    w[0] = src_pack(&M, s, in ? B.bp ^ A->bp : 0u);
    w[1] = in ? (B.clut - A->clut) & 0xFFFFu : 0u;
}

/** @brief The sides the taps of word k of a source block lie past: k + 1 is the U side plus 3 times the V side, each 0 none, 1 min, 2 max.
 * @param k The word.
 * @param d Receives the U and the V side: -1 min, 1 max, 0 none. */
static void src_sides(int k, int d[2]) {
    const int side[2] = { (k + 1) % 3, (k + 1) / 3 };
    for (int a = 0; a < 2; a++) d[a] = (side[a] == 2) - (side[a] == 1);
}

void ground_src_block(const ground_src_from_t* S, int q, uint32_t* w) {
    const ground_quad_t* A = &S->rec[S->K->rec][q];
    memset(w, 0, OPTC_NBR_SRC_WORDS * sizeof(uint32_t));
    if (!A->ok || ((A->lo[0] | A->lo[1]) & 31)) return;
    for (int k = 0; k < (S->scr ? 2 : 8); k++) {
        int d[2];
        src_sides(k, d);
        src_word(S, q, d, &w[2 * k]);
    }
    const uint32_t id = OPTC_NBR_SRC_ID(A->mat, (uint32_t)A->lo[0] >> 5 | (uint32_t)A->lo[1] >> 5 << 3, S->scr);
    w[1] |= id << 16;
    w[3] |= id & 0xFFFF0000u;
}

void ground_src_flat(uint32_t* w) {
    memset(w, 0, OPTC_NBR_SRC_FLAT * OPTC_NBR_SRC_WORDS * sizeof(uint32_t));
    for (uint32_t n = 1; n < OPTC_NBR_SRC_FLAT; n++)
        for (int k = 0; k < 8; k++) {
            src_map_t M;
            int d[2], on[2];
            src_sides(k, d);
            for (int a = 0; a < 2; a++) on[a] = d[a] ? (int)(n >> (2 * a + (d[a] > 0)) & 1u) : 0;
            map_tile(d, on, &M);
            w[n * OPTC_NBR_SRC_WORDS + (uint32_t)k * 2u] = src_pack(&M, d, 0u);
        }
}
