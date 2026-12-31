// games/common/renderer/shadow_outline.c - the player ground shadow's outline as
// a smooth closed curve: its radii in the ring's own plane and the blend between
// two ticks.
//
// The ring is sixteen points at equal angles round the anchor, so a tick's
// outline is sixteen radii. The decal draws the periodic cubic B-spline over them
// (shadow_decal.frag): a radius between the points is a mean of the four nearest
// with weights of 0 or more, so the curve never swings past a neighbour, never
// falls below 0, and rounds each corner of the ring off.
//
// Between two ticks the radii are blended linearly and the plane is turned
// along the shortest arc. The curve is linear in the radii, so it moves as evenly
// as they do.

#include "renderer/shadow.h"

#include <math.h>
#include <string.h>

#define OUTLINE_BYTE_ANGLE 0.0245436926f   /* radians in 1/256 turn */
#define OUTLINE_STEP       0.392699082f    /* radians between two ring points */

int shadow_outline_read(const float ring[SHADOW_FAN_RING][3], shadow_outline* o) {
    memset(o, 0, sizeof *o);
    int far = 0;
    float area = 0.0f;
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const float *p = ring[k], *q = ring[(k + 1) % SHADOW_FAN_RING];
        o->r[k] = hypotf(p[0], p[2]);
        if (o->r[k] > o->r[far]) far = k;
        area += p[0] * q[2] - q[0] * p[2];
    }
    if (!(fabsf(area) > 1e-6f * o->r[far] * o->r[far])) return 0;
    o->winding = area > 0.0f ? 1.0f : -1.0f;
    /* The longest radius names the direction of point 0 best. */
    o->start = atan2f(ring[far][2], ring[far][0]) - o->winding * OUTLINE_STEP * (float)far;
    return 1;
}

/** @brief The rotation of a shadow's three byte-angles as a unit quaternion.
 *
 * The product Y * X * Z of shadow_pose_ring's turn, in the GTE's input axes.
 * @param rot The byte-angles Y, X, Z.
 * @param q Receives w, x, y, z. */
static void outline_quat(const float rot[3], float q[4]) {
    const float h = 0.5f * OUTLINE_BYTE_ANGLE;
    const float cy = cosf(rot[0] * h), sy = -sinf(rot[0] * h);   /* that turn's Y runs the other way */
    const float cx = cosf(rot[1] * h), sx = sinf(rot[1] * h);
    const float cz = cosf(rot[2] * h), sz = sinf(rot[2] * h);
    const float t[4] = { cy * cx, cy * sx, sy * cx, -sy * sx };  /* Y * X */
    q[0] = t[0] * cz - t[3] * sz; q[1] = t[1] * cz + t[2] * sz;
    q[2] = t[2] * cz - t[1] * sz; q[3] = t[3] * cz + t[0] * sz;
}

/** @brief Blends two rotations along the shortest arc.
 *
 * Two rotations half a turn apart have no shortest arc: the newer one stands.
 * @param a The earlier rotation.
 * @param b The newer one.
 * @param t The phase, 0 at a.
 * @param o Receives the rotation. */
static void outline_slerp(const float a[4], const float b[4], float t, float o[4]) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float s = d < 0.0f ? -1.0f : 1.0f;
    d *= s;
    float wa = 0.0f, wb = 1.0f;
    if (d > 0.9999f) { wa = 1.0f - t; wb = t; }
    else if (d > 1e-4f) {
        const float th = acosf(d), n = 1.0f / sinf(th);
        wa = sinf((1.0f - t) * th) * n; wb = sinf(t * th) * n;
    }
    float len = 0.0f;
    for (int i = 0; i < 4; i++) { o[i] = wa * s * a[i] + wb * b[i]; len += o[i] * o[i]; }
    len = 1.0f / sqrtf(len);
    for (int i = 0; i < 4; i++) o[i] *= len;
}

/** @brief Turns a vector by a unit quaternion.
 * @param q The rotation.
 * @param v The vector.
 * @param o Receives the turned vector. */
static void outline_rotate(const float q[4], const float v[3], float o[3]) {
    const float *u = q + 1;
    const float t[3] = { 2.0f * (u[1] * v[2] - u[2] * v[1]), 2.0f * (u[2] * v[0] - u[0] * v[2]),
                         2.0f * (u[0] * v[1] - u[1] * v[0]) };
    o[0] = v[0] + q[0] * t[0] + u[1] * t[2] - u[2] * t[1];
    o[1] = v[1] + q[0] * t[1] + u[2] * t[0] - u[0] * t[2];
    o[2] = v[2] + q[0] * t[2] + u[0] * t[1] - u[1] * t[0];
}

int shadow_outline_place(const shadow_outline* prev, const float prev_rot[3], const shadow_outline* curr,
                         const float curr_rot[3], float t, float axes[2][3], float r[SHADOW_FAN_RING]) {
    if (curr->winding == 0.0f) return 0;
    if (!prev || prev->winding == 0.0f) { prev = curr; prev_rot = curr_rot; t = 1.0f; }
    float qa[4], qb[4], q[4];
    outline_quat(prev_rot, qa); outline_quat(curr_rot, qb);
    outline_slerp(qa, qb, t, q);
    const float c = cosf(curr->start), s = sinf(curr->start);
    const float own[2][3] = { { c, 0.0f, s }, { -s * curr->winding, 0.0f, c * curr->winding } };
    for (int k = 0; k < 2; k++) outline_rotate(q, own[k], axes[k]);
    for (int k = 0; k < SHADOW_FAN_RING; k++) r[k] = prev->r[k] + (curr->r[k] - prev->r[k]) * t;
    return 1;
}
