/* tests/unit/mod_filter_face.h - draws the pixels of one face on the host with a
 * fragment module that holds a mod's texture filter (spv_run.h).
 *
 * The face is a rectangle of 8x8 texels of 4 bits in the last columns and rows
 * of the VRAM image, blended with a constant source factor. Its texels are
 * holes, texels with the STP bit and texels without it, mixed.
 *
 * Checked for each pixel, with a division that is exact and with one that lies
 * two units in the last place to either side, which Vulkan allows (2.5):
 *   - it is drawn where one of the four texels round it is solid, and nowhere else;
 *   - its alpha is 0.5 or 1 exactly, the class of the solid texel of greatest
 *     bilinear weight: the blend, the coverage and STP_SELECT compare it;
 *   - no texel is read past the image, which is not allowed without robust image
 *     access. */
#ifndef MOD_FILTER_FACE_H
#define MOD_FILTER_FACE_H

#include "openpete_scene_bound.h"
#include "spv_run.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The image; the face's page and first texel, so that its last one is the image's; its palette. */
enum { FACE_IMAGE = 1024, FACE_PAGE_X = 960, FACE_PAGE_Y = 768, FACE_AT = 248, FACE_SIZE = 8, FACE_CLUT_Y = 100 };

/* What a pixel came to. */
typedef struct {
    int         drawn;
    float       alpha;
    const char* stop;   /* why the run ended early, NULL when it did not */
} face_pixel_t;

/** @brief Return what a texel is: 0 a hole, 1 solid without the STP bit, 2 with it. */
static uint32_t face_texel(int u, int v) { return (uint32_t)((u * 5 + v * 3 + u * v) & 7) % 3u; }

/** @brief Read a word of the image (spv_run_t.texel). */
static uint32_t face_word(spv_run_t* r, int32_t x, int32_t y) {
    static const uint32_t k_clut[4] = { 0u, 0x1234u, 0xCD21u, 0u };
    uint32_t word = 0;
    if (x < 0 || y < 0 || x >= FACE_IMAGE || y >= FACE_IMAGE) { sr_stop(r, "a texel is read past the image"); return 0; }
    if (y == FACE_CLUT_Y) return k_clut[x & 3];
    for (int k = 0; k < 4; k++) word |= face_texel((x - FACE_PAGE_X) * 4 + k, y - FACE_PAGE_Y) << (4 * k);
    return word;
}

/** @brief Give a specialization constant of a module its value, by its name. */
static void face_constant(uint32_t* w, size_t n, const char* name, uint32_t value) {
    uint32_t id = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == 5 && !strcmp((const char*)&w[i + 2], name)) id = w[i + 1];
        if (!id || op < 48 || op > 50 || w[i + 2] != id) continue;
        if (op == 50) w[i + 3] = value;
        else w[i] = (w[i] & 0xFFFF0000u) | (value ? 48u : 49u);
    }
}

/** @brief Write numbers into an input of a module, by its name; one the module does not have is passed over. */
static void face_input(spv_run_t* r, const char* name, const void* v, size_t count) {
    const long at = sr_global(r, name);
    if (at >= 0) memcpy(&r->mem[at], v, count * 4u);
}

/** @brief Draw the pixel at a texel coordinate.
 * @param w The module, the constants set.
 * @param n Its word count.
 * @param ulp How far each quotient lies from the exact one, in units in the last place. */
static face_pixel_t face_draw(const uint32_t* w, size_t n, float u, float v, int ulp) {
    const float q = 0.7f, uv[2] = { u * q, v * q }, colour[4] = { 0.5f * q, 0.5f * q, 0.5f * q, q };
    const float frag[4] = { 100.5f, 100.5f, 0.5f, 1.0f };
    const int32_t page[5] = { FACE_PAGE_X, FACE_PAGE_Y, 0, FACE_CLUT_Y, 4 };
    uint32_t bound[2];
    face_pixel_t p = { 0, 0.0f, NULL };
    spv_run_t r;
    spv_load(&r, w, n);
    r.texel = face_word;
    r.ulp = ulp;
    openpete_bound_rect(bound, FACE_AT, FACE_AT, FACE_AT + FACE_SIZE - 1, FACE_AT + FACE_SIZE - 1);
    face_input(&r, "vUV", uv, 2);
    face_input(&r, "vQ", &q, 1);
    face_input(&r, "vColor", colour, 4);
    face_input(&r, "vTf", bound, 2);
    face_input(&r, "gl_FragCoord", frag, 4);
    face_input(&r, "pc", page, 5);          /* the push block of the engine's stage, */
    face_input(&r, "op_pc", page, 5);       /* and of the material header */
    spv_enter(&r);
    p.drawn = !r.killed;
    p.stop = r.killed ? NULL : r.stop;
    const long stage = sr_global(&r, "outColor"), out = stage >= 0 ? stage : sr_global(&r, "op_out_color");
    if (out < 0) p.stop = "the module has no colour";
    else p.alpha = sr_f(r.mem[out + 3]);
    spv_run_free(&r);
    return p;
}

/** @brief Return the alpha of the class a pixel draws, 0 where it draws nothing and -1 beside a tie. */
static float face_class(float u, float v) {
    const float x = u - 0.5f, y = v - 0.5f, fx = x - floorf(x), fy = y - floorf(y);
    float most[3] = { 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < 4; i++) {
        const int tu = (int)floorf(x) + (i & 1), tv = (int)floorf(y) + (i >> 1);
        if (tu < FACE_AT || tv < FACE_AT || tu >= FACE_AT + FACE_SIZE || tv >= FACE_AT + FACE_SIZE) continue;
        const float weight = (i & 1 ? fx : 1.0f - fx) * (i >> 1 ? fy : 1.0f - fy);
        const uint32_t k = face_texel(tu, tv);
        most[k] = fmaxf(most[k], weight);
    }
    if (most[1] == 0.0f && most[2] == 0.0f) return 0.0f;
    if (fabsf(most[1] - most[2]) < 1e-3f) return -1.0f;
    return most[2] > most[1] ? 0.5f : 1.0f;
}

/** @brief Draw the pixels of the face and compare each with what it has to be; prints a line for a module that fails.
 * @param words The module, which is left as it was.
 * @param n Its word count.
 * @param name What the module is, for the line.
 * @param select STP_SELECT of a stage that has it: 0 every texel, 1 those without the STP bit, 2 those with it.
 * @return 1 when a pixel is wrong or none was looked at, else 0. */
static int face_check(const uint32_t* words, size_t n, const char* name, int select) {
    static const int k_ulp[] = { 0, -2, 2 };
    int seen[3] = { 0, 0, 0 }, wrong = 0;
    const char* stop = NULL;
    uint32_t* w = (uint32_t*)malloc(n * sizeof *w);
    if (!w) exit(1);
    memcpy(w, words, n * sizeof *w);
    face_constant(w, n, "OP_SCENE_FILTER_WORD", 2u << 8 | 7u);   /* a constant source factor, the bounded filter */
    face_constant(w, n, "STP_SELECT", (uint32_t)select);
    for (int i = 0; i < 13 * 13 * 3; i++) {
        const float u = (float)FACE_AT + (float)(i / 3 % 13) * 0.61f + 0.03f, v = (float)FACE_AT + (float)(i / 39) * 0.61f + 0.05f;
        const float want = face_class(u, v);
        if (want < 0.0f) continue;
        const face_pixel_t p = face_draw(w, n, u, v, k_ulp[i % 3]);
        const int drawn = want > 0.0f && (select == 0 || (select == 2) == (want < 1.0f));
        seen[want == 0.0f ? 0 : want < 1.0f ? 2 : 1]++;
        if (p.stop) stop = p.stop;
        wrong += p.stop || p.drawn != drawn || (drawn && p.alpha != want);
    }
    free(w);
    const int bad = wrong || !seen[0] || !seen[1] || !seen[2];
    if (bad) printf("FAIL %s, STP_SELECT %d: %d of %d pixels wrong%s%s\n", name, select, wrong, seen[0] + seen[1] + seen[2], stop ? ", " : "", stop ? stop : "");
    return bad;
}

#endif /* MOD_FILTER_FACE_H */
