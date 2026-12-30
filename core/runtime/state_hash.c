/* core/runtime/state_hash.c - the per-tick hashes over the gameplay-state
 * regions. Contract in openpete_state_hash.h. */

#include "openpete_state_hash.h"

#include "openpete_fnv1a64.h"
#include "openpete_log.h"
#include "openpete_psx.h"
#include "psx_runtime_host.h"   /* psx_runtime_canonicalize */

#include <stdlib.h>
#include <string.h>

#define XXH_INLINE_ALL
#include "xxhash.h"

#define RAM_BYTES (2u * 1024u * 1024u)

/** @brief Read a little-endian guest word at a main-RAM offset.
 *
 * @param ram Main RAM.
 * @param off The offset; off + 4 lies inside RAM. */
static uint32_t ram_u32(const uint8_t* ram, uint32_t off) {
    return (uint32_t)ram[off] | ((uint32_t)ram[off + 1] << 8) |
           ((uint32_t)ram[off + 2] << 16) | ((uint32_t)ram[off + 3] << 24);
}

/** @brief Count the elements of a sentinel-terminated pool, in bytes, the terminator excluded.
 *
 * @param reg The region: aux holds the sentinel's offset and value.
 * @param ram Main RAM.
 * @param base The pool's main-RAM offset.
 * @return The live bytes, at most reg->length rounded down to elements, or reg->length when the row names no valid element. */
static uint32_t sentinel_live(const OpenpeteStateRegion* reg, const uint8_t* ram, uint32_t base) {
    const uint32_t es = reg->elem_size;
    const uint32_t at = reg->aux & 0xFFu;
    const uint8_t stop = (uint8_t)((reg->aux >> 8) & 0xFFu);
    if (es == 0u || at >= es) return reg->length;
    uint32_t n = 0;
    while ((uint64_t)(n + 1u) * es <= reg->length && base + (uint64_t)n * es + at < RAM_BYTES &&
           ram[base + n * es + at] != stop)
        n++;
    return n * es;
}

/** @brief Return the bytes of a region that are live this tick: its length, clamped by the end pointer, count or sentinel its kind names.
 *
 * An end pointer below the base means an empty pool (the allocator's
 * pointer was reset); the residue behind it is not game-readable, and
 * hashing it would compare stale bytes.
 * @param reg The region.
 * @param ram Main RAM.
 * @param base_vaddr The pool's guest address, 0 for a direct region.
 * @param base The region's main-RAM offset. */
static uint32_t region_live(const OpenpeteStateRegion* reg, const uint8_t* ram, uint32_t base_vaddr,
                            uint32_t base) {
    const uint32_t cap = reg->length;
    if (reg->kind == OPENPETE_REGION_INDIRECT_ARRAY_SENTINEL) return sentinel_live(reg, ram, base);
    const int end_ptr = reg->kind == OPENPETE_REGION_INDIRECT_ARRAY_END_PTR;
    if (!end_ptr && reg->kind != OPENPETE_REGION_INDIRECT_ARRAY_COUNT) return cap;
    const uint32_t aux = psx_runtime_canonicalize(reg->aux);
    if (aux + 4u > RAM_BYTES) return cap;
    const uint32_t v = ram_u32(ram, aux);
    uint64_t live = cap;
    if (end_ptr) live = v >= base_vaddr ? v - base_vaddr : 0u;
    else if (reg->elem_size > 0u) live = (uint64_t)v * reg->elem_size;
    return live < cap ? (uint32_t)live : cap;
}

/** @brief Resolve the bytes a region covers this tick.
 *
 * Regions are main-RAM ranges by contract (a range registered through
 * psx_runtime_register_region is presentation-only and never one);
 * psx_runtime_canonicalize asserts that in a region-guard build.
 * @param reg The region.
 * @param ram Main RAM.
 * @param p Receives the first byte when the count is not 0.
 * @return The byte count, or 0 for a region skipped this tick: an indirect one whose base pointer is NULL or outside RAM, or an empty one. */
static size_t region_span(const OpenpeteStateRegion* reg, const uint8_t* ram, const uint8_t** p) {
    uint32_t base = psx_runtime_canonicalize(reg->start);
    uint32_t vaddr = 0;
    if (reg->kind != OPENPETE_REGION_DIRECT) {
        if (base + 4u > RAM_BYTES) return 0;
        vaddr = ram_u32(ram, base);
        if (vaddr == 0u) return 0;
        base = psx_runtime_canonicalize(vaddr);
    }
    uint32_t end = base + region_live(reg, ram, vaddr, base);
    if (end > RAM_BYTES) end = RAM_BYTES;
    if (end <= base) return 0;
    *p = ram + base;
    return end - base;
}

/** @brief Report whether a region's mask excludes the byte at an offset into it.
 *
 * @param reg The region; a per-element mask repeats every elem_size bytes.
 * @param i The byte offset into the region. */
static int region_masks(const OpenpeteStateRegion* reg, size_t i) {
    const uint32_t es = reg->elem_size;
    const uint32_t off = (uint32_t)(reg->mask_per_element != 0u && es != 0u ? i % es : i);
    for (uint16_t m = 0; m < reg->mask_count; m++)
        if (reg->mask_offsets[m] == off) return 1;
    return 0;
}

/** @brief Fold a region's unmasked bytes into two running FNV-1a-64 hashes.
 *
 * The two chains do not depend on each other, so one pass over the bytes
 * takes the time of one chain.
 * @param reg The region.
 * @param p Its live bytes.
 * @param n Their count.
 * @param per The region's hash.
 * @param total The hash over all regions. */
static void fnv_fold2(const OpenpeteStateRegion* reg, const uint8_t* p, size_t n, uint64_t* per,
                      uint64_t* total) {
    uint64_t a = *per, b = *total;
    const int masked = reg->mask_count != 0;
    for (size_t i = 0; i < n; i++) {
        if (masked && region_masks(reg, i)) continue;
        a = (a ^ p[i]) * OPENPETE_FNV1A64_PRIME;
        b = (b ^ p[i]) * OPENPETE_FNV1A64_PRIME;
    }
    *per = a;
    *total = b;
}

uint64_t gameplay_hash_compute_ex(uint64_t* out_per_region) {
    uint64_t total = openpete_fnv1a64_init();
    const uint8_t* ram = openpete_psx_get_ram();
    for (size_t r = 0; r < openpete_state_region_count; r++) {
        const OpenpeteStateRegion* reg = &openpete_state_regions[r];
        const uint8_t* p = NULL;
        const size_t n = region_span(reg, ram, &p);
        uint64_t per = 0;
        if (n) {
            per = openpete_fnv1a64_init();
            fnv_fold2(reg, p, n, &per, &total);
        }
        if (out_per_region) out_per_region[r] = per;
    }
    return total;
}

/* A masked region's live bytes with the masked ones zeroed. Sized for any
 * region; only the pages a masked region reaches are ever touched. */
static uint8_t s_unmasked[RAM_BYTES] OP_GUARDED_BY(sim);

/** @brief Copy a masked region's live bytes with every masked byte set to zero.
 *
 * @param reg The region.
 * @param p Its live bytes.
 * @param n Their count, at most RAM_BYTES.
 * @return The copy, valid until the next call. */
static const uint8_t* region_unmasked(const OpenpeteStateRegion* reg, const uint8_t* p, size_t n)
    OP_REQUIRES(sim) {
    const size_t es = reg->mask_per_element != 0u && reg->elem_size != 0u ? reg->elem_size : 0u;
    memcpy(s_unmasked, p, n);
    for (uint16_t m = 0; m < reg->mask_count; m++) {
        const size_t off = reg->mask_offsets[m];
        if (es == 0u) {
            if (off < n) s_unmasked[off] = 0;
        } else if (off < es) {
            for (size_t i = off; i < n; i += es) s_unmasked[i] = 0;
        }
    }
    return s_unmasked;
}

uint64_t gameplay_digest_compute(uint64_t* per_region) OP_REQUIRES(sim) {
    const uint8_t* ram = openpete_psx_get_ram();
    for (size_t r = 0; r < openpete_state_region_count; r++) {
        const OpenpeteStateRegion* reg = &openpete_state_regions[r];
        const uint8_t* p = NULL;
        const size_t n = region_span(reg, ram, &p);
        if (n && reg->mask_count) p = region_unmasked(reg, p, n);
        per_region[r] = n ? XXH3_64bits(p, n) : 0u;
    }
    return XXH3_64bits(per_region, openpete_state_region_count * sizeof *per_region);
}

#define OPENPETE_HASH_LOG_MAX_REGIONS 128

void gameplay_hash_log_emit_header(FILE* fp, const char* algorithm) {
    fprintf(fp, "frame,vbl,%s", algorithm);
    /* One column per registered region, headed by its name. The
     * harness uses these to pinpoint which region first diverged.
     * Capped at OPENPETE_HASH_LOG_MAX_REGIONS to keep the per-frame
     * line bounded; over the cap we still emit the total hash and
     * skip extra columns (an error is logged). */
    size_t n = openpete_state_region_count;
    if (n > OPENPETE_HASH_LOG_MAX_REGIONS) {
        OPL_ERROR_F("hash-log",
                    "too many regions (%zu > %d); per-region columns truncated",
                    n, OPENPETE_HASH_LOG_MAX_REGIONS);
        n = OPENPETE_HASH_LOG_MAX_REGIONS;
    }
    for (size_t r = 0; r < n; r++) {
        const char* name = openpete_state_regions[r].name;
        fputc(',', fp);
        /* Sanitize: strip commas / newlines defensively. */
        for (const char* c = name; *c; c++) {
            fputc((*c == ',' || *c == '\n' || *c == '\r') ? '_' : *c, fp);
        }
    }
    fputc('\n', fp);
}

void gameplay_hash_log_emit(FILE* fp, unsigned frame, int vbl, uint64_t total,
                            const uint64_t* per_region) {
    size_t n = openpete_state_region_count;
    if (n > OPENPETE_HASH_LOG_MAX_REGIONS) n = OPENPETE_HASH_LOG_MAX_REGIONS;
    fprintf(fp, "%u,%d,%016llx", frame, vbl, (unsigned long long)total);
    for (size_t r = 0; r < n; r++) {
        fprintf(fp, ",%016llx", (unsigned long long)per_region[r]);
    }
    fputc('\n', fp);
}

void gameplay_hash_log_tick(FILE* fp, unsigned frame, int vbl) {
    uint64_t* per = (uint64_t*)malloc((openpete_state_region_count + 1u) * sizeof *per);
    if (!per) {
        OPL_ERROR_F("hash-log", "no memory for the row of tick %u; row dropped", frame);
        return;
    }
    const uint64_t total = gameplay_hash_compute_ex(per);
    gameplay_hash_log_emit(fp, frame, vbl, total, per);
    free(per);
}
