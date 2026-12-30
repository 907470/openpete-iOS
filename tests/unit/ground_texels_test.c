/* ground_texels_test.c - ground_texels.c against words worked out by hand: a
 * record of four quadrants that make up one picture, its edges read clockwise
 * from the top left corner, in direct colour and through a palette; and
 * ground_src.c: the texel each tap past a tile's edge reads in a turned tile
 * across. */
#include "renderer/ground_src.h"
#include "renderer/ground_texels.h"

#include <stdio.h>
#include <string.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "ground_texels_test: line %d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static uint16_t s_vram[512 * 1024];

/* The CPU's VRAM. */
void GR_ReadVRAM(unsigned short *dst, int x, int y, int dst_w, int dst_h)
{
    for (int j = 0; j < dst_h; j++) memcpy(dst + j * dst_w, &s_vram[(y + j) * 1024 + x], (size_t)dst_w * sizeof *dst);
}

/** @brief Write a record whose quadrants lie at (0,0), (32,0), (0,32) and (32,32) of a page, not turned.
 * @param rec Receives its 16 words.
 * @param page The page and depth bits of material word 0.
 * @param clut The palette word. */
static void record(uint32_t rec[16], uint32_t page, uint32_t clut)
{
    static const uint32_t k_uv[4][2] = {   /* TL and TR, BL and BR: u, v, u, v from the low byte */
        { 0x001F0000u, 0x1F1F1F00u }, { 0x003F0020u, 0x1F3F1F20u }, { 0x201F2000u, 0x3F1F3F00u }, { 0x203F2020u, 0x3F3F3F20u } };
    for (int q = 0; q < 4; q++) {
        const uint32_t e[4] = { 1u << 31 | page, clut, k_uv[q][0], k_uv[q][1] };
        memcpy(&rec[q * 4], e, sizeof e);
    }
}

/* The places along an edge the expected words are given for. */
static const int k_at[4] = { 0, 30, 31, 61 };

/** @brief Compare the four edges with their expected words.
 * @param T What to read from.
 * @param r The record.
 * @param want Per edge and row (outermost, inside it) the words at k_at. */
static void edges(ground_texels_t *T, uint32_t r, const uint16_t want[4][2][4])
{
    uint16_t w[4][2][GROUND_SIDE_TEXELS];
    CHECK(ground_texels_read(T, r, w));
    for (int e = 0; e < 4; e++)
        for (int in = 0; in < 2; in++)
            for (int k = 0; k < 4; k++) {
                if (w[e][in][k_at[k]] == want[e][in][k]) continue;
                fprintf(stderr, "ground_texels_test: edge %d row %d texel %d is %u, not %u\n", e, in, k_at[k],
                        w[e][in][k_at[k]], want[e][in][k]);
                s_bad++;
            }
}

/** @brief The texel a source word sends a tap to, by the word's format (OPTC_NBR_SRC_WORDS).
 * @param w The word x.
 * @param l The tap's texel in its block, an axis past a side at -1 or 31.
 * @param at Receives column and row from the block's first texel. */
static void tap(uint32_t w, const int l[2], int at[2])
{
    const int swap = (int)(w >> 27 & 1u);
    const int off[2] = { (int)((w & 0x3FFFu) ^ 0x2000u) - 0x2000, (int)((w >> 14 & 0x7FFu) ^ 0x400u) - 0x400 };
    for (int a = 0; a < 2; a++) at[a] = off[a] + (w >> (28 + a) & 1u ? -1 : 1) * l[swap ? 1 - a : a];
}

/** @brief The taps past the edges of a tile whose neighbours lie a quarter turn round.
 *
 * Record 1 at column 64 reads record 2 at column 256 across each edge and
 * record 3 at column 448 past its top right corner. The turn takes the
 * reading tile's right to the other's down and its down to the other's left:
 * its right edge meets the other's top, its top the left, its left the bottom
 * and its bottom the right. A quadrant draws 31 of its 32 texels, so the picture's columns
 * and rows are 0 to 30 and 32 to 62. */
static void across(void)
{
    static const struct { int q, l[2], at[2]; } k_taps[] = {
        { 0, { 31,  5 }, {  96,  5 } },   /* inside the tile, into the quadrant beside it */
        { 1, { 31,  0 }, { 318,  0 } }, { 1, { 31, 30 }, { 288,  0 } }, { 3, { 31,  0 }, { 286,  0 } }, { 3, { 31, 30 }, { 256, 0 } },   /* right */
        { 0, {  0, -1 }, { 256,  0 } }, { 0, { 30, -1 }, { 256, 30 } }, { 1, {  4, -1 }, { 256, 36 } },   /* top */
        { 0, { -1,  0 }, { 318, 62 } }, { 2, { -1,  0 }, { 286, 62 } }, { 2, { -1, 30 }, { 256, 62 } },   /* left */
        { 2, {  0, 31 }, { 318,  0 } }, { 3, {  0, 31 }, { 318, 32 } },   /* bottom */
        { 1, { 31, -1 }, { 448,  0 } } };   /* the corner */
    uint32_t rec[4 * 16] = { 0 };
    static ground_quad_t Q[4][4];
    record(&rec[16], 2u << 19 | 64u, 0u);
    record(&rec[32], 2u << 19 | 256u, 0u);
    record(&rec[48], 2u << 19 | 448u, 0u);
    for (int n = 0; n < 16; n++) ground_quad_make(&rec[n * 4], &Q[n / 4][n % 4]);
    const uint16_t beside = GROUND_LINK(2u, 3u);
    const ground_key_t K = { 1u, { beside, beside, beside, beside }, { 0u, GROUND_LINK(3u, 3u), 0u, 0u } };
    const ground_src_from_t S = { (const ground_quad_t (*)[4])Q, &K, 0 };
    for (size_t i = 0; i < sizeof k_taps / sizeof *k_taps; i++) {
        const int *l = k_taps[i].l, q = k_taps[i].q;
        const int side[2] = { l[0] < 0 ? 1 : l[0] > 30 ? 2 : 0, l[1] < 0 ? 1 : l[1] > 30 ? 2 : 0 };
        uint32_t w[OPTC_NBR_SRC_WORDS];
        int at[2];
        ground_src_block(&S, q, w);
        tap(w[(side[0] + 3 * side[1] - 1) * 2], l, at);
        at[0] += Q[1][q].at[0];
        at[1] += Q[1][q].at[1];
        if (at[0] == k_taps[i].at[0] && at[1] == k_taps[i].at[1]) continue;
        fprintf(stderr, "ground_texels_test: quadrant %d, texel %d, %d reads %d, %d, not %d, %d\n", q, l[0], l[1], at[0], at[1],
                k_taps[i].at[0], k_taps[i].at[1]);
        s_bad++;
    }
}

int main(void)
{
    /* Direct colour: the word at column x, row y is y * 1024 + x, and the page
     * begins at column 64. A quadrant draws 31 of its 32 texels, so the face's
     * columns and rows are 0 to 30 and 32 to 62. Clockwise the right edge runs
     * down, the bottom one to the left and the left one up. */
    static const uint16_t k_direct[4][2][4] = {
        { {    64,    94,    96,   126 }, {  1088,  1118,  1120,  1150 } },
        { {   126, 30846, 32894, 63614 }, {   125, 30845, 32893, 63613 } },
        { { 63614, 63584, 63582, 63552 }, { 62590, 62560, 62558, 62528 } },
        { { 63552, 32832, 30784,    64 }, { 63553, 32833, 30785,    65 } } };
    /* Four bits a texel: texel u is index u & 3 of the palette at column 16 of
     * row 480, whose entries are 1000 to 1003. */
    static const uint16_t k_palette[4][2][4] = {
        { { 1000, 1002, 1000, 1002 }, { 1000, 1002, 1000, 1002 } },
        { { 1002, 1002, 1002, 1002 }, { 1001, 1001, 1001, 1001 } },
        { { 1002, 1000, 1002, 1000 }, { 1002, 1000, 1002, 1000 } },
        { { 1000, 1000, 1000, 1000 }, { 1001, 1001, 1001, 1001 } } };
    uint32_t rec[3 * 16] = { 0 };
    static uint16_t kept[512 * 1024];
    record(&rec[16], 2u << 19 | 64u, 0u);
    record(&rec[32], 0u, 480u << 6 | 1u);
    uint16_t w[4][2][GROUND_SIDE_TEXELS];
    ground_texels_t live = { rec, NULL }, then = { rec, kept };
    CHECK(!ground_texels_read(&live, 0u, w));   /* names no texels */
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 1024; x++) s_vram[y * 1024 + x] = (uint16_t)(y * 1024 + x);
    memcpy(kept, s_vram, sizeof kept);
    edges(&live, 1u, k_direct);
    memset(s_vram, 0, sizeof s_vram);
    edges(&then, 1u, k_direct);                 /* from a copy, whatever stands in VRAM since */
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 16; x++) s_vram[y * 1024 + x] = 0x3210u;
    for (int n = 0; n < 4; n++) s_vram[480 * 1024 + 16 + n] = (uint16_t)(1000 + n);
    edges(&live, 2u, k_palette);
    across();
    if (!s_bad) printf("ground_texels_test: PASS\n");
    return s_bad != 0;
}
