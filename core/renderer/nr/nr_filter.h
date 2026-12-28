/* core/renderer/nr/nr_filter.h - the texel filter of the 3D colour stages: the
 * one a run starts with, the one a setter asked for and the one drawn.
 *
 * openpete_native_set_texture_filter stores the wanted one; the thread
 * composing the present latches it and asks the device for a rebuild, whose
 * swap makes the filter the drawn one (variant_request, native_render.c). */
#ifndef OPENPETE_NR_FILTER_H
#define OPENPETE_NR_FILTER_H

#include "openpete.h"

/** @brief Return the texel filter a run starts with.
 *
 * In order: --texture-filter typed on the command line or in a movie's
 * sidecar, OPENPETE_TEXFILTER when it names a filter, the config file's or
 * the saved texture_filter, nearest.
 * @param opts The parsed options, whose field holds the winner of the
 *             flag's own layers.
 * @return An RHI_TEX_FILTER_* value. */
int nr_filter_of_options(const openpete_options_t *opts);

/** @brief Set the texel filter a run starts with (nr_filter_of_options) as the wanted, the queued and the drawn one, and select it for the pipelines created after this call.
 *
 * Runs before the first pipeline is created. A filter other than nearest is
 * logged.
 * @param opts The parsed options. */
void nr_filter_boot(const openpete_options_t *opts);

/** @brief Take the wanted texel filter as the queued one; once per present, on the thread composing it (present_knobs_latch). */
void nr_filter_latch(void);

/** @brief Return the queued texel filter, the one the present's variant request names.
 *
 * @return An RHI_TEX_FILTER_* value. */
int nr_filter_queued(void);

/** @brief Return the texel filter the installed pipelines draw with.
 *
 * @return An RHI_TEX_FILTER_* value. */
int nr_filter_drawn(void);

/** @brief Take the texel filter a rebuild swap installed as the drawn one; a change is logged.
 *
 * @param filter An RHI_TEX_FILTER_* value. */
void nr_filter_shown(int filter);

#endif /* OPENPETE_NR_FILTER_H */
