/* core/renderer/nr/nr_filter_form.c - the modules the texel filters of a plan
 * need (nr_filter_form.h). */
#include "nr_filter_form.h"
#include "nr_filter.h"

#include "../../mods/mod_filter_stages.h"
#include "openpete_env_rows.h"
#include "openpete_mod_api.h"   /* OP_CHAN_* */

#include <stdio.h>
#include <string.h>

/** @brief Compile-pool task: build a claimed record of filtered modules (openpete_mods_form_build). */
static void form_task(void *tag) { openpete_mods_form_build((struct openpete_mod_form *)tag); }

/** @brief Return whether a record says what each of its modules is, or that the player has to let it draw first. */
static int form_settled(const struct openpete_mod_form *f)
{
    const int state = openpete_mods_form_state(f);
    return state == OPENPETE_MOD_FORM_READY || state == OPENPETE_MOD_FORM_HELD;
}

int nr_form_built(rhi_device *dev, struct openpete_mod_form *f, uint32_t table, int now)
{
    static _Atomic uint32_t s_starved;   /* the table over whose modules memory ran out once; thread-roles: the display owner's */
    if (form_settled(f)) return 1;
    if (openpete_mods_form_state(f) == OPENPETE_MOD_FORM_NO_MEMORY) {   /* tried once more, then the player has to choose again */
        if (s_starved == table || table != nr_filter_table()->serial) { openpete_texture_filter_no_memory(table); return 0; }
        s_starved = table;
    }
    if (openpete_mods_form_claim(f)) {
        if (now) openpete_mods_form_build(f);
        else rhi_compile_pool_submit_task(dev, form_task, f);
    } else if (now) {
        rhi_compile_pool_wait(dev, NULL, NULL);
    }
    return form_settled(f);
}

void nr_form_answered(rhi_device *dev, const struct openpete_mod_twin *t, struct openpete_mod_form *f, uint64_t own)
{
    bool any = false;
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) {
        size_t n = 0;
        const rhi_twin_state state = rhi_stage_twin_state(dev, openpete_mods_twin_stage(t, p), own);
        if (state == RHI_TWIN_OUT || state == RHI_TWIN_HELD) return;
        any |= state != RHI_TWIN_NONE && openpete_mods_form_words(f, p, &n);   /* a profile without a module never reached the driver */
    }
    if (any) openpete_mods_form_shown(f);
}

/** @brief Tell the device how one profile of a material stands with a filter, and the record when the driver refused it, which leaves the others their filter.
 *
 * @param dev The device.
 * @param f The filter's record of the material, or NULL.
 * @param stage The profile's stage.
 * @param own The filter's id, 0 for the engine's.
 * @param p OPENPETE_MOD_TWIN_*.
 * @param built Whether the record's build is over. */
static void nr_twin_give_one(rhi_device* dev, struct openpete_mod_form* f, uint64_t stage, uint64_t own, int p, int built) {
    const int ground = p == OPENPETE_MOD_TWIN_TERRAIN;
    size_t n = 0;
    const uint32_t* words = openpete_mods_form_words(f, p, &n);
    if (!built) (void)rhi_stage_twin_await(dev, stage, own);
    else if (!words) (void)rhi_stage_twin_refuse(dev, stage, own, openpete_mods_form_outcome(f, p) != OPENPETE_FORM_HELD);
    else (void)rhi_stage_twin_put(dev, stage, own, words, n, ground ? RHI_SPEC_MOD_TERRAIN : RHI_SPEC_MOD_TWIN);
    if (own && rhi_stage_twin_state(dev, stage, own) == RHI_TWIN_REFUSED) openpete_mods_form_refused(f, p);
}

/** @brief Tell the device how some profiles of a material stand with one filter: the form each has, that it is on its way, or that there is none; its build starts when nobody has asked for it.
 *
 * @param dev The device.
 * @param t The material's head, or NULL for a material without forms.
 * @param plan The plan that draws with the filter.
 * @param form The filter's form in it.
 * @param profiles Bit p for each OPENPETE_MOD_TWIN_* profile that has a pipeline.
 * @param now Nonzero to finish the build before returning.
 * @param whole Whether the profiles are all that have one and none of their pipelines is a late compile still out, so that the pair's mark can be told (nr_form_answered).
 * @return 1 when the device has what there is, 0 when the build is still out. */
static int nr_twin_give(rhi_device* dev, struct openpete_mod_twin* t, const nr_filter_plan* plan, int form, unsigned profiles, int now, int whole) {
    const openpete_filter_t* const filter = plan->of[form];
    /* Without a pipeline to draw with it, the ground's twin would stay held and keep the pair's mark for good. */
    if (form != plan->tex.terrain) profiles &= ~(1u << OPENPETE_MOD_TWIN_TERRAIN);
    if (!profiles) return 1;
    struct openpete_mod_form* const f = openpete_mods_twin_form(t, filter ? nr_filter_planted(plan, form, NULL) : NULL, plan->mod, NULL);
    const int built = nr_form_built(dev, f, plan->table, now);
    const uint64_t own = openpete_filter_own(filter);
    if (built && filter && openpete_mods_form_state(f) == OPENPETE_MOD_FORM_READY) nr_filter_stop_plant("pair");
    for (int p = 0; t && p < OPENPETE_MOD_TWIN_PROFILES; p++) {
        const int ground = p == OPENPETE_MOD_TWIN_TERRAIN;
        if (!(profiles >> p & 1u) || (ground && !filter)) continue;   /* the ground's plain module holds the engine's filter */
        nr_twin_give_one(dev, f, openpete_mods_twin_stage(t, p), own, p, built);
    }
    if (built && whole && filter) nr_form_answered(dev, t, f, own);
    return built;
}

int nr_twins_of(rhi_device* dev, struct openpete_mod_twin* t, unsigned profiles, int now, int whole) {
    const nr_filter_plan plan[2] = { nr_filter_asked(), nr_filter_drawn() };
    int done = 1;
    for (int i = 0; i < 2 * RHI_PIPE_FORMS; i++) {
        const nr_filter_plan* const p = &plan[i / RHI_PIPE_FORMS];
        const int f = i % RHI_PIPE_FORMS;
        if (p->of[f] || rhi_tex_filter_on_models(p->tex.filter[f])) done &= nr_twin_give(dev, t, p, f, profiles, now, whole);
    }
    return done;
}

void nr_forms_note(const openpete_filter_t *last[NR_FORMS_KEPT], const nr_filter_plan *p)
{
    for (int f = 0; f < RHI_PIPE_FORMS; f++) {
        if (!p->of[f]) continue;
        int at = 0;
        while (at < NR_FORMS_KEPT - 1 && last[at] && last[at] != p->of[f]) at++;
        memmove(&last[1], &last[0], (size_t)at * sizeof last[0]);   // NOLINT(bugprone-sizeof-expression): an array of pointers
        last[0] = p->of[f];
    }
}

/** @brief Return whether a stage of the engine draws a surface of some channels.
 * @param stage The stage.
 * @param channels Bit c for each OP_CHAN_* value.
 * @return true when one of them has faces it draws. */
static bool stage_draws(const openpete_mod_filter_stage_t *stage, unsigned channels)
{
    if (strncmp(stage->stock, "terrain", 7) == 0) return channels >> OP_CHAN_TERRAIN & 1u;
    if (strncmp(stage->stock, "shadow_decal", 12) == 0) return channels >> OP_CHAN_SHADOW & 1u;
    return true;
}

const openpete_filter_t *nr_filter_planted(const nr_filter_plan *p, int f, const char *stage)
{
#ifndef OPENPETE_HIDE_DEBUG_FLAGS
    const char *e = op_envrow_get("OPENPETE_FILTER_STAGE_PLANT");
    if (e && *e && strcmp(e, stage ? stage : "material") == 0)
        for (int g = 0; g < RHI_PIPE_FORMS; g++)
            if (p->of[g] && p->of[g] != p->of[f]) return p->of[g];
#else
    (void)stage;
#endif
    return p->of[f];
}

/** @brief Hand the device a stage of the engine with a filter in it that came with the program.
 *
 * @param dev The device.
 * @param of The filter, one of the engine's own.
 * @param own Its id.
 * @param stock The stage's .spv name.
 * @return 1, or 0 when there is none or memory ran out. */
static int builtin_put(rhi_device *dev, const openpete_filter_t *of, uint64_t own, const char *stock)
{
    char name[96];
    size_t n = 0;
    snprintf(name, sizeof name, "flt-%s-%s", of->builtin, stock);
    const uint32_t *words = rhi_embedded_words(name, &n);
    return words && rhi_stage_twin_put(dev, rhi_stage_of_spv(stock), own, words, n, ~0u);
}

int nr_filter_engine_part(rhi_device *dev, const nr_filter_plan *p, const char *mod, const char *dir, int now)
{
    int done = 1;
    const openpete_mod_filter_stage_t *row;
    for (int f = 0; f < RHI_PIPE_FORMS; f++) {
        const unsigned channels = p->of[f] ? nr_filter_plan_channels(p, f) : 0u;
        for (int i = 0; channels && (row = openpete_mod_filter_stage(i)) != NULL; i++) {
            if (!stage_draws(row, channels)) continue;
            if (p->of[f]->builtin) { done &= builtin_put(dev, nr_filter_planted(p, f, row->stock), p->tex.own[f], row->stock); continue; }
            struct openpete_mod_form *const form =
                openpete_mods_twin_form(openpete_mods_stage_twin(row->stock), nr_filter_planted(p, f, row->stock), mod, dir);
            if (!nr_form_built(dev, form, p->table, now)) { done = 0; continue; }
            size_t n = 0;
            const uint32_t *words = openpete_mods_form_words(form, OPENPETE_MOD_TWIN_STOCK, &n);
            if (openpete_mods_form_outcome(form, OPENPETE_MOD_TWIN_STOCK) == OPENPETE_FORM_FILTER_REFUSED)
                openpete_texture_filter_refused(p->of[f]->key, "a stage of the engine does not compile with it");
            done &= words && rhi_stage_twin_put(dev, rhi_stage_of_spv(row->stock), p->tex.own[f], words, n, ~0u);
        }
    }
    return done;
}
