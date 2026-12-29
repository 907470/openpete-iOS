/* core/renderer/nr/nr_filter.h - the texel filters of the 3D colour stages: the
 * ones a run starts with, the ones asked for and the ones drawn.
 *
 * openpete_native_set_texture_filter stores the wanted filter; the thread
 * composing the present latches it into a plan (nr_filter_plan.h) and asks the
 * device for a rebuild (variant_request, native_render.c). The plan's choice
 * becomes the drawn one at the present that has every pipeline it names, all
 * surfaces at once. */
#ifndef OPENPETE_NR_FILTER_H
#define OPENPETE_NR_FILTER_H

#include "openpete.h"
#include "nr_filter_plan.h"

/** @brief Return the pipeline forms a run starts with.
 *
 * In order: OPENPETE_FILTER_CHANNELS when it holds a table;
 * --texture-filter typed on the command line or in a movie's sidecar;
 * OPENPETE_TEXFILTER when it names a filter; the config file's or the saved
 * texture_filter; nearest.
 * @param opts The parsed options, whose field holds the winner of the
 *             flag's own layers.
 * @return The forms. */
rhi_tex_forms nr_filter_of_options(const openpete_options_t *opts);

/** @brief Set the plan a run starts with (nr_filter_of_options) as the queued and the drawn one, and select its forms for the pipelines created after this call.
 *
 * Runs before the first pipeline is created. A plan other than nearest is
 * logged.
 * @param opts The parsed options. */
void nr_filter_boot(const openpete_options_t *opts);

/** @brief Make the queued plan of the wanted filter; once per present, on the thread composing it (present_knobs_latch). */
void nr_filter_latch(void);

/** @brief Return the queued plan's forms, the ones the present's variant request names.
 *
 * @return The forms. */
rhi_tex_forms nr_filter_queued(void);

/** @brief Take the queued plan as the one to draw once its pipelines stand; called when its forms have been requested. */
void nr_filter_ask(void);

/** @brief Make the plan last asked for the drawn one, and log a change.
 *
 * Called at a present with no rebuild in flight, so that all its pipelines are
 * installed. */
void nr_filter_show(void);

/** @brief Return the drawn plan: the forms of the pipelines installed and the choice the draws go by.
 *
 * @return The plan; the presenting thread alone changes it. */
nr_filter_plan nr_filter_drawn(void);

/* What OPENPETE_FILTER_HOLD_PLANT makes of a change of filters. */
enum {
    NR_FILTER_FREE = 0,   /* nothing */
    NR_FILTER_TWIN_OUT,   /* a mod material's filtered twin is still being built */
    NR_FILTER_IN_FLIGHT,  /* the pipelines are still being compiled */
    NR_FILTER_RELEASED    /* the present after: it waits for the compiles */
};
/** @brief Return what the plant holds a change of filters up by at this present, a call a present.
 *
 * OPENPETE_FILTER_HOLD_PLANT=T,S: from the first present that wants another
 * plan than the drawn one, T presents find a twin out and the next S the
 * compiles in flight; the one after waits for them. Read by tests/harness/check_filter_channels.sh; a
 * distribution build reads no plant.
 * @return An NR_FILTER_* value. */
int nr_filter_held(void);

/** @brief Return whether the draws are counted for the shutdown lines: in a run with OPENPETE_FILTER_CHANNELS set.
 * @return Nonzero when they are. */
int nr_filter_noting(void);

/** @brief Count a run of textured triangles, or a pass over retained ground; nothing in a run without a table.
 * @param tag The tag the run took its form by.
 * @param filter The filter of the pipeline bound for it (rhi_bound_tex_filter). */
void nr_filter_note_run(uint32_t tag, int filter);

/** @brief Count one textured triangle of a run by its own tag, so that a run over two kinds of surface shows.
 * @param tag The triangle's tag.
 * @param filter The filter of the pipeline bound for its run.
 * @param blended Nonzero for a blended triangle.
 * @param bare Nonzero when it has no texel bound, with which every filter picks the nearest texel. */
void nr_filter_note_tri(uint32_t tag, int filter, int blended, int bare);

/** @brief Return the tag a feeder's triangles get: its own, or under OPENPETE_FILTER_TAG_PLANT=1 the particles' for every second moby.
 *
 * Mobys of one class then share their material across two kinds of surface,
 * which the games' own scenes do not. A distribution build reads no plant.
 * @param tag The feeder's tag.
 * @return The tag. */
uint32_t nr_filter_planted_tag(uint32_t tag);

/** @brief Count a present's draw calls and pipeline binds for the same line.
 * @param draws The draw calls.
 * @param binds The binds. */
void nr_filter_note_present(uint32_t draws, uint32_t binds);

/** @brief Print what was counted, a line for each channel and filter, and forget it. */
void nr_filter_report(void);

#endif /* OPENPETE_NR_FILTER_H */
