// games/common/renderer/shadow_ellipse.c - the player ground shadow as one
// ellipse: the fit to a tick's silhouette ring and the blend between two ticks.
//
// The fit is made in the ring's own axes, x and z in its plane, before the
// shadow's angles turn it. The ellipse has the ring's area, its
// centroid and the shape of its second moments: the set c + M (s, t) with
// s^2 + t^2 <= 1, where M is a symmetric positive matrix. M is the square root
// of the moments, so no axis is picked and none can swap with the other when the
// two are nearly equal.
//
// Between two ticks the parts are blended and then turned. A sum of symmetric
// positive matrices is one again; the turned half axes have no such property,
// and their blend collapses for two unlike shapes nearly half a turn apart.

#include "renderer/shadow.h"

#include <math.h>
#include <string.h>

#define ELL_BYTE_ANGLE 0.0245436926f   /* radians in 1/256 turn */
#define ELL_PI         3.14159265f

/** @brief The determinant of a fit's symmetric matrix.
 * @param m The entries xx, xz, zz.
 * @return The determinant. */
static float ell_det(const float m[3]) { return m[0] * m[2] - m[1] * m[1]; }

/** @brief Scales a symmetric matrix so that its ellipse has a given area.
 * @param m The entries xx, xz, zz, of positive determinant.
 * @param area The area. */
static void ell_set_area(float m[3], float area) {
    const float k = sqrtf(area / (ELL_PI * ell_det(m)));
    for (int i = 0; i < 3; i++) m[i] *= k;
}

int shadow_ellipse_fit(const float ring[SHADOW_FAN_RING][3], shadow_ellipse* o) {
    memset(o, 0, sizeof *o);
    float a2 = 0, cx = 0, cz = 0, rr = 0;
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const float *p = ring[k], *q = ring[(k + 1) % SHADOW_FAN_RING];
        const float w = p[0] * q[2] - q[0] * p[2];
        a2 += w; cx += (p[0] + q[0]) * w; cz += (p[2] + q[2]) * w;
        rr = fmaxf(rr, p[0] * p[0] + p[2] * p[2]);
    }
    if (!(fabsf(a2) > 1e-6f * rr)) return 0;
    o->c[0] = cx / (3.0f * a2); o->c[1] = cz / (3.0f * a2);
    float xx = 0, xz = 0, zz = 0;
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const float *p = ring[k], *q = ring[(k + 1) % SHADOW_FAN_RING];
        const float x0 = p[0] - o->c[0], z0 = p[2] - o->c[1], x1 = q[0] - o->c[0], z1 = q[2] - o->c[1];
        const float w = (x0 * z1 - x1 * z0) / a2;     /* the sign of a2 cancels: either winding */
        xx += w * (x0 * x0 + x0 * x1 + x1 * x1);
        zz += w * (z0 * z0 + z0 * z1 + z1 * z1);
        xz += w * (x0 * z1 + 2.0f * x0 * z0 + 2.0f * x1 * z1 + x1 * z0) * 0.5f;
    }
    const float d2 = xx * zz - xz * xz;
    if (!(d2 > 0.0f)) return 0;
    const float d = sqrtf(d2);
    o->m[0] = xx + d; o->m[1] = xz; o->m[2] = zz + d;
    o->area = 0.5f * fabsf(a2);
    ell_set_area(o->m, o->area);
    return 1;
}

/** @brief The rotation of a shadow's three byte-angles as a unit quaternion.
 *
 * The product Y * X * Z of shadow_pose_ring's turn, in the GTE's input axes.
 * @param rot The byte-angles Y, X, Z.
 * @param q Receives w, x, y, z. */
static void ell_quat(const float rot[3], float q[4]) {
    const float h = 0.5f * ELL_BYTE_ANGLE;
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
static void ell_slerp(const float a[4], const float b[4], float t, float o[4]) {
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
static void ell_rotate(const float q[4], const float v[3], float o[3]) {
    const float *u = q + 1;
    const float t[3] = { 2.0f * (u[1] * v[2] - u[2] * v[1]), 2.0f * (u[2] * v[0] - u[0] * v[2]),
                         2.0f * (u[0] * v[1] - u[1] * v[0]) };
    o[0] = v[0] + q[0] * t[0] + u[1] * t[2] - u[2] * t[1];
    o[1] = v[1] + q[0] * t[1] + u[2] * t[0] - u[0] * t[2];
    o[2] = v[2] + q[0] * t[2] + u[0] * t[1] - u[1] * t[0];
}

int shadow_ellipse_place(const shadow_ellipse* prev, const float prev_rot[3], const shadow_ellipse* curr,
                         const float curr_rot[3], float t, float out[3][3]) {
    if (!(curr->area > 0.0f)) return 0;
    if (!prev || !(prev->area > 0.0f)) { prev = curr; prev_rot = curr_rot; t = 1.0f; }
    float qa[4], qb[4], q[4], c[2], m[3];
    ell_quat(prev_rot, qa); ell_quat(curr_rot, qb);
    ell_slerp(qa, qb, t, q);
    for (int i = 0; i < 2; i++) c[i] = prev->c[i] + (curr->c[i] - prev->c[i]) * t;
    for (int i = 0; i < 3; i++) m[i] = prev->m[i] + (curr->m[i] - prev->m[i]) * t;
    ell_set_area(m, prev->area + (curr->area - prev->area) * t);
    const float own[3][3] = { { c[0], 0.0f, c[1] }, { m[0], 0.0f, m[1] }, { m[1], 0.0f, m[2] } };
    for (int k = 0; k < 3; k++) ell_rotate(q, own[k], out[k]);
    return 1;
}
