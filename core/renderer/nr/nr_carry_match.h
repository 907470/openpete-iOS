/* core/renderer/nr/nr_carry_match.h - pairs the entries of one 2D capture with
 * those of the previous one, for the sub-tick lerp of the 2D carry.
 *
 * nr_carry_match_captures is the entry point; the match it returns stands
 * until its next call. Simulation thread only. */
#ifndef OPENPETE_NR_CARRY_MATCH_H
#define OPENPETE_NR_CARRY_MATCH_H

#include "nr_scene_tri.h"
#include <stdint.h>

/* The match one present's three passes build. `match[t]` is the previous-capture
 * index paired to current entry `t`, or -1; `ckey[t]` its content key;
 * `occupied[t]` whether an entry of its layer stood on its slot; `anchored[t]`
 * whether the pair came from the rigid-run or the occupancy pass, both of which
 * name the partner by evidence the capture holds rather than by content alone;
 * `ambig[t]` whether the entry's content key is held by two or more entries in
 * either capture. `prev_key[j]` is the content key of previous entry `j`. */
typedef struct carry_match {
    int32_t*  match;
    const uint32_t* prev_key;
    uint32_t* ckey;
    int8_t*   occupied;
    int8_t*   prev_taken;
    int8_t*   anchored;
    int8_t*   ambig;
} carry_match_t;

/* Per-present run tallies for the census. */
typedef struct { int runs, lerped, disagree, segmented, segs; } carry_run_stats_t;

/** @brief Return the largest distance between corresponding vertices of two triangles in screen space.
 *
 * Vertex k of @p a is compared with vertex k of @p b.
 * @param a First triangle.
 * @param b Second triangle.
 * @return The largest per-vertex distance in PSX screen pixels. */
float nr_tri_pos_dist(const scene_tri_t* a, const scene_tri_t* b);

/** @brief Match the entries of one 2D capture to those of the previous one.
 *
 * Grows the scratch to the larger capture, builds the previous capture's key
 * map and runs the passes (carry_pair_all). The scratch is one static, so
 * the function is not reentrant and the match holds until the next call.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param curr Current capture.
 * @param curr_n Current entry count.
 * @param st Receives the rigid-run pass's tallies.
 * @param paired Receives the number of entries paired, 0 when nothing could be.
 * @return The match, or NULL when the scratch cannot grow. */
const carry_match_t* nr_carry_match_captures(const scene_tri_t* prev, int prev_n,
                                             const scene_tri_t* curr, int curr_n,
                                             carry_run_stats_t* st, int* paired);

/** @brief Return whether a previous entry of a current entry's shape stands nearer to it than its partner by more than 0.5 px.
 *
 * The candidate is any previous entry other than the partner, of the
 * current entry's layer and texturing and of its shape (every vertex's
 * offset from the first within 0.5 px). The nearer entry is the likelier
 * predecessor: `crossed` is the case where it stands on `curr` exactly, and a
 * body moving less than its own period (a row of identical
 * sprites rising) pairs with a neighbour one period over only past such an
 * entry.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param curr Current entry.
 * @param self The current entry's partner.
 * @return 1 when such an entry exists, else 0. */
int nr_carry_nearer_twin(const scene_tri_t* prev, int prev_n,
                         const scene_tri_t* curr, int self);

#endif /* OPENPETE_NR_CARRY_MATCH_H */
