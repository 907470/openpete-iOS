// games/common/renderer/shadow_ground.c - players' shadows on see-through
// terrain (ice, glass).
//
// The shadow stage holds a shadow against the opaque world. Ground the game
// draws semi-transparent is not in it, so on mirror ice the shadow would be
// held against the mirror world's floor. Here the drawn see-through faces under
// a shadow go into the scene once more, to carry it (SHADOW_GROUND).
//
// Which faces are ground is read from the game: it puts the shadow's anchor and
// the points of its ring on the floor its collision holds. A see-through face
// counts when it passes one of them at that point's height; water a player falls
// through does not, where the game's floor lies beneath it. Water with waves is
// left out: the game moves it up to 80 units off the floor it keeps for it, so it
// would come and go under the shadow. An opaque face nearer to the point wins
// there, since then the see-through one is a film over other ground. One such
// point is enough: across a shore the opaque part of the ground and the
// see-through part each carry their share of the shadow.
//
// The faces come from the terrain build that feeds the same scene, so they stand
// where that scene draws them. On a tick the shadow is fed before the terrain and
// its fans wait here until the terrain is in; on a present between ticks the
// terrain comes first and a fan is served as it is queued.
//
// Which faces lie near a fan is gathered once and holds until the game runs
// again: the presents in between only ask those faces.

#include "renderer/shadow_ground.h"
#include "renderer/shadow.h"          /* SHADOW_FAN_RING */
#include "renderer/terrain.h"
#include "openpete_native_render.h"

#include "openpete_env_rows.h"
#include "openpete_fiber.h"          /* openpete_feed_key_now, openpete_guest_generation */
#include "openpete_subtick_view.h"   /* openpete_subtick_view_active */
#include "renderer/env_knob.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* World units a face may lie off the height of a point of the shadow. The solid see-through
 * faces of the three games lie within 16.1 units of their collision floor but
 * for 21 of 767. */
#define SHADOW_GROUND_REACH 24.0
/* Up normal below which a face is no ground, as the decal's steepness rule. */
#define SHADOW_GROUND_UP 0.5
/* Share of the view-Z the triangles are fed nearer by, so that they pass the
 * depth test against the ground they repeat; shadow_decal.frag undoes it. */
#define SHADOW_GROUND_PULL (1.0f / 1024.0f)

/* The points a fan's ground is looked for at. */
#define GROUND_POINTS (1 + SHADOW_FAN_RING)
/* See-through faces fed for one fan; the ones past it go without the shadow. The
 * most a box of 1200 units meets in any level of the three games is 24. */
#define GROUND_FACES 32
/* World units a quad's fourth corner may lie off the plane of the others for the
 * quad to be fed from its corners. */
#define GROUND_FLAT 0.5
/* View-Z a face is cut at towards the camera. */
#define GROUND_NEAR 32.0
/* World units a fan's box may move before the faces near it are gathered again. A
 * player covers less between two ticks but for a warp. */
#define GROUND_SWEEP 256.0f
/* World units a face's corners may move between two ticks. */
#define GROUND_DRIFT 128.0f
/* Faces gathered for one fan. */
#define GROUND_LIST 512

/* A see-through face under a fan. */
typedef struct {
    terrain_snap_fkey key;
    int    nc;                   /* its corners, 3 or 4 */
    int    flat;                 /* they lie in one plane */
    double w[4][3];              /* camera-relative world x, y, up */
} ground_face;

/* One fan waiting for the terrain of its scene. */
typedef struct {
    int    fan;                  /* its index in the scene */
    float  floor;                /* its floor when it lies on see-through ground, camera-relative */
    double inv[3][3];            /* camera space to the GTE's input axes, 4096ths */
    double at[GROUND_POINTS][3]; /* the anchor and the ring, camera-relative world x, y, up */
    double lo[3], hi[3];         /* the box its ground is searched in, camera-relative */
    terrain_snap_box box;        /* where that ground stands on the screen */
} ground_fan;

/* The faces near a fan, drawn or not, the see-through ones first. */
typedef struct {
    unsigned guest;              /* openpete_guest_generation at the gathering */
    uint64_t vis[16];            /* the sectors visible then */
    float    box[6];             /* the search boxes it holds for lie inside this one */
    int      n, clear;           /* the faces, and how many are see-through */
    struct { terrain_snap_fkey key; float b[6]; } f[GROUND_LIST];   /* with the box their corners stay in */
} ground_list;

static ground_list s_list[OPENPETE_SHADOW_FANS] OP_GUARDED_BY(sim);
static ground_fan s_wait[OPENPETE_SHADOW_FANS] OP_GUARDED_BY(sim);
static int        s_wait_n OP_GUARDED_BY(sim);
static unsigned   s_wait_epoch OP_GUARDED_BY(sim);

void shadow_ground_queue(int fan, const openpete_shadow_footprint* fp, const double inv[3][3],
                         float z0, float z1, float floor) OP_REQUIRES(sim) {
    const unsigned epoch = openpete_native_scene_epoch();
    if (epoch != s_wait_epoch) { s_wait_epoch = epoch; s_wait_n = 0; }
    if (fan < 0 || s_wait_n >= OPENPETE_SHADOW_FANS) return;
    ground_fan* g = &s_wait[s_wait_n++];
    g->fan = fan;
    g->floor = floor;
    memcpy(g->inv, inv, sizeof g->inv);
    for (int i = 0; i < GROUND_POINTS; i++)
        for (int c = 0; c < 3; c++) g->at[i][c] = (double)fp->wrel[i][c];
    for (int c = 0; c < 2; c++) { g->lo[c] = (double)fp->foot_box[c]; g->hi[c] = (double)fp->foot_box[c + 2]; }
    g->lo[2] = HUGE_VAL; g->hi[2] = -HUGE_VAL;
    for (int i = 0; i < GROUND_POINTS; i++) {
        g->lo[2] = fmin(g->lo[2], g->at[i][2] - SHADOW_GROUND_REACH);
        g->hi[2] = fmax(g->hi[2], g->at[i][2] + SHADOW_GROUND_REACH);
    }
    /* the ground lies within REACH of the ring's own surface, so the ring's
     * screen box holds it but for that parallax */
    const float grow = 32.0f;
    g->box = (terrain_snap_box){ 1e30f, 1e30f, -1e30f, -1e30f, z0 - 128.0f, z1 + 128.0f };
    for (int i = 0; i < GROUND_POINTS; i++) {
        g->box.x0 = fminf(g->box.x0, fp->scr[i][0] - grow); g->box.x1 = fmaxf(g->box.x1, fp->scr[i][0] + grow);
        g->box.y0 = fminf(g->box.y0, fp->scr[i][1] - grow); g->box.y1 = fmaxf(g->box.y1, fp->scr[i][1] + grow);
    }
    if (terrain_snap_ready()) shadow_ground_terrain_fed();
}

/** @brief The camera-relative world corners of a drawn triangle.
 * @param g The fan; supplies the camera.
 * @param t The triangle.
 * @param view The projection distance and the optical axis' screen point.
 * @param w Receives the corners as x, y, up. */
static void ground_corners(const ground_fan* g, const terrain_snap_tri* t, const float view[3], double w[3][3]) {
    for (int k = 0; k < 3; k++) {
        const double z = (double)t->vz[k];
        const double m[3] = { (double)(t->sx[k] - view[1]) * z / (double)view[0],
                              (double)(t->sy[k] - view[2]) * z / (double)view[0], z };
        double v[3];
        for (int j = 0; j < 3; j++)
            v[j] = (g->inv[j][0] * m[0] + g->inv[j][1] * m[1] + g->inv[j][2] * m[2]) / 4096.0;
        w[k][0] = v[2]; w[k][1] = -v[0]; w[k][2] = -v[1];
    }
}

/** @brief A triangle's normal.
 * @param a Its first corner, world x, y, up.
 * @param b Its second.
 * @param c Its third.
 * @param n Receives the normal, twice the triangle's area long.
 * @return 1 when the triangle lies level enough to be ground, 0 when it is steep. */
static int ground_normal(const double a[3], const double b[3], const double c[3], double n[3]) {
    const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    n[0] = uy * vz - uz * vy; n[1] = uz * vx - ux * vz; n[2] = ux * vy - uy * vx;
    return fabs(n[2]) > SHADOW_GROUND_UP * sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
}

/** @brief Lower a fan's gaps, how far the nearest face passes over or under each of its points, by a triangle.
 *
 * A steep triangle changes nothing.
 * @param g The fan.
 * @param a The triangle's first corner, camera-relative world x, y, up.
 * @param b Its second.
 * @param c Its third.
 * @param gap The gaps, one per point.
 * @return 0 for a steep triangle, else 1. */
static int ground_gaps_add(const ground_fan* g, const double a[3], const double b[3], const double c[3],
                            double gap[GROUND_POINTS]) {
    const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    double n[3];
    if (!ground_normal(a, b, c, n)) return 0;
    for (int i = 0; i < GROUND_POINTS; i++) {
        const double px = g->at[i][0] - a[0], py = g->at[i][1] - a[1];
        const double l1 = (px * vy - vx * py) / n[2], l2 = (ux * py - px * uy) / n[2];
        if (l1 < -1e-3 || l2 < -1e-3 || l1 + l2 > 1.001) continue;
        gap[i] = fmin(gap[i], fabs(a[2] + l1 * uz + l2 * vz - g->at[i][2]));
    }
    return 1;
}

/** @brief Whether a quad's third corner lies in the plane of the other three.
 * @param w The corners.
 * @return 1 when it does. */
static int ground_flat(double w[4][3]) {
    double a[3], b[3], d[3];
    for (int c = 0; c < 3; c++) { a[c] = w[1][c] - w[0][c]; b[c] = w[3][c] - w[0][c]; d[c] = w[2][c] - w[0][c]; }
    const double n[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    const double off = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
    return fabs(off) <= GROUND_FLAT * sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
}

/** @brief Whether two boxes meet.
 * @param a The first: x0, y0, z0, x1, y1, z1.
 * @param b The second.
 * @return 1 when they do. */
static int ground_boxes_meet(const float a[6], const float b[6]) {
    return a[0] <= b[3] && b[0] <= a[3] && a[1] <= b[4] && b[1] <= a[4] && a[2] <= b[5] && b[2] <= a[5];
}

/** @brief Widen a box on every side.
 * @param b The box.
 * @param by How far.
 * @param out Receives the wider one. */
static void ground_widen(const float b[6], float by, float out[6]) {
    for (int c = 0; c < 3; c++) { out[c] = b[c] - by; out[c + 3] = b[c + 3] + by; }
}

/** @brief The world box of a face's corners.
 * @param q The face, its corners in world units.
 * @param b Receives the box. */
static void ground_corner_box(const ground_face* q, float b[6]) {
    for (int c = 0; c < 3; c++) { b[c] = 1e30f; b[c + 3] = -1e30f; }
    for (int k = 0; k < q->nc; k++)
        for (int c = 0; c < 3; c++) {
            b[c] = fminf(b[c], (float)q->w[k][c]);
            b[c + 3] = fmaxf(b[c + 3], (float)q->w[k][c]);
        }
}

/** @brief Gather the faces within a distance of a search box.
 *
 * Without a see-through one the list stays empty.
 * @param l The list; its stamps are current.
 * @param wb The search box.
 * @param sweep The distance.
 * @return 1, or 0 when the list is too short for them. */
static int ground_gather(ground_list* l, const float wb[6], float sweep) OP_REQUIRES(sim) {
    float far[6];
    ground_widen(wb, sweep, l->box);
    ground_widen(l->box, GROUND_DRIFT, far);
    l->n = l->clear = 0;
    if (!terrain_snap_clear_near(far)) return 1;
    const terrain_snap_ground_face* f;
    const int n = terrain_snap_ground_faces(far, &f);
    for (int pass = 0; pass < 2; pass++) {
        const int kind = pass ? TERRAIN_GROUND_OPAQUE : TERRAIN_GROUND_CLEAR;
        for (int i = 0; i < n; i++) {
            if (f[i].kind != kind) continue;
            if (l->n == GROUND_LIST) return 0;
            l->f[l->n].key = f[i].key;
            ground_widen(f[i].b, GROUND_DRIFT, l->f[l->n++].b);
        }
        if (!pass) l->clear = l->n;
        if (!l->clear) break;
    }
    return 1;
}

/** @brief The faces a fan's search box can meet, gathered anew when the last ones do not hold.
 *
 * They hold while the game has not run, the box stays inside the gathered one and
 * no sector has come into view.
 * @param fan The fan's index in the scene.
 * @param wb Its search box.
 * @return The list. */
static const ground_list* ground_near(int fan, const float wb[6]) OP_REQUIRES(sim) {
    ground_list* l = &s_list[fan];
    uint64_t vis[16], came = 0;
    int in = l->guest == openpete_guest_generation();
    terrain_snap_visible(vis);
    for (int i = 0; i < 16; i++) came |= vis[i] & ~l->vis[i];
    for (int c = 0; c < 3; c++) in &= l->box[c] <= wb[c] && wb[c + 3] <= l->box[c + 3];
    if (in && !came) return l;
    l->guest = openpete_guest_generation();
    memcpy(l->vis, vis, sizeof l->vis);
    if (!ground_gather(l, wb, GROUND_SWEEP)) ground_gather(l, wb, 0.0f);
    return l;
}

/** @brief Read a face of a list as the present draws it.
 * @param f The face.
 * @param wb The search box.
 * @param P The camera's world place.
 * @param q Receives its corners, camera-relative.
 * @param kind Receives its TERRAIN_GROUND_*.
 * @return Its corner count, or 0 when it is not drawn or its corners' box misses the search box. */
static int ground_face_now(const terrain_snap_fkey* f, const float wb[6], const double P[3], ground_face* q, int* kind) OP_REQUIRES(sim) {
    float b[6];
    q->key = *f;
    q->nc = terrain_snap_face_corners(&(terrain_snap_face){ .sec = f->sec, .pass = f->pass, .face = f->face }, q->w, kind);
    if (!q->nc) return 0;
    ground_corner_box(q, b);
    if (!ground_boxes_meet(b, wb) || !terrain_snap_face_verdict(f->sec, f->pass, f->face)) return 0;
    for (int k = 0; k < q->nc; k++)
        for (int c = 0; c < 3; c++) q->w[k][c] -= P[c];
    return q->nc;
}

/** @brief Read the faces drawn in a fan's box: its gaps to the see-through and to the opaque ones, and the former themselves.
 * @param g The fan.
 * @param P The camera's world place.
 * @param clear Receives the gaps to the see-through faces; HUGE_VAL where none covers the point.
 * @param opaque Receives those to the opaque faces; not read when no see-through face is there.
 * @param face Receives the see-through faces that are not steep.
 * @return Their count, at most GROUND_FACES. */
static int ground_read(const ground_fan* g, const double P[3], double clear[GROUND_POINTS],
                       double opaque[GROUND_POINTS], ground_face face[GROUND_FACES]) OP_REQUIRES(sim) {
    for (int i = 0; i < GROUND_POINTS; i++) clear[i] = opaque[i] = HUGE_VAL;
    float wb[6];
    for (int c = 0; c < 3; c++) { wb[c] = (float)(P[c] + g->lo[c]); wb[c + 3] = (float)(P[c] + g->hi[c]); }
    const ground_list* l = ground_near(g->fan, wb);
    int count = 0;
    for (int i = 0; i < l->n; i++) {
        if (i == l->clear && !count) break;
        ground_face q;
        int kind;
        if (!ground_boxes_meet(l->f[i].b, wb) || !ground_face_now(&l->f[i].key, wb, P, &q, &kind)) continue;
        double* gap = kind == TERRAIN_GROUND_CLEAR ? clear : opaque;
        int level = ground_gaps_add(g, q.w[0], q.w[1], q.w[q.nc == 4 ? 3 : 2], gap);
        if (q.nc == 4) level |= ground_gaps_add(g, q.w[1], q.w[2], q.w[3], gap);
        if (!level || kind != TERRAIN_GROUND_CLEAR || count >= GROUND_FACES) continue;
        q.flat = q.nc == 3 || ground_flat(q.w);
        face[count++] = q;
    }
    return count;
}

/** @brief Feed one triangle to carry a fan's shadow.
 * @param fan The fan's index in the scene.
 * @param v The corners as screen x, y and view-Z. */
static void ground_feed_tri(int fan, const float v[3][3]) OP_REQUIRES(sim) {
    openpete_scene_tri st = {0};
    for (int k = 0; k < 3; k++) {
        st.v[k].sx = v[k][0]; st.v[k].sy = v[k][1];
        st.v[k].z = st.v[k].pvz =
            openpete_native_scene_viewz(openpete_worldvz_scaled(v[k][2] * (1.0f - SHADOW_GROUND_PULL), 1.0f));
        st.v[k].rgba = 0x40000000u;   /* alpha 1/4: the stage tells it from hull (0) and fan (1) */
    }
    st.blend = 3;
    st.koff = (float)fan;
    openpete_native_scene_add_tri(&st, OPENPETE_SCENE_SHADOW_GROUND, 0);
}

/** @brief Feed a flat face, cut at GROUND_NEAR.
 *
 * It covers what the walk draws of the face: the walk's own triangles and
 * their subdivision lie in the same plane within the same outline.
 * @param fan The fan's index in the scene.
 * @param q The face.
 * @param L The camera's linear part (terrain_snap_camera).
 * @param view The projection distance and the optical axis' screen point. */
static void ground_feed_face(int fan, const ground_face* q, double L[3][3], const float view[3]) OP_REQUIRES(sim) {
    double c[4][3];
    float v[5][3];
    int n = 0;
    for (int k = 0; k < q->nc; k++)
        for (int r = 0; r < 3; r++) c[k][r] = L[r][0] * q->w[k][0] + L[r][1] * q->w[k][1] + L[r][2] * q->w[k][2];
    for (int k = 0; k < q->nc; k++) {
        const double* a = c[k];
        const double* b = c[(k + 1) % q->nc];
        const double ends[2] = { 0.0, (GROUND_NEAR - a[2]) / (b[2] - a[2]) };
        const int take[2] = { a[2] >= GROUND_NEAR, (a[2] >= GROUND_NEAR) != (b[2] >= GROUND_NEAR) };
        for (int e = 0; e < 2; e++) {
            if (!take[e]) continue;
            const double z = a[2] + ends[e] * (b[2] - a[2]);
            v[n][0] = (float)((double)view[1] + (a[0] + ends[e] * (b[0] - a[0])) * (double)view[0] / z);
            v[n][1] = (float)((double)view[2] + (a[1] + ends[e] * (b[1] - a[1])) * (double)view[0] / z);
            v[n++][2] = (float)z;
        }
    }
    for (int k = 2; k < n; k++) {
        const float t[3][3] = { { v[0][0], v[0][1], v[0][2] }, { v[k - 1][0], v[k - 1][1], v[k - 1][2] },
                                { v[k][0], v[k][1], v[k][2] } };
        ground_feed_tri(fan, t);
    }
}

/** @brief Feed the captured triangles of bent faces that meet the fan's box and are not steep to carry its shadow.
 * @param g The fan.
 * @param t The see-through triangles.
 * @param n Their count.
 * @param view The projection (ground_corners). */
static void ground_feed(const ground_fan* g, const terrain_snap_tri* t, int n, const float view[3]) OP_REQUIRES(sim) {
    for (int i = 0; i < n; i++) {
        double w[3][3], normal[3];
        ground_corners(g, &t[i], view, w);
        int out = !ground_normal(w[0], w[1], w[2], normal);
        for (int c = 0; c < 3; c++)
            out |= fmax(w[0][c], fmax(w[1][c], w[2][c])) < g->lo[c] || fmin(w[0][c], fmin(w[1][c], w[2][c])) > g->hi[c];
        if (out) continue;
        float v[3][3];
        for (int k = 0; k < 3; k++) { v[k][0] = t[i].sx[k]; v[k][1] = t[i].sy[k]; v[k][2] = t[i].vz[k]; }
        ground_feed_tri(g->fan, (const float (*)[3])v);
    }
}

/** @brief Prints a fan's verdict under OPENPETE_SHADOW_PLAYER_TRACE: the gaps at its anchor and how many of its points lie on see-through ground.
 * @param g The fan.
 * @param clear The see-through faces' gap at the anchor, HUGE_VAL without one.
 * @param opaque The opaque faces'.
 * @param points The points on see-through ground. */
static void ground_trace(const ground_fan* g, double clear, double opaque, int points) OP_REQUIRES(sim) {
    static int on OP_GUARDED_BY(sim) = -1;
    ENV_FLAG_LATCH(on, "OPENPETE_SHADOW_PLAYER_TRACE");
    if (on)
        fprintf(stderr, "[shadow-ground f=%u] leg=%s fan=%d gap=%.2f opaque=%.2f lies=%d points=%d\n",
                openpete_feed_key_now(), openpete_subtick_view_active() ? "inter" : "canon", g->fan, clear, opaque,
                points > 0, points);
}

/** @brief Give one fan the see-through ground it lies on.
 * @param g The fan. */
static void ground_serve(const ground_fan* g) OP_REQUIRES(sim) {
    double clear[GROUND_POINTS], opaque[GROUND_POINTS], L[3][3], P[3];
    ground_face face[GROUND_FACES];
    if (!terrain_snap_camera(L, P)) return;
    const int n = ground_read(g, P, clear, opaque, face);
    int points = 0;
    for (int i = 0; i < GROUND_POINTS; i++) points += clear[i] <= SHADOW_GROUND_REACH && !(opaque[i] < clear[i]);
    ground_trace(g, clear[0], opaque[0], points);
    if (!points) return;
    float view[3];
    terrain_snap_view(&view[0], &view[1], &view[2]);
    openpete_native_shadow_footprint_on_ground(g->fan, (float)SHADOW_GROUND_REACH, g->floor);
    int bent = 0;
    for (int i = 0; i < n; i++) bent += !face[i].flat;
    if (!bent) {
        for (int i = 0; i < n; i++) ground_feed_face(g->fan, &face[i], L, view);
        return;
    }
    /* A bent face comes from the capture, which can return the triangles of others
     * too, listed or not. Then all of them do, so that none is fed twice. */
    terrain_snap_fkey key[GROUND_FACES];
    for (int i = 0; i < n; i++) key[i] = face[i].key;
    const terrain_snap_tri* t;
    const int nt = terrain_snap_capture_clear(&g->box, key, n, &t);
    ground_feed(g, t, nt, view);
}

void shadow_ground_terrain_fed(void) OP_REQUIRES(sim) {
    const int waiting = s_wait_n;
    s_wait_n = 0;
    if (!waiting || s_wait_epoch != openpete_native_scene_epoch()) return;
    for (int i = 0; i < waiting; i++) ground_serve(&s_wait[i]);
}
