/* ground_join_test.c - ground_join.c on made-up edges and quads: the counts and
 * the limit that decide a join, a turned edge, the turns between two frames, the
 * tile past a corner, and the numbering of keys. */
#include "renderer/ground_join.h"

#include <stdio.h>
#include <string.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "ground_join_test: line %d: %s\n", __LINE__, #c); s_bad++; } } while (0)

/** @brief Fill one edge with a colour word in its first n texels and another in the rest.
 * @param n The count.
 * @param a The first word.
 * @param b The other.
 * @return The edge. */
static ground_side_t side(int n, uint16_t a, uint16_t b) {
    uint16_t w[2][GROUND_SIDE_TEXELS];
    ground_side_t S;
    for (int i = 0; i < GROUND_SIDE_TEXELS; i++) w[0][i] = w[1][i] = i < n ? a : b;
    ground_side_make((const uint16_t (*)[GROUND_SIDE_TEXELS])w, &S);
    return S;
}

/** @brief Check the opaque count, both sides of the limit and a turned edge. */
static void rule(void) {
    enum { GREY = 0x4210, NEAR = 0x4631, FAR = 0x4A52 };   /* one and two steps of 31 lighter */
    float e, f;
    const ground_side_t few = side(30, GREY, 0), enough = side(31, GREY, 0), grey = side(62, GREY, GREY);
    CHECK(!ground_side_joins(&few, &grey, 0, &e) && e < .01f);
    CHECK(ground_side_joins(&enough, &grey, 0, &e) && e < .01f);
    const ground_side_t none = side(62, 0, 0);
    CHECK(!ground_side_joins(&none, &grey, 0, &e));
    /* Greys one and two steps of 31 lighter join, three steps do not. */
    const ground_side_t near = side(62, NEAR, NEAR), far = side(62, FAR, FAR), farther = side(62, 0x4E73, 0x4E73);
    CHECK(ground_side_joins(&grey, &near, 0, &e) && e > 2.f && e < 5.f);
    CHECK(ground_side_joins(&grey, &far, 0, &f) && f > e && f <= GROUND_JOIN_LIMIT);
    CHECK(!ground_side_joins(&grey, &farther, 0, &f) && f > GROUND_JOIN_LIMIT && f < 12.f);
    /* The same art read against its direction joins only when the pair says so. */
    const ground_side_t ab = side(24, 0x001F, 0x7C00), ba = side(38, 0x7C00, 0x001F);
    CHECK(ground_side_joins(&ab, &ba, 1, &e) && e < .01f);
    CHECK(!ground_side_joins(&ab, &ba, 0, &e));
}

/** @brief Check the turns: every pair of edges keeps the edge and leads inward, and turns compose. */
static void turns(void) {
    static const int dir[4][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
    CHECK(ground_turn_over(2, 0, 1) == 0u && ground_turn_over(1, 3, 1) == 0u);
    for (int k = 0; k < 32; k++) {
        const int a = k & 3, b = k >> 2 & 3, t = k >> 4, s = t ? -1 : 1;
        const uint32_t g = ground_turn_over(a, b, t);
        int v[2];
        ground_turn_dir(g, dir[a], v);
        CHECK(v[0] == s * dir[b][0] && v[1] == s * dir[b][1]);
        ground_turn_dir(g, dir[(a + 3) & 3], v);   /* out of a */
        CHECK(v[0] == dir[(b + 1) & 3][0] && v[1] == dir[(b + 1) & 3][1]);
        CHECK(ground_turn_then(g, ground_turn_over(b, a, t)) == 0u);
    }
    CHECK(ground_turn_quadrant(0u, 2) == 2 && ground_turn_quadrant(1u, 1) == 2 && ground_turn_quadrant(6u, 0) == 3);
}

/** @brief Check a corner four quads meet at, the same with one of them missing, and the numbering. */
static void corner(void) {
    /* 0 1 over 2 3, each its own record of one colour; the corner is quad 0's corner 2. */
    ground_face_t F[4];
    static ground_sides_t S;
    uint8_t closed[4] = { 0, 0, 0, 0 };
    memset(F, 0, sizeof F);
    for (int i = 0; i < 16; i++) S.side[i] = side(62, 0x4210, 0x4210);
    for (int i = 0; i < 4; i++) F[i].rec = (uint8_t)i;
    F[0].to[1] = GROUND_TO(1, 3, 1); F[1].to[3] = GROUND_TO(0, 1, 1);
    F[2].to[1] = GROUND_TO(3, 3, 1); F[3].to[3] = GROUND_TO(2, 1, 1);
    F[0].to[2] = GROUND_TO(2, 0, 1); F[2].to[0] = GROUND_TO(0, 2, 1);
    F[1].to[2] = GROUND_TO(3, 0, 1); F[3].to[0] = GROUND_TO(1, 2, 1);
    ground_key_t K[3], key, open;
    for (int i = 0; i < 4; i++) ground_face_links(&S, closed, F, i);
    ground_face_key(F, 0, &key);
    CHECK(key.side[1] == GROUND_LINK(1, 0) && key.side[2] == GROUND_LINK(2, 0) && !key.side[0] && !key.side[3]);
    CHECK(key.past[2] == GROUND_LINK(3, 0) && !key.past[0] && !key.past[1] && !key.past[3]);
    closed[3] = 1;                                   /* the tile past the corner joins none */
    for (int i = 0; i < 4; i++) ground_face_links(&S, closed, F, i);
    ground_face_key(F, 0, &open);
    CHECK(open.side[1] == key.side[1] && open.side[2] == key.side[2] && !open.past[2]);
    F[0].plain = 6u;                                 /* both edges continue the record itself */
    ground_face_links(&S, closed, F, 0);
    ground_face_key(F, 0, &open);
    CHECK(open.past[2] == GROUND_LINK(0, 0));
    /* An answer stands until the caller, who wrote a side, clears it. */
    F[0].plain = 0u;
    S.side[1 * 4 + 3] = side(62, 0x001F, 0x001F);
    ground_face_links(&S, closed, F, 0);
    CHECK(F[0].link[1] == GROUND_LINK(1, 0));
    memset(S.known, 0, sizeof S.known);
    ground_face_links(&S, closed, F, 0);
    CHECK(!F[0].link[1] && F[0].link[2] == GROUND_LINK(2, 0));
    uint32_t at[8] = { 0 };
    CHECK(ground_key_number(at, 3, K, 0, 1, &key) == 0u && ground_key_number(at, 3, K, 1, 1, &open) == 1u);
    CHECK(ground_key_number(at, 3, K, 2, 3, &open) == 2u && ground_key_number(at, 3, K, 1, 3, &key) == 0u);
    CHECK(ground_key_number(at, 3, K, 1, 3, &open) == 2u);
}

/** @brief Run the checks.
 * @return 0 when all hold. */
int main(void) {
    rule();
    turns();
    corner();
    if (!s_bad) puts("ground_join_test: PASS");
    return s_bad != 0;
}
