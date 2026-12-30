/* ground_pub_test.c - the neighbour table handed to the terrain cache in parts
 * (ground_pub.c into nbr_copy.c): what a refusal leaves behind reaches the
 * cache with a later table, whatever was handed over between; and the buffer
 * the next table is written into is one that no frame in flight reads. */
#include "renderer/ground_pub.h"
#include "nr/nbr_copy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "ground_pub_test: line %d: %s\n", __LINE__, #c); s_bad++; } } while (0)

enum { PART = OPTC_NBR_PART_WORDS, LONG = 40 * PART + 8, SHORT = 3 * PART + 8 };

static nbr_copy_t s_copy;
static uint32_t s_gen;
static int s_refuse;

/* The terrain cache's end (native_terrain_cache.c), its lock taken unless s_refuse. */
int openpete_tercache_nbr_publish(const uint32_t *words, uint32_t n, uint32_t *parts)
{
    return !s_refuse && nbr_copy_take(&s_copy, words, n, parts, ++s_gen);
}

uint32_t openpete_tercache_nbr_wrong(const uint32_t *words, uint32_t n, const uint32_t *wait) { return nbr_copy_wrong(&s_copy, words, n, wait); }

/** @brief Build a table over the last one and hand over what changed, as a build of the scene does.
 * @param P The table.
 * @param want Its words.
 * @param n Their count.
 * @return The words handed over. */
static uint32_t build(ground_pub_t *P, const uint32_t *want, uint32_t n)
{
    uint32_t parts[OPTC_NBR_PART_SET] = { 0 };
    CHECK(ground_pub_room(P, n));
    const uint32_t sent = ground_pub_words(P, 0u, want, n, NULL, parts);
    if (sent || P->waits || P->n != n) ground_pub_put(P, n, parts);
    return sent;
}

/** @brief Hand over a table of no words but a zero header.
 * @param P The table. */
static void none(ground_pub_t *P)
{
    const uint32_t parts[OPTC_NBR_PART_SET] = { 1u };
    memset(P->w, 0, OPTC_NBR_HEAD_WORDS * sizeof *P->w);
    ground_pub_put(P, OPTC_NBR_HEAD_WORDS, parts);
}

/** @brief Count the words of a table the cache's copy differs in.
 * @param want The words.
 * @param n Their count.
 * @return The count; all of them when the copy is shorter. */
static uint32_t differ(const uint32_t *want, uint32_t n)
{
    uint32_t bad = 0;
    for (uint32_t i = 0; i < n; i++) bad += i >= s_copy.cap || s_copy.words[i] != want[i];
    return bad;
}

/** @brief Drop the copy and a table. */
static void drop(ground_pub_t *P)
{
    free(s_copy.words); free(s_copy.marks); free(P->w);
    s_copy = (nbr_copy_t){ 0 };
    *P = (ground_pub_t){ 0 };
}

/** @brief A table refused, another one or none, then the first again, equal to what was refused. */
static void refused(void)
{
    static ground_pub_t P;
    static uint32_t a[LONG], b[LONG], c[LONG];
    static const uint32_t nothing[OPTC_NBR_PART_SET];
    for (uint32_t i = 0; i < LONG; i++) { a[i] = i + 1u; b[i] = i < 300u ? 7u * i + 5u : i + 1u; c[i] = i * 3u + 11u; }
    for (int between = 0; between < 3; between++) {
        /* A shorter table between; the header alone; the header alone, itself refused. */
        CHECK(build(&P, c, LONG) == LONG && !P.waits && differ(c, LONG) == 0u);
        s_refuse = 1;
        CHECK(build(&P, a, LONG) && P.waits && P.n == LONG);
        s_refuse = between == 2;
        if (between == 0) { CHECK(build(&P, b, SHORT) && P.n == SHORT && differ(b, SHORT) == 0u); }
        else { none(&P); CHECK(P.waits == (between == 2)); }
        CHECK(nbr_copy_wrong(&s_copy, P.w, LONG, P.late) == 0u);
        s_refuse = 0;
        (void)build(&P, a, LONG);
        CHECK(!P.waits && P.n == LONG && differ(a, LONG) == 0u);
        CHECK(memcmp(P.late, nothing, sizeof nothing) == 0);
        CHECK(build(&P, a, LONG) == 0u);
        drop(&P);
    }
    /* The words of a part past the table's end count as had: they are copied with it. */
    memset(c, 0, sizeof c);
    CHECK(build(&P, a, SHORT) == SHORT && P.n == SHORT);
    memcpy(c, a, SHORT * sizeof *a);
    (void)build(&P, c, LONG);
    CHECK(differ(c, LONG) == 0u);
    /* A table that reaches a late part and one that does not. */
    s_refuse = 1;
    (void)build(&P, a, LONG);
    s_refuse = 0;
    (void)build(&P, a, SHORT);
    CHECK(!P.waits && nbr_copy_wrong(&s_copy, P.w, LONG, P.late) == 0u && nbr_copy_wrong(&s_copy, P.w, LONG, nothing) > 0u);
    drop(&P);
    /* A part never given is no difference, a word lost of one that was given is. */
    CHECK(ground_pub_room(&P, LONG));
    memset(P.w, 0xFF, LONG * sizeof *P.w);
    uint32_t parts[OPTC_NBR_PART_SET] = { 0 };
    CHECK(ground_pub_words(&P, 0u, a, SHORT, NULL, parts) == SHORT);
    ground_pub_put(&P, LONG, parts);
    CHECK(ground_pub_wrong(&P) == 0u && nbr_copy_wrong(&s_copy, P.w, LONG, nothing) > 0u);
    s_copy.words[5] ^= 1u;
    CHECK(ground_pub_wrong(&P) == 1u);
    drop(&P);
}

/** @brief The buffer written next: never the bound one nor one a frame in flight may read. */
static void picked(void)
{
    enum { N = RHI_FRAMES_IN_FLIGHT + 2 };
    char mem[N];
    rhi_buffer *at[N];
    for (int i = 0; i < N; i++) at[i] = (rhi_buffer *)(void *)&mem[i];
    /* 0 is bound; 1 was unbound in frame 10 with the newest table, 2 in frame 9, 3 in frame 8. */
    nbr_buf_t b[N] = { { at[0], 64u, 9u, 0u }, { at[1], 64u, 8u, 10u }, { at[2], 64u, 7u, 9u }, { at[3], 64u, 6u, 8u } };
    CHECK(nbr_buf_pick(b, N, at[0], 10u, 64u) == 3);
    CHECK(nbr_buf_pick(b, N, at[0], 11u, 64u) == 2);
    CHECK(nbr_buf_pick(b, N, at[0], 12u, 64u) == 1);
    b[3].serial = b[2].serial = 10u;
    CHECK(nbr_buf_pick(b, N, at[0], 11u, 64u) == -1);
    /* A free place comes after one with room, and before one too small. */
    b[3] = (nbr_buf_t){ 0 };
    CHECK(nbr_buf_pick(b, N, at[0], 11u, 64u) == 3 && nbr_buf_pick(b, N, at[0], 12u, 64u) == 1 && nbr_buf_pick(b, N, at[0], 12u, 65u) == 3);
    b[3] = (nbr_buf_t){ at[3], 32u, 6u, 0u };
    CHECK(nbr_buf_pick(b, N, at[0], 11u, 64u) == 3);
}
_Static_assert(RHI_FRAMES_IN_FLIGHT == 2, "the frames of picked() are written for two in flight");

int main(void)
{
    refused();
    picked();
    if (!s_bad) printf("ground_pub_test: PASS\n");
    return s_bad != 0;
}
