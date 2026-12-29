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

/** @brief Run the cases.
 * @return 0 when every one holds, else 1. */
int main(void)
{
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
