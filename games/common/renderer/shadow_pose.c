// games/common/renderer/shadow_pose.c - the player ground-shadow ring between
// two ticks: the record pair a sub-tick present draws from, and the blend of
// the two ticks' rings.
//
// The ring is blended as points round its anchor, each tick's sixteen points
// turned by that tick's own angles first. An angle that wraps past 255, an
// orientation the game writes in another triple of angles, and a silhouette
// that changes animation between the ticks are then all the same case: two
// positions of one point.

#include "renderer/shadow.h"

#include <math.h>
#include <string.h>

#define POSE_BYTE_ANGLE 0.0245436926f   /* radians in 1/256 turn */

static shadow_pose_pair s_pair OP_GUARDED_BY(sim);
static int              s_pair_on OP_GUARDED_BY(sim);

void shadow_pose_set_pair(const shadow_pose_pair* p) OP_REQUIRES(sim) {
    s_pair_on = p != NULL;
    if (p) s_pair = *p;
}

const shadow_pose_pair* shadow_pose_get_pair(void) OP_REQUIRES(sim) {
    return s_pair_on && s_pair.alpha < 1.0 ? &s_pair : NULL;
}

void shadow_pose_anchor(const shadow_pose_pair* p, uint32_t off, double pos[3]) {
    int32_t a[3], b[3];
    memcpy(a, p->prev_sh + off, sizeof a);
    memcpy(b, p->curr_sh + off, sizeof b);
    for (int i = 0; i < 3; i++) pos[i] = (double)a[i] + ((double)b[i] - (double)a[i]) * p->alpha;
}

void shadow_pose_heights(const shadow_pose_pair* p, uint32_t off, double up[2]) {
    int32_t a, b;
    memcpy(&b, p->curr_sh + off + 8u, sizeof b);
    memcpy(&a, (p->pos_on ? p->prev_sh : p->curr_sh) + off + 8u, sizeof a);
    up[0] = (double)a; up[1] = (double)b;
}

/** @brief Turns one ring point by the shadow's angles, in the GTE's input axes.
 *
 * The product Y * X * Z of the rotations the shadow routines fold into the
 * camera matrix, in float.
 * @param rot The byte-angles Y, X, Z.
 * @param v The point.
 * @param o Receives the turned point. */
static void pose_turn(const float rot[3], const float v[3], float o[3]) {
    const float k = POSE_BYTE_ANGLE;
    const float sy = sinf(rot[0] * k), cy = cosf(rot[0] * k);
    const float sx = sinf(rot[1] * k), cx = cosf(rot[1] * k);
    const float sz = sinf(rot[2] * k), cz = cosf(rot[2] * k);
    const float x1 = cz * v[0] - sz * v[1], y1 = sz * v[0] + cz * v[1];
    const float y2 = cx * y1 - sx * v[2],   z2 = sx * y1 + cx * v[2];
    o[0] = cy * x1 - sy * z2;
    o[1] = y2;
    o[2] = sy * x1 + cy * z2;
}

/** @brief The length of a vector.
 *
 * @param v The vector.
 * @return Its length. */
static float pose_len(const float v[3]) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

void shadow_pose_ring(const shadow_pose* prev, const shadow_pose* curr, double alpha,
                      float w[SHADOW_FAN_RING][3]) {
    const float t = (float)alpha;
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        float a[3], b[3];
        pose_turn(curr->rot, curr->ring[k], b);
        memcpy(w[k], b, sizeof b);
        if (!prev) continue;
        pose_turn(prev->rot, prev->ring[k], a);
        float d[3];
        for (int i = 0; i < 3; i++) d[i] = a[i] + (b[i] - a[i]) * t;
        const float la = pose_len(a), len = la + (pose_len(b) - la) * t, ld = pose_len(d);
        /* Two nearly opposite points have no direction between them: the
         * newer one stands. */
        if (ld < 0.1f * len) continue;
        const float s = ld > 0.0f ? len / ld : 1.0f;
        for (int i = 0; i < 3; i++) w[k][i] = d[i] * s;
    }
}
