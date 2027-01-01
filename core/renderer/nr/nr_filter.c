/* core/renderer/nr/nr_filter.c - the texel filters of the 3D colour stages
 * (nr_filter.h). */

#include "nr_filter.h"
#include "openpete_config.h"
#include "openpete_env_rows.h"
#include "openpete_fiber.h"      /* openpete_feed_key_now */
#include "openpete_live_latch.h"
#include "openpete_log.h"
#include "openpete_mod_api.h"   /* OP_CHAN_* */
#include "openpete_mods.h"      /* OPENPETE_THREAD_LOCAL */
#include "openpete_native_render.h"
#include "openpete_texture_filter.h"
#include "openpete_thread_roles.h"
#include "rhi.h"
#include "rhi_pipe_census.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The setters' wanted filter, an RHI_TEX_FILTER_* value. */
static _Atomic(int) s_texfilter_want = 0;
static _Atomic(unsigned) s_named_over;   /* the count of choices at a start whose filter OPENPETE_TEXFILTER named, 0 for another start; thread-roles: written at start */

/* The plans made of it or of a mod's table: the one queued by the latch, the
 * one asked for, whose pipelines may still compile, and the one drawn, whose
 * serial says how often it changed. Written at init and by the presenting
 * thread; a reader on another thread copies one whole under the lock, which is
 * held for that copy alone. */
enum { QUEUED, ASKED, DRAWN, PLANS };
static const op_lock_cap_t s_plan_lock;
static atomic_int          s_plan_busy;
static nr_filter_plan      s_plan[PLANS] OP_GUARDED_BY_CAP(s_plan_lock);

/* The counts of a run with a table (nr_filter_note_run, nr_filter_note_tri),
 * by channel and filter; the presenting thread's, read at shutdown. */
enum { RUNS, TRIS, BLENDED, BARE, COUNTS };
static _Atomic(int)                s_noting;   /* a table is set, as the last latch found it */
static _Atomic(unsigned long long) s_count[16][RHI_TEX_FILTERS][COUNTS];
static _Atomic(unsigned long long) s_presents, s_draws, s_binds;

/** @brief Take the plans' lock, spinning over another thread's copy. */
static void plans_lock(void) OP_ACQUIRE_CAP(s_plan_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    while (atomic_exchange_explicit(&s_plan_busy, 1, memory_order_acquire)) { }
}

/** @brief Let the plans' lock go. */
static void plans_unlock(void) OP_RELEASE_CAP(s_plan_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    atomic_store_explicit(&s_plan_busy, 0, memory_order_release);
}

/** @brief Copy a plan; any thread.
 * @param which QUEUED, ASKED or DRAWN.
 * @return The plan. */
static nr_filter_plan plan_get(int which)
{
    plans_lock();
    const nr_filter_plan p = s_plan[which];
    plans_unlock();
    return p;
}

/** @brief Replace a plan.
 * @param which QUEUED, ASKED or DRAWN.
 * @param p The plan. */
static void plan_put(int which, const nr_filter_plan *p)
{
    plans_lock();
    s_plan[which] = *p;
    plans_unlock();
}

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

_Static_assert((int)OPENPETE_TEXTURE_FILTER_NUMBERS == (int)RHI_FILTER_NUMBERS, "the settings and the device have one count");

/** @brief Return the one filter a run starts with where no table names more.
 * @param opts The parsed options.
 * @param named Receives whether the harness variable named it, which a typed flag outranks; may be NULL.
 * @return An RHI_TEX_FILTER_* value. */
static int tex_filter_boot(const openpete_options_t *opts, bool *named)
{
    const int f = openpete_config_knob_pinned("texture_filter") ? -1 : tex_filter_from_env();
    if (named) *named = f >= 0;
    return f >= 0 ? f : tex_filter_of(opts->texture_filter == OPENPETE_TEXTURE_FILTER_BILINEAR);
}

rhi_tex_forms nr_filter_of_options(const openpete_options_t *opts) { return plan_now(tex_filter_boot(opts, NULL), 0).tex; }

void nr_filter_boot(const openpete_options_t *opts)
{
    bool named;
    const int filter = tex_filter_boot(opts, &named);
    atomic_store(&s_named_over, named ? openpete_texture_filter_choices() : 0u);
    op_live_set(&s_texfilter_want, filter);
    const nr_filter_plan p = plan_now(filter, 0);
    for (int i = 0; i < PLANS; i++) plan_put(i, &p);
    rhi_set_tex_forms(p.tex);
    openpete_texture_filter_table_t t;
    openpete_texture_filter_table(&t);
    openpete_native_texture_filter_table(&t);   /* one made before the device was */
    char text[160];
    nr_filter_plan_text(&p, text, sizeof text);
    if (rhi_tex_forms_first(p.tex))
        OPL_INFO_F("native", "texture-filter: %s", text);
}

/* The table in force as this thread last copied it. */
static OPENPETE_THREAD_LOCAL openpete_texture_filter_table_t t_table;

const openpete_texture_filter_table_t *nr_filter_table(void) { return &t_table; }

/** @brief Return whether the filter that the harness variable named at start still stands over the choice, which has not been made anew since. */
static bool named_over(void) { return atomic_load(&s_named_over) == openpete_texture_filter_choices(); }

/** @brief Return the plan to draw at this present: the harness table's, else that of the table in force where a mod is the choice, else the wanted filter's.
 *
 * A filter that the harness variable named at start is drawn over the choice of
 * the file until another choice is made.
 *
 * A mod's plan is announced at each present, so that the model decodes build
 * their faces' bounds while its modules are still being made.
 * @param still The presents since the first at this VBL.
 * @return The plan. */
static nr_filter_plan plan_wanted(unsigned still)
{
    if (!table_text()) {
        if (openpete_texture_filter_serial() != t_table.serial) openpete_texture_filter_table(&t_table);
        if (t_table.by_mod && !named_over()) {
            const nr_filter_plan p = nr_filter_plan_of_mod(&t_table);
            rhi_announce_tex_forms(p.tex);
            return p;
        }
    }
    nr_filter_plan p = plan_now(op_live_get(&s_texfilter_want), still);
    p.table = t_table.serial;
    return p;
}

void nr_filter_latch(bool whole)
{
    static _Atomic(unsigned) s_vbl, s_still;   /* thread-roles: the presenting thread's */
    const unsigned vbl = openpete_feed_key_now();
    s_still = s_vbl == vbl ? s_still + 1u : 0u;
    s_vbl = vbl;
    const nr_filter_plan want = plan_wanted(s_still), drawn = plan_get(DRAWN);
    const nr_filter_plan p = nr_filter_plan_next(&want, &drawn, whole);
    plan_put(QUEUED, &p);
    s_noting = table_text() != NULL;
}

nr_filter_plan nr_filter_queued(void) { return plan_get(QUEUED); }

nr_filter_plan nr_filter_asked(void) { return plan_get(ASKED); }

void nr_filter_ask(void)
{
    const nr_filter_plan p = plan_get(QUEUED);
    plan_put(ASKED, &p);
}

void nr_filter_unask(void)
{
    const nr_filter_plan p = plan_get(DRAWN);
    plan_put(ASKED, &p);
}

bool nr_filter_show(void)
{
    nr_filter_plan p = plan_get(ASKED);
    const nr_filter_plan before = plan_get(DRAWN);
    const bool same = nr_filter_plan_same(&p, &before);
    if (same && p.table == before.table) return false;
    p.choice.serial = before.choice.serial + !same;
    plan_put(DRAWN, &p);
    if (same) return false;
    if (nr_filter_plan_alike(&p, &before)) return true;
    char text[160];
    nr_filter_plan_text(&p, text, sizeof text);
    OPL_INFO_F("native", "texture-filter -> %s (pipelines re-baked), module sets prepared so far: %u", text, openpete_mods_forms_built());
    return true;
}

static _Atomic(uint32_t) s_whole;   /* thread-roles: written by the presenting thread, read on any thread */

static _Atomic(unsigned) s_settled;   /* compiles_begun at the last complete picture; thread-roles: as s_whole */

/** @brief Return how many compiles a texture filter's change can wait for were begun since the start: glslang's, and the rebuilds' creates that the driver did not take from its cache; one the driver says nothing about counts. */
static unsigned compiles_begun(void)
{
    unsigned hit, miss, unknown;
    rhi_pc_tally_get(RHI_PC_PHASE_REBUILD, &hit, &miss, &unknown);
    return openpete_mods_shader_compiles() + miss + unknown;
}

void nr_filter_composed(nr_filter_picture p)
{
    if (p.whole) atomic_store(&s_settled, compiles_begun());
    atomic_store(&s_whole, p.whole ? p.table : 0u);
}

void nr_filter_presented(nr_filter_picture p)
{
    nr_filter_composed(p);
    openpete_texture_filter_presented(p.table);
}

uint32_t openpete_native_texture_filter_whole(void) { return atomic_load(&s_whole); }

int openpete_native_texture_filter_compiling(void) { return compiles_begun() != atomic_load(&s_settled); }

void nr_filter_stop_plant(const char *at)
{
#ifndef OPENPETE_HIDE_DEBUG_FLAGS
    const char *e = op_envrow_get("OPENPETE_FILTER_STOP_PLANT");
    if (!e || strcmp(e, at) != 0) return;
    fprintf(stderr, "filter-stop-plant: %s: the process ends here\n", at);
    _Exit(137);
#else
    (void)at;
#endif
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
    const nr_filter_plan queued = plan_get(QUEUED), drawn = plan_get(DRAWN);
    s_at = nr_filter_plan_same(&queued, &drawn) ? 0 : s_at + 1;
    if (!s_at || s_at > s_twin + s_flight + 1) return NR_FILTER_FREE;
    if (s_at == s_twin + s_flight + 1) return NR_FILTER_RELEASED;
    const int held = s_at <= s_twin ? NR_FILTER_TWIN_OUT : NR_FILTER_IN_FLIGHT;
    fprintf(stderr, "filter-hold-plant: present %d held, %s\n", (int)s_at, held == NR_FILTER_TWIN_OUT ? "twin out" : "in flight");
    return held;
#endif
}

nr_filter_plan nr_filter_drawn(void) { return plan_get(DRAWN); }

/* Announced so that the model decodes build their faces' bounds from now on,
 * not from the rebuild request. */
void openpete_native_set_texture_filter(int bilinear) {
    const int filter = tex_filter_of(bilinear);
    op_live_set(&s_texfilter_want, filter);
    rhi_announce_tex_forms(plan_now(filter, 0).tex);
}

void openpete_native_texture_filter_table(const openpete_texture_filter_table_t *t) {
    if (t->by_mod && !table_text() && !named_over()) rhi_announce_tex_forms(nr_filter_plan_of_mod(t).tex);
}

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
