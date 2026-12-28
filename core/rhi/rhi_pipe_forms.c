/* rhi_pipe_forms.c - which built object each form of a pipeline names
 * (rhi_pipe_forms.h). */
#include "rhi_pipe_forms.h"

/** @brief Return the index of a key among some keys, -1 when it is not there.
 * @param have The keys.
 * @param n Their count.
 * @param key The key.
 * @return The index of its first place, or -1. */
static int key_at(const uint64_t *have, int n, uint64_t key)
{
    for (int i = 0; i < n; i++)
        if (have[i] == key) return i;
    return -1;
}

unsigned rhi_pipe_forms_assign(const uint64_t *have, int n, unsigned used, const uint64_t want[RHI_PIPE_FORMS],
                               const int old[RHI_PIPE_FORMS], int at[RHI_PIPE_FORMS])
{
    unsigned missing = 0;
    int own = -1, low = -1;   /* the first object a used form owns; the lowest form in use */
    for (int f = 0; f < RHI_PIPE_FORMS; f++) {
        at[f] = -1;
        if (!(used >> f & 1u)) continue;
        if (low < 0) low = f;
        at[f] = key_at(have, n, want[f]);
        if (own < 0) own = at[f];
        if (at[f] >= 0) continue;
        missing |= 1u << f;
        at[f] = old ? old[f] : -1;
    }
    for (int f = 0; f < RHI_PIPE_FORMS; f++)
        if ((used >> f & 1u) && at[f] < 0) at[f] = own >= 0 ? own : 0;
    for (int f = 0; f < RHI_PIPE_FORMS; f++)
        if (!(used >> f & 1u)) at[f] = low >= 0 ? at[low] : 0;
    return missing;
}

unsigned rhi_pipe_forms_missing(const uint64_t *have, int n, unsigned used, const uint64_t want[RHI_PIPE_FORMS])
{
    unsigned need = 0;
    for (int f = 0; f < RHI_PIPE_FORMS; f++) {
        if (!(used >> f & 1u) || key_at(have, n, want[f]) >= 0) continue;
        int twice = 0;
        for (int g = 0; g < f; g++) twice |= (need >> g & 1u) && want[g] == want[f];
        if (!twice) need |= 1u << f;
    }
    return need;
}
