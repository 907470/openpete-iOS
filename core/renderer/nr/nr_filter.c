/* core/renderer/nr/nr_filter.c - the texel filters of the 3D colour stages
 * (nr_filter.h). */

#include "nr_filter.h"
#include "openpete_config.h"
#include "openpete_env_rows.h"
#include "openpete_fiber.h"      /* openpete_feed_key_now */
#include "openpete_live_latch.h"
#include "openpete_log.h"
#include "openpete_mod_api.h"   /* OP_CHAN_* */
#include "openpete_native_render.h"
#include "openpete_texture_filter.h"
#include "rhi.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* The setters' wanted filter, an RHI_TEX_FILTER_* value, and the plans made of
 * it, as words (nr_filter_plan_word): the one queued by the latch, the one
 * asked for, whose pipelines may still compile, and the one drawn, with how
 * often it changed. */
static _Atomic(int)      s_texfilter_want = 0;
static _Atomic(uint32_t) s_queued = 0;   /* thread-roles: written at init and by the presenting thread */
static _Atomic(uint32_t) s_asked  = 0;   /* thread-roles: written at init and by the presenting thread */
static _Atomic(uint32_t) s_drawn  = 0;   /* thread-roles: written at init and by the presenting thread */
static _Atomic(uint32_t) s_serial = 0;   /* thread-roles: written by the presenting thread */

/* The counts of a run with a table (nr_filter_note_run, nr_filter_note_tri),
 * by channel and filter; the presenting thread's, read at shutdown. */
enum { RUNS, TRIS, BLENDED, BARE, COUNTS };
static _Atomic(int)                s_noting;   /* a table is set, as the last latch found it */
static _Atomic(unsigned long long) s_count[16][RHI_TEX_FILTERS][COUNTS];
static _Atomic(unsigned long long) s_presents, s_draws, s_binds;

/** @brief Return the texel filter the OPENPETE_TEXFILTER harness variable names, -1 when it is unset or names none.
 *
 * Names (rhi.h RHI_TEX_FILTER_*): 0 nearest; 3 bilinear, half-integer
 * centres, taps bounded to the face's drawn texels; 3i the same bounded to
 * the tile's art, blended terrain at filtered coverage; 3ic is 3i with
 * nearest coverage everywhere; 4i integer centres, unbounded; 4ib integer centres
 * bounded to the art; 1t half-integer centres, unbounded. The names from 3s
 * draw terrain as 3i and filter the scene's faces as well: 3s bounded; 3sf
 * unbounded; 3sc, 3sd and 3sr the controls with every edge closed, with every
 * quad's shared edge open and without the joint box; 3su the control with
 * nearest coverage on blended faces other than terrain; 3sb the picture behind
 * those; 3sp the filtered fragments painted. A named filter is logged, any
 * other value warned about.
 * @return An RHI_TEX_FILTER_* value, or -1. */
static int tex_filter_from_env(void)
{
    const char *e = op_envrow_get("OPENPETE_TEXFILTER");
    if (!e || !*e) return -1;
    const int f = nr_filter_named(e, strlen(e));
    if (f >= 0) OPL_INFO_F("native", "texture filter: %s (%d, OPENPETE_TEXFILTER)", e, f);
    else OPL_WARN_F("native", "OPENPETE_TEXFILTER=%s names no filter; ignored", e);
    return f;
}

/** @brief Return the RHI filter a --texture-filter value stands for: bilinear filters terrain, bounded to the tile's art, and moby and player faces, bounded to the triangle's.
 *
 * @param bilinear Non-zero for bilinear.
 * @return An RHI_TEX_FILTER_* value. */
static int tex_filter_of(int bilinear)
{
    return bilinear ? RHI_TEX_FILTER_SCENE_BOUND : RHI_TEX_FILTER_NEAREST;
}

/** @brief Return the table of OPENPETE_FILTER_CHANNELS, a harness variable (nr_filter_plan_table), or NULL; looked up once a run, since every present asks.
 * @return The text. */
static const char *table_text(void)
{
    static _Atomic(const char *) s_text;   /* thread-roles: the same value from any thread */
    static _Atomic(int) s_read;            /* thread-roles: set behind s_text */
    if (!s_read) {
        const char *e = op_envrow_get("OPENPETE_FILTER_CHANNELS");
        s_text = e && *e ? e : NULL;
        s_read = 1;
    }
    return s_text;
}

/** @brief Return the plan to draw: the harness table's at this VBL, else one filter for every surface.
 * @param filter The filter without a table.
 * @param still The presents since the first at this VBL.
 * @return The plan. */
static nr_filter_plan plan_now(int filter, unsigned still)
{
    static _Atomic(int) told;   /* thread-roles: a warning's one-shot latch, any thread */
    const char *t = table_text();
    nr_filter_plan p;
    if (t && nr_filter_plan_table(t, openpete_feed_key_now(), still, &p)) return p;
    if (t && !atomic_exchange(&told, 1))
        OPL_WARN_F("native", "OPENPETE_FILTER_CHANNELS=%s is no table of channel:filter; ignored", t);
    return nr_filter_plan_one(filter);
}

/** @brief Return the one filter a run starts with where no table names more.
 * @param opts The parsed options.
 * @return An RHI_TEX_FILTER_* value. */
static int tex_filter_boot(const openpete_options_t *opts)
{
    if (!openpete_config_knob_pinned("texture_filter")) {
        const int named = tex_filter_from_env();
        if (named >= 0) return named;
    }
    return tex_filter_of(opts->texture_filter == OPENPETE_TEXTURE_FILTER_BILINEAR);
}

rhi_tex_forms nr_filter_of_options(const openpete_options_t *opts) { return plan_now(tex_filter_boot(opts), 0).tex; }

void nr_filter_boot(const openpete_options_t *opts)
{
    const int filter = tex_filter_boot(opts);
    op_live_set(&s_texfilter_want, filter);
    const nr_filter_plan p = plan_now(filter, 0);
    s_drawn = s_asked = s_queued = nr_filter_plan_word(&p);
    rhi_set_tex_forms(p.tex);
    char text[160];
    nr_filter_plan_text(&p, text, sizeof text);
    if (rhi_tex_forms_first(p.tex))
        OPL_INFO_F("native", "texture-filter: %s", text);
}

void nr_filter_latch(void)
{
    static _Atomic(unsigned) s_vbl, s_still;   /* thread-roles: the presenting thread's */
    const unsigned vbl = openpete_feed_key_now();
    s_still = s_vbl == vbl ? s_still + 1u : 0u;
    s_vbl = vbl;
    const nr_filter_plan p = plan_now(op_live_get(&s_texfilter_want), s_still);
    s_queued = nr_filter_plan_word(&p);
    s_noting = table_text() != NULL;
}

rhi_tex_forms nr_filter_queued(void) { return nr_filter_plan_of(s_queued).tex; }

void nr_filter_ask(void) { s_asked = s_queued; }

void nr_filter_show(void)
{
    if (s_asked == s_drawn) return;
    s_drawn = s_asked;
    atomic_fetch_add(&s_serial, 1u);
    const nr_filter_plan p = nr_filter_plan_of(s_drawn);
    char text[160];
    nr_filter_plan_text(&p, text, sizeof text);
    OPL_INFO_F("native", "texture-filter -> %s (pipelines re-baked)", text);
}

int nr_filter_held(void)
{
#ifdef OPENPETE_HIDE_DEBUG_FLAGS
    return NR_FILTER_FREE;
#else
    static _Atomic(int) s_twin = -1, s_flight, s_at;   /* thread-roles: the presenting thread's */
    if (s_twin < 0) {
        const char *e = op_envrow_get("OPENPETE_FILTER_HOLD_PLANT");
        int twin = 0, flight = 0;
        if (e && sscanf(e, "%d,%d", &twin, &flight) != 2) twin = flight = 0;
        s_twin = twin;
        s_flight = flight;
    }
    if (s_twin + s_flight == 0) return NR_FILTER_FREE;
    s_at = s_queued == s_drawn ? 0 : s_at + 1;
    if (!s_at || s_at > s_twin + s_flight + 1) return NR_FILTER_FREE;
    if (s_at == s_twin + s_flight + 1) return NR_FILTER_RELEASED;
    const int held = s_at <= s_twin ? NR_FILTER_TWIN_OUT : NR_FILTER_IN_FLIGHT;
    fprintf(stderr, "filter-hold-plant: present %d held, %s\n", (int)s_at, held == NR_FILTER_TWIN_OUT ? "twin out" : "in flight");
    return held;
#endif
}

nr_filter_plan nr_filter_drawn(void)
{
    nr_filter_plan p = nr_filter_plan_of(s_drawn);
    p.choice.serial = s_serial;
    return p;
}

/* Announced so that the model decodes build their faces' bounds from now on,
 * not from the rebuild request. */
void openpete_native_set_texture_filter(int bilinear) {
    const int filter = tex_filter_of(bilinear);
    op_live_set(&s_texfilter_want, filter);
    rhi_announce_tex_forms(plan_now(filter, 0).tex);
}

/* No table of a mod is drawn: under one the engine's own filter is off. */
void openpete_native_texture_filter_table(const openpete_texture_filter_table_t *t) {
    if (t->by_mod && openpete_native_get_texture_filter()) openpete_native_set_texture_filter(0);
}

uint32_t openpete_native_texture_filter_whole(void) { return openpete_texture_filter_serial(); }

int openpete_native_get_texture_filter(void) {
    return op_live_get(&s_texfilter_want) != RHI_TEX_FILTER_NEAREST;
}

int nr_filter_noting(void) { return s_noting; }

/** @brief Add to one count of a channel and filter in a run with a table.
 * @param tag The tag that names the channel.
 * @param filter An RHI_TEX_FILTER_* value.
 * @param what The count.
 * @param n What to add. */
static void count_add(uint32_t tag, int filter, int what, unsigned n)
{
    if (s_noting && filter >= 0 && filter < RHI_TEX_FILTERS)
        atomic_fetch_add_explicit(&s_count[tag >> 28][filter][what], n, memory_order_relaxed);
}

void nr_filter_note_run(uint32_t tag, int filter) { count_add(tag, filter, RUNS, 1); }

void nr_filter_note_tri(uint32_t tag, int filter, int blended, int bare)
{
    count_add(tag, filter, TRIS, 1);
    count_add(tag, filter, BLENDED, blended != 0);
    count_add(tag, filter, BARE, bare != 0);
}

uint32_t nr_filter_planted_tag(uint32_t tag)
{
#ifndef OPENPETE_HIDE_DEBUG_FLAGS
    static _Atomic int on = -1;     /* thread-roles: a first-use latch, any thread */
    static _Atomic unsigned mobys;  /* thread-roles: a harness count, any thread */
    if (atomic_load_explicit(&on, memory_order_relaxed) < 0) {
        const char *e = op_envrow_get("OPENPETE_FILTER_TAG_PLANT");
        atomic_store_explicit(&on, e && *e == '1', memory_order_relaxed);
    }
    if (atomic_load_explicit(&on, memory_order_relaxed) && tag >> 28 == OP_CHAN_MOBY && atomic_fetch_add(&mobys, 1u) & 1u)
        return (tag & 0x0FFFFFFFu) | (uint32_t)OP_CHAN_PARTICLE << 28;
#endif
    return tag;
}

void nr_filter_note_present(uint32_t draws, uint32_t binds)
{
    s_presents++;
    s_draws += draws;
    s_binds += binds;
}

void nr_filter_report(void)
{
    if (s_noting)
        fprintf(stderr, "filter-channels: composes=%llu draws=%llu binds=%llu\n", (unsigned long long)s_presents,
                (unsigned long long)s_draws, (unsigned long long)s_binds);
    for (int i = 0; i < 16 * RHI_TEX_FILTERS; i++) {
        const int c = i / RHI_TEX_FILTERS, f = i % RHI_TEX_FILTERS;
        unsigned long long n[COUNTS];
        for (int k = 0; k < COUNTS; k++) n[k] = atomic_exchange(&s_count[c][f][k], 0ull);
        if (n[RUNS] + n[TRIS])
            fprintf(stderr, "filter-channel: %s filter=%d runs=%llu tris=%llu blended=%llu bare=%llu\n",
                    nr_filter_channel(c) ? nr_filter_channel(c) : c ? "other" : "untagged", f, n[RUNS], n[TRIS], n[BLENDED], n[BARE]);
    }
}
