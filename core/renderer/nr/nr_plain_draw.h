/* core/renderer/nr/nr_plain_draw.h - what a pass that draws no scene
 * uses: a pipeline bound without a scene's blocks, and the quad of a
 * rectangle; defined in native_render.c. */
#ifndef OPENPETE_NR_PLAIN_DRAW_H
#define OPENPETE_NR_PLAIN_DRAW_H

#include "rhi.h"
#include <stdint.h>

/** @brief Fill six vertices, two triangles, with a clip-space rect carrying one vertex colour.
 *
 * VRAM is uploaded top-down, so a VRAM panel passes v0 < v1; a bottom-up
 * GL readback passes v0 > v1. The colour is written to every vertex; the
 * version stamp and OSD toast quads use it for their tint and alpha, and
 * nr_build_panel passes opaque white.
 * @param out Receives the vertices, triangles tl-tr-br and tl-br-bl.
 * @param cx Rect centre x, clip space.
 * @param cy Rect centre y, clip space.
 * @param hx Half-extent x.
 * @param hy Half-extent y.
 * @param u0 Texture u at the left edge.
 * @param v0 Texture v at the top edge.
 * @param u1 Texture u at the right edge.
 * @param v1 Texture v at the bottom edge.
 * @param rgba Vertex colour, packed RGBA8. */
void nr_build_panel_tinted(rhi_vertex out[6], float cx, float cy, float hx, float hy,
                           float u0, float v0, float u1, float v1, uint32_t rgba);

/** @brief Build the six vertices of an untinted textured rectangle.
 *
 * nr_build_panel_tinted with a white vertex colour.
 * @param out Receives two triangles, six vertices, at z 0.
 * @param cx Rect centre x, clip space.
 * @param cy Rect centre y, clip space.
 * @param hx Half-extent x, clip space.
 * @param hy Half-extent y, clip space.
 * @param u0 Texture u at the left edge.
 * @param v0 Texture v at the top edge.
 * @param u1 Texture u at the right edge.
 * @param v1 Texture v at the bottom edge. */
void nr_build_panel(rhi_vertex out[6], float cx, float cy, float hx, float hy,
                    float u0, float v0, float u1, float v1);

/** @brief Bind a pipeline in a pass that draws no scene (a resolve, a filter, the VRAM picture, the chrome).
 *
 * The chrome's gouraud pipes are key-resolve pipes and take the key images
 * (bind_key_images). A twin of a scene pipe reads blocks that only a scene's
 * draws fill (bind_scene_pipe): given one, this binds its stock pipeline.
 * @param p Pipeline to bind. */
void nr_bind_plain_pipe(rhi_pipeline* p);

#endif /* OPENPETE_NR_PLAIN_DRAW_H */
