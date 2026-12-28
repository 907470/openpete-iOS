/* shadow_ground.h - players' shadows on see-through terrain. */
#ifndef OPENPETE_RENDERER_SHADOW_GROUND_H
#define OPENPETE_RENDERER_SHADOW_GROUND_H

#include "openpete_native_render.h"
#include "openpete_thread_roles.h"

/** @brief Give a fan just fed the see-through ground it lies on, now when the scene holds its terrain, else once it does.
 * @param fan The index openpete_native_add_shadow_footprint returned.
 * @param fp Its block.
 * @param inv The rows from shadow_cam_inverse.
 * @param z0 The least view-Z of the ring's points.
 * @param z1 The greatest.
 * @param floor The least camera-relative height opaque ground takes the shadow at when the fan lies on see-through ground. */
void shadow_ground_queue(int fan, const openpete_shadow_footprint* fp, const double inv[3][3],
                         float z0, float z1, float floor) OP_REQUIRES(sim);
/** @brief Feed the see-through ground of the waiting fans; called when a terrain build has fed the scene. */
void shadow_ground_terrain_fed(void) OP_REQUIRES(sim);

#endif
