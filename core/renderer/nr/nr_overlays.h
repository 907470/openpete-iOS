/* core/renderer/nr/nr_overlays.h - the stats block, the version line, the
 * settings menu and the on-screen messages, drawn over a picture.
 *
 * Their glyph lists are published through openpete_native_render.h, from the
 * sim thread. The functions here belong to the thread that holds the device: once
 * at bring-up and at shutdown, and per picture latch, size, prepare, draw. */
#ifndef OPENPETE_NR_OVERLAYS_H
#define OPENPETE_NR_OVERLAYS_H

#include "rhi.h"
#include <stdbool.h>

/* What the overlays take from the renderer for one picture. */
typedef struct {
    rhi_pipeline *resolve;    /* overlay_resolve.frag, box + straight alpha; NULL: every overlay draws at 1x */
    rhi_pipeline *gouraud;    /* opaque, depth-tested: the glyphs */
    rhi_pipeline *hud_avg;    /* untextured HUD, alpha blend: the version line's fade at 1x */
    rhi_pipeline *hud_sub;    /* untextured HUD, subtractive: the menu's and the messages' panels */
    int           win_w, win_h;   /* the picture's extent in pixels, the unit of overlay space */
    int           perf_level;     /* openpete_perf_stats.h: the stats level latched for this present */
} nr_overlay_ctx;

/** @brief Create the overlays' buffers at bring-up.
 *
 * The buffers a present rewrites are per-present rings, since the present
 * before may still read them. The stats block's and the menu's quads are
 * rewritten on a layout change alone, under a device wait, and are single.
 * The supersample targets and the version line's buffers are made by the
 * present that first needs them. The stats block's glyph buffer is required;
 * each of the others may be missing and its overlay then takes its fallback.
 * @param dev The device.
 * @return false when the required buffer could not be made. */
bool nr_overlays_create(rhi_device *dev);

/** @brief Destroy every target and buffer the overlays own and clear their state.
 *
 * The device is idle and no thread draws or builds an overlay. Serves
 * shutdown and a failed bring-up, where most of them were never made.
 * @param dev The device. */
void nr_overlays_destroy(rhi_device *dev);

/** @brief Take every changed glyph list (stats readout, version line, menu) for this present's draws. */
void nr_overlays_latch(void);

/** @brief Place the overlays of a picture and size what they draw into.
 *
 * Runs outside a frame: a target that changes size waits the device idle.
 * @param c The pipelines, extent and stats level of this picture. */
void nr_overlays_size(const nr_overlay_ctx *c);

/** @brief Render the overlays' supersampled layers, each in its own render pass.
 *
 * Runs inside a frame and before the pass the overlays are drawn into, since
 * render passes do not nest.
 * @param c The pipelines, extent and stats level of this picture.
 * @param zones Whether each layer is timed in a GPU zone of its own. */
void nr_overlays_prepare(const nr_overlay_ctx *c, bool zones);

/** @brief Draw the overlays into the open pass: the stats block, the version line, the messages, the settings menu on top.
 *
 * @param c The pipelines, extent and stats level of this picture.
 * @return The settings menu's glyph-layer vertices drawn. */
int nr_overlays_draw(const nr_overlay_ctx *c);

/** @brief Return how often the stats block's target was rasterized and how often a present reused it.
 *
 * @param reused Receives the presents that reused the held raster.
 * @return The rasters run. */
unsigned long long nr_overlays_perf_rasters(unsigned long long *reused);

#endif /* OPENPETE_NR_OVERLAYS_H */
