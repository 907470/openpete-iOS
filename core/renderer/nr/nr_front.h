/* core/renderer/nr/nr_front.h - which of two overlapping scene triangles stands
 * nearer the camera. */
#ifndef OPENPETE_NR_FRONT_H
#define OPENPETE_NR_FRONT_H

#include "nr_scene_tri.h"

/* The ground a face is held against: scene triangles by index, and the screen
 * box around them all. */
typedef struct {
    const scene_tri_t* scene;
    const int* tri;
    int n;
    float box[4];                /* x0, y0, x1, y1 */
} nr_front_ground;

/** @brief Take a list of scene triangles as the ground faces are held against.
 * @param g Receives the ground; it keeps both pointers.
 * @param scene Scene triangles.
 * @param tri The ground's indices into @p scene.
 * @param n Their count. */
void nr_front_ground_set(nr_front_ground* g, const scene_tri_t* scene, const int* tri, int n);

/** @brief Whether a triangle is nearer the camera than another at some point of the screen both cover.
 *
 * One over view depth is linear over the screen on either plane, so is the
 * difference of the two, and it is greatest at a corner of the area both cover: a
 * corner of one inside the other, or a crossing of two edges. A triangle with a
 * corner at or behind the eye, or without a view depth, has no such area.
 * @param t The triangle.
 * @param o The other.
 * @return 1 when it is. */
int nr_tri_in_front(const scene_tri_t* t, const scene_tri_t* o);

/** @brief Whether a triangle is nearer the camera than the ground at some point of the screen both cover.
 * @param g The ground.
 * @param t The triangle.
 * @return 1 when it is. */
int nr_front_of_ground(const nr_front_ground* g, const scene_tri_t* t);

#endif /* OPENPETE_NR_FRONT_H */
