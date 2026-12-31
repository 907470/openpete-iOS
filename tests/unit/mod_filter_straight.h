/* tests/unit/mod_filter_straight.h - the colour a pixel has to have under a filter
 * without t, worked out from the rules and not from the shaders, and the pixels of
 * a module (mod_filter_same.h) held against it.
 *
 * The rules: the bilinear weights of the texels a face's bound keeps decide whether
 * the pixel is drawn, its STP class and its coverage. Its colour is the mean of the
 * texels that are solid, of that class and inside the bound, by the filter's
 * weights; the nearest of them where these leave no sum. Light is laid over the
 * mean, and the result lies from 0 to 1.
 *
 * Pixels of the ground that lie in a tile and whose taps go past a side at most by
 * one: there a source word names the texel of the neighbour's record, with a
 * place, a depth class and a palette of its own. Pixels in and round a rectangle of
 * a walked face. None with a fade, a ring, turned axes or a clamping word, none in
 * the lighting view, and none so near to a tie that a rounding decides. */
#ifndef MOD_FILTER_STRAIGHT_H
#define MOD_FILTER_STRAIGHT_H

#include "mod_filter_same.h"

#include <math.h>

/* What a pixel shows of the rules. */
enum { STRAIGHT_THIRD, STRAIGHT_FULL, STRAIGHT_OPAQUE_HOLE, STRAIGHT_JOINED, STRAIGHT_JOINED_CLASS, STRAIGHT_BOUNDED, STRAIGHT_NEGATIVE,
       STRAIGHT_BOUND_COLOUR, STRAIGHT_NO_SUM, STRAIGHT_NOTHING, STRAIGHT_KINDS };
static const char* const k_straight_kinds[STRAIGHT_KINDS] = {
    "see-through edge with a weighted texel that is off", "drawn at full strength", "opaque with a weighted hole",
    "on a neighbour's record", "on one of another depth class", "with a weighted texel past the bound", "with a negative weight",
    "with a mean outside 0 to 1", "with weights without a sum", "that draw nothing" };

/* A filter: its weights of the four texels, in the order (0,0), (1,0), (0,1), (1,1), at place f. */
typedef void straight_weights_t(const double f[2], double v[4]);

/* The four texels of a pixel. */
typedef struct {
    uint32_t word[4], kinds;
    int      kept[4], past[4], near, blend, cover;     /* inside the bound; on a neighbour's record; the nearest; 1 where the blend reads the alpha */
    double   f[2], err;     /* err: how far a colour may lie from the rules', by the roundings of the coordinate */
} straight_taps_t;

/* The counts of a run. */
typedef struct { int looked, wrong, stopped, seen[STRAIGHT_KINDS]; const char* why; } straight_t;

/** @brief Read a texel of the pixel's image: its colour word.
 * @param x Its column in texels of its own depth.
 * @param y Its row.
 * @param depth Its bits, 4, 8 or 16.
 * @param clut The first column and the row of its palette. */
static uint32_t straight_word(int x, int y, int depth, const int clut[2]) {
    const int in = 16 / depth, word = (int)same_word(NULL, x / in, y);
    if (depth == 16) return (uint32_t)word;
    return same_word(NULL, clut[0] + (word >> (x % in * depth) & ((1 << depth) - 1)), clut[1]);
}

/** @brief Find the place of a pixel between its four texels.
 * @param uv Its coordinate.
 * @param first Receives the first texel.
 * @param t Receives the place and which of the four is nearest.
 * @return 0 where a rounding would decide, else 1. */
static int straight_place(const float uv[2], int first[2], straight_taps_t* t) {
    int d[2];
    for (int k = 0; k < 2; k++) {
        const double at = (double)uv[k] - 0.5;
        first[k] = (int)floor(at);
        t->f[k] = at - floor(at);
        d[k] = t->f[k] > 0.5;
        if (fabs(t->f[k] - 0.5) < 0.01 || t->f[k] < 0.001 || t->f[k] > 0.999) return 0;
    }
    t->near = d[0] + 2 * d[1];
    return 1;
}

/** @brief Read one texel of a ground pixel, through the source word of the side it lies past.
 * @param p The pixel.
 * @param l The texel, from the tile's first one.
 * @param i Which of the four it is.
 * @param t Receives its word. */
static void straight_ground_texel(const same_pixel_t* p, const int l[2], int i, straight_taps_t* t) {
    const int class = p->mat[0] >> 19 & 3, side = (l[0] < 0 ? 1 : l[0] > 30 ? 2 : 0) + 3 * (l[1] < 0 ? 1 : l[1] > 30 ? 2 : 0);
    int at[2] = { l[0], l[1] }, to[2] = { 0, 0 }, other = 0, row = 0;
    if (p->nbr && side) {
        const uint32_t w = p->src[side - 1][0];
        to[0] = (int)(w & 0x3FFFu) - (w & 0x2000u ? 0x4000 : 0);
        to[1] = (int)(w >> 14 & 0x7FFu) - (w >> 24 & 1u ? 0x800 : 0);
        other = w >> 25 & 3;
        row = (int)(p->src[side - 1][1] >> 6);
        t->past[i] = 1 + (other != 0);
    } else {
        for (int k = 0; k < 2; k++) at[k] = at[k] < 0 ? 0 : at[k] > 31 ? 31 : at[k];
    }
    const int x = (int)((p->mat[0] & 0x3FFu) << (2 - class)) + (int)(p->block & 7u) * 32 + at[0] + to[0];
    const int y = (int)(p->mat[0] >> 10 & 0x1FFu) + (int)(p->mat[0] >> 31) * 512 + (int)(p->block >> 3 & 7u) * 32 + at[1] + to[1];
    const int clut[2] = { (int)(p->mat[1] & 0xFFFFu), (int)(p->mat[1] >> 16) + row };
    t->word[i] = straight_word(x, y, 4 << (class ^ other), clut);
    t->kept[i] = 1;
}

/** @brief Read the four texels of a ground pixel.
 * @return 0 for a pixel that is not looked at, else 1. */
static int straight_ground(const same_pixel_t* p, straight_taps_t* t) {
    const uint32_t out = 1u << SAME_RING | 1u << SAME_PAST | 1u << SAME_SWAPPED | 1u << SAME_BACKWARD | 1u << SAME_CLAMPED | 1u << SAME_LADDER | 1u << SAME_FOG |
                         1u << SAME_LIGHTING | 1u << SAME_NO_BOUND | 1u << SAME_PLAIN;
    const float uv[2] = { p->uv[0] - (float)(p->block & 7u) * 32.0f, p->uv[1] - (float)(p->block >> 3 & 7u) * 32.0f };
    int first[2];
    if (p->kinds & out || !straight_place(uv, first, t)) return 0;
    if ((p->kinds & 1u << SAME_BPP16) && (p->kinds & 1u << SAME_CLASS)) return 0;     /* no neighbour of a 16-bit tile has another depth */
    for (int k = 0; k < 2; k++) {
        const int near = first[k] + (k ? t->near >> 1 : t->near & 1);
        if (near < 0 || near > 30) return 0;                                         /* it is not one of the four */
    }
    for (int i = 0; i < 4; i++) {
        const int l[2] = { first[0] + (i & 1), first[1] + (i >> 1) };
        straight_ground_texel(p, l, i, t);
    }
    t->blend = (int)(p->mat[0] >> 21 & 3u);
    t->cover = t->blend && p->filter == 2u;
    return 1;
}

/** @brief Make a walked pixel's face a rectangle, and read its four texels.
 * @return 0 for a pixel that is not looked at, else 1. */
static int straight_scene(same_pixel_t* p, straight_taps_t* t) {
    const int depth = p->page[4], clut[2] = { p->page[2], p->page[3] };
    int first[2];
    if (p->kinds & ~SAME_OF_SHADOW || !straight_place(p->uv, first, t)) return 0;
    openpete_bound_rect(p->bound, 101, 101, 110, 110);
    for (int i = 0; i < 4; i++) {
        const int u = first[0] + (i & 1), v = first[1] + (i >> 1);
        t->kept[i] = u >= 101 && v >= 101 && u <= 110 && v <= 110;
        t->word[i] = straight_word(p->page[0] * (16 / depth) + u, p->page[1] + v, depth, clut);
    }
    t->blend = (int)(p->filter >> 8);
    t->cover = t->blend != 0;
    return 1;
}

/** @brief Work out which texels a pixel's mean takes, and its class and coverage, by the bilinear weights.
 * @param t The texels.
 * @param on Receives 1 for each texel the mean takes.
 * @param m Receives the bilinear weights of these, 0 for the rest.
 * @param cover Receives the coverage, 0 where nothing is drawn.
 * @return The class, 0 or 1, or -1 where a rounding would decide. */
static int straight_class(const straight_taps_t* t, int on[4], double m[4], double* cover) {
    double most[2] = { 0.0, 0.0 }, sum = 0.0, clear = 0.0;
    for (int i = 0; i < 4; i++) {
        m[i] = t->kept[i] ? (i & 1 ? t->f[0] : 1.0 - t->f[0]) * (i >> 1 ? t->f[1] : 1.0 - t->f[1]) : 0.0;
        if (!t->word[i]) clear += m[i];
        else most[t->word[i] >> 15] = fmax(most[t->word[i] >> 15], m[i]);
    }
    if (t->cover && fabs(most[0] - most[1]) < 1e-3 && most[0] > 0.0) return -1;
    const int class = t->cover ? most[1] > most[0] : (int)(t->word[t->near] >> 15);
    for (int i = 0; i < 4; i++) {
        on[i] = t->kept[i] && t->word[i] && (!t->blend || (int)(t->word[i] >> 15) == class);
        if (!on[i]) m[i] = 0.0;
        sum += m[i];
    }
    *cover = t->cover ? (sum > 0.0 ? sum / (sum + clear) : 0.0) : t->word[t->near] ? 1.0 : 0.0;
    return class;
}

/** @brief Take the texels a pixel's mean leaves out from a filter's weights, and give all of it to one texel where no sum is left.
 * @param t The texels; err grows as the weights' sizes over their sum, by which a division takes their roundings up.
 * @param on Which of them the mean takes.
 * @param m Their bilinear weights.
 * @param v The filter's weights.
 * @return 0 where a rounding would decide, 1 for weights with a sum, 2 for one texel. */
static int straight_sum(straight_taps_t* t, const int on[4], const double m[4], double v[4]) {
    double s = 0.0, a = 0.0;
    int pick = t->near, best = 99;
    for (int i = 0; i < 4; i++) {
        if (!on[i]) v[i] = 0.0;
        s += v[i];
        a += fabs(v[i]);
    }
    if ((a > 0.5e-30 && a < 2e-30) || (a > 0.0 && fabs(s) > 0.5e-4 * a && fabs(s) < 2e-4 * a)) return 0;
    if (a > 1e-30 && fabs(s) > 1e-4 * a) { t->err = 2e-4 * a / fabs(s); return 1; }
    for (int i = 0; i < 4; i++) {
        const int far = ((i ^ t->near) & 1) + ((i ^ t->near) >> 1);
        if (m[i] > 0.0 && far * 4 + i < best) { best = far * 4 + i; pick = i; }
    }
    for (int i = 0; i < 4; i++) v[i] = i == pick;
    return 2;
}

/** @brief Note what a drawn pixel shows.
 * @param t The texels; kinds receives it.
 * @param raw The filter's weights before any texel was left out.
 * @param v Those of the mean.
 * @param cover The coverage. */
static void straight_note(straight_taps_t* t, const double raw[4], const double v[4], double cover) {
    for (int i = 0; i < 4; i++) {
        const int hole = !t->word[i] && t->kept[i] && fabs(raw[i]) > 0.01;
        if (hole && t->cover && cover < 0.999) t->kinds |= 1u << STRAIGHT_THIRD;
        if (hole && !t->blend) t->kinds |= 1u << STRAIGHT_OPAQUE_HOLE;
        if (!t->kept[i] && t->word[i] && fabs(raw[i]) > 0.01) t->kinds |= 1u << STRAIGHT_BOUNDED;
        if (t->past[i] && fabs(v[i]) > 0.01) t->kinds |= 1u << STRAIGHT_JOINED;
        if (t->past[i] == 2 && fabs(v[i]) > 0.01) t->kinds |= 1u << STRAIGHT_JOINED_CLASS;
        if (v[i] < 0.0) t->kinds |= 1u << STRAIGHT_NEGATIVE;
    }
    if (t->blend && !t->cover) t->kinds |= 1u << STRAIGHT_FULL;
}

/** @brief Work out a pixel's colour.
 * @param p The pixel.
 * @param t Its texels; kinds receives what it shows.
 * @param weights The filter.
 * @param out Receives the colour the stage writes, 0 where it draws nothing.
 * @return 0 where a rounding would decide, else 1. */
static int straight_colour(const same_pixel_t* p, straight_taps_t* t, straight_weights_t* weights, double out[4]) {
    double raw[4], v[4], m[4], cover, s = 0.0;
    int on[4];
    const int class = straight_class(t, on, m, &cover);
    memset(out, 0, 4 * sizeof *out);
    if (class < 0) return 0;
    if (cover == 0.0) { t->kinds |= 1u << STRAIGHT_NOTHING; return 1; }
    weights(t->f, raw);
    memcpy(v, raw, sizeof v);
    const int sum = straight_sum(t, on, m, v);
    if (!sum) return 0;
    straight_note(t, raw, v, cover);
    if (sum == 2) t->kinds |= 1u << STRAIGHT_NO_SUM;
    for (int i = 0; i < 4; i++) s += v[i];
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < 4; i++) {
            const uint32_t c = t->word[i] >> (5 * k) & 31u;
            out[k] += (double)(c << 3 | c >> 2) / 255.0 * v[i] / s;
        }
        if (out[k] < -1e-3 || out[k] > 1.001) t->kinds |= 1u << STRAIGHT_BOUND_COLOUR;
        out[k] = fmin(fmax(out[k] * (double)p->colour[k] * 255.0 / 128.0, 0.0), 1.0) * (t->blend == 1 ? 1.0 : cover);
    }
    out[3] = (class ? 0.5 : 1.0) * (t->blend == 1 ? cover : 1.0);
    return 1;
}

/** @brief Draw pixels with a module and count those that are not what the rules make of them.
 * @param w The module; its constants are written.
 * @param n Its word count.
 * @param stage SAME_GROUND or SAME_SCENE.
 * @param pixels How many are made up; those that qualify are looked at.
 * @param weights The module's filter.
 * @param s Its counts, which are added to. */
static void straight_compare(uint32_t* w, size_t n, int stage, int pixels, straight_weights_t* weights, straight_t* s) {
    for (int i = 0; i < pixels; i++) {
        uint32_t got[4], reads;
        double want[4], off = 0.0;
        same_pixel_t p;
        straight_taps_t t;
        memset(&t, 0, sizeof t);
        t.err = 2e-4;
        same_pixel(&p, stage, i);
        s_same = &p;
        if (!(stage == SAME_GROUND ? straight_ground(&p, &t) : straight_scene(&p, &t)) || !straight_colour(&p, &t, weights, want)) continue;
        const char* const stop = same_draw(w, n, &p, got, &reads);
        if (stop) { s->stopped++; s->why = stop; continue; }
        for (int k = 0; k < 4; k++) off = fmax(off, isfinite(sr_f(got[k])) ? fabs((double)sr_f(got[k]) - want[k]) : 1.0);
        s->looked++;
        s->wrong += off > t.err;
        for (int k = 0; k < STRAIGHT_KINDS; k++) s->seen[k] += t.kinds >> k & 1u;
    }
}

#endif /* MOD_FILTER_STRAIGHT_H */
