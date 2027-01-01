/* nr_filter_plan_test - nr_filter_plan.c alone: the plan a filter or a table
 * stands for, and the texts that are no table. */
#include "nr_filter_plan.h"

#include <stdio.h>
#include <string.h>

#include "openpete_mod_api.h"

enum { N = RHI_TEX_FILTER_NEAREST, B = RHI_TEX_FILTER_SCENE_BOUND, F = RHI_TEX_FILTER_SCENE_FREE };

static int s_bad;

/** @brief Hold a plan to the filter each channel must draw with and to the forms in use.
 * @param what The case.
 * @param p The plan.
 * @param terrain The terrain's filter.
 * @param moby The mobys'.
 * @param rest Every other channel's.
 * @param used The forms in use. */
static void hold(const char *what, const nr_filter_plan *p, int terrain, int moby, int rest, unsigned used)
{
    int wrong = p->tex.used != used || p->tex.filter[p->tex.terrain] != terrain;
    for (int c = 0; c < 16; c++) {
        const int f = nr_filter_form(&p->choice, (uint32_t)c << 28 | 7u);
        const int want = c == OP_CHAN_TERRAIN ? terrain : c == OP_CHAN_MOBY ? moby : rest;
        wrong |= nr_filter_channel(c) ? !(p->tex.used >> f & 1u) || p->tex.filter[f] != want : f != (used == 2);
    }
    /* One form for all, and only then, divides no run. */
    wrong |= (nr_filter_split(&p->choice) == NULL) != ((used & (used - 1u)) == 0u);
    const nr_filter_plan again = nr_filter_plan_of(nr_filter_plan_word(p));
    wrong |= again.tex.used != p->tex.used || memcmp(again.choice.form, p->choice.form, sizeof again.choice.form) != 0;
    if (wrong) printf("FAIL: %s (used %#x)\n", what, p->tex.used);
    s_bad |= wrong;
}

/** @brief Hold what a mod's table makes: which channels share a form, whose filter each form has, how far each reads, and what each was before; the lowest bit of a filter's id says that it reads numbers, whatever its key. */
static void by_mod(void)
{
    static const openpete_filter_t narrow = { .footprint = OPENPETE_FILTER_2X2, .key = "00000000000000a1ff" }, wide = { .footprint = OPENPETE_FILTER_5X5, .key = "00000000000000b2ff", .params = 1 };
    openpete_texture_filter_table_t t = { .serial = 9, .by_mod = 1, .filters = 2, .filter = { &wide, &narrow } };
    memset(t.channel, -1, sizeof t.channel);
    t.channel[OP_CHAN_MOBY] = t.channel[OP_CHAN_SHADOW] = 0;
    t.channel[OP_CHAN_TERRAIN] = t.channel[OP_CHAN_TRACER] = 1;
    const nr_filter_plan p = nr_filter_plan_of_mod(&t);
    const int moby = nr_filter_form(&p.choice, (uint32_t)OP_CHAN_MOBY << 28), ground = nr_filter_form(&p.choice, (uint32_t)OP_CHAN_TERRAIN << 28);
    int wrong = p.table != 9 || p.tex.used != 7 || p.choice.form[OP_CHAN_PLAYER] != 0 || p.tex.terrain != ground || !nr_filter_plan_by_mod(&p);
    wrong |= p.choice.form[OP_CHAN_SHADOW] != moby || p.choice.form[OP_CHAN_TRACER] != ground || p.of[moby] != &wide || p.of[ground] != &narrow || p.of[0];
    wrong |= p.tex.own[moby] != 0xb3 || p.tex.own[ground] != 0xa0 || p.tex.own[0] || p.tex.filter[moby] != B || p.tex.filter[ground] != B;
    wrong |= p.tex.reach[moby] != 2 || p.tex.reach[ground] != 1 || rhi_tex_forms_models_reach(p.tex) != 2;
    wrong |= nr_filter_plan_channels(&p, moby) != (1u << OP_CHAN_MOBY | 1u << OP_CHAN_SHADOW) || nr_filter_plan_channels(&p, ground) != (1u << OP_CHAN_TERRAIN | 1u << OP_CHAN_TRACER);
    if (wrong) printf("FAIL: a mod's table\n");
    s_bad |= wrong;
    /* The same filters the other way round: the numbers change places with them. */
    t.channel[OP_CHAN_MOBY] = t.channel[OP_CHAN_SHADOW] = 1;
    t.channel[OP_CHAN_TERRAIN] = t.channel[OP_CHAN_TRACER] = 0;
    nr_filter_plan q = nr_filter_plan_of_mod(&t);
    nr_filter_plan_was(&q, &p);
    wrong = nr_filter_plan_same(&p, &q) || q.tex.was[q.choice.form[OP_CHAN_MOBY]] != moby + 1 || q.tex.was[q.choice.form[OP_CHAN_TERRAIN]] != ground + 1 ||
            q.tex.was[q.choice.form[OP_CHAN_PLAYER]] != 1;
    /* Two forms become one: it was what its lowest channel had. */
    for (int c = 0; c < OPENPETE_TEXTURE_FILTER_CHANNELS; c++) t.channel[c] = 0;
    q = nr_filter_plan_of_mod(&t);
    nr_filter_plan_was(&q, &p);
    wrong |= q.tex.used != 2 || q.choice.form[0] != 1 || q.tex.was[1] != moby + 1;
    if (wrong) printf("FAIL: what a form was before\n");
    s_bad |= wrong;
    /* Another serial draws alike. */
    nr_filter_plan again = p;
    again.table = 10;
    again.choice.serial = 3;
    if (!nr_filter_plan_same(&p, &again)) { printf("FAIL: two tables that draw alike\n"); s_bad = 1; }
    memset(t.channel, -1, sizeof t.channel);
    q = nr_filter_plan_of_mod(&t);
    if (nr_filter_plan_by_mod(&q) || q.tex.used != 1) { printf("FAIL: a mod that draws nearest everywhere\n"); s_bad = 1; }
}

/** @brief Hold one statement.
 * @param what The statement.
 * @param holds Whether it does. */
static void so(const char *what, bool holds)
{
    if (!holds) printf("FAIL: %s\n", what);
    s_bad |= !holds;
}

/** @brief Hold the way from a plan drawn to the one wanted: surfaces with one filter that drew two stay apart until the picture is whole. */
static void on_the_way(void)
{
    static const openpete_filter_t wide = { .footprint = OPENPETE_FILTER_5X5, .key = "00000000000000b2ff" }, narrow = { .footprint = OPENPETE_FILTER_2X2, .key = "00000000000000a1ff" },
                                   next = { .footprint = OPENPETE_FILTER_2X2, .key = "00000000000000c3ff" };
    openpete_texture_filter_table_t t = { .serial = 1, .by_mod = 1, .id = "one", .filters = 2, .filter = { &wide, &narrow } };
    memset(t.channel, -1, sizeof t.channel);
    t.channel[OP_CHAN_MOBY] = t.channel[OP_CHAN_SHADOW] = 0;
    t.channel[OP_CHAN_TERRAIN] = 1;
    nr_filter_plan drawn = nr_filter_plan_of_mod(&t);
    openpete_texture_filter_table_t u = { .serial = 2, .by_mod = 1, .id = "two", .filters = 1, .filter = { &next } };
    memset(u.channel, 0, sizeof u.channel);
    const nr_filter_plan want = nr_filter_plan_of_mod(&u);
    so("one form in the plan wanted", want.tex.used == 2);
    for (int whole = 0; whole < 2; whole++) {   /* what is drawn before the change may be whole or not */
        nr_filter_plan p = nr_filter_plan_next(&want, &drawn, whole);
        const int moby = p.choice.form[OP_CHAN_MOBY], ground = p.choice.form[OP_CHAN_TERRAIN], player = p.choice.form[OP_CHAN_PLAYER];
        so("three forms for the three before", moby != ground && moby != player && ground != player && p.choice.form[OP_CHAN_SHADOW] == moby);
        so("all of the one filter", p.of[moby] == &next && p.of[ground] == &next && p.of[player] == &next && nr_filter_plan_alike(&p, &want));
        so("of the table wanted", p.table == 2 && !strcmp(p.mod, "two"));
        nr_filter_plan_was(&p, &drawn);
        so("each after its own", p.tex.was[moby] == drawn.choice.form[OP_CHAN_MOBY] + 1 && p.tex.was[ground] == drawn.choice.form[OP_CHAN_TERRAIN] + 1 &&
                                 p.tex.was[player] == drawn.choice.form[OP_CHAN_PLAYER] + 1);
        char text[64], one[64];
        nr_filter_plan_text(&p, text, sizeof text);
        nr_filter_plan_text(&want, one, sizeof one);
        so("one name", !strcmp(text, one));
        const nr_filter_plan still = nr_filter_plan_next(&want, &p, false), last = nr_filter_plan_next(&want, &p, true);
        so("apart while a material waits", nr_filter_plan_same(&still, &p));
        so("together once the picture is whole", nr_filter_plan_same(&last, &want));
        const nr_filter_plan rest = nr_filter_plan_next(&want, &last, true);
        so("and so it stays", nr_filter_plan_same(&rest, &want));
    }
    /* The same surfaces from one mod's filter to another's. */
    u.filter[0] = &wide;
    const nr_filter_plan before = nr_filter_plan_of_mod(&u);
    const nr_filter_plan at_once = nr_filter_plan_next(&want, &before, false);
    so("another filter is taken while a material waits", at_once.of[at_once.choice.form[OP_CHAN_MOBY]] == &next);
    /* From the engine's filters to a mod's, and back. */
    nr_filter_plan own;
    (void)nr_filter_plan_table("terrain:bilinear", 0, 0, &own);
    const nr_filter_plan to = nr_filter_plan_next(&want, &own, true);
    so("the engine's two apart on the way to a mod's", to.choice.form[OP_CHAN_MOBY] != to.choice.form[OP_CHAN_TERRAIN]);
    const nr_filter_plan all = nr_filter_plan_one(B), from = nr_filter_plan_next(&all, &drawn, true);
    so("a mod's two apart on the way to the engine's", from.choice.form[OP_CHAN_MOBY] != from.choice.form[OP_CHAN_TERRAIN]);
    char both[96];
    t.channel[OP_CHAN_PLAYER] = t.channel[OP_CHAN_TRACER] = 1;
    for (int c = 0; c < OPENPETE_TEXTURE_FILTER_CHANNELS; c++)
        if (t.channel[c] < 0) t.channel[c] = 0;
    const nr_filter_plan two = nr_filter_plan_of_mod(&t);
    nr_filter_plan_text(&two, both, sizeof both);
    so("two mods' filters are both named", strchr(both, ',') != NULL);
    /* The same forms on other surfaces are another choice for the device. */
    const nr_filter_plan with = nr_filter_plan_of_mod(&t);
    t.channel[OP_CHAN_SHADOW] = 1;
    const nr_filter_plan other = nr_filter_plan_of_mod(&t);
    so("another surface, the same forms", with.tex.used == other.tex.used && !memcmp(with.of, other.of, sizeof with.of) && with.tex.terrain == other.tex.terrain);
    so("told apart by the device", !rhi_tex_forms_same(with.tex, other.tex));
    /* The engine's filters alone: no material waits for a module, and nothing is kept apart. */
    nr_filter_plan a, b = nr_filter_plan_one(B);
    (void)nr_filter_plan_table("terrain:bilinear,moby:3sf", 0, 0, &a);
    const nr_filter_plan c = nr_filter_plan_next(&b, &a, false);
    so("the engine's own go in one step", nr_filter_plan_same(&c, &b));
}

/** @brief Run the cases.
 * @return 0 when every one holds, else 1. */
int main(void)
{
    by_mod();
    on_the_way();
    nr_filter_plan p = nr_filter_plan_one(N);
    hold("nearest everywhere", &p, N, N, N, 1);
    p = nr_filter_plan_one(B);
    hold("bilinear everywhere has no plain form", &p, B, B, B, 2);
    static const struct { const char *text; unsigned vbl, still; int terrain, moby, rest; unsigned used; } k_ok[] = {
        { "terrain:bilinear", 0, 0, B, N, N, 3 },
        { "terrain:bilinear,moby:nearest", 0, 0, B, N, N, 3 },
        { "any:bilinear", 0, 0, B, B, B, 2 },
        { "moby:nearest,any:bilinear", 0, 0, B, N, B, 3 },
        { "terrain:bilinear,moby:3sf", 0, 0, B, F, N, 7 },
        { "terrain:3sf,moby:bilinear,any:3sf", 0, 0, F, B, F, 6 },
        { "any:bilinear;2000=terrain:bilinear;3000=any:nearest", 1999, 0, B, B, B, 2 },
        { "any:bilinear;2000=terrain:bilinear;3000=any:nearest", 2000, 0, B, N, N, 3 },
        { "any:bilinear;2000=terrain:bilinear;3000=any:nearest", 9000, 0, N, N, N, 1 },
        { "any:nearest;p20=terrain:bilinear;2000=any:bilinear", 1999, 19, N, N, N, 1 },
        { "any:nearest;p20=terrain:bilinear;2000=any:bilinear", 1999, 20, B, N, N, 3 },
        { "any:nearest;p20=terrain:bilinear;2000=any:bilinear", 1999, 0, N, N, N, 1 },
        { "any:nearest;p20=terrain:bilinear;2000=any:bilinear", 2000, 20, B, B, B, 2 },
    };
    for (size_t i = 0; i < sizeof k_ok / sizeof k_ok[0]; i++) {
        memset(&p, 0xFF, sizeof p);
        if (!nr_filter_plan_table(k_ok[i].text, k_ok[i].vbl, k_ok[i].still, &p)) { printf("FAIL: refused: %s\n", k_ok[i].text); s_bad = 1; continue; }
        hold(k_ok[i].text, &p, k_ok[i].terrain, k_ok[i].moby, k_ok[i].rest, k_ok[i].used);
    }
    static const char *const k_no[] = { "", "terrain", "terrain:", "sky:bilinear", "portal:bilinear", "moby:soft",
        "moby:bilinear,", "moby:bilinear,moby:nearest", "any:bilinear,any:nearest", "any:bilinear;terrain:bilinear",
        "any:bilinear;x=any:nearest", "any:bilinear;5=", "any:bilinear;p=any:nearest", "p5=any:bilinear" };
    for (size_t i = 0; i < sizeof k_no / sizeof k_no[0]; i++)
        if (nr_filter_plan_table(k_no[i], 0, 0, &p)) { printf("FAIL: taken: \"%s\"\n", k_no[i]); s_bad = 1; }
    /* Every channel its own filter: seven forms and no plain one. */
    if (!nr_filter_plan_table("terrain:3s,moby:3sf,player:3sc,flame:3sd,particle:3sp,shadow:3sr,tracer:3su", 0, 0, &p) ||
        p.tex.used != 0xFE) { printf("FAIL: seven filters (used %#x)\n", p.tex.used); s_bad = 1; }
    char text[64];
    (void)nr_filter_plan_table("moby:3sf,terrain:bilinear", 0, 0, &p);
    nr_filter_plan_text(&p, text, sizeof text);
    if (strcmp(text, "moby:harness form,terrain:bilinear") != 0) { printf("FAIL: text \"%s\"\n", text); s_bad = 1; }
    nr_filter_plan_text(&p, text, 12);   /* a short buffer is cut, not overrun */
    if (strlen(text) != 11) { printf("FAIL: cut text \"%s\"\n", text); s_bad = 1; }
    p = nr_filter_plan_one(B);
    nr_filter_plan_text(&p, text, sizeof text);
    if (strcmp(text, "bilinear") != 0) { printf("FAIL: text \"%s\"\n", text); s_bad = 1; }
    printf("nr_filter_plan_test: %s\n", s_bad ? "FAIL" : "ok");
    return s_bad;
}
