/* ground_pub.c - what the terrain cache holds of the neighbour table; see
 * ground_pub.h. */
#include "ground_pub.h"

#include <stdlib.h>
#include <string.h>

int ground_pub_room(ground_pub_t* P, size_t words) {
    if (P->cap >= words) return 1;
    const size_t cap = (words + OPTC_NBR_PART_WORDS - 1u) / OPTC_NBR_PART_WORDS * OPTC_NBR_PART_WORDS;
    uint32_t* w = calloc(cap, sizeof *w);
    if (!w) return 0;
    if (P->w) memcpy(w, P->w, P->cap * sizeof *w);
    free(P->w);
    P->w = w;
    P->cap = cap;
    return 1;
}

uint32_t ground_pub_words(ground_pub_t* P, uint32_t at, const uint32_t* src, uint32_t n, const uint32_t* look, uint32_t* parts) {
    uint32_t sent = 0;
    for (uint32_t i = 0, k; i < n; i += k) {
        const uint32_t p = (at + i) / OPTC_NBR_PART_WORDS, left = (p + 1u) * OPTC_NBR_PART_WORDS - (at + i);
        const uint32_t bit = 1u << (p & 31u);
        k = left < n - i ? left : n - i;
        if (look && !(look[p >> 5] & bit)) continue;
        if ((P->had[p >> 5] & bit) && memcmp(P->w + at + i, src + i, k * sizeof *src) == 0) continue;
        memcpy(P->w + at + i, src + i, k * sizeof *src);
        parts[p >> 5] |= bit;
        sent += k;
    }
    return sent;
}

void ground_pub_put(ground_pub_t* P, uint32_t n, const uint32_t parts[OPTC_NBR_PART_SET]) {
    for (uint32_t k = 0; k < OPTC_NBR_PART_SET; k++) {
        P->had[k] |= parts[k];
        P->late[k] |= parts[k];
    }
    P->waits = !openpete_tercache_nbr_publish(P->w, n, P->late);
    if (!P->waits) P->n = n;
}

uint32_t ground_pub_wrong(const ground_pub_t* P) {
    uint32_t out[OPTC_NBR_PART_SET];
    for (uint32_t k = 0; k < OPTC_NBR_PART_SET; k++) out[k] = ~P->had[k] | P->late[k];
    return P->n ? openpete_tercache_nbr_wrong(P->w, P->n, out) : 0u;
}
