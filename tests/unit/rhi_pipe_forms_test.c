/* rhi_pipe_forms_test - rhi_pipe_forms.c alone: which object each form of a
 * pipeline names, and which forms need a build. Every case also holds the
 * invariant that no form is without an object. */
#include "rhi_pipe_forms.h"

#include <stdio.h>

typedef struct {
    const char *name;
    int         n;
    uint64_t    have[4];
    unsigned    used;
    uint64_t    want[RHI_PIPE_FORMS];
    int         old[RHI_PIPE_FORMS];
    int         at[RHI_PIPE_FORMS];
    unsigned    missing, need;
} forms_case;

#define NONE { -1, -1, -1, -1, -1, -1, -1, -1 }
#define ALL(x) { x, x, x, x, x, x, x, x }

static const forms_case k_case[] = {
    { "the plain form alone", 1, { 10 }, 1, { 10 }, NONE, ALL(0), 0, 0 },
    { "one filter everywhere: form 0 is it", 1, { 20 }, 2, { 0, 20 }, NONE, ALL(0), 0, 0 },
    { "two forms, two objects", 2, { 20, 10 }, 3, { 10, 20 }, NONE, { 1, 0, 1, 1, 1, 1, 1, 1 }, 0, 0 },
    { "equal create infos share one", 1, { 10 }, 7, { 10, 10, 10 }, NONE, ALL(0), 0, 0 },
    { "a failed form keeps its object", 2, { 10, 20 }, 6, { 0, 20, 30 }, { 0, 1, 0, 0, 0, 0, 0, 0 },
      { 1, 1, 0, 1, 1, 1, 1, 1 }, 4, 4 },
    { "a failed form of a new pipeline takes another's", 1, { 30 }, 6, { 0, 20, 30 }, NONE, ALL(0), 2, 2 },
    { "every form failed", 1, { 10 }, 6, { 0, 20, 30 }, ALL(0), ALL(0), 6, 6 },
    { "one build for two forms of one create info", 1, { 10 }, 7, { 10, 20, 20 }, ALL(0), ALL(0), 6, 2 },
};

/** @brief Run the cases.
 * @return 0 when every one holds, else 1. */
int main(void)
{
    int bad = 0;
    for (size_t i = 0; i < sizeof k_case / sizeof k_case[0]; i++) {
        const forms_case *c = &k_case[i];
        int at[RHI_PIPE_FORMS], wrong = 0;
        const unsigned missing = rhi_pipe_forms_assign(c->have, c->n, c->used, c->want, c->old, at);
        const unsigned need = rhi_pipe_forms_missing(c->have, c->n, c->used, c->want);
        for (int f = 0; f < RHI_PIPE_FORMS; f++) wrong |= at[f] != c->at[f] || at[f] < 0 || at[f] >= c->n;
        wrong |= missing != c->missing || need != c->need;
        if (wrong)
            printf("FAIL: %s: missing %#x need %#x at %d %d %d %d\n", c->name, missing, need, at[0], at[1], at[2], at[3]);
        bad |= wrong;
    }
    int at[RHI_PIPE_FORMS];
    const uint64_t have[1] = { 10 }, want[RHI_PIPE_FORMS] = { 10 };
    (void)rhi_pipe_forms_assign(have, 1, 1, want, NULL, at);
    bad |= at[0] != 0 || at[RHI_PIPE_FORMS - 1] != 0;
    printf("rhi_pipe_forms_test: %zu cases, %s\n", sizeof k_case / sizeof k_case[0], bad ? "FAIL" : "ok");
    return bad;
}
