/* core/renderer/nr/nr_carry.h - storage helpers of the 2D carry, defined in
 * native_render.c beside the carry's runs.
 *
 * Simulation thread only. */
#ifndef OPENPETE_NR_CARRY_H
#define OPENPETE_NR_CARRY_H

#include "mod_vec.h"
#include <stddef.h>

/** @brief Grow a run sized from a carry run, without a growth log of its own.
 *
 * The carry run it follows logs the growth; an allocation failure is
 * returned to the caller, which reports it.
 * @param v The run.
 * @param elem Element size in bytes, used on first use.
 * @param n Elements required.
 * @return 1 when the run holds @p n elements, 0 when it cannot. */
int nr_carry_side_fit(mod_fvec *v, size_t elem, int n);

#endif /* OPENPETE_NR_CARRY_H */
