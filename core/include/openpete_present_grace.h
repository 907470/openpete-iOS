/* openpete_present_grace.h - the inline presenter's pre-acquire grace: how
 * long it may wait for a submission still rendering to a swapchain image
 * before it refuses the present, as pure functions of the pacer's deadlines
 * and the present's measured cost.
 *
 * The inline presenter runs on the sim's thread, so a wait there delays the
 * sim. The host loop publishes a limit, the latest instant the present may
 * return without the next tick starting late; the presenter measures what a
 * present costs after the wait (the acquire, the recording, the submit and
 * the queue present) and waits only until that cost still fits before the
 * limit.
 *
 * Leaf header: no openpete dependencies, so the unit test drives it. */

#ifndef OPENPETE_PRESENT_GRACE_H
#define OPENPETE_PRESENT_GRACE_H

#include <stdint.h>

/* Kept between the present's predicted return and the limit, for the host
 * loop's work after the render (the present's records, the loop tail). The
 * eager producer stops the same distance before a sim deadline. */
#define OP_PRESENT_LIMIT_GUARD_NS 500000

/* Tail spans measured before the derived grace replaces the fallback. */
#define OP_PRESENT_TAIL_WARMUP 8

/* The cost of a present after its grace: an EMA of the measured spans. */
typedef struct {
    int64_t ema;   /* mean span in ns, weight 1/8 */
    int     n;     /* spans measured, saturated at OP_PRESENT_TAIL_WARMUP */
} op_present_tail_t;

/** @brief Fold one present's post-grace span into the tail estimate.
 *
 * A span of 0 or less carries no measurement and is ignored.
 * @param t The estimate.
 * @param span_ns The span from the grace's end to the present's return, ns. */
static inline void op_present_tail_learn(op_present_tail_t *t, int64_t span_ns)
{
    if (span_ns <= 0) return;
    t->ema = t->n ? (t->ema * 7 + span_ns) / 8 : span_ns;
    if (t->n < OP_PRESENT_TAIL_WARMUP) t->n++;
}

/** @brief Return the instant an inline present must return by so that the next tick starts on its deadline.
 *
 * @p vbls_to_tick is how many VBLs after the present's own VBL the game is
 * expected to draw next: 1 for an intermediate present (the next VBL may
 * draw, and the shed predictor admitted the present against it) and for a
 * canonical present one VBL after the previous canonical; 2 for a canonical
 * present two or more VBLs after the previous one. Values above 2 are taken
 * as 2, since a longer gap is a lag or a load and not a cadence. With 2, the
 * VBL in between does not draw, so its deadline may pass as long as it
 * still runs to completion before the tick's: the limit is the tick's
 * deadline less that VBL's mean execution.
 * @param next_vbl_ns The deadline of the VBL after the present's (the pacer's present deadline).
 * @param vbl_period_ns The sim (VBL) period.
 * @param vbls_to_tick VBLs until the next drawing VBL, as above; 0 counts as 1.
 * @param update_vbl_ns The mean execution of a VBL that does not draw.
 * @return The limit on the deadline's clock, OP_PRESENT_LIMIT_GUARD_NS before the tick's start. */
static inline int64_t op_present_limit(int64_t next_vbl_ns, int64_t vbl_period_ns,
                                       unsigned vbls_to_tick, int64_t update_vbl_ns)
{
    const int64_t between = vbls_to_tick >= 2 ? vbl_period_ns - update_vbl_ns : 0;
    return next_vbl_ns + (between > 0 ? between : 0) - OP_PRESENT_LIMIT_GUARD_NS;
}

/** @brief Return whether the grace can be derived: a published limit, a clock, and a warm tail estimate.
 *
 * A limit of 0 is none published (a present outside the host loop's
 * present phase); @p now_ns 0 is no clock installed.
 * @param now_ns The instant of the check, on the limit's clock.
 * @param limit_ns The published limit, 0 for none.
 * @param tail The post-grace cost estimate.
 * @return Nonzero when op_present_grace_ns derives the grace. */
static inline int op_present_grace_derived(int64_t now_ns, int64_t limit_ns,
                                           const op_present_tail_t *tail)
{
    return limit_ns != 0 && now_ns != 0 && tail->n >= OP_PRESENT_TAIL_WARMUP;
}

/** @brief Return how long the inline presenter may wait for a busy swapchain image before it refuses the present.
 *
 * Derived: the limit, less now, less the tail bound (the tail EMA plus a
 * quarter, the bound the shed predictor puts on a present's cost), clamped
 * to [0, @p cap]. 0 means the present is refused at once when an image is
 * busy: any wait would make the next tick late. The fallback applies where
 * op_present_grace_derived refuses.
 * @param now_ns The instant of the check, on the limit's clock.
 * @param limit_ns The published limit, 0 for none.
 * @param tail The post-grace cost estimate.
 * @param fallback_ns The grace when no derivation is possible.
 * @param cap_ns The largest grace derived.
 * @return The grace in ns. */
static inline int64_t op_present_grace_ns(int64_t now_ns, int64_t limit_ns,
                                          const op_present_tail_t *tail,
                                          int64_t fallback_ns, int64_t cap_ns)
{
    if (!op_present_grace_derived(now_ns, limit_ns, tail)) return fallback_ns;
    const int64_t g = limit_ns - now_ns - (tail->ema + tail->ema / 4);
    return g <= 0 ? 0 : g > cap_ns ? cap_ns : g;
}

#endif /* OPENPETE_PRESENT_GRACE_H */
