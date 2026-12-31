/* ground_texels.c - the texels along a ground record's edges; see
 * ground_texels.h. */
#include "ground_texels.h"

#include <stdlib.h>

extern void GR_ReadVRAM(unsigned short* dst, int x, int y, int dst_w, int dst_h);

void ground_quad_make(const uint32_t* e, ground_quad_t* Q) {
    int unit = 1;
    Q->bp = (e[0] >> 19) & 3u; Q->mat = e[0] & 0x1FFFFFu; Q->clut = e[1] & 0x7FFFu;
    for (int a = 0; a < 2; a++) {
        const int tl = (int)(e[2] >> (8 * a) & 255u);
        const int dx = (int)(e[2] >> (16 + 8 * a) & 255u) - tl, dy = (int)(e[3] >> (8 * a) & 255u) - tl;
        Q->ex[a] = dx / 31; Q->ey[a] = dy / 31;
        unit &= Q->ex[a] * 31 == dx && Q->ey[a] * 31 == dy;
        const int end = tl + 31 * (Q->ex[a] + Q->ey[a]);
        Q->lo[a] = end < tl ? end : tl;
    }
    Q->ok = (e[0] >> 31) && unit && abs(Q->ex[0]) + abs(Q->ex[1]) == 1 && abs(Q->ey[0]) + abs(Q->ey[1]) == 1
            && Q->ex[0] * Q->ey[0] + Q->ex[1] * Q->ey[1] == 0;
    Q->at[0] = (int)((e[0] & 0x3FFu) << (Q->bp < 2u ? 2u - Q->bp : 0u)) + Q->lo[0];
    Q->at[1] = (int)(e[0] >> 10 & 0x1FFu) + Q->lo[1];
}

/** @brief Read one word of VRAM.
 * @param vram The texels, or NULL for the CPU's VRAM as it is.
 * @param x Its column, 0 to 1023.
 * @param y Its row, 0 to 511.
 * @return The word. */
static uint16_t texel_at(const uint16_t* vram, int x, int y) {
    uint16_t c;
    if (vram) return vram[y * 1024 + x];
    GR_ReadVRAM(&c, x, y, 1, 1);
    return c;
}

int ground_texels_read(void* ctx, uint32_t r, uint16_t w[4][2][GROUND_SIDE_TEXELS]) {
    enum { LAST = GROUND_SIDE_TEXELS - 1, HALF = GROUND_SIDE_TEXELS / 2 };
    const ground_texels_t* T = ctx;
    ground_quad_t Q[4];
    int ok = 1;
    for (uint32_t q = 0; q < 4u; q++) { ground_quad_make(&T->rec[(r * 4u + q) * 4u], &Q[q]); ok &= Q[q].ok; }
    for (int at = 0; ok && at < 4 * 2 * GROUND_SIDE_TEXELS; at++) {
        const int e = at / (2 * GROUND_SIDE_TEXELS), in = at / GROUND_SIDE_TEXELS & 1, i = at % GROUND_SIDE_TEXELS;
        const int along = e < 2 ? i : LAST - i, deep = e == 0 || e == 3 ? in : LAST - in;
        const int x = e & 1 ? deep : along, y = e & 1 ? along : deep;
        const ground_quad_t* B = &Q[x / HALF | y / HALF << 1];
        int t[2];
        for (int a = 0; a < 2; a++)
            t[a] = B->at[a] + (B->ex[a] + B->ey[a] < 0 ? HALF - 1 : 0) + x % HALF * B->ex[a] + y % HALF * B->ey[a];
        const int sh = B->bp < 2u ? 2 - (int)B->bp : 0;
        uint16_t c = texel_at(T->vram, t[0] >> sh & 1023, t[1] & 511);
        if (B->bp < 2u) {
            const uint32_t n = (uint32_t)c >> ((t[0] & ((1 << sh) - 1)) << (2u + B->bp)) & ((1u << (4u << B->bp)) - 1u);
            c = texel_at(T->vram, (int)(((B->clut & 63u) * 16u + n) & 1023u), (int)(B->clut >> 6 & 511u));
        }
        w[e][in][i] = c;
    }
    return ok;
}
