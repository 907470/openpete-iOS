/* ground_judge_test.c - ground_judge.c on a made-up strip of quads: the phases a
 * scene goes through, the large slices it starts with, a record whose place or colours change once and twice, one
 * that scrolls, and the groups no quad names any more. */
#include "renderer/ground_judge.h"

#include <stdio.h>
#include <string.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "ground_judge_test: line %d: %s\n", __LINE__, #c); s_bad++; } } while (0)

enum { QUADS = 3000, RECS = 40, MANY = 100 };

/* What the made-up records hold: one colour each. */
static uint16_t s_colour[GROUND_RECS];

/** @brief Give a record's edges its one colour (ground_read_fn).
 * @param ctx A count, stepped a call.
 * @param rec The record.
 * @param w Receives the texels.
 * @return 1. */
static int read_flat(void* ctx, uint32_t rec, uint16_t w[4][2][GROUND_SIDE_TEXELS]) {
    ++*(int*)ctx;
    for (int i = 0; i < 4 * 2 * GROUND_SIDE_TEXELS; i++) w[i / 124][i / 62 & 1][i % 62] = s_colour[rec];
    return 1;
}

/** @brief List a strip of quads left to right, the records in turn.
 * @param J The judge.
 * @param next The phase that comes after. */
static void strip(ground_judge_t* J, int next) {
    CHECK(ground_judge_list(J, QUADS) && J->phase == next);
    for (int f = 0; f < QUADS; f++) {
        J->F[f].rec = (uint8_t)(f % RECS);
        if (f + 1 < QUADS) J->F[f].to[1] = GROUND_TO(f + 1, 3, 1);
        if (f) J->F[f].to[3] = GROUND_TO(f - 1, 1, 1);
    }
}

/** @brief Step a judge until its groups wait to be shown, and show them.
 * @param J The judge.
 * @param G The groups.
 * @param made Receives the records taken anew.
 * @return The slices. */
static int settle(ground_judge_t* J, ground_groups_t* G, int* made) {
    uint64_t named[GROUND_GROUPS / 64u] = { ~0ull >> (64 - RECS) };
    int n = 0, calls = 0;
    *made = 0;
    while (J->phase != GROUND_JUDGE_FLIP && n < 1000) {
        const uint32_t had = G->nowed;
        const int large = J->first != 0u, read = calls;
        *made += ground_judge_step(J, G, read_flat, &calls);
        CHECK(calls - read <= (large ? 43 : 16) && (large || G->nowed - had <= 256u));
        n++;
    }
    for (int f = 0; f < J->n; f++) named[J->grp[f] >> 6] |= 1ull << (J->grp[f] & 63u);
    (void)ground_groups_drop(G, named);
    J->phase = GROUND_JUDGE_DONE;
    return n;
}

/** @brief List pairs of quads, few pairs of the same two records.
 * @param J The judge, a scene of MANY records. */
static void pairs(ground_judge_t* J) {
    CHECK(ground_judge_list(J, QUADS));
    for (int f = 0; f < QUADS; f++) {
        J->F[f].rec = (uint8_t)((f / 2 + (f & 1) * (f / (2 * MANY))) % MANY);
        J->F[f].to[1] = GROUND_TO(f ^ 1, 3, 1);
        J->F[f].to[3] = GROUND_TO(f ^ 1, 1, 1);
    }
}

/** @brief A new scene's slices: each goes on over the phases to its count of work, no two runs differ, and small ones follow once the groups stand or 12 are spent.
 * @param G The groups. */
static void first_slices(ground_groups_t* G) {
    /* Records read, then the phase and the place in it a slice ends at. A record is 851 units of the 36,000,
     * a quad 1 to link and 2 to key, a new group 30: the third slice does 14 records, all 3,000 quads' links, and
     * keys 1,649 quads into 593 new groups. */
    static const int k_end[4][3] = {
        { 43, GROUND_JUDGE_READ, 0 }, { 43, GROUND_JUDGE_READ, 0 }, { 14, GROUND_JUDGE_KEY, 1649 }, { 0, GROUND_JUDGE_FLIP, QUADS } };
    static ground_judge_t J;
    for (int run = 0; run < 2; run++) {
        ground_groups_reset(G, MANY);
        ground_judge_scene(&J, MANY);
        pairs(&J);
        for (int n = 0; n < 4; n++) {
            int calls = 0;
            (void)ground_judge_step(&J, G, read_flat, &calls);
            CHECK(calls == k_end[n][0] && J.phase == k_end[n][1] && J.at == k_end[n][2]);
        }
    }
    /* Its groups stand: records that move are read again in small slices. */
    int calls = 0;
    J.phase = GROUND_JUDGE_DONE;
    for (uint32_t r = 7; r < 40; r++) ground_judge_moved(&J, r, 0);
    (void)ground_judge_step(&J, G, read_flat, &calls);
    CHECK(calls == 16);
    /* Quads listed again before the scene's groups stand: its large slices do them, none in that one build.
     * After them it does small ones, up to one past 512 groups. */
    ground_groups_reset(G, MANY);
    ground_judge_scene(&J, MANY);
    pairs(&J);
    for (int n = 0; n < 3; n++) (void)ground_judge_step(&J, G, read_flat, &calls);
    ground_groups_reset(G, MANY);
    pairs(&J);
    ground_judge_rest(&J, G);
    CHECK(J.first && J.phase == GROUND_JUDGE_LINK && J.at == 0);
    J.first = 0u;
    ground_judge_rest(&J, G);
    CHECK(J.phase == GROUND_JUDGE_KEY && G->nowed >= 512u && G->nowed < 512u + 256u);
    for (int n = 0; n < 3; n++) { G->nowed = 0u; ground_judge_rest(&J, G); }
    CHECK(J.phase == GROUND_JUDGE_FLIP);
    /* A scene whose records keep moving has 12 large slices, no more. */
    ground_judge_scene(&J, MANY);
    CHECK(ground_judge_list(&J, QUADS));
    for (int n = 0; n < 13; n++) {
        calls = 0;
        (void)ground_judge_step(&J, G, read_flat, &calls);
        CHECK(calls == (n < 12 ? 43 : 16));
        for (uint32_t r = 0; r < MANY; r++) { J.moves[r] = 0u; ground_judge_moved(&J, r, 0); }
    }
}

/** @brief A scene whose every build lists its quads anew has its joins all the same, and one judged to the end at once the same ones.
 *
 * The build that lists the quads of a new scene reads nothing; from the second
 * on such a build does a slice as well.
 * @param G The groups. */
static void whole_builds(ground_groups_t* G) {
    static ground_judge_t J, K;
    static uint16_t grp[QUADS];
    int calls = 0, n = 0;
    ground_groups_reset(G, MANY);
    ground_judge_scene(&J, MANY);
    for (; J.phase != GROUND_JUDGE_FLIP && n < 100; n++) {
        const int read = calls;
        pairs(&J);
        ground_judge_listed(&J, G, read_flat, &calls);
        CHECK(calls - read == (n == 0 ? 0 : n < 3 ? 43 : n == 3 ? 14 : 0));
        G->nowed = 0u;   /* the caller made the blocks */
    }
    CHECK(J.phase == GROUND_JUDGE_FLIP && n == 5 && calls == MANY);
    memcpy(grp, J.grp, sizeof grp);
    pairs(&J);           /* its joins stand again in the build that lists them */
    ground_judge_listed(&J, G, read_flat, &calls);
    CHECK(J.phase == GROUND_JUDGE_FLIP && calls == MANY && !memcmp(grp, J.grp, sizeof grp));
    ground_judge_scene(&K, MANY);
    pairs(&K);
    ground_judge_listed(&K, G, read_flat, &calls);
    CHECK(calls == MANY && K.phase == GROUND_JUDGE_READ);
    ground_judge_finish(&K, G, read_flat, &calls);
    CHECK(calls == 2 * MANY && K.phase == GROUND_JUDGE_FLIP && !K.first && !memcmp(grp, K.grp, sizeof grp));
}

/** @brief Records written at every tick to what they held do not keep another's new colour from being found.
 * @param G The groups. */
static void turns(ground_groups_t* G) {
    static ground_judge_t J;
    int made, calls = 0, n = 0;
    ground_groups_reset(G, RECS);
    ground_judge_scene(&J, RECS);
    strip(&J, GROUND_JUDGE_READ);
    settle(&J, G, &made);
    s_colour[30] ^= 0x0421;
    ground_judge_written(&J, 30);
    do {
        for (uint32_t r = 5; r < 9; r++) ground_judge_written(&J, r);
        made = ground_judge_step(&J, G, read_flat, &calls);
    } while (++n < 10 && !made);
    CHECK(n == 3 && made == 1 && calls == 6 && J.moves[30] == 1);
}

/** @brief A write marks a record that was read and can still join, until it is looked at, moves or the scene ends; a change found takes the other marks along.
 * @param G The groups. */
static void marks(ground_groups_t* G) {
    static ground_judge_t J;
    int made, calls = 0;
    ground_groups_reset(G, RECS);
    ground_judge_scene(&J, RECS);
    ground_judge_written(&J, 4);
    CHECK(!J.look[0] && J.unread[0] == (1ull << RECS) - 1u);
    strip(&J, GROUND_JUDGE_READ);
    settle(&J, G, &made);
    s_colour[1] ^= 0x0842;
    for (uint32_t r = 1; r < 5; r++) ground_judge_written(&J, r);
    CHECK(ground_judge_step(&J, G, read_flat, &calls) == 1 && calls == 2 && !J.look[0] && J.unread[0] == 3ull << 3);
    settle(&J, G, &made);
    ground_judge_written(&J, 6);
    ground_judge_moved(&J, 6, 0);
    CHECK(!J.look[0] && J.unread[0] == 1ull << 6);
    settle(&J, G, &made);
    ground_judge_moved(&J, 20, 1);
    ground_judge_written(&J, 20);
    s_colour[20] ^= 0x0842;
    CHECK(!J.look[0] && !ground_judge_missed(&J, read_flat, &calls));
    ground_judge_written(&J, 7);
    ground_judge_scene(&J, RECS);
    CHECK(!J.look[0]);
}

/** @brief The record a quad's group reads across an edge, with its turn.
 * @param J The judge.
 * @param G The groups.
 * @param f The quad.
 * @param e The edge.
 * @return The tile. */
static uint16_t across(const ground_judge_t* J, const ground_groups_t* G, int f, int e) { return J->grp[f] ? G->K[J->grp[f]].side[e] : 0u; }

/** @brief Run the checks.
 * @return 0 when all hold. */
int main(void) {
    static ground_judge_t J;
    ground_groups_t G = { 0 };
    int made, calls = 0;
    CHECK(ground_groups_alloc(&G));
    for (int r = 0; r < RECS; r++) s_colour[r] = 0x4210;
    ground_groups_reset(&G, RECS);
    CHECK(G.n == RECS && G.names[7][0] == 1ull << 7);
    ground_judge_scene(&J, RECS);
    CHECK(ground_judge_owes(&J) && !ground_judge_owes(NULL));
    strip(&J, GROUND_JUDGE_READ);
    CHECK(settle(&J, &G, &made) == 2 && made == RECS && !ground_judge_owes(&J));
    CHECK(across(&J, &G, 45, 1) == GROUND_LINK(6, 0) && across(&J, &G, 45, 3) == GROUND_LINK(4, 0));
    CHECK(G.names[J.grp[45]][0] == 7ull << 4);
    const uint32_t full = G.n;
    CHECK(G.nowed == full && !G.nidle);
    /* Nothing written: nothing is read. Three records written to with what they held: two looked at a slice, no judging. */
    CHECK(ground_judge_step(&J, &G, read_flat, &calls) == 0 && calls == 0 && !ground_judge_missed(&J, read_flat, &calls));
    calls = 0;
    for (uint32_t r = 5; r < 8; r++) ground_judge_written(&J, r);
    for (int n = 0; n < 3; n++) CHECK(ground_judge_step(&J, &G, read_flat, &calls) == 0 && calls == (n ? 3 : 2) && !ground_judge_owes(&J));
    /* Another colour once: all is judged again, and the record joins none of the old one. */
    s_colour[3] = 0x001F;
    CHECK(ground_judge_missed(&J, read_flat, &calls) == 1);   /* no one told of it */
    ground_judge_written(&J, 3);
    CHECK(!ground_judge_missed(&J, read_flat, &calls) && ground_judge_step(&J, &G, read_flat, &calls) == 1 && ground_judge_owes(&J));
    CHECK(settle(&J, &G, &made) == 2 + 3 && !made);
    CHECK(!across(&J, &G, 42, 1) && across(&J, &G, 42, 3) == GROUND_LINK(1, 0) && !J.closed[3]);
    /* Groups gone are given up, the others keep their numbers, and new ones take those given up. */
    CHECK(G.n <= full + 4u && G.nidle && G.names[J.grp[45]][0] == 7ull << 4 && G.names[G.idle[0]][0] == 0u);
    const uint32_t wide = G.n, idle = G.nidle, next = G.idle[idle - 1u];
    const ground_key_t key = { 5, { GROUND_LINK(30, 3), 0, 0, 0 }, { 0, 0, 0, 0 } };
    CHECK(ground_group(&G, &key) == next && ground_group(&G, &key) == next && G.n == wide && G.nidle == idle - 1u);
    /* Another place, its colours unlike before: the second change closes it, though the art goes on. */
    s_colour[3] = 0x4210;
    ground_judge_moved(&J, 3, 0);
    CHECK(J.closed[3] && J.phase == GROUND_JUDGE_LINK);
    settle(&J, &G, &made);
    CHECK(!across(&J, &G, 42, 1) && !J.grp[43]);
    /* A move is one change with the colours that come of it. */
    s_colour[9] = 0x4631;
    ground_judge_moved(&J, 9, 0);
    CHECK(!J.closed[9] && J.phase == GROUND_JUDGE_READ);
    settle(&J, &G, &made);
    CHECK(made == 1 && !J.closed[9] && J.moves[9] == 1 && across(&J, &G, 48, 1) == GROUND_LINK(9, 0));
    ground_judge_moved(&J, 20, 1);
    CHECK(J.closed[20]);
    settle(&J, &G, &made);
    CHECK(!across(&J, &G, 59, 1) && across(&J, &G, 59, 3) == GROUND_LINK(18, 0));
    /* The same records on other quads: nothing is read, and all is done in one go. */
    const uint16_t kept = J.grp[45];
    strip(&J, GROUND_JUDGE_LINK);
    ground_judge_rest(&J, &G);
    CHECK(J.phase == GROUND_JUDGE_FLIP && J.grp[45] == kept && J.closed[20]);
    ground_judge_scene(&J, RECS);
    CHECK(!J.closed[20] && J.phase == GROUND_JUDGE_LIST);
    ground_judge_moved(&J, 20, 0);
    CHECK(J.phase == GROUND_JUDGE_LIST);
    turns(&G);
    whole_builds(&G);
    marks(&G);
    first_slices(&G);
    ground_groups_free(&G);
    if (!s_bad) puts("ground_judge_test: PASS");
    return s_bad != 0;
}
