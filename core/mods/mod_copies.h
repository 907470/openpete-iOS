/* mod_copies.h - which of several copies of one mod (equal manifest ids) loads.
 * Pure: no files, no logging. */
#ifndef OPENPETE_MOD_COPIES_H
#define OPENPETE_MOD_COPIES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the choice reads of one discovered mod. */
typedef struct {
    const char* id;      /* manifest id; "" when the manifest gives none */
    const char* version; /* manifest version */
    uint32_t    api_pin; /* 0 when the manifest names no api */
    int         enabled; /* in the enabled set */
} mod_copy_t;

/** @brief Compare two version strings: digit runs by value, every other character by its code.
 *
 * "1.10" is above "1.9", and a string that continues the other ("1.0.1"
 * against "1.0") is above it.
 * @param a First version.
 * @param b Second version.
 * @return Below, equal to or above 0 as @p a is below, equal to or above @p b. */
int mod_version_cmp(const char* a, const char* b);

/** @brief Name the copy that is used among the discovered mods that share row i's manifest id.
 *
 * An enabled copy goes before one that is not, then the higher version, then
 * the later row. The choice is made over the whole group, so it does not hang
 * on the order of the rows. No choice is made in a group with a pin below
 * @p api_min: such mods load side by side without a key, and every other one
 * of their id is refused. A pin above @p api_max counts for nothing, since
 * that mod is refused by itself.
 * @param c The rows, in priority order.
 * @param n Their count.
 * @param i The row asked about.
 * @param api_min The first api whose mods need a mod key of their own.
 * @param api_max The engine's mod api version.
 * @return The row in use, which is @p i when it is not one of several copies. */
int mod_copy_used(const mod_copy_t* c, int n, int i, uint32_t api_min, uint32_t api_max);

#ifdef __cplusplus
}
#endif
#endif
