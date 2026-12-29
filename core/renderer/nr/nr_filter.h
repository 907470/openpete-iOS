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

/** @brief Make the queued plan of the wanted filter, or of the table in force where a mod is the choice; once per present, on the thread composing it (present_knobs_latch).
 *
 * @param whole Whether every material draws what the drawn plan says (nr_filter_plan_next). */
void nr_filter_latch(bool whole);

/** @brief Return the queued plan, whose forms the present's variant request names.
 *
 * @return The plan. */
nr_filter_plan nr_filter_queued(void);

/** @brief Return the plan last asked for (nr_filter_ask); any thread.
 *
 * @return The plan. */
nr_filter_plan nr_filter_asked(void);

/** @brief Return the table of the mod's choice in force, as the calling thread's last nr_filter_latch copied it.
 *
 * @return The table, valid until the thread's next latch. */
const openpete_texture_filter_table_t *nr_filter_table(void);

/** @brief Take the queued plan as the one to draw once its pipelines stand; called when its forms have been requested. */
void nr_filter_ask(void);

/** @brief Forget the plan asked for, which cannot be drawn: the drawn one takes its place. */
void nr_filter_unask(void);

/** @brief Make the plan last asked for the drawn one, and log a change of filter.
 *
 * Called once the pipelines draw its forms.
 * @return true when what is drawn changed. */
bool nr_filter_show(void);

/* What a picture was drawn with, latched where it is composed. */
typedef struct {
    uint32_t table;   /* the serial of the drawn plan's table, 0 for none */
    bool     whole;   /* nothing of the plan was still being made */
} nr_filter_picture;

/** @brief Tell the loader of a picture that was handed to the screen (openpete_texture_filter_presented), and publish whether the table is in it as a whole (openpete_native_texture_filter_whole).
 * @param p What it was drawn with. */
void nr_filter_presented(nr_filter_picture p);

/** @brief Publish whether the drawn table is in the picture as a whole, for a run without a screen, whose pictures are handed to nobody.
 * @param p What the picture is drawn with. */
void nr_filter_composed(nr_filter_picture p);

/** @brief Return the drawn plan: the forms of the pipelines installed and the choice the draws go by.
 *
 * Any thread.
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

/** @brief End the process on the spot, as a graphics driver that stops would, where OPENPETE_FILTER_STOP_PLANT asks for it; a distribution build reads no plant.
 *
 * Called between a mark and the first compile that it is for, so that the
 * next start has to find the line.
 * @param at `table` for the filters of a table, `pair` for a filter and a material. */
void nr_filter_stop_plant(const char *at);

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
