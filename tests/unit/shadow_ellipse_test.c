/* tests/unit/shadow_ellipse_test.c - the player shadow's ellipse
 * (shadow_ellipse.c): the fit to a ring and the blend between two ticks.
 *
 * A ring sampled from an ellipse returns its moments; a silhouette ring keeps
 * its own area and centroid; a turned ring gives the turned ellipse; the ellipse
 * turns as shadow_pose_ring turns the ring; and between two unlike shapes nearly
 * half a turn apart it keeps the blended area and never gets thinner than the
 * thinner of the two. */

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
 * @param shift The entry the ring starts at.
 * @param ring Receives the points. */
static void silhouette(const float sil[8], int shift, float ring[SHADOW_FAN_RING][3]) {
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const float a = sil[(k / 2 + shift) % 8], b = sil[(k / 2 + 1 + shift) % 8];
        const double r = (k & 1) ? 0.5 * (a + b) : a, th = 2.0 * PI * k / SHADOW_FAN_RING;
        ring[k][0] = (float)(r * cos(th)); ring[k][1] = 0.0f; ring[k][2] = (float)(r * sin(th));
    }
}

/** @brief The area and the shorter principal half axis of a placed ellipse.
 * @param e The centre and the half axes.
 * @param shorter Receives the shorter principal half axis.
 * @return The area. */
static double measure(float e[3][3], double* shorter) {
    double aa = 0, bb = 0, ab = 0;
    for (int i = 0; i < 3; i++) { aa += e[1][i] * e[1][i]; bb += e[2][i] * e[2][i]; ab += e[1][i] * e[2][i]; }
    const double d = sqrt((aa - bb) * (aa - bb) / 4 + ab * ab);
    *shorter = sqrt(fmax((aa + bb) / 2 - d, 0.0));
    return PI * sqrt(fmax(aa * bb - ab * ab, 0.0));
}

/** @brief A sampled ellipse, turned and off centre: the centre is exact, and the ellipse is its own shape at the ring's area. */
static void test_ellipse(void) {
    const double a = 300, b = 170, th = 0.4, cx = 20, cz = -7;
    float ring[SHADOW_FAN_RING][3];
    for (int k = 0; k < SHADOW_FAN_RING; k++) {
        const double t = 2 * PI * k / SHADOW_FAN_RING, x = a * cos(t), z = b * sin(t);
        ring[k][0] = (float)(cx + x * cos(th) - z * sin(th));
        ring[k][2] = (float)(cz + x * sin(th) + z * cos(th));
        ring[k][1] = 0.0f;
    }
    shadow_ellipse e;
    near_to(shadow_ellipse_fit(ring, &e), 1, 0, "ellipse fitted");
    const double k = sqrt(sin(2 * PI / SHADOW_FAN_RING) / (2 * PI / SHADOW_FAN_RING));  /* polygon to ellipse, per axis */
    near_to(e.c[0], cx, 0.01, "centre x"); near_to(e.c[1], cz, 0.01, "centre z");
    near_to(e.m[0], k * (a * cos(th) * cos(th) + b * sin(th) * sin(th)), 0.05, "matrix xx");
    near_to(e.m[1], k * (a - b) * cos(th) * sin(th), 0.05, "matrix xz");
    near_to(e.m[2], k * (a * sin(th) * sin(th) + b * cos(th) * cos(th)), 0.05, "matrix zz");
}

/** @brief Rings at the edge of having a shape: one radius 0, a mirrored winding, all radii 0. */
static void test_degenerate(void) {
    const float sil[8] = { 0, 90, 120, 90, 100, 80, 110, 95 }, none[8] = { 0 };
    float ring[SHADOW_FAN_RING][3], mirror[SHADOW_FAN_RING][3];
    shadow_ellipse e, f;
    silhouette(sil, 0, ring);
    near_to(shadow_ellipse_fit(ring, &e), 1, 0, "one radius 0 fitted");
    near_to(PI * (e.m[0] * e.m[2] - e.m[1] * e.m[1]) / e.area, 1.0, 1e-4, "its area is the ring's");
    for (int k = 0; k < SHADOW_FAN_RING; k++)
        for (int i = 0; i < 3; i++) mirror[k][i] = ring[SHADOW_FAN_RING - 1 - k][i];
    near_to(shadow_ellipse_fit(mirror, &f), 1, 0, "other winding fitted");
    for (int i = 0; i < 3; i++) near_to(f.m[i], e.m[i], 0.01, "winding leaves the matrix");
    silhouette(none, 0, ring);
    near_to(shadow_ellipse_fit(ring, &e), 0, 0, "no area, no fit");
    float out[3][3]; const float rot[3] = { 0 };
    near_to(shadow_ellipse_place(&f, rot, &e, rot, 0.5f, out), 0, 0, "newer tick without area draws nothing");
    near_to(shadow_ellipse_place(&e, rot, &f, rot, 0.0f, out), 1, 0, "earlier tick without area leaves the newer");
    near_to(out[1][0], f.m[0], 0.01, "which stands alone");
}

/** @brief The ellipse of a ring turned by shadow_pose_ring is the ellipse turned by shadow_ellipse_place. */
static void test_turn(void) {
    const float sil[8] = { 120, 90, 60, 80, 140, 85, 55, 95 };
    const float rots[4][3] = { { 37, 0, 0 }, { 200, 14, 0 }, { 5, 250, 9 }, { 130, 20, 240 } };
    for (int n = 0; n < 4; n++) {
        shadow_pose p; shadow_ellipse e; float w[SHADOW_FAN_RING][3], out[3][3];
        silhouette(sil, 0, p.ring); memcpy(p.rot, rots[n], sizeof p.rot);
        shadow_pose_ring(NULL, &p, 1.0, w);
        near_to(shadow_ellipse_fit(p.ring, &e), 1, 0, "turned ring fitted");
        near_to(shadow_ellipse_place(NULL, NULL, &e, p.rot, 1.0f, out), 1, 0, "turned ellipse placed");
        const float det = e.m[0] * e.m[2] - e.m[1] * e.m[1];
        for (int k = 0; k < SHADOW_FAN_RING; k++) {
            const float x = p.ring[k][0] - e.c[0], z = p.ring[k][2] - e.c[1];
            const float s = (e.m[2] * x - e.m[1] * z) / det, t = (e.m[0] * z - e.m[1] * x) / det;
            for (int i = 0; i < 3; i++)
                near_to(out[0][i] + s * out[1][i] + t * out[2][i], w[k][i], 0.02, "a ring point turned");
        }
    }
}

/** @brief Two unlike silhouettes 112 byte-angles apart at 101 phases: area, thinness and the two ends. */
static void test_blend(void) {
    const float sil[8] = { 100, 70, 50, 70, 100, 70, 50, 70 };
    const float ra[3] = { 0 }, rb[3] = { 112, 0, 0 };
    float a[SHADOW_FAN_RING][3], b[SHADOW_FAN_RING][3], out[3][3], end[3][3];
    shadow_ellipse ea, eb;
    silhouette(sil, 0, a); silhouette(sil, 2, b);
    near_to(shadow_ellipse_fit(a, &ea) + shadow_ellipse_fit(b, &eb), 2, 0, "both fitted");
    double thin = 0, low = 0;
    shadow_ellipse_place(NULL, NULL, &ea, ra, 1.0f, end); measure(end, &thin);
    for (int n = 0; n <= 100; n++) {
        const float t = (float)n / 100.0f;
        shadow_ellipse_place(&ea, ra, &eb, rb, t, out);
        near_to(measure(out, &low) / (ea.area + (eb.area - ea.area) * t), 1.0, 1e-4, "area between the ticks");
        near_to(fmin(low / thin, 1.0), 1.0, 1e-4, "never thinner than the ticks");
        if (n == 0) for (int i = 0; i < 9; i++) near_to(out[i / 3][i % 3], end[i / 3][i % 3], 0.01, "phase 0 is the earlier tick");
    }
    shadow_ellipse_place(NULL, NULL, &eb, rb, 1.0f, end);
    for (int i = 0; i < 9; i++) near_to(out[i / 3][i % 3], end[i / 3][i % 3], 0.01, "phase 1 is the newer tick");
}

/** @brief One shape turning 36 byte-angles past the wrap from 250 to 30 stands at 12 in the middle, whichever tick is the earlier. */
static void test_wrap(void) {
    const float sil[8] = { 120, 90, 60, 80, 140, 85, 55, 95 };
    const float ra[3] = { 250, 0, 0 }, rb[3] = { 30, 0, 0 }, mid[3] = { 12, 0, 0 };
    float ring[SHADOW_FAN_RING][3], want[3][3], out[3][3];
    shadow_ellipse e;
    silhouette(sil, 0, ring);
    near_to(shadow_ellipse_fit(ring, &e), 1, 0, "wrapping ring fitted");
    shadow_ellipse_place(NULL, NULL, &e, mid, 1.0f, want);
    for (int way = 0; way < 2; way++) {
        shadow_ellipse_place(&e, way ? rb : ra, &e, way ? ra : rb, 0.5f, out);
        for (int i = 0; i < 9; i++) near_to(out[i / 3][i % 3], want[i / 3][i % 3], 0.05, "the short way past the wrap");
    }
}

/** @brief Runs every case.
 * @return 0 when all expectations hold, else 1. */
int main(void) {
    test_ellipse(); test_degenerate(); test_turn(); test_blend(); test_wrap();
    printf("shadow_ellipse_test: %d checks, %d failed\n", s_checks, s_fail);
    return s_fail != 0;
}
