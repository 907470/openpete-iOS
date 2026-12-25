/* core/renderer/big.c - the file a move splits. */

#include "big.h"
#include "depth.h"
#include "record.h"
#include "prof.h"
#include <stdio.h>

#define BIG_ROWS 8

static int s_rows[BIG_ROWS];

/* The scratch of a carry. */
typedef struct carry_scratch {
    int   depth;   /* reached so far */
    float at[3];
} carry_scratch_t;

static void carry_note(const carry_scratch_t *s);
static int carry_deep(int n);
static int s_carried;
static carry_scratch_t s_scratch;

/* How far one step goes. The bound below is of the same kind. */
#define CARRY_STEP 3
#define CARRY_UNUSED 11   /* nothing expands it */
#define BIG_BOUND 12

/* --- the carry ---
 * Its functions call each other in both directions. */

/** @brief Lock the carry. */
static void carry_lock(void) OP_REQUIRES(sim) { s_rows[0]++; }

static int s_carried = 7;
static carry_scratch_t s_scratch = { .depth = DEPTH, .at = { 0.5f, 1.0f, 2.0f } };

/** @brief Return how far one step carries n.
 *
 * Rounds down.
 * @param n Entries.
 * @param r The record it starts from.
 * @return The step. */
static int carry_step(int n, const record_t *r)
{
    static int s_calls = 2;
    OP_PROF_SCOPE("carry.step");
    int step = n / CARRY_STEP;
    int rest = n % CARRY_STEP;
    s_calls++;
    s_calls += rest;
    return step + r->v + s_calls;
}

#ifdef HIDE_DEBUG_FLAGS
/** @brief Return 0: the probe is compiled out.
 * @return 0. */
static int carry_probe(void) { return 0; }
#else
/** @brief Return the probe's level.
 * @return The level. */
static int carry_probe(void) { return 2; }
#endif

/** @brief Return the deepest carry of n entries.
 *
 * Calls carry_step for the first row.
 * @param n Entries.
 * @param rows Rows,
 *        one per step.
 * @return The depth. */
static int carry_depth(int n,
                       const int *rows) OP_REQUIRES(sim)
{
    record_t r = { n };
#if defined(_WIN32)
    int base = 1;
#elif defined(__APPLE__)
    int base = 2;
#else
    int base = 3;
#endif
    s_scratch.depth = DEPTH + base + carry_probe();
    extern int s_carried;
    s_carried++;
    carry_note(&s_scratch);
    return rows[0] + carry_step(n, &r) + carry_deep(n);
}

/** @brief Say where the scratch stands.
 * @param s The scratch. */
static void carry_note(const carry_scratch_t *s) { printf("[carry_depth] %d %s\n", s->depth, __FILE__); }

/** @brief Return a number no other uses.
 * @return It. */
static int big_other(void) { return BIG_BOUND + (int)s_scratch.at[0]; }

/** @brief Return twice n, the entry the carry calls last.
 * @param n Entries.
 * @return The double. */
static int carry_deep(int n) { return 2 * n; }

int big_run(int n)
{
    carry_lock();
    return carry_depth(n, s_rows) + big_other() + carry_deep(1);
}
