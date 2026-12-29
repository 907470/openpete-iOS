/* tests/unit/shadow_ground_test.c - which see-through faces carry a player's
 * shadow (shadow_ground.c).
 *
 * A fan with its ring on level ground stands before a camera that looks along
 * world x. Faces are laid under, beside, below and above it, and the fan is on
 * see-through ground exactly when such a face passes one of its points at the
 * point's own height with no opaque face nearer there, whether the shadow or the
 * terrain is fed first. It is served once, in its own scene. */
#include "renderer/shadow_ground.h"
#include "renderer/shadow.h"
#include "renderer/terrain.h"
#include "openpete_thread_roles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum { MAX_FACE = 48 };
static const double H = 400.0;
static const double CAM[3] = { 70000.0, 30000.0, 9000.0 };   /* the camera's world place; it looks along x */
static struct { double w[4][3]; int kind; } s_face[MAX_FACE];
static int s_face_n, s_on_ground, s_other_fan, s_fed, s_walked, s_failed;
static float s_near;          /* the least view-Z fed */
static int s_walk_all;        /* the capture returns faces that are not listed */
static float s_reach;         /* how far below the fan the shadow stage takes the ground */
static float s_floor;         /* the least height it takes opaque ground at */
static unsigned s_epoch = 1, s_terrain_epoch;

/* What shadow_ground.c links against. */
unsigned openpete_native_scene_epoch(void) OP_REQUIRES_SHARED(sim) { return s_epoch; }
void openpete_native_shadow_footprint_on_ground(int fan, float reach, float floor) OP_REQUIRES(sim) {
    s_on_ground += fan == 0; s_other_fan += fan == 1; s_reach = reach; s_floor = floor;
}
void openpete_native_scene_add_tri(const openpete_scene_tri* t, int category, int carry) OP_REQUIRES(sim) {
    (void)carry;
    s_fed += category == OPENPETE_SCENE_SHADOW_GROUND && t->blend == 3 && t->koff == 0.0f;
    for (int k = 0; k < 3; k++) s_near = fminf(s_near, t->v[k].pvz);
}
int terrain_snap_ready(void) OP_REQUIRES_SHARED(sim) { return s_terrain_epoch == s_epoch; }
void terrain_snap_view(float* h, float* ofx, float* ofy) { *h = (float)H; *ofx = 0.0f; *ofy = 0.0f; }
int terrain_snap_camera(double L[3][3], double P[3]) {
    static const double l[3][3] = { { 0, -1, 0 }, { 0, 0, -1 }, { 1, 0, 0 } };
    memcpy(L, l, sizeof l); memcpy(P, CAM, sizeof CAM);
    return 1;
}
/* The faces whose corner box meets the box, as terrain_snap_faces. */
int terrain_snap_faces(const float (*wb)[6], int nb, const terrain_snap_face** out) OP_REQUIRES_SHARED(sim) {
    static terrain_snap_face f[MAX_FACE];
    int n = 0;
    (void)nb; *out = f;
    if (!terrain_snap_ready()) return -1;
    for (int i = 0; i < s_face_n; i++) {
        int meets = 1;
        for (int c = 0; c < 3; c++) {
            double lo = 1e30, hi = -1e30;
            for (int k = 0; k < 4; k++) { lo = fmin(lo, s_face[i].w[k][c]); hi = fmax(hi, s_face[i].w[k][c]); }
            meets &= lo <= wb[0][c + 3] && hi >= wb[0][c];
        }
        if (meets) f[n++] = (terrain_snap_face){ .face = (uint16_t)i, .verd = TERRAIN_FACE_FLAT };
    }
    return n;
}
int terrain_snap_clear_near(const float wb[6]) OP_REQUIRES_SHARED(sim) {
    (void)wb;
    for (int i = 0; i < s_face_n; i++)
        if (s_face[i].kind == TERRAIN_GROUND_CLEAR) return 1;
    return 0;
}
int terrain_snap_face_corners(const terrain_snap_face* f, double w[4][3], int* kind) OP_REQUIRES_SHARED(sim) {
    memcpy(w, s_face[f->face].w, sizeof s_face[0].w);
    *kind = s_face[f->face].kind;
    return 4;
}
/* The faces as the walk draws them: two triangles each, projected; the listed ones, or every see-through one under s_walk_all. */
int terrain_snap_capture_clear(const terrain_snap_box* b, const terrain_snap_fkey* fk, int nfk, const terrain_snap_tri** out) OP_REQUIRES(sim) {
    static terrain_snap_tri t[2 * MAX_FACE];
    static const int k[2][3] = { { 0, 1, 3 }, { 1, 2, 3 } };
    int f[MAX_FACE], n = 0;
    (void)b; *out = t;
    for (int i = 0; i < (s_walk_all ? s_face_n : nfk); i++) {
        const int q = s_walk_all ? i : fk[i].face;
        if (s_face[q].kind == TERRAIN_GROUND_CLEAR) f[n++] = q;
    }
    s_walked += n;
    memset(t, 0, sizeof t);
    for (int i = 0; i < 2 * n; i++)
        for (int c = 0; c < 3; c++) {
            const double* w = s_face[f[i / 2]].w[k[i % 2][c]];
            const double z = w[0] - CAM[0];
            t[i].vz[c] = (float)z;
            t[i].sx[c] = (float)(-(w[1] - CAM[1]) * H / z);
            t[i].sy[c] = (float)(-(w[2] - CAM[2]) * H / z);
        }
    return 2 * n;
}
unsigned openpete_feed_key_now(void) { return 0; }
int openpete_subtick_view_active(void) { return 0; }

/** @brief Lay a face.
 * @param kind Its TERRAIN_GROUND_*.
 * @param q Its corners as camera-relative x, y, up, in ring order. */
static void face(int kind, const double q[4][3]) {
    for (int k = 0; k < 4; k++)
        for (int c = 0; c < 3; c++) s_face[s_face_n].w[k][c] = CAM[c] + q[k][c];
    s_face[s_face_n++].kind = kind;
}

/** @brief Lay a level rectangle.
 * @param kind Its TERRAIN_GROUND_*.
 * @param x0 Its nearest x.
 * @param x1 Its farthest.
 * @param y0 Its least y.
 * @param y1 Its greatest.
 * @param up Its height. */
static void floor_at(int kind, double x0, double x1, double y0, double y1, double up) {
    const double q[4][3] = { { x0, y0, up }, { x1, y0, up }, { x1, y1, up }, { x0, y1, up } };
    face(kind, q);
}

/** @brief Queue a fan: its anchor at (2000, 0, -500), its ring 300 round it.
 * @param fan Its index in the scene.
 * @param drop How much lower the points with y > 100 stand. */
static void queue(int fan, double drop) OP_REQUIRES(sim) {
    static const double inv[3][3] = { { 4096, 0, 0 }, { 0, 4096, 0 }, { 0, 0, 4096 } };
    static const float ring[8][2] = { { 1, 0 }, { .7f, .7f }, { 0, 1 }, { -.7f, .7f }, { -1, 0 }, { -.7f, -.7f }, { 0, -1 }, { .7f, -.7f } };
    openpete_shadow_footprint fp;
    memset(&fp, 0, sizeof fp);
    for (int i = 0; i <= SHADOW_FAN_RING; i++) {
        fp.wrel[i][0] = 2000.0f + (i ? 300.0f * ring[(i - 1) / 2][0] : 0.0f);
        fp.wrel[i][1] = i ? 300.0f * ring[(i - 1) / 2][1] : 0.0f;
        fp.wrel[i][2] = -500.0f - (fp.wrel[i][1] > 100.0f ? (float)drop : 0.0f);
    }
    fp.foot_box[0] = 1700.0f; fp.foot_box[1] = -300.0f; fp.foot_box[2] = 2300.0f; fp.foot_box[3] = 300.0f;
    fp.foot_low[0] = -500.0f - (float)drop - 64.0f;
    fp.caster_up = -400.0f;
    shadow_ground_queue(fan, &fp, inv, 1700.0f, 2300.0f, fp.foot_low[0] + 32.0f);
}

/** @brief Feed the scene's terrain. */
static void terrain_fed(void) OP_REQUIRES(sim) {
    s_terrain_epoch = s_epoch;
    shadow_ground_terrain_fed();
}

/** @brief Start a scene. */
static void scene(void) { s_epoch++; s_on_ground = s_other_fan = s_fed = s_walked = 0; s_near = 1e30f; s_reach = s_floor = 0.0f; }

/** @brief Check a condition and print it.
 * @param what The case.
 * @param ok Whether it holds. */
static void check(const char* what, int ok) {
    printf("%-4s %s: on see-through ground %d and %d, triangles %d\n", ok ? "ok" : "FAIL", what, s_on_ground,
           s_other_fan, s_fed);
    s_failed += !ok;
}

/** @brief Run the laid faces against one fan, with either feed first, and clear them.
 * @param what The case.
 * @param drop As queue's.
 * @param want 1 when the fan lies on see-through ground. */
static void run(const char* what, double drop, int want) OP_REQUIRES(sim) {
    for (int terrain_first = 0; terrain_first < 2; terrain_first++) {
        char line[128];
        snprintf(line, sizeof line, "%s, %s first", what, terrain_first ? "terrain" : "shadow");
        scene();
        if (terrain_first) terrain_fed();
        queue(0, drop);
        if (!terrain_first) terrain_fed();
        check(line, s_on_ground == want && (s_fed > 0) == want && s_floor == (want ? -532.0f - (float)drop : 0.0f));
    }
    s_face_n = 0;
}

/** @brief A fan is served once in its own scene and never in another. */
static void scenes(void) OP_REQUIRES(sim) {
    floor_at(1, 1000, 3000, -900, 900, -500);
    scene(); queue(0, 0);
    check("a scene without terrain", s_on_ground == 0 && s_fed == 0);
    scene(); terrain_fed();
    check("the next scene, its terrain and no fan", s_on_ground == 0 && s_fed == 0);
    scene(); queue(0, 0); terrain_fed(); terrain_fed();
    check("terrain twice after the fan", s_on_ground == 1 && s_fed == 2);
    scene(); terrain_fed(); queue(0, 0); terrain_fed();
    check("terrain before and after the fan", s_on_ground == 1 && s_fed == 2);
    scene(); queue(0, 0); queue(1, 0); terrain_fed();
    check("two fans before the terrain", s_on_ground == 1 && s_other_fan == 1);
    scene(); queue(0, 0); terrain_fed(); queue(1, 0);
    check("a fan on either side of it", s_on_ground == 1 && s_other_fan == 1);
    scene(); queue(0, 0);
    scene(); queue(1, 0); terrain_fed();
    check("a fan left by the scene before", s_on_ground == 0 && s_other_fan == 1);
    s_face_n = 0;
    floor_at(1, -1000, 3000, -900, 900, -500);
    scene(); terrain_fed(); queue(0, 0);
    check("a flat face reaching behind the camera is cut before it", s_fed == 2 && s_walked == 0 && s_near > 30.0f && s_near < 33.0f);
    s_face_n = 0;
    for (int i = 0; i < 40; i++) floor_at(1, 1000, 3000, -320 + 16 * i, -304 + 16 * i, -500);
    scene(); terrain_fed(); queue(0, 0);
    check("40 faces under one shadow: the first 32 carry it", s_on_ground == 1 && s_fed == 64);
    s_face_n = 0;
    {
        const double bent[4][3] = { { 1000, -900, -500 }, { 3000, -900, -500 }, { 3000, 900, -450 }, { 1000, 900, -500 } };
        face(TERRAIN_GROUND_CLEAR, bent);
        scene(); terrain_fed(); queue(0, 0);
        check("a bent face comes from the walk", s_on_ground == 1 && s_walked == 1 && s_fed > 0);
    }
    for (s_walk_all = 0; s_walk_all < 2; s_walk_all++) {
        const double flat[4][3] = { { 1000, -900, -500 }, { 1900, -900, -500 }, { 1900, 900, -500 }, { 1000, 900, -500 } };
        const double bent[4][3] = { { 1900, -900, -500 }, { 3000, -900, -500 }, { 3000, 900, -490 }, { 1900, 900, -500 } };
        s_face_n = 0;
        face(TERRAIN_GROUND_CLEAR, flat); face(TERRAIN_GROUND_CLEAR, bent);
        scene(); terrain_fed(); queue(0, 0);
        check(s_walk_all ? "a flat face beside a bent one, in a sector the build walked" :
                           "a flat face beside a bent one, in a sector the cache owns", s_on_ground == 1 && s_fed == 4);
    }
    s_walk_all = 0;
    s_face_n = 0;
}

/** @brief The shadow stage takes the ground wherever the search did: at every depth, and no shallower than the search's own bound. */
static void depths(void) OP_REQUIRES(sim) {
    int taken = 0, dropped = 0;
    for (int d = 0; d <= 40; d++) {
        floor_at(TERRAIN_GROUND_CLEAR, 1000, 3000, -900, 900, -500 - d);
        scene(); terrain_fed(); queue(0, 0);
        taken += s_on_ground;
        dropped += s_on_ground && !((float)d <= s_reach);
        s_face_n = 0;
    }
    scene();
    check("ground 0 to 40 under the shadow: the stage drops none the search took", taken == 25 && dropped == 0);
}

/** @brief A steep see-through face carries no shadow, neither alone nor as half of a bent one. */
static void steep(void) OP_REQUIRES(sim) {
    const double wall[4][3] = { { 1990, -900, -900 }, { 2010, -900, -100 }, { 2010, 900, -100 }, { 1990, 900, -900 } };
    floor_at(TERRAIN_GROUND_CLEAR, 1000, 3000, -900, 900, -500);
    face(TERRAIN_GROUND_CLEAR, wall);
    scene(); terrain_fed(); queue(0, 0);
    check("a see-through wall on ice: only the ice carries it", s_on_ground == 1 && s_fed == 2);
    s_face_n = 0;
    const double half[4][3] = { { 1000, -900, -500 }, { 3000, -900, -500 }, { 2000, 0, 3000 }, { 1000, 900, -500 } };
    face(TERRAIN_GROUND_CLEAR, half);
    scene(); terrain_fed(); queue(0, 0);
    check("a bent face with one steep half: the level half carries it", s_on_ground == 1 && s_walked == 1 && s_fed == 1);
    s_face_n = 0;
}

/** @brief Run every case, as the sim thread.
 * @return 0 when all hold. */
static int run_cases(void) {
    OP_ROLE_BIND(sim);
    floor_at(1, 1000, 3000, -900, 900, -500);
    run("ice under the whole shadow", 0, 1);
    floor_at(1, 1000, 3000, -900, 900, -500); floor_at(0, 1000, 3000, -900, 900, -2548);
    run("ice over a deep opaque floor", 0, 1);
    floor_at(0, 1000, 3000, -900, 150, -500); floor_at(1, 1000, 3000, 150, 900, -500);
    run("anchor on the shore, part of the ring on the ice", 0, 1);
    floor_at(0, 1000, 3000, -900, 150, -500); floor_at(1, 1000, 3000, 150, 900, -900);
    run("the ring over a ledge, ice 400 lower", 0, 0);
    floor_at(0, 1000, 3000, -900, 150, -500); floor_at(1, 1000, 3000, 150, 900, -900);
    run("the same ledge, the game puts the ring's points on the ice", 400, 1);
    floor_at(0, 1000, 3000, -900, 900, -500); floor_at(1, 1000, 3000, -900, 900, 300);
    run("ice as a roof overhead", 0, 0);
    floor_at(0, 1000, 3000, -900, 900, -500); floor_at(1, 1000, 3000, -900, 900, -490);
    run("a film 10 over opaque ground", 0, 0);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -500);
    run("water with waves at the shadow's height", 0, 0);
    floor_at(1, 1000, 3000, -900, 900, -523);
    run("23 under the shadow", 0, 1);
    floor_at(1, 1000, 3000, -900, 900, -526);
    run("26 under the shadow", 0, 0);
    {
        const double wall[4][3] = { { 1990, -900, -900 }, { 2010, -900, -100 }, { 2010, 900, -100 }, { 1990, 900, -900 } };
        face(1, wall);
        run("a see-through wall through the shadow", 0, 0);
    }
    run("nothing at all", 0, 0);
    scenes();
    depths();
    steep();
    printf("%d failed\n", s_failed);
    return s_failed != 0;
}

/** @brief Run the cases.
 * @return 0 when all hold. */
int main(void) { return run_cases(); }
