/* nbr_copy.h - the terrain cache's own copy of the texel filter's neighbour
 * table, taken part by part, and which buffer the next table is written into.
 *
 * Neither locks nor draws: native_terrain_cache.c holds the copy's lock. */
#ifndef OPENPETE_NBR_COPY_H
#define OPENPETE_NBR_COPY_H

#include <stdint.h>

#include "rhi.h"

/* The copy: cap words, whole parts (OPTC_NBR_PART_WORDS), and per part the
 * generation it was taken at last, 0 for one never taken. */
typedef struct {
    uint32_t *words, *marks;
    uint32_t  cap;
} nbr_copy_t;

/* A buffer of the table: its room in bytes, the generation it holds, and the
 * serial of the last frame that may read it, set when another is bound. */
typedef struct {
    rhi_buffer *buf;
    uint32_t    cap, gen;
    uint64_t    serial;
} nbr_buf_t;

/** @brief Take the named parts that begin inside a table of n words, whole, and clear their bits.
 *
 * A part past the table keeps its bit, so a bit is clear only when the copy
 * holds that part's words.
 * @param C The copy; grown when it is too small, what it holds kept.
 * @param words The table; readable up to the end of the part n ends in.
 * @param n Its word count.
 * @param parts A bit per part; the bits of those taken are cleared.
 * @param gen The generation to mark them with.
 * @return 0 when memory was refused, which leaves the copy and the bits as they were, else 1. */
int nbr_copy_take(nbr_copy_t *C, const uint32_t *words, uint32_t n, uint32_t *parts, uint32_t gen);

/** @brief Count the words of a table that the copy does not hold, those of the parts still to be taken left out.
 * @param C The copy.
 * @param words The table.
 * @param n Its word count.
 * @param wait A bit per part still to be taken.
 * @return The count. */
uint32_t nbr_copy_wrong(const nbr_copy_t *C, const uint32_t *words, uint32_t n, const uint32_t *wait);

/** @brief Pick the buffer to write next: of those no frame in flight reads, the one with room that holds the newest table, else a free place, else one too small.
 * @param b The buffers.
 * @param count Their count.
 * @param bound The buffer the draws bind.
 * @param fs The frame serial.
 * @param bytes The room needed.
 * @return Its index, or -1 when every one is in use. */
int nbr_buf_pick(const nbr_buf_t *b, int count, const rhi_buffer *bound, uint64_t fs, uint32_t bytes);

#endif /* OPENPETE_NBR_COPY_H */
