/* mod_spv_walk.h - the step from one SPIR-V instruction to the next, for
 * readers of modules that may be malformed.
 *
 * A module is a header of five words and then instructions; the high half
 * of an instruction's first word counts its words, the low half is its
 * opcode. */
#ifndef OPENPETE_MOD_SPV_WALK_H
#define OPENPETE_MOD_SPV_WALK_H

#include <stddef.h>
#include <stdint.h>

/** @brief Return the word count of the instruction at a word index, or 0 when it is malformed.
 *
 * @param w The module words.
 * @param n The word count.
 * @param i The instruction's first word; at or past n reads as 0.
 * @return The instruction's word count, 0 for a zero count or one that runs past the module. */
static inline uint32_t ins_len(const uint32_t* w, size_t n, size_t i) {
    if (i >= n) return 0;
    const uint32_t wc = w[i] >> 16;
    return (wc == 0 || wc > n - i) ? 0 : wc;
}

#endif /* OPENPETE_MOD_SPV_WALK_H */
