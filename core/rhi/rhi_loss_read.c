/* rhi_loss_read.c - see rhi_loss_read.h. */
#include "rhi_loss_read.h"

#include <stdio.h>
#include <string.h>

#define FOUR_GIB ((uint64_t)1 << 32)

void rhi_loss_range_add(rhi_loss_ranges *r, const rhi_loss_range *e, uint32_t serial)
{
    uint32_t at = r->n;
    if (at < r->cap) {
        r->n++;
    } else {
        for (uint32_t i = 0; i < r->n; i++)
            if (r->e[i].freed && (at >= r->n || r->e[i].freed < r->e[at].freed)) at = i;
        if (at >= r->n) { r->refused++; return; }
    }
    r->e[at] = *e;
    r->e[at].made = serial;
    r->e[at].freed = 0;
}

void rhi_loss_range_gone(rhi_loss_ranges *r, uint64_t handle, bool image, uint32_t serial)
{
    for (uint32_t i = r->n; i-- > 0; ) {
        rhi_loss_range *e = &r->e[i];
        if (e->handle != handle || (e->w != 0) != image || e->freed) continue;
        e->freed = serial ? serial : 1;
        return;
    }
}

/** @brief Test one range for a relation to the block a fault lies in.
 * @param e The range.
 * @param lo First byte of the block.
 * @param hi Last byte of the block.
 * @param rel The relation.
 * @param key Receives the rank within the relation, the lowest named first.
 * @return true when the relation holds. */
static bool relates(const rhi_loss_range *e, uint64_t lo, uint64_t hi, rhi_loss_rel rel, uint64_t *key)
{
    const uint64_t end = e->address + e->size;
    const bool holds = lo < end && hi >= e->address;
    if (rel == RHI_LOSS_IN_FREED) { *key = UINT32_MAX - e->freed; return e->freed && holds; }
    if (e->freed) return false;
    switch (rel) {
    case RHI_LOSS_IN_LIVE: *key = e->size; return holds;
    case RHI_LOSS_WRAPPED: {
        const uint64_t top = e->address + FOUR_GIB;
        *key = top - lo;
        return lo < top && hi >= top - RHI_LOSS_WRAP_MAX;
    }
    case RHI_LOSS_ABOVE: *key = e->address - hi; return e->address > hi;
    default: *key = lo - end; return end <= lo;
    }
}

/** @brief Find the lowest-ranked range of a relation after a given one.
 * @param r Record.
 * @param lo First byte of the block the fault lies in.
 * @param hi Its last byte.
 * @param rel The relation.
 * @param key In, the rank last named; out, the rank found.
 * @param at In, the index last named, UINT32_MAX for the first; out, the index found.
 * @return false when no more relate. */
static bool next_hit(const rhi_loss_ranges *r, uint64_t lo, uint64_t hi, rhi_loss_rel rel, uint64_t *key,
                     uint32_t *at)
{
    uint64_t best = 0;
    uint32_t bi = UINT32_MAX;
    for (uint32_t i = 0; i < r->n; i++) {
        uint64_t k;
        if (!relates(&r->e[i], lo, hi, rel, &k)) continue;
        if (*at != UINT32_MAX && (k < *key || (k == *key && i <= *at))) continue;   /* named already */
        if (bi == UINT32_MAX || k < best) { best = k; bi = i; }
    }
    *key = best;
    *at = bi;
    return bi != UINT32_MAX;
}

uint32_t rhi_loss_ranges_find(const rhi_loss_ranges *r, uint64_t address, uint64_t precision,
                              rhi_loss_hit out[RHI_LOSS_HITS])
{
    static const uint8_t k_most[RHI_LOSS_RELS] = { 4, 4, 4, 1, 1 };
    const uint64_t mask = precision ? precision - 1 : 0;
    const uint64_t lo = address & ~mask, hi = lo | mask;
    uint32_t n = 0;
    for (int rel = 0; rel < RHI_LOSS_RELS; rel++) {
        uint64_t key = 0;
        uint32_t at = UINT32_MAX;
        for (int k = 0; k < k_most[rel] && next_hit(r, lo, hi, (rhi_loss_rel)rel, &key, &at); k++) {
            const uint64_t from = r->e[at].address + (rel == RHI_LOSS_WRAPPED ? FOUR_GIB : 0);
            out[n++] = (rhi_loss_hit){ at, (rhi_loss_rel)rel, (int64_t)(address - from) };
        }
    }
    return n;
}

void rhi_loss_landed_words(const volatile uint32_t *w, uint32_t serial, uint32_t n, bool *landed)
{
    for (uint32_t i = 0; i < n; i++) landed[i] = w[i] == serial;
}

void rhi_loss_landed_stamps(const uint64_t (*q)[2], uint32_t n, const uint64_t *prev, uint32_t prev_n,
                            bool *landed)
{
    for (uint32_t i = 0; i < n; i++) landed[i] = q[i][1] != 0 && !(i < prev_n && q[i][0] == prev[i]);
}

bool rhi_loss_missing(const bool *landed, const bool *ended, int n)
{
    for (int z = 0; z < n; z++)
        if (ended[z] && !landed[z * 2 + 1]) return true;
    return false;
}

void rhi_loss_progress_read(const bool *landed, const char *const *name, int n, rhi_loss_progress *out)
{
    size_t at = 0;
    memset(out, 0, sizeof *out);
    out->next = -1;
    for (int z = 0; z < n; z++) {
        const bool begun = landed[z * 2], completed = landed[z * 2 + 1];
        out->begun += begun;
        out->completed += completed;
        if (!begun && out->next < 0) out->next = z;
        if (begun && !completed && at < sizeof out->open)
            at += (size_t)snprintf(out->open + at, sizeof out->open - at, " %s", name[z]);
    }
}
