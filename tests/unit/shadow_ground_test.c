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
static int s_face_n, s_on_ground, s_other_fan, s_fed, s_failed;
static float s_near;          /* the least view-Z fed */
static int s_undrawn = -1;    /* the face the build's camera drops */
static int s_cells = 1;       /* the cells along a side the build draws every face in */
static double s_middle;       /* how near a fed corner comes to the point (2000, 0) at up -487.5 */
static float s_reach;         /* how far below the fan the shadow stage takes the ground */
static float s_floor;         /* the least height it takes opaque ground at */
static unsigned s_epoch = 1, s_terrain_epoch;
static unsigned s_guest = 1;  /* the guest generation */
static uint64_t s_vis = 1;    /* the visible sectors 0 to 63 */
static int s_searches;        /* gatherings */
static double s_walked_by;    /* how far the fan has moved along x */

/* What shadow_ground.c links against. */
unsigned openpete_native_scene_epoch(void) OP_REQUIRES_SHARED(sim) { return s_epoch; }
void openpete_native_shadow_footprint_on_ground(int fan, float reach, float floor) OP_REQUIRES(sim) {
    s_on_ground += fan == 0; s_other_fan += fan == 1; s_reach = reach; s_floor = floor;
}
void openpete_native_scene_add_tri(const openpete_scene_tri* t, int category, int carry) OP_REQUIRES(sim) {
    (void)carry;
    s_fed += category == OPENPETE_SCENE_SHADOW_GROUND && t->blend == 3 && t->koff == 0.0f;
    for (int k = 0; k < 3; k++) {
        const double z = (double)t->v[k].pvz / (1.0 - 1.0 / 1024.0);
        const double at[3] = { z, -t->v[k].sx * z / H, -t->v[k].sy * z / H };   /* camera-relative */
        s_near = fminf(s_near, t->v[k].pvz);
        s_middle = fmin(s_middle, fabs(at[0] - 2000.0) + fabs(at[1]) + fabs(at[2] + 487.5));
    }
}
int terrain_snap_ready(void) OP_REQUIRES_SHARED(sim) { return s_terrain_epoch == s_epoch; }
unsigned openpete_guest_generation(void) { return s_guest; }
int terrain_snap_visible(uint64_t vis[16]) OP_REQUIRES_SHARED(sim) {
    memset(vis, 0, 16 * sizeof *vis);
    vis[0] = s_vis;
    return 1;
}
int terrain_snap_face_cells(int sec, int pass, int face) OP_REQUIRES_SHARED(sim) {
    (void)sec; (void)pass;
    return face == s_undrawn ? 0 : s_cells;
}
void terrain_snap_view(float* h, float* ofx, float* ofy) { *h = (float)H; *ofx = 0.0f; *ofy = 0.0f; }
int terrain_snap_camera(double L[3][3], double P[3]) {
    static const double l[3][3] = { { 0, -1, 0 }, { 0, 0, -1 }, { 1, 0, 0 } };
    memcpy(L, l, sizeof l); memcpy(P, CAM, sizeof CAM);
    return 1;
}
/* The faces whose corner box meets the box. */
int terrain_snap_ground_faces(const float wb[6], const terrain_snap_ground_face** out) OP_REQUIRES(sim) {
    static terrain_snap_ground_face f[MAX_FACE];
    int n = 0;
    *out = f;
    s_searches++;
    if (!terrain_snap_ready()) return -1;
    for (int i = 0; i < s_face_n; i++) {
        terrain_snap_ground_face o = { .key = { .face = (uint16_t)i }, .kind = (uint8_t)s_face[i].kind };
        int meets = 1;
        for (int c = 0; c < 3; c++) {
            o.b[c] = 1e30f; o.b[c + 3] = -1e30f;
            for (int k = 0; k < 4; k++) {
                o.b[c] = fminf(o.b[c], (float)s_face[i].w[k][c]);
                o.b[c + 3] = fmaxf(o.b[c + 3], (float)s_face[i].w[k][c]);
            }
            meets &= o.b[c] <= wb[c + 3] && o.b[c + 3] >= wb[c];
        }
        if (meets) f[n++] = o;
    }
    return n;
}
int terrain_snap_clear_near(const float wb[6]) OP_REQUIRES_SHARED(sim) {
    (void)wb;
    for (int i = 0; i < s_face_n; i++)
        if (s_face[i].kind != TERRAIN_GROUND_OPAQUE) return 1;
    return 0;
}
int terrain_snap_face_corners(const terrain_snap_face* f, double w[4][3], int* kind) OP_REQUIRES_SHARED(sim) {
    memcpy(w, s_face[f->face].w, sizeof s_face[0].w);
    *kind = s_face[f->face].kind;
    return 4;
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
    static const float ring[8][2] = { { 1, 0 }, { .7f, .7f }, { 0, 1 }, { -.7f, .7f }, { -1, 0 }, { -.7f, -.7f }, { 0, -1 }, { .7f, -.7f } };
    openpete_shadow_footprint fp;
    memset(&fp, 0, sizeof fp);
    for (int i = 0; i <= SHADOW_FAN_RING; i++) {
        fp.wrel[i][0] = 2000.0f + (float)s_walked_by + (i ? 300.0f * ring[(i - 1) / 2][0] : 0.0f);
        fp.wrel[i][1] = i ? 300.0f * ring[(i - 1) / 2][1] : 0.0f;
        fp.wrel[i][2] = -500.0f - (fp.wrel[i][1] > 100.0f ? (float)drop : 0.0f);
    }
    fp.foot_box[0] = 1700.0f + (float)s_walked_by; fp.foot_box[1] = -300.0f; fp.foot_box[2] = 2300.0f + (float)s_walked_by; fp.foot_box[3] = 300.0f;
    fp.foot_low[0] = -500.0f - (float)drop - 64.0f;
    fp.caster_up = -400.0f;
    shadow_ground_queue(fan, &fp, fp.foot_low[0] + 32.0f);
}

/** @brief Feed the scene's terrain. */
static void terrain_fed(void) OP_REQUIRES(sim) {
    s_terrain_epoch = s_epoch;
    shadow_ground_terrain_fed();
}

/** @brief Start a scene. */
static void scene(void) { s_epoch++; s_guest++; s_on_ground = s_other_fan = s_fed = 0; s_middle = 1e30; s_near = 1e30f; s_reach = s_floor = 0.0f; }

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
    check("a flat face reaching behind the camera is cut before it", s_fed == 2 && s_near > 30.0f && s_near < 33.0f);
    s_face_n = 0;
    for (int i = 0; i < 40; i++) floor_at(1, 1000, 3000, -320 + 16 * i, -304 + 16 * i, -500);
    scene(); terrain_fed(); queue(0, 0);
    check("40 faces under one shadow: the first 32 carry it", s_on_ground == 1 && s_fed == 64);
    s_face_n = 0;
    {
        const double bent[4][3] = { { 1000, -900, -500 }, { 3000, -900, -500 }, { 3000, 900, -450 }, { 1000, 900, -500 } };
        face(TERRAIN_GROUND_CLEAR, bent);
        scene(); terrain_fed(); queue(0, 0);
        check("a bent face drawn whole: two triangles, none through its middle", s_on_ground == 1 && s_fed == 2 && s_middle > 1.0);
        s_cells = 2;
        scene(); terrain_fed(); queue(0, 0);
        check("drawn in two by two cells: eight, through the mean of its corners", s_on_ground == 1 && s_fed == 8 && s_middle < 0.01);
        s_cells = 4;
        scene(); terrain_fed(); queue(0, 0);
        check("in four by four: 32", s_on_ground == 1 && s_fed == 32 && s_middle < 0.01);
        s_cells = 1;
    }
    {
        const double flat[4][3] = { { 1000, -900, -500 }, { 1900, -900, -500 }, { 1900, 900, -500 }, { 1000, 900, -500 } };
        const double bent[4][3] = { { 1900, -900, -500 }, { 3000, -900, -500 }, { 3000, 900, -490 }, { 1900, 900, -500 } };
        s_face_n = 0;
        face(TERRAIN_GROUND_CLEAR, flat); face(TERRAIN_GROUND_CLEAR, bent);
        scene(); terrain_fed(); queue(0, 0);
        check("a flat face beside a bent one", s_on_ground == 1 && s_fed == 4);
    }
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
    check("a bent face with one steep half: the level half carries it", s_on_ground == 1 && s_fed == 1);
    s_face_n = 0;
}

/** @brief Queue the fan in a new scene of the same tick and check whether its faces were gathered again.
 * @param what The case.
 * @param want How often they are. */
static void again(const char* what, int want) OP_REQUIRES(sim) {
    const int before = s_searches;
    scene(); s_guest--;
    terrain_fed(); queue(0, 0);
    printf("%-4s %s: gathered %d times\n", s_searches - before == want ? "ok" : "FAIL", what, s_searches - before);
    s_failed += s_searches - before != want;
}

/** @brief The faces near a fan are gathered once and hold until something they rest on changes. */
static void gathering(void) OP_REQUIRES(sim) {
    floor_at(TERRAIN_GROUND_CLEAR, 1000, 3000, -900, 900, -500);
    scene(); terrain_fed(); queue(0, 0);
    again("the next present", 0);
    check("  it is served all the same", s_on_ground == 1 && s_fed == 2);
    s_walked_by = 200; again("the player 200 on", 0);
    s_walked_by = 300; again("the player 300 on", 1);
    s_walked_by = 0;   again("and back", 1);
    s_vis |= 2;        again("a sector comes into view", 1);
    s_vis &= ~2ull;    again("it leaves the view", 0);
    s_guest++;         again("the game has run", 1);
    s_undrawn = 0;     again("the camera drops the face", 0);
    check("  it is not served", s_on_ground == 0 && s_fed == 0);
    s_undrawn = -1;    again("the camera draws it again", 0);
    check("  it is served", s_on_ground == 1 && s_fed == 2);
    s_face_n = 0;
    s_guest++;         again("no see-through face near", 0);
    again("  and the next present", 0);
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
    run("water with waves at the shadow's height", 0, 1);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -590);
    run("a trough 90 under it", 0, 1);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -602);
    run("a trough 102 under it", 0, 0);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -440); floor_at(0, 1000, 3000, -900, 900, -530);
    run("a crest 60 over it, the bed 30 under it", 0, 1);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -495); floor_at(0, 1000, 3000, -900, 900, -510);
    run("waves over ground that is the floor", 0, 0);
    floor_at(TERRAIN_GROUND_WAVES, 1000, 3000, -900, 900, -900); floor_at(1, 1000, 3000, -900, 900, -500);
    run("ice over water with waves", 0, 1);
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
    gathering();
    steep();
    printf("%d failed\n", s_failed);
    return s_failed != 0;
}

/** @brief Run the cases.
 * @return 0 when all hold. */
int main(void) { return run_cases(); }
