/* tests/unit/spv_run.h - runs a small SPIR-V module on the host: what a
 * texture filter's text comes to, with numbers for its arguments.
 *
 * Header only. Every value is a row of 32-bit numbers, a pointer the place of
 * its first one in the memory. An index past its array, vector or matrix stops
 * the run, as do too many instructions and an instruction that is not known
 * here.
 *
 * A fragment is run by itself: its derivatives are 0. An image of whole numbers
 * is read through the texel function of the run, one of floats reads 0. */
#ifndef SPV_RUN_H
#define SPV_RUN_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SR_MEM (1u << 20)      /* numbers of all variables */
#define SR_STEPS 5000000u      /* instructions of one run  */
#define SR_OPEN 1200u          /* elements of an array whose length the module leaves open */

typedef struct { uint32_t at, n; uint32_t* v; } sr_id_t;   /* a definition's word; numbers of its type or value */

typedef struct spv_run spv_run_t;
struct spv_run {
    const uint32_t* w;
    size_t   n;
    sr_id_t* id;
    uint32_t bound, steps, top, entry;
    uint32_t* mem;
    const char* stop;      /* why the run ended early, NULL when it did not */
    int      killed;       /* it ended in a discard */
    uint32_t reads;        /* reads of images, a gather one */
    int      ulp;          /* how far each quotient lies from the exact one, in units in the last place */
    uint32_t (*texel)(spv_run_t* r, int32_t x, int32_t y);   /* a word of the images of whole numbers, NULL for none */
};

/** @brief Stop a run for a reason, unless it has stopped. */
static void sr_stop(spv_run_t* r, const char* why) { if (!r->stop) r->stop = why; }

/** @brief Return the word of an id's definition. */
static const uint32_t* sr_def(const spv_run_t* r, uint32_t id) { return &r->w[r->id[id].at]; }

/** @brief Return an id's numbers. */
static uint32_t* sr_v(const spv_run_t* r, uint32_t id) { return r->id[id].v; }

/** @brief Return a float's bits. */
static uint32_t sr_u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/** @brief Return the float that bits are. */
static float sr_f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/** @brief Return the type of the id-th member of a type, and how many numbers stand ahead of it; stops the run past the end. */
static uint32_t sr_member(spv_run_t* r, uint32_t type, uint32_t k, uint32_t* skip) {
    const uint32_t* t = sr_def(r, type);
    const uint32_t op = t[0] & 0xFFFFu;
    *skip = 0;
    if (op == 30) {
        if (k + 2 >= t[0] >> 16) { sr_stop(r, "a member past the struct"); return 0; }
        for (uint32_t j = 0; j < k; j++) *skip += r->id[t[2 + j]].n;
        return t[2 + k];
    }
    const uint32_t count = op == 28 ? sr_v(r, t[3])[0] : op == 29 ? SR_OPEN : op == 23 || op == 24 ? t[3] : 0;
    if (k >= count) { sr_stop(r, "an index past the end"); return 0; }
    *skip = k * r->id[t[2]].n;
    return t[2];
}

/** @brief Divide, off by the run's units in the last place; 0 divided is 0. */
static float sr_divide(const spv_run_t* r, float x, float y) {
    float q = x / y;
    if (q == 0.0f || !isfinite(q)) return q;
    for (int k = 0; k < abs(r->ulp); k++) q = nextafterf(q, r->ulp < 0 ? -INFINITY : INFINITY);
    return q;
}

/** @brief Work out one number of an instruction with float or whole operands. */
static uint32_t sr_number(spv_run_t* r, uint32_t op, uint32_t a, uint32_t b, uint32_t c) {
    const float x = sr_f(a), y = sr_f(b);
    const int32_t i = (int32_t)a, j = (int32_t)b;
    switch (op) {
    case 83: case 124: return a;
    case 109: return x > -1.0f && x < 4294967296.0f ? (uint32_t)x : 0;
    case 110: return x > -2147483648.0f && x < 2147483648.0f ? (uint32_t)(int32_t)x : 0;
    case 111: return sr_u((float)i);
    case 112: return sr_u((float)a);
    case 126: return 0u - a;
    case 127: return a ^ 0x80000000u;
    case 128: return a + b;
    case 129: return sr_u(x + y);
    case 130: return a - b;
    case 131: return sr_u(x - y);
    case 132: return a * b;
    case 133: return sr_u(x * y);
    case 134: return b ? a / b : 0;
    case 135: return j ? (uint32_t)(int32_t)((int64_t)i / j) : 0;
    case 136: return sr_u(sr_divide(r, x, y));
    case 137: return b ? a % b : 0;
    case 138: case 139: return j ? (uint32_t)(int32_t)((int64_t)i % j) : 0;
    case 141: return sr_u(x - y * floorf(x / y));
    case 156: return isnan(x);
    case 157: return isinf(x);
    case 164: case 170: return a == b;
    case 165: case 171: return a != b;
    case 166: return a | b;
    case 167: return a & b;
    case 168: return !a;
    case 169: return a ? b : c;
    case 172: return a > b;
    case 173: return i > j;
    case 174: return a >= b;
    case 175: return i >= j;
    case 176: return a < b;
    case 177: return i < j;
    case 178: return a <= b;
    case 179: return i <= j;
    case 180: return x == y;
    case 182: case 183: return !(x == y);
    case 184: return x < y;
    case 186: return x > y;
    case 188: return x <= y;
    case 190: return x >= y;
    case 194: return a >> (b & 31u);
    case 195: return (uint32_t)(i >> (b & 31u));
    case 196: return a << (b & 31u);
    case 197: return a | b;
    case 198: return a ^ b;
    case 199: return a & b;
    case 200: return ~a;
    case 202: return c ? (uint32_t)((int32_t)(a << (32u - ((b & 31u) + c))) >> (32u - c)) : 0;
    case 203: return c ? a << (32u - ((b & 31u) + c)) >> (32u - c) : 0;
    case 207: case 208: case 209: case 210: case 211: case 212: case 213: case 214: case 215: return 0;   /* a derivative */
    default: sr_stop(r, "an instruction that is not known here"); return 0;
    }
}

/** @brief Work out one number of an instruction of GLSL.std.450. */
static uint32_t sr_ext(spv_run_t* r, uint32_t k, uint32_t a, uint32_t b, uint32_t c) {
    const float x = sr_f(a), y = sr_f(b), z = sr_f(c);
    const int32_t i = (int32_t)a, j = (int32_t)b;
    switch (k) {
    case 1: case 2: return sr_u(rintf(x));
    case 3: return sr_u(truncf(x));
    case 4: return sr_u(fabsf(x));
    case 5: return i < 0 ? 0u - a : a;
    case 6: return sr_u((float)((x > 0.0f) - (x < 0.0f)));
    case 8: return sr_u(floorf(x));
    case 9: return sr_u(ceilf(x));
    case 10: return sr_u(x - floorf(x));
    case 13: return sr_u(sinf(x));
    case 14: return sr_u(cosf(x));
    case 26: return sr_u(powf(x, y));
    case 27: return sr_u(expf(x));
    case 28: return sr_u(logf(x));
    case 29: return sr_u(exp2f(x));
    case 30: return sr_u(log2f(x));
    case 31: return sr_u(sqrtf(x));
    case 32: return sr_u(1.0f / sqrtf(x));
    case 37: return sr_u(y < x ? y : x);
    case 38: return a < b ? a : b;
    case 39: return i < j ? a : b;
    case 40: return sr_u(x < y ? y : x);
    case 41: return a > b ? a : b;
    case 42: return i > j ? a : b;
    case 43: return sr_u(fminf(fmaxf(x, y), z));
    case 45: return sr_ext(r, 39, sr_ext(r, 42, a, b, 0), c, 0);
    case 46: return sr_u(x * (1.0f - z) + y * z);
    case 48: return sr_u(y < x ? 0.0f : 1.0f);
    case 49: { const float t = fminf(fmaxf((z - x) / (y - x), 0.0f), 1.0f); return sr_u(t * t * (3.0f - 2.0f * t)); }
    case 50: return sr_u(fmaf(x, y, z));
    case 73: for (uint32_t k = 0; k < 32; k++) if (a >> k & 1u) return k;
        return ~0u;
    default: sr_stop(r, "a function that is not known here"); return 0;
    }
}

/** @brief Return the length of a difference, or of one vector when the second is NULL. */
static float sr_length(const uint32_t* a, const uint32_t* b, uint32_t n) {
    float s = 0.0f;
    for (uint32_t k = 0; k < n; k++) { const float d = sr_f(a[k]) - (b ? sr_f(b[k]) : 0.0f); s += d * d; }
    return sqrtf(s);
}

/** @brief Give a variable its place in the memory. */
static void sr_variable(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const uint32_t n = r->id[sr_def(r, w[1])[3]].n;
    if (n > SR_MEM - r->top) { sr_stop(r, "too much memory"); return; }
    v[0] = r->top;
    r->top += n;
    if (w[0] >> 16 > 4) memcpy(&r->mem[v[0]], sr_v(r, w[4]), n * 4u);
}

/** @brief Follow an access chain. */
static void sr_access(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    uint32_t type = sr_def(r, sr_def(r, w[3])[1])[3], skip = 0;
    v[0] = sr_v(r, w[3])[0];
    for (uint32_t k = 4; k < w[0] >> 16 && !r->stop; k++) {
        type = sr_member(r, type, sr_v(r, w[k])[0], &skip);
        v[0] += skip;
    }
}

/** @brief Take a number out of a vector at an index, or put one in. */
static void sr_dynamic(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const int take = (w[0] & 0xFFFFu) == 77;
    const uint32_t at = sr_v(r, w[take ? 4 : 5])[0], size = r->id[w[3]].n;
    if (at >= size) { sr_stop(r, "an index past the end"); return; }
    if (take) { v[0] = sr_v(r, w[3])[at]; return; }
    memcpy(v, sr_v(r, w[3]), size * 4u);
    v[at] = sr_v(r, w[4])[0];
}

/** @brief Take a member out of a whole value, or put one in. */
static void sr_fixed(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const int take = (w[0] & 0xFFFFu) == 81;
    const uint32_t whole = w[take ? 3 : 4];
    uint32_t type = sr_def(r, whole)[1], at = 0, skip = 0;
    for (uint32_t k = take ? 4 : 5; k < w[0] >> 16 && !r->stop; k++) {
        type = sr_member(r, type, w[k], &skip);
        at += skip;
    }
    if (r->stop) return;
    if (take) { memcpy(v, &sr_v(r, whole)[at], r->id[w[2]].n * 4u); return; }
    memcpy(v, sr_v(r, whole), r->id[w[2]].n * 4u);
    memcpy(&v[at], sr_v(r, w[3]), r->id[w[3]].n * 4u);
}

/** @brief Put a value together of others: a shuffle of two vectors, or a composite. */
static void sr_construct(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const uint32_t wc = w[0] >> 16, first = r->id[w[3]].n;
    if ((w[0] & 0xFFFFu) == 79) {
        for (uint32_t k = 5; k < wc; k++) v[k - 5] = w[k] < first ? sr_v(r, w[3])[w[k]] : sr_v(r, w[4])[w[k] - first];
        return;
    }
    for (uint32_t k = 3; k < wc; k++) {
        memcpy(v, sr_v(r, w[k]), r->id[w[k]].n * 4u);
        v += r->id[w[k]].n;
    }
}

/** @brief Add the products of two rows of numbers.
 * @param step How far apart the numbers of the first stand. */
static uint32_t sr_dot(const uint32_t* a, uint32_t step, const uint32_t* b, uint32_t n) {
    float s = 0.0f;
    for (uint32_t k = 0; k < n; k++) s += sr_f(a[k * step]) * sr_f(b[k]);
    return sr_u(s);
}

/** @brief Work out a product with a vector, or whether any or all of a vector's booleans are set. */
static void sr_vectors(const spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const uint32_t op = w[0] & 0xFFFFu, n = r->id[w[2]].n, *a = sr_v(r, w[3]);
    if (op == 154 || op == 155) {
        v[0] = op == 155;
        for (uint32_t k = 0; k < r->id[w[3]].n; k++) v[0] = op == 154 ? v[0] | a[k] : v[0] & a[k];
        return;
    }
    const uint32_t *b = sr_v(r, w[4]), of = r->id[w[4]].n;
    for (uint32_t k = 0; k < n; k++) v[k] = op == 142 ? sr_u(sr_f(a[k]) * sr_f(b[0])) : sr_dot(&a[k], n, b, of);   /* by a number, a matrix by a vector, a dot product */
}

/** @brief The cross product of two vectors of three numbers. */
static void sr_cross(const uint32_t* a, const uint32_t* b, uint32_t* v) {
    for (uint32_t k = 0; k < 3; k++) v[k] = sr_u(sr_f(a[(k + 1) % 3]) * sr_f(b[(k + 2) % 3]) - sr_f(a[(k + 2) % 3]) * sr_f(b[(k + 1) % 3]));
}

/** @brief Work out an instruction number by number. */
static void sr_numbers(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const uint32_t op = w[0] & 0xFFFFu, wc = w[0] >> 16, first = op == 12 ? 5 : 3;
    const uint32_t *a = sr_v(r, w[first]), *b = wc > first + 1 ? sr_v(r, w[first + 1]) : a, *c = wc > first + 2 ? sr_v(r, w[first + 2]) : a;
    if (op == 12 && (w[4] == 66 || w[4] == 67)) { v[0] = sr_u(sr_length(a, w[4] == 67 ? b : NULL, r->id[w[first]].n)); return; }
    if (op == 12 && w[4] == 68) { sr_cross(a, b, v); return; }
    const uint32_t one = op == 169 && r->id[w[3]].n == 1;   /* one condition for whole values */
    const uint32_t all = op == 202 || op == 203;            /* one place for all fields */
    for (uint32_t k = 0; k < r->id[w[2]].n; k++) v[k] = op == 12 ? sr_ext(r, w[4], a[k], b[k], c[k]) : sr_number(r, op, a[one ? 0 : k], b[all ? 0 : k], c[all ? 0 : k]);
}

/** @brief Read a texel: of whole numbers the run's own, else 0. */
static void sr_fetch(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    const uint32_t* at = sr_v(r, w[4]);
    memset(v, 0, r->id[w[2]].n * 4u);
    r->reads++;
    if (r->texel && (*sr_def(r, sr_def(r, w[1])[2]) & 0xFFFFu) == 21) v[0] = r->texel(r, (int32_t)at[0], (int32_t)at[1]);
}

/** @brief Read the four words round a place of an image of whole numbers of 1024 by 1024, a coordinate past it held to its edge. */
static void sr_gather(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    static const int k_x[] = { 0, 1, 1, 0 }, k_y[] = { 1, 1, 0, 0 };
    const uint32_t* at = sr_v(r, w[4]);
    r->reads++;
    const float x = floorf(sr_f(at[0]) * 1024.0f - 0.5f), y = floorf(sr_f(at[1]) * 1024.0f - 0.5f);
    for (int k = 0; k < 4; k++)
        v[k] = r->texel ? r->texel(r, (int32_t)fminf(fmaxf(x + (float)k_x[k], 0.0f), 1023.0f), (int32_t)fminf(fmaxf(y + (float)k_y[k], 0.0f), 1023.0f)) : 0;
}

/** @brief Run one instruction that is no branch and no call.
 * @param v Has room for its result.
 * @param from The block the run came from. */
static void sr_plain(spv_run_t* r, const uint32_t* w, uint32_t* v, uint32_t from) {
    switch (w[0] & 0xFFFFu) {
    case 59: sr_variable(r, w, v); break;
    case 61: memcpy(v, &r->mem[sr_v(r, w[3])[0]], r->id[w[2]].n * 4u); break;
    case 65: sr_access(r, w, v); break;
    case 77: case 78: sr_dynamic(r, w, v); break;
    case 44: case 79: case 80: sr_construct(r, w, v); break;
    case 81: case 82: sr_fixed(r, w, v); break;
    case 95: sr_fetch(r, w, v); break;
    case 96: sr_gather(r, w, v); break;
    case 142: case 145: case 148: case 154: case 155: sr_vectors(r, w, v); break;
    case 245:
        for (uint32_t k = 3; k + 1 < w[0] >> 16; k += 2)
            if (w[k + 1] == from) memcpy(v, sr_v(r, w[k]), r->id[w[2]].n * 4u);
        break;
    default: sr_numbers(r, w, v); break;
    }
}

/** @brief Give an id room for its result. */
static uint32_t* sr_room(spv_run_t* r, uint32_t id) {
    if (!r->id[id].v) r->id[id].v = (uint32_t*)calloc(r->id[id].n + 1u, 4);
    if (!r->id[id].v) exit(1);
    return r->id[id].v;
}

/** @brief Return the block a branch leads to, 0 for an instruction that is no branch. */
static uint32_t sr_branch(const spv_run_t* r, const uint32_t* w) {
    uint32_t to = 0;
    switch (w[0] & 0xFFFFu) {
    case 249: return w[1];
    case 250: return sr_v(r, w[1])[0] ? w[2] : w[3];
    case 251:
        to = w[2];
        for (uint32_t k = 3; k + 1 < w[0] >> 16; k += 2)
            if (w[k] == sr_v(r, w[1])[0]) to = w[k + 1];
        return to;
    default: return 0;
    }
}

/** @brief Return whether an instruction does nothing in a run: a function's or block's head, a merge, a line. */
static int sr_idle(uint32_t op) { return op == 54 || op == 248 || op == 8 || op == 246 || op == 247 || op == 317; }

/** @brief Run a function.
 * @param fn Its id.
 * @param call The OpFunctionCall, NULL for the entry point.
 * @param ret Receives what it returns; may be NULL. */
static void sr_function(spv_run_t* r, uint32_t fn, const uint32_t* call, uint32_t* ret) {
    const uint32_t *w = sr_def(r, fn), top = r->top;
    uint32_t arg = 4, here = 0, from = 0;
    while (!r->stop) {
        const uint32_t op = w[0] & 0xFFFFu, to = sr_branch(r, w), *at = w;
        w = to ? sr_def(r, to) : w + (w[0] >> 16);
        if (++r->steps > SR_STEPS) sr_stop(r, "too many instructions");
        if (op == 254 && ret) memcpy(ret, sr_v(r, at[1]), r->id[at[1]].n * 4u);
        if (op == 252) { r->killed = 1; sr_stop(r, "a discard"); }
        if (op >= 252 && op <= 255) break;
        if (op == 248) { from = here; here = at[1]; }
        if (op == 62) memcpy(&r->mem[sr_v(r, at[1])[0]], sr_v(r, at[2]), r->id[at[2]].n * 4u);
        if (to || op == 62 || sr_idle(op)) continue;
        uint32_t* v = sr_room(r, at[2]);
        if (op == 55 && call) memcpy(v, sr_v(r, call[arg++]), r->id[at[2]].n * 4u);
        else if (op == 57) sr_function(r, at[3], at, v);
        else sr_plain(r, at, v, from);
    }
    r->top = top;
}

/** @brief Return the place in the memory of the global variable with a debug name, or -1. */
static long sr_global(const spv_run_t* r, const char* name) {
    for (size_t i = 5; i < r->n; i += r->w[i] >> 16)
        if ((r->w[i] & 0xFFFFu) == 5 && strcmp((const char*)&r->w[i + 2], name) == 0 && (*sr_def(r, r->w[i + 1]) & 0xFFFFu) == 59 && sr_v(r, r->w[i + 1])) return (long)sr_v(r, r->w[i + 1])[0];
    return -1;
}

/** @brief Note a type and how many numbers a value of it has. */
static void sr_type(spv_run_t* r, const uint32_t* w, uint32_t at) {
    sr_id_t* d = &r->id[w[1]];
    d->at = at;
    switch (w[0] & 0xFFFFu) {
    case 20: case 21: case 22: case 32: d->n = 1; break;
    case 23: case 24: d->n = r->id[w[2]].n * w[3]; break;
    case 28: d->n = r->id[w[2]].n * sr_v(r, w[3])[0]; break;
    case 29: d->n = r->id[w[2]].n * SR_OPEN; break;
    case 30: for (uint32_t k = 2; k < w[0] >> 16; k++) d->n += r->id[w[k]].n; break;
    default: break;
    }
}

/** @brief Work out a constant that is an instruction on others. */
static void sr_constant(spv_run_t* r, const uint32_t* w, uint32_t* v) {
    uint32_t of[8] = { ((w[0] >> 16) - 1u) << 16 | w[3], w[1], w[2] };
    if (w[0] >> 16 > 9) { sr_stop(r, "a constant that is not known here"); return; }
    for (uint32_t k = 4; k < w[0] >> 16; k++) of[k - 1] = w[k];
    sr_plain(r, of, v, 0);
}

/** @brief Note where an instruction with a type and a result stands, and give a constant or a global variable its value.
 * @param global Whether it stands ahead of the functions. */
static void sr_result(spv_run_t* r, const uint32_t* w, uint32_t at, int global) {
    const uint32_t op = w[0] & 0xFFFFu;
    r->id[w[2]].at = at;
    r->id[w[2]].n = r->id[w[1]].n;
    if (!global) return;
    uint32_t* v = sr_room(r, w[2]);
    if (op == 41 || op == 48) v[0] = 1;
    else if (op == 43 || op == 50) v[0] = w[3];
    else if (op == 52) sr_constant(r, w, v);
    else if (op == 44 || op == 59) sr_plain(r, w, v, 0);
}

/** @brief Read a module in, its inputs 0.
 * @param r Receives the state; spv_run_free frees it.
 * @param w The words, which have to outlive the state.
 * @param n Their count. */
static void spv_load(spv_run_t* r, const uint32_t* w, size_t n) {
    uint32_t in_fn = 0;
    memset(r, 0, sizeof *r);
    r->w = w;
    r->n = n;
    r->bound = w[3];
    r->id = (sr_id_t*)calloc(r->bound, sizeof *r->id);
    r->mem = (uint32_t*)calloc(SR_MEM, 4);
    if (!r->id || !r->mem) exit(1);
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        const uint32_t *x = &w[i], op = x[0] & 0xFFFFu;
        const int result = op == 12 || (op >= 41 && op <= 61 && op != 56) || (op >= 65 && op <= 245);
        if (op == 15) r->entry = x[2];
        in_fn |= op == 54;
        if ((op >= 19 && op <= 33) || op == 248) sr_type(r, x, (uint32_t)i);
        else if (result) sr_result(r, x, (uint32_t)i, !in_fn);
    }
}

/** @brief Run the entry point of a module that is read in. */
static void spv_enter(spv_run_t* r) { sr_function(r, r->entry, NULL, NULL); }

/** @brief Free a run's state. */
static void spv_run_free(spv_run_t* r) {
    for (uint32_t k = 0; k < r->bound; k++) free(r->id[k].v);
    free(r->id);
    free(r->mem);
}

#endif /* SPV_RUN_H */
