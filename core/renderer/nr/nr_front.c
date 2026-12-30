/* core/renderer/nr/nr_front.c - which of two overlapping scene triangles stands
 * nearer the camera (nr_front.h). */

#include "nr_front.h"

#include <math.h>

/** @brief The screen box of a triangle.
 * @param t The triangle.
 * @param b Receives x0, y0, x1, y1. */
static void front_box(const scene_tri_t* t, float b[4]) {
    b[0] = fminf(t->v[0].sx, fminf(t->v[1].sx, t->v[2].sx));
    b[1] = fminf(t->v[0].sy, fminf(t->v[1].sy, t->v[2].sy));
    b[2] = fmaxf(t->v[0].sx, fmaxf(t->v[1].sx, t->v[2].sx));
    b[3] = fmaxf(t->v[0].sy, fmaxf(t->v[1].sy, t->v[2].sy));
}

/** @brief Whether two screen boxes meet.
 * @param a The first.
 * @param b The second.
 * @return 1 when they do. */
static int front_boxes_meet(const float a[4], const float b[4]) {
    return a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
}

/** @brief Whether every corner of a triangle has a view depth in front of the eye.
 * @param t The triangle.
 * @return 1 when it does. */
static int front_has_depth(const scene_tri_t* t) {
    return t->v[0].pvz > 0.0f && t->v[1].pvz > 0.0f && t->v[2].pvz > 0.0f;
}

/** @brief Read one over a triangle's view depth at a point of the screen.
 * @param t The triangle.
 * @param x The point.
 * @param y The point.
 * @param inv Receives the value.
 * @return 1, or 0 when the triangle does not cover the point. */
static int front_at(const scene_tri_t* t, double x, double y, double* inv) {
    const double ax = t->v[0].sx, ay = t->v[0].sy;
    const double bx = t->v[1].sx - ax, by = t->v[1].sy - ay, cx = t->v[2].sx - ax, cy = t->v[2].sy - ay;
    const double det = bx * cy - by * cx;
    if (fabs(det) < 1e-9) return 0;
    const double u = ((x - ax) * cy - (y - ay) * cx) / det, v = (bx * (y - ay) - by * (x - ax)) / det;
    if (u < 0.0 || v < 0.0 || u + v > 1.0) return 0;
    *inv = (1.0 - u - v) / t->v[0].pvz + u / t->v[1].pvz + v / t->v[2].pvz;
    return 1;
}

/** @brief Whether a triangle is nearer than another at a corner of either that the other covers.
 * @param t The triangle.
 * @param o The other.
 * @return 1 when it is. */
static int front_at_corners(const scene_tri_t* t, const scene_tri_t* o) {
    double inv;
    for (int k = 0; k < 3; k++) {
        if (front_at(o, t->v[k].sx, t->v[k].sy, &inv) && 1.0 / t->v[k].pvz > inv) return 1;
        if (front_at(t, o->v[k].sx, o->v[k].sy, &inv) && inv > 1.0 / o->v[k].pvz) return 1;
    }
    return 0;
}

/** @brief Whether an edge is nearer than another where the two cross on the screen.
 * @param a The edge's first end.
 * @param b Its second.
 * @param c The other edge's first end.
 * @param d Its second.
 * @return 1 when it is; 0 when they do not cross. */
static int front_at_crossing(const openpete_scene_vert* a, const openpete_scene_vert* b,
                             const openpete_scene_vert* c, const openpete_scene_vert* d) {
    const double ex = b->sx - a->sx, ey = b->sy - a->sy, fx = d->sx - c->sx, fy = d->sy - c->sy;
    const double gx = c->sx - a->sx, gy = c->sy - a->sy, det = ex * fy - ey * fx;
    if (fabs(det) < 1e-9) return 0;
    const double s = (gx * fy - gy * fx) / det, r = (gx * ey - gy * ex) / det;
    if (s < 0.0 || s > 1.0 || r < 0.0 || r > 1.0) return 0;
    return (1.0 - s) / a->pvz + s / b->pvz > (1.0 - r) / c->pvz + r / d->pvz;
}

int nr_tri_in_front(const scene_tri_t* t, const scene_tri_t* o) {
    if (!front_has_depth(t) || !front_has_depth(o)) return 0;
    if (front_at_corners(t, o)) return 1;
    for (int k = 0; k < 9; k++)
        if (front_at_crossing(&t->v[k / 3], &t->v[(k / 3 + 1) % 3], &o->v[k % 3], &o->v[(k + 1) % 3])) return 1;
    return 0;
}

void nr_front_ground_set(nr_front_ground* g, const scene_tri_t* scene, const int* tri, int n) {
    *g = (nr_front_ground){ scene, tri, n, { 1e30f, 1e30f, -1e30f, -1e30f } };
    for (int i = 0; i < n; i++) {
        float b[4];
        front_box(&scene[tri[i]], b);
        g->box[0] = fminf(g->box[0], b[0]); g->box[1] = fminf(g->box[1], b[1]);
        g->box[2] = fmaxf(g->box[2], b[2]); g->box[3] = fmaxf(g->box[3], b[3]);
    }
}

int nr_front_of_ground(const nr_front_ground* g, const scene_tri_t* t) {
    float a[4], b[4];
    front_box(t, a);
    if (!front_boxes_meet(a, g->box)) return 0;
    for (int i = 0; i < g->n; i++) {
        const scene_tri_t* o = &g->scene[g->tri[i]];
        front_box(o, b);
        if (front_boxes_meet(a, b) && nr_tri_in_front(t, o)) return 1;
    }
    return 0;
}
