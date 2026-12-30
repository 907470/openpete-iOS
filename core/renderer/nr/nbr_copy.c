/* nbr_copy.c - the terrain cache's copy of the neighbour table; see
 * nbr_copy.h. */
#include "nbr_copy.h"

#include <stdlib.h>
#include <string.h>

#include "openpete_terrain_cache.h"

/** @brief Give the copy room, what it holds kept and the parts added marked as never taken.
 * @param C The copy.
 * @param n The words, whole parts.
 * @return 0 when memory was refused, which leaves the copy as it was, else 1. */
static int copy_room(nbr_copy_t *C, uint32_t n)
{
    if (n <= C->cap) return 1;
    uint32_t *w = (uint32_t *)calloc(n, sizeof *w);
    uint32_t *m = (uint32_t *)calloc(n / OPTC_NBR_PART_WORDS, sizeof *m);
    if (!w || !m) { free(w); free(m); return 0; }
    const nbr_copy_t old = *C;
    if (old.cap) {
        memcpy(w, old.words, old.cap * sizeof *w);
        memcpy(m, old.marks, old.cap / OPTC_NBR_PART_WORDS * sizeof *m);
    }
    C->words = w;
    C->marks = m;
    C->cap = n;
    free(old.words);
    free(old.marks);
    return 1;
}

int nbr_copy_take(nbr_copy_t *C, const uint32_t *words, uint32_t n, uint32_t *parts, uint32_t gen)
{
    const uint32_t np = (n + OPTC_NBR_PART_WORDS - 1u) / OPTC_NBR_PART_WORDS;
    if (!copy_room(C, np * OPTC_NBR_PART_WORDS)) return 0;
    for (uint32_t p = 0; p < np; p++) {
        const uint32_t at = p * OPTC_NBR_PART_WORDS, bit = 1u << (p & 31u);
        if (!(parts[p >> 5] & bit)) continue;
        memcpy(C->words + at, words + at, OPTC_NBR_PART_WORDS * sizeof *words);
        C->marks[p] = gen;
        parts[p >> 5] &= ~bit;
    }
    return 1;
}

uint32_t nbr_copy_wrong(const nbr_copy_t *C, const uint32_t *words, uint32_t n, const uint32_t *wait)
{
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t p = i / OPTC_NBR_PART_WORDS;
        if (!(wait[p >> 5] >> (p & 31u) & 1u)) wrong += i >= C->cap || C->words[i] != words[i];
    }
    return wrong;
}

int nbr_buf_pick(const nbr_buf_t *b, int count, const rhi_buffer *bound, uint64_t fs, uint32_t bytes)
{
    int best = -1;
    uint64_t rank = 0;
    for (int i = 0; i < count; i++) {
        const int stands = b[i].buf != NULL;
        if (stands && (b[i].buf == bound || b[i].serial + RHI_FRAMES_IN_FLIGHT > fs)) continue;
        const uint64_t r = !stands ? 2u : b[i].cap < bytes ? 1u : 3u + (uint64_t)b[i].gen;
        if (r > rank) { rank = r; best = i; }
    }
    return best;
}
