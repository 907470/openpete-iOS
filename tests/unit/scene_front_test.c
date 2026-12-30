/* scene_front_test - nr_front.c on laid-out triangles: a face in front of the ground
 * at any point both cover draws after a shadow on it, one behind it does not. */
#include "nr_front.h"

#include <stdio.h>

static int s_failed;

/** @brief Report one case.
 * @param what The case.
 * @param got The outcome.
 * @param want The outcome it should have. */
static void check(const char* what, int got, int want) {
    printf("%-4s %s\n", got == want ? "ok" : "FAIL", what);
    s_failed += got != want;
}

/** @brief Make a triangle of three corners.
 * @param c Per corner the screen x, y and the view depth.
 * @return The triangle. */
static scene_tri_t tri(const float c[3][3]) {
    scene_tri_t t = { 0 };
    for (int k = 0; k < 3; k++) { t.v[k].sx = c[k][0]; t.v[k].sy = c[k][1]; t.v[k].pvz = c[k][2]; }
    return t;
}

/** @brief Hold a face against one ground triangle, in both windings of the face.
 * @param what The case.
 * @param f The face.
 * @param o The ground.
 * @param want Whether the face is in front. */
static void hold(const char* what, const float f[3][3], const float o[3][3], int want) {
    const float back[3][3] = { { f[0][0], f[0][1], f[0][2] }, { f[2][0], f[2][1], f[2][2] }, { f[1][0], f[1][1], f[1][2] } };
    const scene_tri_t a = tri(f), b = tri(back), g = tri(o);
    check(what, nr_tri_in_front(&a, &g), want);
    check("  wound the other way", nr_tri_in_front(&b, &g), want);
}

/** @brief Run every case.
 * @return 0 when all hold, else 1. */
int main(void) {
    static const float ground[3][3] = { { 0, 0, 2000 }, { 100, 0, 2000 }, { 0, 100, 1000 } };
    hold("inside, nearer", (const float[3][3]){ { 10, 10, 900 }, { 20, 10, 900 }, { 10, 20, 900 } }, ground, 1);
    hold("inside, behind", (const float[3][3]){ { 10, 10, 2500 }, { 20, 10, 2500 }, { 10, 20, 2500 } }, ground, 0);
    hold("inside, nearer than the far edge alone", (const float[3][3]){ { 5, 80, 1500 }, { 10, 80, 1500 }, { 5, 85, 1500 } }, ground, 0);
    hold("through the ground, one corner nearer", (const float[3][3]){ { 10, 10, 1500 }, { 20, 10, 2500 }, { 10, 20, 2500 } }, ground, 1);
    hold("nearer, beside it", (const float[3][3]){ { 80, 80, 500 }, { 90, 80, 500 }, { 80, 90, 500 } }, ground, 0);
    hold("around it, nearer", (const float[3][3]){ { -500, -500, 900 }, { 900, -500, 900 }, { -500, 900, 900 } }, ground, 1);
    hold("around it, behind", (const float[3][3]){ { -500, -500, 2500 }, { 900, -500, 2500 }, { -500, 900, 2500 } }, ground, 0);
    hold("across it, no corner inside, nearer", (const float[3][3]){ { -50, 20, 900 }, { 150, 20, 900 }, { 150, 21, 900 } }, ground, 1);
    hold("across it, no corner inside, behind", (const float[3][3]){ { -50, 20, 2500 }, { 150, 20, 2500 }, { 150, 21, 2500 } }, ground, 0);
    hold("in its plane", (const float[3][3]){ { 0, 0, 2000 }, { 100, 0, 2000 }, { 0, 100, 1000 } }, ground, 0);
    hold("without a depth", (const float[3][3]){ { 10, 10, 0 }, { 20, 10, 0 }, { 10, 20, 0 } }, ground, 0);

    static const float far[3][3] = { { 200, 200, 3000 }, { 300, 200, 3000 }, { 200, 300, 3000 } };
    const scene_tri_t s[3] = { tri(far), tri(ground), tri((const float[3][3]){ { 210, 210, 2500 }, { 220, 210, 2500 }, { 210, 220, 2500 } }) };
    nr_front_ground g;
    nr_front_ground_set(&g, s, (const int[2]){ 1, 0 }, 2);
    check("over the second of two", nr_front_of_ground(&g, &s[2]), 1);
    nr_front_ground_set(&g, s, (const int[1]){ 1 }, 1);
    check("the first alone does not reach it", nr_front_of_ground(&g, &s[2]), 0);
    nr_front_ground_set(&g, s, NULL, 0);
    check("no ground", nr_front_of_ground(&g, &s[2]), 0);
    return s_failed != 0;
}
