/* ground_pub.h - the neighbour table as the terrain cache was last given it,
 * and the parts of it that still wait to be taken. */
#ifndef OPENPETE_GROUND_PUB_H
#define OPENPETE_GROUND_PUB_H

#include <stddef.h>

#include "openpete_terrain_cache.h"   /* OPTC_NBR_PART_* */

#ifdef __cplusplus
extern "C" {
#endif

/* The table's words w, cap of them, whole parts (OPTC_NBR_PART_WORDS); n the
 * word count of the last table taken, 0 before the first. Per part a bit: had
 * for one ever given, late for one not taken yet. Of a part that is had, the
 * terrain cache holds the words that stand here unless it is late; waits says
 * that the last table given was refused. */
typedef struct {
    uint32_t* w;
    size_t    cap;
    uint32_t  n;
    uint32_t  had[OPTC_NBR_PART_SET], late[OPTC_NBR_PART_SET];
    int       waits;
} ground_pub_t;

/** @brief Give the words room, keeping what they hold; those added are 0.
 * @param P The table.
 * @param words The words wanted.
 * @return 0 when memory was refused, else 1. */
int ground_pub_room(ground_pub_t* P, size_t words);

/** @brief Bring a run of words up to the given ones and mark the parts that differed or were never given.
 * @param P The table, with room for the run.
 * @param at The run's first word in the table.
 * @param src The words.
 * @param n Their count.
 * @param look The parts to compare, or NULL for all.
 * @param parts Receives a bit per part to give (ground_pub_put).
 * @return The words of those parts. */
uint32_t ground_pub_words(ground_pub_t* P, uint32_t at, const uint32_t* src, uint32_t n, const uint32_t* look, uint32_t* parts);

/** @brief Give the terrain cache the changed parts with those it did not take before (openpete_tercache_nbr_publish).
 *
 * What it does not take, all of a table refused and the parts past the end of
 * a shorter one, stays late and goes with the next table that reaches it.
 * @param P The table.
 * @param n Its word count.
 * @param parts The parts that changed. */
void ground_pub_put(ground_pub_t* P, uint32_t n, const uint32_t parts[OPTC_NBR_PART_SET]);

/** @brief Count the words of the last table taken that the terrain cache's copy does not hold (openpete_tercache_nbr_wrong).
 *
 * Only parts given and not late are compared: one never given stands here as
 * it was allocated, and no word of a table names it.
 * @param P The table.
 * @return The count. */
uint32_t ground_pub_wrong(const ground_pub_t* P);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GROUND_PUB_H */
