/* tests/unit/mod_filter_same.h - draws the same pixels on the host with two
 * fragment modules (spv_run.h) and compares every bit of their colours: of the
 * retained ground (terrain.frag), of a walked face (psx_scene.frag) or of a drop
 * shadow (shadow_decal_tex.frag).
 *
 * The pixels come from a row of numbers that is the same for every pair. A ground
 * pixel lies in a tile, at one of its sides or corners or past it; the tile stands
 * anywhere in the image or ends at its last column, scrolls in a ring of 32 or 64
 * rows or not, and has a source block or none, whose words shift, swap and turn
 * the axes, clamp them, change the depth class and the palette. A walked one lies
 * in or round a triangle or a rectangle, and so does a shadow's. All have 4, 8 or
 * 16 bits a texel, texels without holes, with some and with hardly anything else,
 * one STP class or both, and the fades a face can have. same_t.seen counts the
 * pixels drawn of each kind. */
#ifndef MOD_FILTER_SAME_H
#define MOD_FILTER_SAME_H

#include "mod_filter_face.h"
#include "spv_run.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The stages. */
enum { SAME_SCENE, SAME_GROUND, SAME_SHADOW, SAME_STAGES };

/* The kinds of a pixel, a bit each. */
enum { SAME_INSIDE, SAME_SIDE, SAME_CORNER, SAME_PAST, SAME_RING, SAME_BORDER, SAME_BPP4, SAME_BPP8, SAME_BPP16, SAME_BLOCK,
       SAME_SWAPPED, SAME_BACKWARD, SAME_CLAMPED, SAME_CLASS, SAME_HOLES, SAME_STP, SAME_BLENDED, SAME_COVER, SAME_ROWS, SAME_LADDER,
       SAME_FOG, SAME_LIGHTING, SAME_NO_BOUND, SAME_PLAIN, SAME_KINDS };
/* Those a shadow can have, and a walked face besides. */
#define SAME_OF_SHADOW (1u << SAME_BPP4 | 1u << SAME_BPP8 | 1u << SAME_BPP16 | 1u << SAME_HOLES | 1u << SAME_STP | 1u << SAME_BLENDED | 1u << SAME_COVER)
#define SAME_OF_SCENE (SAME_OF_SHADOW | 1u << SAME_ROWS | 1u << SAME_LADDER | 1u << SAME_FOG | 1u << SAME_LIGHTING)
#define SAME_OF_GROUND (((1u << SAME_KINDS) - 1u) & ~(1u << SAME_ROWS))
static const char* const k_same_kinds[SAME_KINDS] = {
    "inside", "at a side", "at a corner", "past the tile", "in a ring", "at the image's last column", "4 bits", "8 bits", "16 bits",
    "with a source block", "with swapped axes", "running backwards", "clamped", "of another depth class", "with holes", "of both classes",
    "blended", "with coverage", "in the fog band", "on the palette ladder", "with fog",
    "in the lighting view", "without a bound", "without a texture" };

/* A pixel: what its module is given. */
typedef struct {
    int      stage;
    uint32_t seed, mat[4], block, nbr, src[8][2], bound[2], filter, kinds;
    int      holes, both;       /* of 8 words how many are holes; whether the STP bit is mixed */
    float    uv[2], colour[4], lad[2];
    int32_t  page[5];
    uint32_t fade[2];
} same_pixel_t;

/* A comparison's counts. */
typedef struct { int drawn, differ, stopped, reads, seen[SAME_KINDS]; const char* why; } same_t;   /* reads: pixels with another count of image reads */

/** @brief Return the next number of a row. */
static uint32_t same_next(uint32_t* s) {
    uint32_t z = (*s += 0x9E3779B9u);
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    return z ^ (z >> 16);
}

/** @brief Return a number from 0 to n - 1 of a row. */
static uint32_t same_of(uint32_t* s, uint32_t n) { return same_next(s) % n; }

/** @brief Return a float from lo to hi of a row. */
static float same_between(uint32_t* s, float lo, float hi) { return lo + (hi - lo) * (float)same_of(s, 4096u) / 4096.0f; }

/* The pixel being drawn, for the image's reader. */
static const same_pixel_t* s_same;

/** @brief Read a word of the image (spv_run_t.texel): made up, by the pixel's share of holes and classes; 0 past the image. */
static uint32_t same_word(spv_run_t* r, int32_t x, int32_t y) {
    uint32_t s = s_same->seed ^ (uint32_t)(y * 1024 + x) * 0x9E3779B1u;
    (void)r;
    if (x < 0 || y < 0 || x >= 1024 || y >= 1024 || (int)same_of(&s, 8) < s_same->holes) return 0;
    const uint32_t w = (same_next(&s) & 0x7FFFu) | 1u;
    return s_same->both ? w | (same_next(&s) & 0x8000u) : w;
}

/** @brief Return a coordinate in a tile n texels long: inside it, round one of its ends, or exactly between or on two texels. */
static float same_place(uint32_t* s, int n) {
    switch (same_of(s, 6)) {
    case 0: return same_between(s, -1.4f, 1.6f);
    case 1: return same_between(s, (float)n - 3.0f, (float)n + 1.5f);
    case 2: return 0.5f * (float)same_of(s, 2u * (uint32_t)n + 3u);
    default: return same_between(s, 1.0f, (float)n - 2.0f);
    }
}

/** @brief Note what kind of place a ground pixel has among its four texels.
 * @param l The first of the four, from the tile's first texel.
 * @param rows The drawn texels of a column. */
static uint32_t same_where(const int l[2], int rows) {
    const int u = l[0] < 0 || l[0] > 29, v = l[1] < 0 || l[1] >= rows - 1;
    const int past = l[0] < -1 || l[0] > 30 || l[1] < -1 || l[1] > rows - 1;
    return past ? 1u << SAME_PAST : u && v ? 1u << SAME_CORNER : u || v ? 1u << SAME_SIDE : 1u << SAME_INSIDE;
}

/** @brief Make up the source block of a ground pixel. */
static void same_block(same_pixel_t* p, uint32_t* s) {
    p->nbr = 1u << 16;
    p->kinds |= 1u << SAME_BLOCK;
    const uint32_t turn = same_of(s, 8), clamp = same_of(s, 4), other = same_of(s, 4) == 0;
    for (int k = 0; k < 8; k++) {
        const uint32_t u = (uint32_t)((int)same_of(s, 65) - 32) & 0x3FFFu, v = (uint32_t)((int)same_of(s, 65) - 32) & 0x7FFu;
        p->src[k][0] = u | v << 14 | (other ? same_of(s, 2) : 0u) << 25 | turn << 27 | clamp << 30;
        p->src[k][1] = same_of(s, 3) << 6;
    }
    if (turn & 1u) p->kinds |= 1u << SAME_SWAPPED;
    if (turn & 6u) p->kinds |= 1u << SAME_BACKWARD;
    if (clamp) p->kinds |= 1u << SAME_CLAMPED;
    if (other) p->kinds |= 1u << SAME_CLASS;
}

/** @brief Give a ground pixel its fade: none, the palette ladder, or fog. */
static void same_ground_fade(same_pixel_t* p, uint32_t* s) {
    const uint32_t fade = same_of(s, 4);
    p->lad[1] = same_between(s, 0.0f, 1.1f);
    if (fade == 1) {
        p->mat[3] = 0x40000000u;
        if ((p->kinds & 1u << SAME_BPP16) == 0) p->kinds |= 1u << SAME_LADDER;
    } else if (fade == 2) {
        p->mat[2] = 0x80000000u | (same_next(s) & 0x3FFFFFFFu);
        p->mat[3] = same_next(s) & 0x7FFFFFFFu;
        p->kinds |= 1u << SAME_FOG;
    }
}

/** @brief Make up a pixel of the retained ground. */
static void same_ground(same_pixel_t* p, uint32_t* s) {
    const uint32_t bppc = same_of(s, 3), border = same_of(s, 4) == 0, span = same_of(s, 5), cls = same_of(s, 4);
    const uint32_t ring = span == 1 ? 1 : span == 2 ? 2 : 0, bu = border ? 7 : same_of(s, 8), bv = same_of(s, 4) * 2;
    const uint32_t wide = 64u << bppc, aux = same_of(s, 2);
    const int rows = ring ? 16 << ring : 31;
    p->kinds |= 1u << (SAME_BPP4 + bppc) | border << SAME_BORDER | (uint32_t)(ring != 0) << SAME_RING;
    p->block = bu | bv << 3 | ring << 12 | 0x8000u;
    p->mat[0] = (border ? 1024u - wide : same_of(s, 4) * 64u) | same_of(s, 2) << 18 | bppc << 19 | cls << 21 | (same_of(s, 24) ? 1u << 23 : 0u) | aux << 31;
    p->mat[1] = same_of(s, bppc == 1 ? 48 : 64) * 16u | (same_of(s, 490) + aux * 512u) << 16;
    if (!(p->mat[0] & 1u << 23)) { p->block = 0; p->kinds |= 1u << SAME_PLAIN; }      /* no texture, no bound */
    else if (same_of(s, 16) == 0) { p->block = 0; p->kinds |= 1u << SAME_NO_BOUND; }
    p->filter = same_of(s, 4) ? 2u : 6u;
    if (cls) p->kinds |= 1u << SAME_BLENDED | (uint32_t)(p->filter == 2u) << SAME_COVER;
    const float at[2] = { same_place(s, 31), same_place(s, rows) };
    const int l[2] = { (int)floorf(at[0] - 0.5f), (int)floorf(at[1] - 0.5f) };
    p->uv[0] = (float)(bu * 32u) + at[0];
    p->uv[1] = (float)(bv * 32u) + at[1];
    p->kinds |= same_where(l, rows);
    if (same_of(s, 3)) same_block(p, s);
    same_ground_fade(p, s);
}

/** @brief Make up a pixel of a walked face or of a drop shadow, which has no fade. */
static void same_scene(same_pixel_t* p, uint32_t* s) {
    const uint32_t bppc = same_of(s, 3), blend = same_of(s, 4), fade = same_of(s, 4), rect = same_of(s, 3) == 0;
    int c[6];
    p->kinds |= 1u << (SAME_BPP4 + bppc);
    p->filter = blend << 8 | 7u;
    if (blend) p->kinds |= 1u << SAME_BLENDED | 1u << SAME_COVER;
    p->page[0] = (int32_t)(same_of(s, 12) * 64u);
    p->page[1] = (int32_t)(same_of(s, 3) * 256u);
    p->page[2] = (int32_t)(same_of(s, 48) * 16u);
    p->page[3] = (int32_t)(10u + same_of(s, 490));
    p->page[4] = 4 << bppc;
    for (int k = 0; k < 6; k++) c[k] = 100 + (int)same_of(s, 12);
    p->bound[0] = (uint32_t)(c[0] | c[1] << 8 | c[2] << 16) | (uint32_t)c[3] << 24;
    p->bound[1] = (uint32_t)(c[4] | c[5] << 8) | same_of(s, 8) << 16 | 1u << 19 | rect << 20 | same_of(s, 16) << 25;
    p->uv[0] = same_between(s, 99.0f, 113.0f);
    p->uv[1] = same_between(s, 99.0f, 113.0f);
    if (p->stage == SAME_SHADOW) return;
    p->lad[1] = same_between(s, 0.0f, 1.1f);
    if (fade == 1 && bppc != 2) {
        p->colour[3] = (float)(same_of(s, 15) << 4 | (1u + same_of(s, 15))) / 255.0f;
        p->kinds |= 1u << SAME_ROWS;
    } else if (fade == 2) {
        p->fade[0] = 0x80000000u | (same_next(s) & 0x3FFFFFFFu);
        p->fade[1] = same_next(s) & 0x7FFFFFFFu;
        p->kinds |= 1u << SAME_FOG;
    } else if (fade == 3 && bppc != 2) {
        p->fade[1] = 0x40000000u;
        p->kinds |= 1u << SAME_LADDER;
    }
}

/** @brief Write numbers into a global variable of a module, by its name; one the module does not have is passed over. */
static void same_input(spv_run_t* r, const char* name, size_t skip, const void* v, size_t count) {
    const long at = sr_global(r, name);
    if (at >= 0) memcpy(&r->mem[(size_t)at + skip], v, count * 4u);
}

/** @brief Give a module of a drop shadow what it reads: the sprite in the push block, whose depth test every pixel passes. */
static void same_shadow_inputs(spv_run_t* r, const same_pixel_t* p) {
    const float far = 100.0f, one = 1.0f;
    const uint32_t at[2] = { (uint32_t)(p->page[0] | p->page[1] << 10), (uint32_t)(p->page[2] | p->page[3] << 10) | (uint32_t)(p->page[4] >> 3) << 20 };
    same_input(r, "vTf", 0, p->bound, 2);
    same_input(r, "pc", 12, &one, 1);           /* h */
    same_input(r, "pc", 16, &far, 1);           /* band */
    same_input(r, "pc", 23, &one, 1);           /* pvw, pvh */
    same_input(r, "pc", 24, &one, 1);
    same_input(r, "pc", 29, at, 2);             /* tpage, clut */
}

/** @brief Give a module of the ground or of a walked face what it reads of the face. */
static void same_face_inputs(spv_run_t* r, const same_pixel_t* p) {
    const float one = 1.0f;
    if (p->stage == SAME_GROUND) {
        same_input(r, "vMat", 0, p->mat, 4);
        same_input(r, "vTexBlock", 0, &p->block, 1);
        same_input(r, "op_nbr_word", 0, &p->nbr, 1);
        same_input(r, "op_nbr_s", 2 * (2 * (2 + 512) + 8), p->src, 16);     /* block 1; block 0 stays 0 */
        same_input(r, "g", 22, &one, 1);                                   /* ofH.z */
        same_input(r, "g", 1088, p->lad, 2);                               /* hd_lad */
        return;
    }
    same_input(r, "vTf", 0, p->bound, 2);
    same_input(r, "pc", 0, p->page, 5);
    same_input(r, "pc", 5, p->fade, 2);
    same_input(r, "pc", 7, p->lad, 2);
}

/** @brief Draw a pixel.
 * @param w The module, whose constants are set.
 * @param n Its word count.
 * @param p The pixel.
 * @param out Receives its colour, 0 where it draws nothing.
 * @param reads Receives how often it read an image.
 * @return Why the run ended early, NULL when it did not. */
static const char* same_draw(uint32_t* w, size_t n, const same_pixel_t* p, uint32_t out[4], uint32_t* reads) {
    const float q = p->stage == SAME_SHADOW ? 1.0f : 0.7f, uv[2] = { p->uv[0] * q, p->uv[1] * q }, frag[4] = { 100.5f, 100.5f, 0.5f, 1.0f };
    float colour[4];
    spv_run_t r;
    for (int k = 0; k < 4; k++) colour[k] = p->colour[k] * q;
    face_constant(w, n, p->stage == SAME_GROUND ? "OP_TEX_FILTER" : "OP_SCENE_FILTER_WORD", p->filter);
    face_constant(w, n, "NOTEX", p->kinds >> SAME_LIGHTING & 1u);
    spv_load(&r, w, n);
    s_same = p;
    r.texel = same_word;
    same_input(&r, "vUV", 0, uv, 2);
    same_input(&r, "vQ", 0, &q, 1);
    same_input(&r, "vColor", 0, colour, 4);
    same_input(&r, "gl_FragCoord", 0, frag, 4);
    if (p->stage == SAME_SHADOW) same_shadow_inputs(&r, p);
    else same_face_inputs(&r, p);
    spv_enter(&r);
    const long at = sr_global(&r, "outColor");
    const char* stop = at < 0 ? "the module has no colour" : r.killed ? NULL : r.stop;
    for (int k = 0; k < 4; k++) out[k] = r.killed || stop ? 0 : r.mem[at + k];
    *reads = r.reads;
    spv_run_free(&r);
    return stop;
}

/** @brief Make up the i-th pixel of a stage. */
static void same_pixel(same_pixel_t* p, int stage, int i) {
    static const int k_holes[] = { 0, 0, 0, 2, 4, 7 };
    uint32_t s = (uint32_t)i * 7919u + (uint32_t)stage;
    memset(p, 0, sizeof *p);
    p->stage = stage;
    p->seed = same_next(&s);
    p->holes = k_holes[same_of(&s, 6)];
    p->both = same_of(&s, 2);
    for (int k = 0; k < 3; k++) p->colour[k] = same_between(&s, 0.1f, 1.0f);
    p->colour[3] = 1.0f;
    if (stage == SAME_GROUND) same_ground(p, &s);
    else same_scene(p, &s);
    if (p->holes) p->kinds |= 1u << SAME_HOLES;
    if (p->both) p->kinds |= 1u << SAME_STP;
    if (stage != SAME_SHADOW && same_of(&s, 12) == 0) p->kinds |= 1u << SAME_LIGHTING;
}

/** @brief Draw pixels with two modules and count those whose colours differ in a bit.
 * @param a One module; its constants are written.
 * @param an Its word count.
 * @param b The other one.
 * @param bn Its word count.
 * @param stage Which stage both are of.
 * @param pixels How many.
 * @param t Receives the counts. */
static void same_compare(uint32_t* a, size_t an, uint32_t* b, size_t bn, int stage, int pixels, same_t* t) {
    memset(t, 0, sizeof *t);
    for (int i = 0; i < pixels; i++) {
        uint32_t ca[4], cb[4], ra, rb;
        same_pixel_t p;
        same_pixel(&p, stage, i);
        const char *wa = same_draw(a, an, &p, ca, &ra), *wb = same_draw(b, bn, &p, cb, &rb);
        if (wa || wb) { t->stopped++; t->why = wa ? wa : wb; continue; }
        t->differ += memcmp(ca, cb, sizeof ca) != 0;
        t->reads += ra != rb;
        if (!(ca[0] | ca[1] | ca[2] | ca[3])) continue;
        t->drawn++;
        for (int k = 0; k < SAME_KINDS; k++) t->seen[k] += p.kinds >> k & 1u;
    }
}

#endif /* MOD_FILTER_SAME_H */
