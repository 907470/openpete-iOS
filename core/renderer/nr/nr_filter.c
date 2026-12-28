/* core/renderer/nr/nr_filter.c - the texel filter of the 3D colour stages
 * (nr_filter.h). */

#include "nr_filter.h"
#include "openpete_config.h"
#include "openpete_env_rows.h"
#include "openpete_live_latch.h"
#include "openpete_log.h"
#include "openpete_native_render.h"
#include "rhi.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

/* The texel filter, an RHI_TEX_FILTER_* value that the pipelines bake as
 * spec-const 10: the setters' wanted value, the queued one nr_filter_latch
 * took from it, and the one of the pipelines installed. */
static _Atomic(int) s_texfilter_want    = 0;
static _Atomic(int) s_texfilter_pending = 0;   /* thread-roles: written at init and by the presenting thread */
static _Atomic(int) s_tex_filter        = 0;   /* thread-roles: written at init and by the presenting thread */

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
    static const struct { const char *name; int filter; } k_names[] = {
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
    const char *e = op_envrow_get("OPENPETE_TEXFILTER");
    if (!e || !*e) return -1;
    for (size_t i = 0; i < sizeof k_names / sizeof k_names[0]; i++) {
        if (strcmp(e, k_names[i].name) != 0) continue;
        OPL_INFO_F("native", "texture filter: %s (%d, OPENPETE_TEXFILTER)", e, k_names[i].filter);
        return k_names[i].filter;
    }
    OPL_WARN_F("native", "OPENPETE_TEXFILTER=%s names no filter; ignored", e);
    return -1;
}

/** @brief Return the RHI filter a --texture-filter value stands for: bilinear filters terrain, bounded to the tile's art, and moby and player faces, bounded to the triangle's.
 *
 * @param bilinear Non-zero for bilinear.
 * @return An RHI_TEX_FILTER_* value. */
static int tex_filter_of(int bilinear)
{
    return bilinear ? RHI_TEX_FILTER_SCENE_BOUND : RHI_TEX_FILTER_NEAREST;
}

/** @brief Return a filter's name in the log: the --texture-filter value, or "harness form" for a filter only OPENPETE_TEXFILTER selects.
 *
 * @param filter An RHI_TEX_FILTER_* value.
 * @return The name. */
static const char *tex_filter_name(int filter)
{
    if (filter == RHI_TEX_FILTER_NEAREST) return "nearest";
    return filter == RHI_TEX_FILTER_SCENE_BOUND ? "bilinear" : "harness form";
}

int nr_filter_of_options(const openpete_options_t *opts)
{
    if (!openpete_config_knob_pinned("texture_filter")) {
        const int named = tex_filter_from_env();
        if (named >= 0) return named;
    }
    return tex_filter_of(opts->texture_filter == OPENPETE_TEXTURE_FILTER_BILINEAR);
}

void nr_filter_boot(const openpete_options_t *opts)
{
    s_tex_filter = s_texfilter_pending = nr_filter_of_options(opts);
    op_live_set(&s_texfilter_want, s_tex_filter);
    rhi_set_tex_forms(rhi_tex_forms_one(s_tex_filter));
    if (s_tex_filter)
        OPL_INFO_F("native", "texture-filter: %s", tex_filter_name(s_tex_filter));
}

void nr_filter_latch(void) { s_texfilter_pending = op_live_get(&s_texfilter_want); }

int nr_filter_queued(void) { return s_texfilter_pending; }

int nr_filter_drawn(void) { return s_tex_filter; }

void nr_filter_shown(int filter)
{
    if (filter != s_tex_filter)
        OPL_INFO_F("native", "texture-filter -> %s (pipelines re-baked)", tex_filter_name(filter));
    s_tex_filter = filter;
}

/* Queued like the texture mapping, and announced so that the model decodes
 * build their faces' bounds from now on, not from the rebuild request. */
void openpete_native_set_texture_filter(int bilinear) {
    const int filter = tex_filter_of(bilinear);
    op_live_set(&s_texfilter_want, filter);
    rhi_announce_tex_filter(filter);
}

int openpete_native_get_texture_filter(void) {
    return op_live_get(&s_texfilter_want) != RHI_TEX_FILTER_NEAREST;
}
