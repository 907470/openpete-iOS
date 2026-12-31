/* tests/unit/shadow_outline_test.c - the player shadow's smooth outline
 * (shadow_outline.c): the radii read off a ring and the blend between two ticks.
 *
 * The plane's axes and the radii give every ring point back, whichever way the
 * ring is turned and wound; the curve over the radii, as shadow_decal.frag draws it,
 * stays between its neighbours; and between two ticks it moves evenly. */

#include "renderer/shadow.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI 3.14159265358979323846

static int s_fail, s_checks;

/** @brief Counts one expectation and reports it when it fails.
 * @param got The value.
 * @param want The expected value.
 * @param tol The allowed distance.
 * @param what Its description. */
static void near_to(double got, double want, double tol, const char* what) {
    s_checks++;
    if (fabs(got - want) <= tol) return;
    s_fail++;
    fprintf(stderr, "FAIL %s: %.5f, expected %.5f within %g\n", what, got, want, tol);
}

/** @brief Builds a flat ring from eight silhouette radii doubled by midpoints.
 * @param sil The radii.
 * @param from The angle of point 0.
 * @param way 1 or -1, the way the points run.
 * @param ring Receives the points. */
static void silhouette(const float sil[8], double from, int way, float ring[SHADOW_FAN_RING][3]) {
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const float a = sil[k / 2], b = sil[(k / 2 + 1) % 8];
        const double r = (k & 1) ? 0.5 * (a + b) : a, th = from + way * 2.0 * PI * k / SHADOW_FAN_RING;
        ring[k][0] = (float)(r * cos(th)); ring[k][1] = 0.0f; ring[k][2] = (float)(r * sin(th));
    }
}

/** @brief The curve's radius, as the decal's edge_radius takes it.
 * @param r The sixteen radii.
 * @param a The angle in sixteenths of a turn, 0 or more.
 * @return The radius. */
static double curve(const float r[SHADOW_FAN_RING], double a) {
    const double f = a - floor(a), g = 1.0 - f;
    const double w[4] = { g * g * g, 3 * f * f * f - 6 * f * f + 4, 3 * g * g * g - 6 * g * g + 4, f * f * f };
    double sum = 0;
    for (int i = 0; i < 4; i++) sum += w[i] * r[((int)floor(a) + i + 15) % SHADOW_FAN_RING] / 6.0;
    return sum;
}

/** @brief Every ring point stands at its radius along the placed axes, turned as shadow_pose_ring turns it. */
static void test_points(void) {
    const float sil[8] = { 120, 90, 60, 80, 140, 85, 55, 95 };
    const float rots[4][3] = { { 37, 0, 0 }, { 200, 14, 0 }, { 5, 250, 9 }, { 130, 20, 240 } };
    for (int n = 0; n < 8; n++) {
        shadow_pose p; shadow_outline o; float w[SHADOW_FAN_RING][3], ax[2][3], r[SHADOW_FAN_RING];
        silhouette(sil, 1.1 * n, n & 4 ? -1 : 1, p.ring); memcpy(p.rot, rots[n & 3], sizeof p.rot);
        shadow_pose_ring(NULL, &p, 1.0, w);
        near_to(shadow_outline_read(p.ring, &o), 1, 0, "outline read");
        near_to(shadow_outline_place(NULL, NULL, &o, p.rot, 1.0f, ax, r), 1, 0, "outline placed");
        for (int k = 0; k < SHADOW_FAN_RING; k++) {
            const double th = 2 * PI * k / SHADOW_FAN_RING;
            for (int i = 0; i < 3; i++)
                near_to(r[k] * (cos(th) * ax[0][i] + sin(th) * ax[1][i]), w[k][i], 0.05, "a ring point");
        }
    }
}

/** @brief Between a long radius and a short one the curve passes neither, and a radius of 0 pulls it to no less than 0. */
static void test_no_overshoot(void) {
    const float sils[3][8] = { { 255, 10, 255, 10, 10, 10, 255, 255 }, { 0, 200, 0, 0, 90, 0, 0, 0 }, { 80, 80, 80, 80, 80, 80, 80, 80 } };
    for (int n = 0; n < 3; n++) {
        float ring[SHADOW_FAN_RING][3]; shadow_outline o;
        silhouette(sils[n], 0.3, 1, ring);
        near_to(shadow_outline_read(ring, &o), 1, 0, "outline read");
        for (int i = 0; i < 1600; i++) {
            const double a = i / 100.0, c = curve(o.r, a);
            double lo = 1e9, hi = 0;
            for (int j = 0; j < 4; j++) {
                const double v = o.r[(i / 100 + j + 15) % SHADOW_FAN_RING];
                lo = fmin(lo, v); hi = fmax(hi, v);
            }
            near_to(fmin(fmax(c, lo), hi), c, 1e-3, "the curve between its neighbours");
        }
    }
}

/** @brief Between two unlike ticks each point of the curve moves in equal steps, and the two ends are the ticks themselves. */
static void test_blend(void) {
    const float sa[8] = { 100, 70, 50, 70, 100, 70, 50, 70 }, sb[8] = { 60, 160, 240, 90, 50, 90, 240, 160 };
    const float ra[3] = { 250, 0, 0 }, rb[3] = { 30, 0, 0 }, mid[3] = { 12, 0, 0 };
    float a[SHADOW_FAN_RING][3], b[SHADOW_FAN_RING][3], ax[2][3], want[2][3], r[SHADOW_FAN_RING];
    shadow_outline oa, ob;
    silhouette(sa, 0, 1, a); silhouette(sb, 0, 1, b);
    near_to(shadow_outline_read(a, &oa) + shadow_outline_read(b, &ob), 2, 0, "both read");
    for (int n = 0; n <= 20; n++) {
        const float t = (float)n / 20.0f;
        near_to(shadow_outline_place(&oa, ra, &ob, rb, t, ax, r), 1, 0, "placed between the ticks");
        for (int i = 0; i < 64; i++)
            near_to(curve(r, i / 4.0), curve(oa.r, i / 4.0) * (1 - t) + curve(ob.r, i / 4.0) * t, 0.01, "even motion");
        for (int k = 0; k < 2; k++)
            near_to(ax[k][0] * ax[k][0] + ax[k][1] * ax[k][1] + ax[k][2] * ax[k][2], 1.0, 1e-5, "unit axes");
    }
    shadow_outline_place(NULL, NULL, &ob, mid, 1.0f, want, r);
    shadow_outline_place(&oa, ra, &ob, rb, 0.5f, ax, r);
    for (int i = 0; i < 6; i++) near_to(ax[i / 3][i % 3], want[i / 3][i % 3], 1e-3, "the short way past the wrap");
}

/** @brief A ring without area has no outline; one tick without an outline leaves the other. */
static void test_degenerate(void) {
    const float none[8] = { 0 }, sil[8] = { 0, 90, 120, 90, 100, 80, 110, 95 }, rot[3] = { 0 };
    float ring[SHADOW_FAN_RING][3], ax[2][3], r[SHADOW_FAN_RING];
    shadow_outline e, f;
    silhouette(none, 0, 1, ring); near_to(shadow_outline_read(ring, &e), 0, 0, "no area, no outline");
    silhouette(sil, 0, 1, ring); near_to(shadow_outline_read(ring, &f), 1, 0, "one radius 0 read");
    near_to(shadow_outline_place(&f, rot, &e, rot, 0.5f, ax, r), 0, 0, "newer tick without one draws nothing");
    near_to(shadow_outline_place(&e, rot, &f, rot, 0.0f, ax, r), 1, 0, "earlier tick without one leaves the newer");
    near_to(r[4], 120, 1e-3, "which stands alone");
}

/** @brief Runs every case.
 * @return 0 when all expectations hold, else 1. */
int main(void) {
    test_points(); test_no_overshoot(); test_blend(); test_degenerate();
    printf("shadow_outline_test: %d checks, %d failed\n", s_checks, s_fail);
    return s_fail != 0;
}
