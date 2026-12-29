/* rhi_loss_read.h - what the numbers of a GPU loss report mean.
 *
 * Which recorded allocations a faulting address belongs to, which marks of a
 * recording the GPU reached, and which zones it left open. Pure; no Vulkan,
 * no lock. */
#ifndef OPENPETE_RHI_LOSS_READ_H
#define OPENPETE_RHI_LOSS_READ_H

#include <stdbool.h>
#include <stdint.h>

/* One buffer's or image memory's GPU address range. */
typedef struct {
    uint64_t    handle;           /* the buffer, or an image's memory */
    uint64_t    address, size;
    const char *what;             /* static label */
    uint32_t    w, h;             /* an image's extent, 0 for a buffer */
    uint32_t    made, freed;      /* recording serials; freed 0 while it lives */
} rhi_loss_range;

/* The ranges made, freed ones included. */
typedef struct {
    rhi_loss_range *e;
    uint32_t        n, cap;
    uint32_t        refused;      /* ranges not recorded: full, with none freed */
} rhi_loss_ranges;

/* What a range is to a faulting address. */
typedef enum {
    RHI_LOSS_IN_LIVE = 0,         /* the address lies inside it */
    RHI_LOSS_IN_FREED,            /* the address lies where it was before it was freed */
    RHI_LOSS_WRAPPED,             /* the address is a small negative offset from its start, taken modulo 2^32 */
    RHI_LOSS_ABOVE,               /* it starts nearest above the address */
    RHI_LOSS_BELOW,               /* it ends nearest below the address */
    RHI_LOSS_RELS
} rhi_loss_rel;

/* One range named for an address. */
typedef struct {
    uint32_t     i;               /* index into rhi_loss_ranges.e */
    rhi_loss_rel rel;
    int64_t      off;             /* the address less the range's start; negative for WRAPPED and ABOVE */
} rhi_loss_hit;

#define RHI_LOSS_HITS 14          /* the most rhi_loss_ranges_find names */
#define RHI_LOSS_WRAP_MAX (1u << 20)   /* the largest negative offset read as a wrapped one */

/** @brief Record one range; its made serial is @p serial.
 *
 * A full record gives up the range freed longest ago; with none freed the
 * new one is counted in refused.
 * @param r Record with cap entries.
 * @param e The range.
 * @param serial The recording under way. */
void rhi_loss_range_add(rhi_loss_ranges *r, const rhi_loss_range *e, uint32_t serial);

/** @brief Mark the live range of a handle freed; does nothing for an unrecorded one.
 *
 * A buffer and a memory object may hold the same handle value, so the kind
 * is matched too: an image's range has a width, a buffer's none.
 * @param r Record.
 * @param handle The handle.
 * @param image true for an image's memory, false for a buffer.
 * @param serial The recording under way. */
void rhi_loss_range_gone(rhi_loss_ranges *r, uint64_t handle, bool image, uint32_t serial);

/** @brief Name the recorded ranges a faulting address belongs to or lies near.
 *
 * An address is known to @p precision bytes, so a range holds it when it
 * holds any byte of that block. An index that went below zero in 32 bits
 * faults just under 4 GiB past its buffer's start, where any number of other
 * allocations may lie nearer: those buffers are searched for by that offset.
 * Up to four ranges a relation are named (one each for above and below), in
 * the order of rhi_loss_rel: the smallest first of those that hold it, the
 * latest freed first, the smallest negative offset first.
 * @param r Record.
 * @param address The address as reported.
 * @param precision A power of two; 0 reads as 1.
 * @param out Receives RHI_LOSS_HITS entries at most.
 * @return How many were written. */
uint32_t rhi_loss_ranges_find(const rhi_loss_ranges *r, uint64_t address, uint64_t precision,
                              rhi_loss_hit out[RHI_LOSS_HITS]);

/** @brief Read which marks of a recording landed: those whose word holds the recording's serial.
 * @param w The words.
 * @param serial The recording's serial, nonzero.
 * @param n Their count.
 * @param landed Receives n results. */
void rhi_loss_landed_words(const volatile uint32_t *w, uint32_t serial, uint32_t n, bool *landed);

/** @brief Read which timestamps of a recording were written.
 *
 * The queries are reset by the recording itself, so one the GPU never
 * started still offers the values of the recording before it: an available
 * value equal to the one last harvested from its query is not this
 * recording's.
 * @param q Value and availability of each query.
 * @param n Their count.
 * @param prev The values last harvested.
 * @param prev_n Their count.
 * @param landed Receives n results. */
void rhi_loss_landed_stamps(const uint64_t (*q)[2], uint32_t n, const uint64_t *prev, uint32_t prev_n,
                            bool *landed);

/** @brief Return whether a zone that was ended has no completion.
 * @param landed Begin and end of each zone, interleaved.
 * @param ended Whether the recording ended each zone.
 * @param n Zone count.
 * @return true when one is missing. */
bool rhi_loss_missing(const bool *landed, const bool *ended, int n);

/* How far the GPU came in one recording. */
typedef struct {
    int  begun, completed;
    int  next;                    /* the first zone not begun, -1 when every one was */
    char open[512];               /* the zones begun and not completed, each after a space; "" for none */
} rhi_loss_progress;

/** @brief Sum up a recording's landed marks.
 * @param landed Begin and end of each zone, interleaved.
 * @param name Each zone's label.
 * @param n Zone count.
 * @param out Receives the summary. */
void rhi_loss_progress_read(const bool *landed, const char *const *name, int n, rhi_loss_progress *out);

#endif /* OPENPETE_RHI_LOSS_READ_H */
