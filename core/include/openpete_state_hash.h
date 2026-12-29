/* core/include/openpete_state_hash.h - the per-tick hashes of the
 * gameplay-state regions (openpete_state_regions, openpete_psx.h).
 *
 * Two algorithms cover the same bytes. FNV-1a-64 is the format of every
 * stored and cross-program value: the .psxtrace goldens, the reference
 * emulator's dumpers and --gameplay-hash-log. XXH3-64 is what the bug-report
 * recorder computes on every tick, about an order of magnitude cheaper. A
 * CSV of either names its algorithm in the header's third column, and values
 * of different algorithms are never comparable. */
#ifndef OPENPETE_STATE_HASH_H
#define OPENPETE_STATE_HASH_H

#include "openpete_thread_roles.h"

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The header's third column: the algorithm of the total and region hashes. */
#define GAMEPLAY_HASH_FNV  "fnv1a64"
#define GAMEPLAY_HASH_XXH3 "xxh3_64"

/** @brief Compute the FNV-1a-64 hash over every registered gameplay-state region, and optionally one hash per region.
 *
 * Any change to gameplay state appears as a hash divergence at the first
 * tick the change reaches a registered region; the per-region hashes name
 * that region without a RAM dump. Indirect regions read their base pointer
 * from RAM and are skipped when it is NULL or its slot lies outside RAM;
 * END_PTR, COUNT and SENTINEL kinds clamp the hashed length to the live
 * part of the pool. Bytes at a region's mask offsets are excluded from both
 * the per-region and the total hash.
 * @param out_per_region NULL, or an array of at least
 *        openpete_state_region_count slots receiving each region's hash;
 *        0 marks a skipped region.
 * @return The total hash: one FNV-1a-64 over the bytes of all regions in
 *         registration order. */
uint64_t gameplay_hash_compute_ex(uint64_t* out_per_region);

/** @brief Compute the XXH3-64 hash of every registered gameplay-state region and a total over them.
 *
 * Covers exactly the bytes gameplay_hash_compute_ex covers. A masked byte
 * counts as zero, so its value never reaches the hash.
 * @param per_region At least openpete_state_region_count slots receiving
 *        each region's hash; 0 marks a skipped region.
 * @return The total: XXH3-64 of the per-region hashes. */
uint64_t gameplay_digest_compute(uint64_t* per_region) OP_REQUIRES(sim);

/** @brief Write a gameplay hash CSV's header: frame, vbl, the algorithm and one column per region.
 *
 * A region name has commas, CR and LF replaced by '_'. More than
 * OPENPETE_HASH_LOG_MAX_REGIONS regions log an error and truncate the
 * columns to that many.
 * @param fp The file.
 * @param algorithm GAMEPLAY_HASH_FNV or GAMEPLAY_HASH_XXH3. */
void gameplay_hash_log_emit_header(FILE* fp, const char* algorithm);

/** @brief Append one gameplay hash CSV row: frame, vbl, the total hash and each region hash in hex.
 *
 * The row carries at most OPENPETE_HASH_LOG_MAX_REGIONS region columns,
 * matching the header.
 * @param fp The file.
 * @param frame The tick counter.
 * @param vbl The VBL counter.
 * @param total The total hash.
 * @param per_region One hash per registered region. */
void gameplay_hash_log_emit(FILE* fp, unsigned frame, int vbl, uint64_t total,
                            const uint64_t* per_region);

/** @brief Hash the state in RAM with gameplay_hash_compute_ex and append its row to the --gameplay-hash-log file.
 *
 * @param fp The log file.
 * @param frame The tick counter.
 * @param vbl The VBL counter. */
void gameplay_hash_log_tick(FILE* fp, unsigned frame, int vbl);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_STATE_HASH_H */
