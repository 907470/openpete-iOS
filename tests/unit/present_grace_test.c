/* tests/unit/present_grace_test.c - the inline presenter's pre-acquire grace
 * (openpete_present_grace.h): the present limit from the pacer's deadlines,
 * the post-grace cost estimate, and the grace from both, each over a table
 * of cases with the expected value worked by hand. */

#include "openpete_present_grace.h"

#include <stdio.h>

#define MS 1000000LL
/* The VBL period in whole ns: 37609/2250000 s. */
#define VBL 16715111LL
#define FALLBACK (8 * MS)
#define CAP (40 * MS)

static int s_fail;

/** @brief Count and print a mismatch between a computed and an expected value.
 * @param what The case's name.
 * @param got The computed value.
 * @param want The expected value. */
static void expect(const char *what, long long got, long long want)
{
    if (got == want) return;
    fprintf(stderr, "FAIL %s: got %lld, want %lld\n", what, got, want);
    s_fail++;
}

/** @brief Return a tail estimate with mean @p ema over @p n spans.
 * @param ema The mean in ns.
 * @param n The spans measured.
 * @return The estimate. */
static op_present_tail_t tail(int64_t ema, int n)
{
    op_present_tail_t t = { ema, n };
    return t;
}

/** @brief Check op_present_limit against hand-worked limits. */
static void limit_cases(void)
{
    static const struct {
        const char *what;
        int64_t next_vbl, period;
        unsigned vbls;
        int64_t update, want;
    } k[] = {
        { "intermediate: the next VBL", 100 * MS, VBL, 1, 1 * MS, 100 * MS - OP_PRESENT_LIMIT_GUARD_NS },
        { "unknown gap counts as 1", 100 * MS, VBL, 0, 1 * MS, 100 * MS - OP_PRESENT_LIMIT_GUARD_NS },
        { "canonical every VBL", 100 * MS, VBL, 1, 1 * MS, 100 * MS - OP_PRESENT_LIMIT_GUARD_NS },
        { "canonical every 2 VBLs: the tick less the update VBL", 100 * MS, VBL, 2, 1 * MS,
          100 * MS + VBL - 1 * MS - OP_PRESENT_LIMIT_GUARD_NS },
        { "a gap of 3 is taken as 2", 100 * MS, VBL, 3, 1 * MS,
          100 * MS + VBL - 1 * MS - OP_PRESENT_LIMIT_GUARD_NS },
        { "update VBL not measured yet", 100 * MS, VBL, 2, 0, 100 * MS + VBL - OP_PRESENT_LIMIT_GUARD_NS },
        { "update VBL longer than a period adds nothing", 100 * MS, VBL, 2, 20 * MS,
          100 * MS - OP_PRESENT_LIMIT_GUARD_NS },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        expect(k[i].what, op_present_limit(k[i].next_vbl, k[i].period, k[i].vbls, k[i].update), k[i].want);
}

/** @brief Check op_present_grace_ns, its fallbacks and its clamps. */
static void grace_cases(void)
{
    static const struct {
        const char *what;
        int64_t now, limit, ema;
        int n;
        int64_t want;
    } k[] = {
        { "no limit published: fallback", 50 * MS, 0, 2 * MS, 8, FALLBACK },
        { "no clock: fallback", 0, 70 * MS, 2 * MS, 8, FALLBACK },
        { "tail not warm: fallback", 50 * MS, 70 * MS, 2 * MS, 7, FALLBACK },
        { "derived: limit - now - (ema + ema/4)", 50 * MS, 70 * MS, 4 * MS, 8, 15 * MS },
        { "derived above the constant", 50 * MS, 80 * MS, 2 * MS, 8, 27500000 },
        { "derived below the constant", 50 * MS, 58 * MS, 4 * MS, 8, 3 * MS },
        { "cost exactly fills the budget: 0", 50 * MS, 55 * MS, 4 * MS, 8, 0 },
        { "cost exceeds the budget: 0", 50 * MS, 54 * MS, 4 * MS, 8, 0 },
        { "limit already past: 0", 50 * MS, 49 * MS, 1 * MS, 8, 0 },
        { "unlock publishes now: 0", 50 * MS, 50 * MS, 0, 8, 0 },
        { "capped", 50 * MS, 500 * MS, 1 * MS, 8, CAP },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        const op_present_tail_t t = tail(k[i].ema, k[i].n);
        expect(k[i].what, op_present_grace_ns(k[i].now, k[i].limit, &t, FALLBACK, CAP), k[i].want);
        expect(k[i].what, op_present_grace_derived(k[i].now, k[i].limit, &t),
               k[i].limit != 0 && k[i].now != 0 && k[i].n >= OP_PRESENT_TAIL_WARMUP);
    }
}

/** @brief Check op_present_tail_learn: seeding, the 1/8 EMA, ignored spans and the warm-up count. */
static void tail_cases(void)
{
    op_present_tail_t t = tail(0, 0);
    op_present_tail_learn(&t, 0);
    op_present_tail_learn(&t, -5);
    expect("non-positive spans ignored", t.n, 0);
    op_present_tail_learn(&t, 8 * MS);
    expect("first span seeds the mean", t.ema, 8 * MS);
    op_present_tail_learn(&t, 16 * MS);
    expect("1/8 step toward the span", t.ema, 9 * MS);
    for (int i = 0; i < 20; i++) op_present_tail_learn(&t, 9 * MS);
    expect("count saturates at the warm-up", t.n, OP_PRESENT_TAIL_WARMUP);
    expect("steady span is the mean", t.ema, 9 * MS);
}

/** @brief Check the composed grace on the legacy pacer's canonical present against the constant it replaces.
 *
 * The drawing VBL is due at 0 and the update VBL at one period; the grace
 * check runs 4 ms in, the update VBL takes 0.5 ms and the post-grace cost is
 * 3 ms. The derived grace ends the present 0.5 ms before the next tick's
 * start less the update VBL, and is longer than the constant. With every
 * VBL drawing, the same check may wait only until the next VBL. */
static void composed_cases(void)
{
    const op_present_tail_t t = tail(3 * MS, OP_PRESENT_TAIL_WARMUP);
    const int64_t now = 4 * MS, cost = 3 * MS + 3 * MS / 4;
    const int64_t two = op_present_grace_ns(now, op_present_limit(VBL, VBL, 2, MS / 2), &t, FALLBACK, CAP);
    expect("gap 2: the grace", two, 2 * VBL - MS / 2 - OP_PRESENT_LIMIT_GUARD_NS - now - cost);
    expect("gap 2: present returns before the tick less the update VBL",
           now + two + cost <= 2 * VBL - MS / 2, 1);
    expect("gap 2: longer than the constant", two > FALLBACK, 1);
    const int64_t one = op_present_grace_ns(now, op_present_limit(VBL, VBL, 1, MS / 2), &t, FALLBACK, CAP);
    expect("gap 1: the grace", one, VBL - OP_PRESENT_LIMIT_GUARD_NS - now - cost);
    expect("gap 1: present returns before the next VBL", now + one + cost <= VBL, 1);
}

int main(void)
{
    limit_cases();
    grace_cases();
    tail_cases();
    composed_cases();
    if (s_fail) return 1;
    printf("present_grace_test: ok\n");
    return 0;
}
