/* mod_copies.c - which of several copies of one mod loads (mod_copies.h). */
#include "mod_copies.h"

#include <string.h>

/** @brief Take the digit run at *p: skip its leading zeros, advance *p past it and return its length. */
static size_t digit_run(const char** p, const char** start) {
    while (**p == '0') (*p)++;
    *start = *p;
    while (**p >= '0' && **p <= '9') (*p)++;
    return (size_t)(*p - *start);
}

/// @brief Report whether a character is a decimal digit.
static int is_digit(char c) { return c >= '0' && c <= '9'; }

int mod_version_cmp(const char* a, const char* b) {
    while (*a && *b) {
        if (is_digit(*a) && is_digit(*b)) {
            const char *da, *db;
            const size_t na = digit_run(&a, &da), nb = digit_run(&b, &db);
            if (na != nb) return na < nb ? -1 : 1;
            const int c = memcmp(da, db, na);
            if (c) return c;
        } else {
            if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
            a++;
            b++;
        }
    }
    return (*a != 0) - (*b != 0);
}

/** @brief Report whether a copy at row j is used rather than the one at row i: enabled first, then the higher version, then the later row. */
static int copy_beats(const mod_copy_t* c, int j, int i) {
    if (c[j].enabled != c[i].enabled) return c[j].enabled;
    const int v = mod_version_cmp(c[j].version, c[i].version);
    return v ? v > 0 : j > i;
}

int mod_copy_used(const mod_copy_t* c, int n, int i, uint32_t api_min, uint32_t api_max) {
    if (!c[i].id[0] || c[i].api_pin > api_max) return i;
    int used = i;
    for (int j = 0; j < n; j++) {
        if (c[j].api_pin > api_max || strcmp(c[j].id, c[i].id) != 0) continue;
        if (c[j].api_pin < api_min) return i;
        if (copy_beats(c, j, used)) used = j;
    }
    return used;
}
