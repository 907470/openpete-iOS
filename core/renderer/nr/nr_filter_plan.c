/* core/renderer/nr/nr_filter_plan.c - which texel filter each kind of surface
 * draws with (nr_filter_plan.h). */
#include "nr_filter_plan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openpete_mod_api.h"   /* OP_CHAN_* */

enum { CHANS = 16 };

/* The channels a filter reaches, by OP_CHAN_* value. */
static const char *const k_chan[CHANS] = {
    [OP_CHAN_MOBY] = "moby", [OP_CHAN_TERRAIN] = "terrain", [OP_CHAN_PLAYER] = "player", [OP_CHAN_FLAME] = "flame",
    [OP_CHAN_PARTICLE] = "particle", [OP_CHAN_SHADOW] = "shadow", [OP_CHAN_TRACER] = "tracer",
};

const char *nr_filter_channel(int chan) { return chan >= 0 && chan < CHANS ? k_chan[chan] : NULL; }

int nr_filter_named(const char *name, size_t n)
{
    static const struct { const char *name; int filter; } k_names[] = {
        { "nearest", RHI_TEX_FILTER_NEAREST },
        { "bilinear", RHI_TEX_FILTER_SCENE_BOUND },
        { "0", RHI_TEX_FILTER_NEAREST },
        { "3", RHI_TEX_FILTER_BILINEAR_HALF_DRAWN },
        { "3i", RHI_TEX_FILTER_BILINEAR_HALF_ART },
        { "3ic", RHI_TEX_FILTER_BILINEAR_HALF_ART_CUT },
        { "4i", RHI_TEX_FILTER_BILINEAR_INT },
        { "4ib", RHI_TEX_FILTER_BILINEAR_INT_ART },
        { "1t", RHI_TEX_FILTER_BILINEAR_HALF_FREE },
        { "3s", RHI_TEX_FILTER_SCENE_BOUND },
        { "3sf", RHI_TEX_FILTER_SCENE_FREE },
        { "3sc", RHI_TEX_FILTER_SCENE_CLEAR },
        { "3sd", RHI_TEX_FILTER_SCENE_DIAG },
        { "3sp", RHI_TEX_FILTER_SCENE_PAINT },
        { "3sr", RHI_TEX_FILTER_SCENE_REACH },
        { "3su", RHI_TEX_FILTER_SCENE_UNCOVERED },
        { "3sb", RHI_TEX_FILTER_SCENE_BEHIND },
    };
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
        if (strlen(k_names[i].name) == n && memcmp(k_names[i].name, name, n) == 0) return k_names[i].filter;
    return -1;
}

const char *nr_filter_name(int filter)
{
    if (filter == RHI_TEX_FILTER_NEAREST) return "nearest";
    return filter == RHI_TEX_FILTER_SCENE_BOUND ? "bilinear" : "harness form";
}

/** @brief Return the form of a filter in a plan, giving it the next free one when it has none; 0 for nearest and for one more than the forms hold.
 * @param p The plan.
 * @param from The form of the plan before that each form follows, filled in with the form.
 * @param filter An RHI_TEX_FILTER_* value.
 * @param of The mod's filter, NULL for the engine's.
 * @param old The form of the plan before that this one follows; the same for all where that does not count.
 * @return The form. */
static int form_of(nr_filter_plan *p, int from[RHI_PIPE_FORMS], int filter, const openpete_filter_t *of, int old)
{
    int f = 1;
    if (filter == RHI_TEX_FILTER_NEAREST) return 0;
    while (f < RHI_PIPE_FORMS && p->tex.filter[f] && !(p->tex.filter[f] == filter && p->of[f] == of && from[f] == old)) f++;
    if (f == RHI_PIPE_FORMS) return 0;
    from[f] = old;
    p->tex.filter[f] = (uint8_t)filter;
    p->of[f] = of;
    p->tex.own[f] = openpete_filter_own(of);
    if (of) p->tex.reach[f] = of->footprint == OPENPETE_FILTER_2X2 ? 1 : 2;
    return f;
}

/* A form's number in rhi_tex_forms.map, which holds one for each of the seven channels. */
enum { FORM_NO_BITS = 3 };
_Static_assert(RHI_PIPE_FORMS <= 1 << FORM_NO_BITS && OPENPETE_TEXTURE_FILTERS_MAX * FORM_NO_BITS <= 32, "the map holds the form of each channel");

/** @brief Make the plan of a filter for each channel: form 0 for nearest, one form for each other filter, in channel order.
 *
 * A filter more than the forms hold draws nearest; seven channels name seven
 * at most.
 * @param filter The filter of each channel, by OP_CHAN_* value; the rest is not read.
 * @param of The mod's filter of each channel; NULL when all are the engine's.
 * @param before The plan by whose forms channels with one filter are kept apart (nr_filter_plan_next), or NULL.
 * @return The plan. */
static nr_filter_plan plan_of(const int filter[CHANS], const openpete_filter_t *const *of, const nr_filter_plan *before)
{
    nr_filter_plan p = { .tex = { 0 } };
    int from[RHI_PIPE_FORMS] = { 0 };
    for (int c = 0; c < CHANS; c++) {
        if (!k_chan[c]) continue;
        const int f = form_of(&p, from, filter[c], of ? of[c] : NULL, before ? before->choice.form[c] : 0);
        p.tex.used |= (uint8_t)(1u << f);
        p.tex.map = p.tex.map << FORM_NO_BITS | (uint32_t)f;
        p.choice.form[c] = (uint8_t)f;
    }
    p.tex.terrain = p.choice.form[OP_CHAN_TERRAIN];
    /* With one form for every channel the rest takes it too, so that no run
     * is divided by it. */
    const int one = p.choice.form[OP_CHAN_MOBY];
    for (int c = 0; c < CHANS; c++)
        if (!k_chan[c] && p.tex.used == 1u << one) p.choice.form[c] = (uint8_t)one;
    return p;
}

_Static_assert(OPENPETE_TEXTURE_FILTER_CHANNELS <= CHANS, "a table's channels are among the tags'");

nr_filter_plan nr_filter_plan_of_mod(const openpete_texture_filter_table_t *t)
{
    int filter[CHANS] = { 0 };
    const openpete_filter_t *of[CHANS] = { 0 };
    for (int c = 0; c < OPENPETE_TEXTURE_FILTER_CHANNELS; c++) {
        if (t->channel[c] < 0 || t->channel[c] >= t->filters) continue;
        of[c] = t->filter[t->channel[c]];
        filter[c] = RHI_TEX_FILTER_SCENE_BOUND;
    }
    nr_filter_plan p = plan_of(filter, of, NULL);
    p.table = t->serial;
    snprintf(p.mod, sizeof p.mod, "%s", t->id);
    return p;
}

bool nr_filter_plan_same(const nr_filter_plan *a, const nr_filter_plan *b)
{
    return rhi_tex_forms_same(a->tex, b->tex) && memcmp(a->choice.form, b->choice.form, sizeof a->choice.form) == 0;
}

bool nr_filter_plan_alike(const nr_filter_plan *a, const nr_filter_plan *b)
{
    bool alike = true;
    for (int c = 0; c < CHANS; c++) {
        const int f = a->choice.form[c], g = b->choice.form[c];
        if (k_chan[c]) alike &= a->tex.filter[f] == b->tex.filter[g] && a->of[f] == b->of[g];
    }
    return alike;
}

nr_filter_plan nr_filter_plan_next(const nr_filter_plan *want, const nr_filter_plan *drawn, bool whole)
{
    const bool alike = nr_filter_plan_alike(want, drawn);
    if (alike ? whole : !nr_filter_plan_by_mod(want) && !nr_filter_plan_by_mod(drawn)) return *want;
    nr_filter_plan p = *drawn;
    if (!alike) {
        int filter[CHANS];
        const openpete_filter_t *of[CHANS];
        for (int c = 0; c < CHANS; c++) {
            filter[c] = want->tex.filter[want->choice.form[c]];
            of[c] = want->of[want->choice.form[c]];
        }
        p = plan_of(filter, of, drawn);
    }
    p.table = want->table;
    memcpy(p.mod, want->mod, sizeof p.mod);
    return p;
}

bool nr_filter_plan_by_mod(const nr_filter_plan *p)
{
    bool has = false;
    for (int f = 0; f < RHI_PIPE_FORMS; f++) has |= p->of[f] != NULL;
    return has;
}

unsigned nr_filter_plan_channels(const nr_filter_plan *p, int f)
{
    unsigned m = 0;
    for (int c = 0; c < CHANS; c++)
        if (k_chan[c] && p->choice.form[c] == f) m |= 1u << c;
    return m;
}

void nr_filter_plan_was(nr_filter_plan *p, const nr_filter_plan *before)
{
    for (int f = 0; f < RHI_PIPE_FORMS; f++) p->tex.was[f] = (uint8_t)(before->tex.terrain + 1u);
    for (int c = CHANS - 1; c >= 0; c--)
        if (k_chan[c]) p->tex.was[p->choice.form[c]] = (uint8_t)(before->choice.form[c] + 1u);
}

_Static_assert(RHI_TEX_FILTERS <= 16, "a filter fits its four bits of the word");
_Static_assert(OP_CHAN_TRACER == 8, "the channels are 1 to 8 and fill the word");

uint32_t nr_filter_plan_word(const nr_filter_plan *p)
{
    uint32_t w = 0;
    for (int c = 0; c < CHANS; c++)
        if (k_chan[c]) w |= (uint32_t)p->tex.filter[p->choice.form[c]] << 4 * (c - 1);
    return w;
}

nr_filter_plan nr_filter_plan_of(uint32_t word)
{
    int filter[CHANS] = { 0 };
    for (int c = 1; c <= OP_CHAN_TRACER; c++) filter[c] = (int)(word >> 4 * (c - 1) & 15u);
    return plan_of(filter, NULL, NULL);
}

nr_filter_plan nr_filter_plan_one(int filter)
{
    int all[CHANS];
    for (int c = 0; c < CHANS; c++) all[c] = filter;
    return plan_of(all, NULL, NULL);
}

/** @brief Read one entry of a table, `channel:filter`.
 * @param s The entry.
 * @param n Its length.
 * @param filter The filter each channel was given so far, -1 for none; the entry's is written.
 * @param any Receives the filter of an `any` entry.
 * @return 1, or 0 when it is no entry or names a channel twice. */
static int table_entry(const char *s, size_t n, int filter[CHANS], int *any)
{
    const char *colon = memchr(s, ':', n);
    if (!colon) return 0;
    const size_t cn = (size_t)(colon - s);
    const int f = nr_filter_named(colon + 1, n - cn - 1u);
    int *to = cn == 3u && memcmp(s, "any", 3) == 0 ? any : NULL;
    for (int c = 0; c < CHANS && !to; c++)
        if (k_chan[c] && strlen(k_chan[c]) == cn && memcmp(k_chan[c], s, cn) == 0) to = &filter[c];
    if (f < 0 || !to || *to >= 0) return 0;
    *to = f;
    return 1;
}

/** @brief Read one table into a plan.
 * @param s The table.
 * @param n Its length.
 * @param out Receives the plan.
 * @return 1, or 0 when an entry is wrong. */
static int table_read(const char *s, size_t n, nr_filter_plan *out)
{
    int filter[CHANS], any = -1;
    for (int c = 0; c < CHANS; c++) filter[c] = -1;
    for (const char *const end = s + n; s <= end;) {
        const char *comma = memchr(s, ',', (size_t)(end - s));
        const size_t en = (size_t)((comma ? comma : end) - s);
        if (!table_entry(s, en, filter, &any)) return 0;
        s += en + 1u;
    }
    for (int c = 0; c < CHANS; c++)
        if (filter[c] < 0) filter[c] = any >= 0 ? any : RHI_TEX_FILTER_NEAREST;
    *out = plan_of(filter, NULL, NULL);
    return 1;
}

int nr_filter_plan_table(const char *text, unsigned vbl, unsigned still, nr_filter_plan *out)
{
    nr_filter_plan at = { .tex = { 0 } };
    for (int first = 1; text; first = 0) {
        unsigned from = 0;
        const int paused = !first && *text == 'p';
        text += paused;
        if (!first) {
            char *eq = NULL;
            from = (unsigned)strtoul(text, &eq, 10);
            if (eq == text || *eq != '=') return 0;
            text = eq + 1;
        }
        const size_t n = strcspn(text, ";");
        nr_filter_plan p;
        if (!table_read(text, n, &p)) return 0;
        if (first || (paused ? still : vbl) >= from) at = p;
        text = text[n] ? text + n + 1 : NULL;
    }
    *out = at;
    return 1;
}

/** @brief Write the name of a form's filter for the log: the engine's, or a mod's by the first digits of its key.
 * @param p The plan.
 * @param f The form.
 * @param out Receives the name.
 * @return @p out. */
static const char *form_text(const nr_filter_plan *p, int f, char out[24])
{
    if (p->of[f]) snprintf(out, 24, "mod filter %.8s", p->of[f]->key);
    else snprintf(out, 24, "%s", nr_filter_name(p->tex.filter[f]));
    return out;
}

void nr_filter_plan_text(const nr_filter_plan *p, char *out, size_t size)
{
    char name[24];
    int same = 1, at = 0;
    const int moby = p->choice.form[OP_CHAN_MOBY];
    for (int c = 0; c < CHANS; c++)
        if (k_chan[c]) same &= p->tex.filter[p->choice.form[c]] == p->tex.filter[moby] && p->of[p->choice.form[c]] == p->of[moby];
    if (same) {
        snprintf(out, size, "%s", form_text(p, moby, name));
        return;
    }
    if (size) out[0] = 0;
    for (int c = 0; c < CHANS; c++) {
        const int f = p->choice.form[c];
        if (!k_chan[c] || !f || at < 0 || (size_t)at >= size) continue;
        at += snprintf(out + at, size - (size_t)at, "%s%s:%s", at ? "," : "", k_chan[c], form_text(p, f, name));
    }
}
