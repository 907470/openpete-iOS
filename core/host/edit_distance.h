/* core/host/edit_distance.h - how far a mistyped word is from a known one, for
 * the "did you mean" hints. */
#ifndef OPENPETE_EDIT_DISTANCE_H
#define OPENPETE_EDIT_DISTANCE_H

#include <string.h>

/** @brief Return the Levenshtein distance between two strings.
 *
 * @param a first string.
 * @param b second string.
 * @return the edit distance, or 99 when either string is longer than 32
 *         characters. */
static inline int op_edit_distance(const char* a, const char* b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la > 32 || lb > 32) return 99;
    int prev[33], cur[33];
    for (size_t j = 0; j <= lb; j++) prev[j] = (int)j;
    for (size_t i = 1; i <= la; i++) {
        cur[0] = (int)i;
        for (size_t j = 1; j <= lb; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int d = prev[j] + 1;
            if (cur[j - 1] + 1 < d) d = cur[j - 1] + 1;
            if (prev[j - 1] + cost < d) d = prev[j - 1] + cost;
            cur[j] = d;
        }
        memcpy(prev, cur, sizeof(int) * (lb + 1));
    }
    return prev[lb];
}

#endif /* OPENPETE_EDIT_DISTANCE_H */
