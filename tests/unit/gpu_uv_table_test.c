/* tests/unit/gpu_uv_table_test.c - psx_uv_plane_setup against the measured
 * table of the texel the PSX GPU reads at each pixel of a textured triangle
 * and sprite.
 *
 * The table (data/gpu-uv/uv.texels, written by
 * tools/gpu_blackbox/measure_uv.py) holds triangle cases (T, the vertices in
 * GP0 order) and sprite cases (S x y w h u v), each followed by runs of drawn
 * pixels with their texel coordinates (R y x n U V; U and V are the first
 * value then the steps between neighbours mod 256, d*r for r equal steps).
 * A triangle case checks the plane of its own vertices at every listed
 * pixel; a sprite case checks the planes of both triangles the sprite is fed
 * as (psx_uv.h) at every pixel of the sprite. A pixel passes when
 * floor(psx_uv_plane_at) mod 256 equals the table's u and v. A triangle
 * whose setup reports zero area must list no pixel. Each plane is also
 * checked to be affine (the caller evaluates it between pixels), and a setup
 * returning anything but 0 or 1 fails.
 *
 * The test also checks psx_uv_plane_max_unread, the axes on which the 2D
 * feed drops a triangle's largest texel from its texture-pack query box.
 * Each triangle (a sprite as its two triangles; a sprite pixel belongs to
 * the triangle whose closed outline holds its centre) is fed as
 * ui_sprite.c feeds it: each vertex gets the plane at (x - 0.5, y - 0.5)
 * plus 2^-13, as a float, and the box max is the truncated largest fed
 * value. On every qualifying axis no listed pixel's unwrapped plane texel
 * may reach that max. Engagement: the census cases (the first 300 triangle
 * and 127 sprite cases, per the table's header) drop at least one axis of
 * each kind. Calibration: the same check under a looser rule (an integer
 * fed max within 2^-13 on an axis whose texel grows with its screen axis)
 * must find a triangle that reads its max, so the check can fail. */
#include "renderer/psx_uv.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    long cases, pixels, bad_cases, bad_pixels, zero_area_drawn, not_affine, bad_return;
    int shown;
    long t_cases, s_cases;          /* triangle and sprite cases opened */
    long drop[2], drop_census[2];   /* dropped axes [u, v], all and census */
    long drop_read, loose_read;     /* dropped axes whose max a pixel reads: the rule, the looser rule */
} tally_t;

/* The census cases lead each kind in the table (its header: a sample of 300
 * census triangles; 127 census sprites), and the case counts identify the
 * layout those numbers describe. */
#define CENSUS_TRIS    300
#define CENSUS_SPRITES 127
#define TABLE_TRIS     1894
#define TABLE_SPRITES  307

/* ui_sprite.c's UI_TEXEL_GUARD: the 2D feed's offset above the plane. */
#define FEED_GUARD (1.0 / 8192.0)

/** @brief Expands a run-length coded list of n texel coordinates.
 * @param s The coded list.
 * @param n The run length.
 * @param out Receives n values in 0..255.
 * @return 0, or -1 when the list does not hold exactly n values. */
static int expand(const char* s, int n, int* out)
{
    char* end;
    long v = strtol(s, &end, 10);
    int k = 0;
    if (end == s) return -1;
    out[k++] = (int)(v & 0xFF);
    s = end;
    while (*s == ',') {
        const long d = strtol(s + 1, &end, 10);
        long r = 1;
        if (*end == '*') r = strtol(end + 1, &end, 10);
        s = end;
        for (long i = 0; i < r; i++) {
            if (k >= n) return -1;
            v += d;
            out[k++] = (int)(v & 0xFF);
        }
    }
    return k == n ? 0 : -1;
}

/** @brief Reads the texel coordinate a plane gives at a pixel.
 * @param p The plane.
 * @param x The pixel column.
 * @param y The pixel row.
 * @param which_v Nonzero for v.
 * @return floor of the plane's value, mod 256. */
static int texel(const psx_uv_plane* p, int x, int y, int which_v)
{
    return (int)((long long)floor(psx_uv_plane_at(p, x, y, which_v)) & 0xFF);
}

/** @brief Tests a plane for affinity at a few points.
 * @param p The plane.
 * @return 1 when the midpoint values equal the means of their ends within 1e-6. */
static int affine(const psx_uv_plane* p)
{
    static const double pts[3][4] = { { 0, 0, 37, 11 }, { -5, 300, 120, 2 }, { 17.25, 3.5, 18.75, 90 } };
    for (int w = 0; w < 2; w++)
        for (int i = 0; i < 3; i++) {
            const double a = psx_uv_plane_at(p, pts[i][0], pts[i][1], w);
            const double b = psx_uv_plane_at(p, pts[i][2], pts[i][3], w);
            const double m = psx_uv_plane_at(p, (pts[i][0] + pts[i][2]) / 2, (pts[i][1] + pts[i][3]) / 2, w);
            if (fabs(m - (a + b) / 2) > 1e-6) return 0;
        }
    return 1;
}

typedef struct {
    int kind, ok[2], census;
    psx_uv_plane pl[2];
    int iv[2][3][4];                 /* each triangle's vertices {x, y, u, v} */
    long long rmax[2][2];            /* per triangle and axis: largest texel a listed pixel reads */
    long tpx[2];                     /* per triangle: listed pixels it holds */
    char text[160];
    long bad, px;
} case_t;

/** @brief Tests whether a pixel's centre lies inside or on a triangle's outline.
 * @param iv The triangle's vertices {x, y, u, v}.
 * @param x The pixel column.
 * @param y The pixel row.
 * @return 1 when no edge function of the centre is positive while another is negative. */
static int holds_centre(const int iv[3][4], int x, int y)
{
    const double px = x + 0.5, py = y + 0.5;
    int pos = 0, neg = 0;
    for (int i = 0; i < 3; i++) {
        const int* a = iv[i];
        const int* b = iv[(i + 1) % 3];
        const double e = (double)(b[0] - a[0]) * (py - a[1]) - (double)(b[1] - a[1]) * (px - a[0]);
        pos |= e > 0;
        neg |= e < 0;
    }
    return !(pos && neg);
}

/** @brief Computes one axis's fed range over a triangle's vertices as the 2D feed does.
 * @param p The triangle's texel plane.
 * @param iv The triangle's vertices {x, y, u, v}.
 * @param w The axis: 0 u, 1 v.
 * @param fmin Receives the smallest fed value.
 * @param fmax Receives the largest fed value. */
static void fed_range(const psx_uv_plane* p, const int iv[3][4], int w, float* fmin, float* fmax)
{
    for (int j = 0; j < 3; j++) {
        const float f = (float)(psx_uv_plane_at(p, iv[j][0] - 0.5, iv[j][1] - 0.5, w) + FEED_GUARD);
        if (j == 0 || f > *fmax) *fmax = f;
        if (j == 0 || f < *fmin) *fmin = f;
    }
}

/** @brief Tests the looser drop rule on one axis.
 *
 * The rule: the own-axis gradient is positive and the fed max lies within
 * the guard above a whole number.
 * @param p The triangle's texel plane.
 * @param w The axis: 0 u, 1 v.
 * @param fmax The axis's largest fed value.
 * @return 1 when the looser rule drops the axis's max. */
static int loose_drops(const psx_uv_plane* p, int w, float fmax)
{
    const double own = w ? psx_uv_plane_at(p, 0, 1, 1) - psx_uv_plane_at(p, 0, 0, 1)
                         : psx_uv_plane_at(p, 1, 0, 0) - psx_uv_plane_at(p, 0, 0, 0);
    const double frac = (double)fmax - floor((double)fmax + 0.5);
    return own > 0 && frac >= 0.0 && frac <= FEED_GUARD * 1.0001;
}

/** @brief Applies the box-max drop check to one triangle of a closed case.
 *
 * For each axis that is not flat (fed span of half a texel or more),
 * counts a drop under psx_uv_plane_max_unread and under the looser rule,
 * and a read when a listed pixel's texel reaches the truncated fed max.
 * @param c The case.
 * @param k The triangle within the case.
 * @param t The tally. */
static void check_drop(const case_t* c, int k, tally_t* t)
{
    const psx_uv_plane* p = &c->pl[k];
    const int axes = psx_uv_plane_max_unread(p);
    for (int w = 0; w < 2; w++) {
        float fmin = 0.0f, fmax = 0.0f;
        fed_range(p, c->iv[k], w, &fmin, &fmax);
        if (fmax - fmin < 0.5f) continue;
        const int reads = c->rmax[k][w] >= (long long)(int)fmax;
        if (reads && loose_drops(p, w, fmax)) t->loose_read++;
        if (!(axes & (w ? PSX_UV_AXIS_V : PSX_UV_AXIS_U))) continue;
        t->drop[w]++;
        if (c->census) t->drop_census[w]++;
        if (!reads) continue;
        t->drop_read++;
        if (t->shown++ < 8) fprintf(stderr, "max read on a dropped %c axis: %s triangle %d\n", w ? 'v' : 'u', c->text, k);
    }
}

/** @brief Closes a case: counts it and reports it when any pixel failed.
 * @param c The case.
 * @param t The tally. */
static void close_case(case_t* c, tally_t* t)
{
    if (!c->kind) return;
    t->cases++;
    for (int k = 0; k < c->kind; k++)
        if (c->ok[k] && c->tpx[k]) check_drop(c, k, t);
    if (c->bad) {
        t->bad_cases++;
        if (t->shown++ < 8) fprintf(stderr, "mismatch: %s: %ld of %ld pixels\n", c->text, c->bad, c->px);
    }
    c->kind = 0;
}

/** @brief Opens a triangle or sprite case from its table row.
 * @param line The row.
 * @param c Receives the case.
 * @param t The tally.
 * @return 1 opened, 0 bad row. */
static int open_case(const char* line, case_t* c, tally_t* t)
{
    memset(c, 0, sizeof *c);
    snprintf(c->text, sizeof c->text, "%.150s", line);
    c->text[strcspn(c->text, "\n")] = 0;
    int iv[2][3][4] = { { { 0 } } }, n = 0;
    if (line[0] == 'T') {
        int* q = &iv[0][0][0];
        if (sscanf(line + 1, "%d %d %d %d %d %d %d %d %d %d %d %d",
                   q, q + 1, q + 2, q + 3, q + 4, q + 5, q + 6, q + 7, q + 8, q + 9, q + 10, q + 11) != 12) return 0;
        n = 1;
        c->census = ++t->t_cases <= CENSUS_TRIS;
    } else {
        int x, y, w, h, u, v;
        if (sscanf(line + 1, "%d %d %d %d %d %d", &x, &y, &w, &h, &u, &v) != 6) return 0;
        const int cr[4][4] = { { x, y, u, v }, { x + w, y, u + w, v }, { x, y + h, u, v + h }, { x + w, y + h, u + w, v + h } };
        static const int idx[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };
        for (int k = 0; k < 2; k++)
            for (int j = 0; j < 3; j++) memcpy(iv[k][j], cr[idx[k][j]], sizeof iv[k][j]);
        n = 2;
        c->census = ++t->s_cases <= CENSUS_SPRITES;
    }
    memcpy(c->iv, iv, sizeof c->iv);
    for (int k = 0; k < n; k++) {
        const int r = psx_uv_plane_setup((const int (*)[4])iv[k], &c->pl[k]);
        if (r != 0 && r != 1) t->bad_return++;
        c->ok[k] = r == 1;
        if (c->ok[k] && !affine(&c->pl[k])) t->not_affine++;
    }
    c->kind = n;
    return 1;
}

/** @brief Records the texels a drawn pixel reads in a triangle's per-axis maxima, when the pixel is the triangle's.
 *
 * Every pixel of a triangle case is its triangle's; a sprite pixel belongs
 * to each of its two triangles whose closed outline holds its centre.
 * @param c The open case.
 * @param k The triangle within the case.
 * @param x The pixel column.
 * @param y The pixel row. */
static void note_read(case_t* c, int k, int x, int y)
{
    if (c->kind == 2 && !holds_centre((const int (*)[4])c->iv[k], x, y)) return;
    for (int w = 0; w < 2; w++) {
        const long long r = (long long)floor(psx_uv_plane_at(&c->pl[k], x, y, w));
        if (!c->tpx[k] || r > c->rmax[k][w]) c->rmax[k][w] = r;
    }
    c->tpx[k]++;
}

/** @brief Checks one run of pixels against the open case.
 * @param line The R row.
 * @param c The open case.
 * @param t The tally.
 * @return 0, or -1 on a bad row. */
static int check_run(const char* line, case_t* c, tally_t* t)
{
    int y, x, n, off = 0;
    static char us[65536], vs[65536];
    static int u[4096], v[4096];
    if (!c->kind || sscanf(line + 1, "%d %d %d %65535s %65535s%n", &y, &x, &n, us, vs, &off) != 5 || n <= 0 || n > 4096)
        return -1;
    if (expand(us, n, u) || expand(vs, n, v)) return -1;
    for (int i = 0; i < n; i++) {
        int bad = 0;
        for (int k = 0; k < c->kind; k++) {
            if (!c->ok[k]) { t->zero_area_drawn++; bad = 1; continue; }
            bad |= texel(&c->pl[k], x + i, y, 0) != u[i] || texel(&c->pl[k], x + i, y, 1) != v[i];
            note_read(c, k, x + i, y);
        }
        c->px++; t->pixels++;
        if (bad) { c->bad++; t->bad_pixels++; }
    }
    return 0;
}

/** @brief Runs every table case against psx_uv_plane_setup.
 * @param argc Argument count.
 * @param argv argv[1] is the table path.
 * @return 0 on pass, 1 on a mismatch or a bad table. */
int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s uv.texels\n", argv[0]); return 1; }
    FILE* f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }
    static char line[140000];
    tally_t t;
    case_t c;
    memset(&t, 0, sizeof t);
    memset(&c, 0, sizeof c);
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        if (line[0] == 'T' || line[0] == 'S') {
            close_case(&c, &t);
            if (!open_case(line, &c, &t)) { fprintf(stderr, "bad row: %s", line); return 1; }
        } else if (line[0] != 'R' || check_run(line, &c, &t)) {
            fprintf(stderr, "bad row: %.200s\n", line);
            return 1;
        }
    }
    close_case(&c, &t);
    fclose(f);
    printf("gpu_uv_table_test: %ld cases, %ld pixels; %ld cases mismatch (%ld pixels), %ld pixels drawn on a zero-area setup, %ld planes not affine, %ld setups returned neither 0 nor 1\n",
           t.cases, t.pixels, t.bad_cases, t.bad_pixels, t.zero_area_drawn, t.not_affine, t.bad_return);
    printf("gpu_uv_table_test: box-max drop: %ld u and %ld v axes dropped (%ld u, %ld v on census cases); %ld read their max; looser rule: %ld read their max\n",
           t.drop[0], t.drop[1], t.drop_census[0], t.drop_census[1], t.drop_read, t.loose_read);
    const int layout = t.t_cases == TABLE_TRIS && t.s_cases == TABLE_SPRITES;
    if (!layout)
        fprintf(stderr, "table holds %ld triangle and %ld sprite cases, not %d and %d: the census case counts need re-reading from its header\n",
                t.t_cases, t.s_cases, TABLE_TRIS, TABLE_SPRITES);
    if (!t.drop_census[0] || !t.drop_census[1]) fprintf(stderr, "%s", "box-max drop: no census case dropped an axis of each kind (VACUOUS)\n");
    if (!t.loose_read) fprintf(stderr, "%s", "box-max drop: the looser rule finds no read max, so the check cannot fail (calibration)\n");
    const int fail = t.cases == 0 || t.pixels == 0 || t.bad_cases || t.not_affine || t.bad_return ||
                     !layout || t.drop_read || !t.drop_census[0] || !t.drop_census[1] || !t.loose_read;
    printf("%s\n", fail ? "FAIL" : "PASS");
    return fail;
}
