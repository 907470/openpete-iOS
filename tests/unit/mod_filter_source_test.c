// tests/unit/mod_filter_source_test.c - a texture filter's file checked by
// itself (core/mods/mod_filter_source.c and what it is made of).
//
// For each rule of the manual's sections "The function" and "Rules" a text
// that keeps it and one that breaks it, with the line and the words of the
// refusal; the manual's printed filters and those that authors wrote from it;
// texts and modules that are too large, too deep or damaged; and an accepted
// filter in one module with a material that uses the same names.
// Usage: mod_filter_source_test <staged sdk> <data/mod-filter>

#include "mod_filter.h"
#include "mod_filter_edit.h"
#include "mod_filter_macros.h"
#include "mod_filter_source.h"
#include "mod_glsl.h"
#include "mod_spv_filter.h"
#include "spv_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <pthread.h>
#include <sys/resource.h>
#endif

static int s_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        s_fail++; \
    } \
} while (0)

/* How a manifest declares the text of a case. */
typedef struct { int footprint, picks, sees; } row_t;
static const row_t N4 = { OPENPETE_MOD_FILTER_2X2, 4, OPENPETE_MOD_FILTER_NOTHING };
static const row_t N3 = { OPENPETE_MOD_FILTER_2X2, 3, OPENPETE_MOD_FILTER_NOTHING };
static const row_t N16 = { OPENPETE_MOD_FILTER_4X4, 16, OPENPETE_MOD_FILTER_NOTHING };
static const row_t T2 = { OPENPETE_MOD_FILTER_2X2, 4, OPENPETE_MOD_FILTER_TEXELS };
static const row_t T4 = { OPENPETE_MOD_FILTER_4X4, 12, OPENPETE_MOD_FILTER_TEXELS };
static const row_t T4ALL = { OPENPETE_MOD_FILTER_4X4, 16, OPENPETE_MOD_FILTER_TEXELS };
static const row_t T5 = { OPENPETE_MOD_FILTER_5X5, 4, OPENPETE_MOD_FILTER_TEXELS };

/* The two forms, on one line, and a body that names nothing else. */
#define NF "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])"
#define TF "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])"
#define END "\n{ w[0] = 1.0; }\n"
#define N(body) NF "\n{\n" body "\n}\n"
#define T(body) TF "\n{\n" body "\n}\n"

#define WORK "w[0] += f.x; w[1] += f.y; w[2] += px.x; w[3] += px.y; w[0] *= f.x; w[1] *= f.y; w[2] *= px.x; w[3] *= px.y; "
#define ENDLESS "nothing ends this loop"
#define NO_TEXTURE "a filter reads no texture, its texels come in t"
#define NO_IO "a filter has no inputs, outputs or buffers"
#define UNLISTED "it is not among the words and functions of GLSL that a filter may use"
#define MACRO " begins like op_at, OP_PICKS and OpTexel, which are the engine's"
#define TOO_LONG "the filter takes more than 32768 steps for one pixel, every turn of its loops and every call counted"
#define MACROS "the macros write out more than 262144 words here: use a function"
#define DEEP "more than 500 operators, brackets and branches in one another"
#define ENGINES "the names that begin like op_at, OP_PICKS and OpTexel are the engine's, and it has no "

typedef struct { const row_t* row; const char* text; int line; const char* why; } case_t;

/* What a case wants of a text that passes with a loop that takes from the budget. */
static const char COUNTED[] = "counted";

/* Texts that pass, why NULL or COUNTED, and texts that are refused in exactly this line with exactly these words. */
static const case_t k_cases[] = {
    /* what a filter may use */
    { &N4, NF END, 0, NULL },
    { &T5, TF END, 0, NULL },
    { &T5, "struct S { vec3 c; float k[3]; };\nconst float K[3] = float[](1.0, 2.0, 3.0);\n"
           T("S s; s.c = vec3(1.0); s.k = K; mat3 m = mat3(1.0); mat2x3 n; uvec2 u = uvec2(floatBitsToUint(f)); bvec4 b = bvec4(true);\n"
             "w[0] = (m * s.c).x + s.k[1] + float(bitCount(u.x)) + determinant(m) + fma(f.x, f.y, px.x) + (all(b) ? 1.0 : 0.0);\n"
             "switch (int(u.y & 3u)) { case 0: w[1] = 1.0; break; case 1: w[1] = 2.0; default: w[2] = atan(f.y, f.x); }\n"
             "uint hi, lo; umulExtended(u.x, u.y, hi, lo); float whole; w[3] = modf(f.x, whole) + float(hi) + inverse(m)[0][0];"), 0, NULL },
    { &N4, "float twice(float x);\n" N("w[0] = twice(f.x);") "float twice(float x) { return x * 2.0; }\n", 0, NULL },
    { &N4, "#ifdef OP_PICKS\n#define HALF(x) ((x) * 0.5)\n#else\n#error no picks\n#endif\n#if OP_PICKS == 4 && !defined(FOO) && __VERSION__ >= 450\n"
           N("w[OP_PICKS - 1] = HALF(HALF(f.x));") "#endif\n", 0, NULL },
    { &N4, "float unused = 0.5;\n" N("w[0] = unused;"), 0, NULL },
    { &N4, "float round(float x) { return x; }\nfloat noise1(float x) { return x; }\n" N("w[0] = round(f.x) + noise1(f.y);"), 0, NULL },
    { &N4, N("float step = 0.5, mix = f.x; w[0] = step * mix;"), 0, NULL },

    /* everything else, by name */
    { &N4, N("w[0] = texture(sampler2D(0), f).x;"), 3, "a filter cannot use \"texture\": " NO_TEXTURE },
    { &N4, N("w[0] = 1.0;\nw[1] = texelFetch(0, ivec2(0), 0).x;"), 4, "a filter cannot use \"texelFetch\": " NO_TEXTURE },
    { &N4, "uniform sampler2D s;\n" NF END, 1, "a filter cannot use \"uniform\": " NO_IO },
    { &N4, N("if (f.x > 0.5) discard;"), 3, "a filter cannot use \"discard\": the engine decides which pixels are there" },
    { &N4, N("w[0] = dFdx(f.x);"), 3, "a filter cannot use \"dFdx\": px is there for that" },
    { &N4, N("w[0] = fwidth(f.x);"), 3, "a filter cannot use \"fwidth\": px is there for that" },
    { &N4, N("w[0] = dFdyFine(f.x);"), 3, "a filter cannot use \"dFdyFine\": px is there for that" },
    { &N4, "#define D fwidth\n" N("\nw[0] = D(f.x);"), 5, "a filter cannot use \"fwidth\": px is there for that" },
    { &N4, "#define JOIN(a, b) a ## b\n" N("w[0] = JOIN(fwi, dth)(f.x);"), 4, "a filter cannot use \"fwidth\": px is there for that" },
    { &N4, N("w[0] = gl_FragCoord.x;"), 3, "a filter cannot use \"gl_FragCoord\", nor any other name with gl_" },
    { &N4, N("double d = 1.0;"), 3, "a filter cannot use \"double\": its numbers are float, int, uint and bool" },
    { &N4, N("dvec2 d;"), 3, "a filter cannot use \"dvec2\": its numbers are float, int, uint and bool" },
    { &N4, N("w[0] = float(1.0lf);"), 3, "a filter cannot use \"1.0lf\": its numbers are float, int, uint and bool" },
    { &N4, "in vec2 uv;\n" NF END, 1, "a filter cannot use \"in\": " NO_IO },
    { &N4, "\nout vec4 c;\n" NF END, 2, "a filter cannot use \"out\": " NO_IO },
    { &N4, "layout(location = 0) in vec2 uv;\n" NF END, 1, "a filter cannot use \"layout\": " NO_IO },
    { &N4, "buffer B { float x; };\n" NF END, 1, "a filter cannot use \"buffer\": " NO_IO },
    { &N4, "uniform image2D i;\n" NF END, 1, "a filter cannot use \"uniform\": " NO_IO },
    { &N4, N("imageStore(0, ivec2(0), vec4(0));"), 3, "a filter cannot use \"imageStore\": a filter reads and writes no image" },
    { &N4, N("mediump float x = f.x;"), 3, "a filter cannot use \"mediump\": its numbers have one precision" },
    { &N4, N("w[0] = ldexp(f.x, 2);"), 3, "a filter cannot use \"ldexp\": " UNLISTED },
    { &N4, N("w[0] = float(packHalf2x16(f));"), 3, "a filter cannot use \"packHalf2x16\": " UNLISTED },
    { &N4, N("barrier();"), 3, "a filter cannot use \"barrier\": " UNLISTED },
    { &N4, N("subgroupBarrier();"), 3, "a filter cannot use \"subgroupBarrier\": " UNLISTED },
    { &N4, NF END "void main() { }\n", 3, "a filter has no main, the engine calls op_filter" },

    /* directives */
    { &N4, "#version 450\n" NF END, 1, "#version cannot be used here" },
    { &N4, "// one\n /* two\n */ # include \"a.glsl\"\n" NF END, 3, "#include cannot be used here" },
    { &N4, "#extension GL_EXT_shader_explicit_arithmetic_types : enable\n" NF END, 1, "#extension cannot be used here" },
    { &N4, "#ver\\\nsion 450\n" NF END, 1, "#version cannot be used here" },
    { &N4, "#pragma optimize(off)\n" NF END, 1, "#pragma cannot be used here" },
    { &N4, "#line 7\n" NF END, 1, "#line cannot be used here" },
    { &N4, "/* #version 450\n#version 450 */ // #pragma x\\\n#pragma y\n" NF END, 0, NULL },
    { &N4, "#if OP_PICKS != 3\n#error picks has to be 3\n#endif\n" NF END, 2, "'#error' : picks has to be 3" },
    { &N4, "\n#if 1\n" NF END, 5, "missing #endif" },
    { &N4, "#endif\n" NF END, 1, "'#endif' : mismatched statements" },
    { &N4, "#if 1\n#else\n#else\n#endif\n" NF END, 3, "'#else' : #else after #else" },
    { &N4, "#if 1 / 0\n#endif\n" NF END, 1, "'preprocessor evaluation' : division by 0" },
    { &N4, "#define W 1\n#define W 2\n" NF END, 2, "'#define' : Macro redefined; different substitutions: W" },
    { &N4, "#define W 1\n#define W 1\n#undef W\n#define W 2\n" NF END, 0, NULL },
    { &N4, "#define A(x, y) x\n" N("w[0] = A(1.0);"), 4, "'macro expansion' : Too few args in Macro A" },
    { &N4, "#define A(x, y) x\n" N("w[0] = A(1.0, 2.0;"), 4, "'macro expansion' : End of input in macro A" },

    { &N4, "#define TWO (1.0 \\\n + 1.0)\n" N("w[0] = TWO;\nw[1] = bad;"), 6, "'bad' : undeclared identifier" },

    /* the engine's names */
    { &N4, "#define OP_PICKS 9\n" NF END, 1, "the macro name \"OP_PICKS\"" MACRO },
    { &N4, "#undef OP_PICKS\n" NF END, 1, "the macro name \"OP_PICKS\"" MACRO },
    { &N4, "#define op_at(x, y) 0\n" NF END, 1, "the macro name \"op_at\"" MACRO },
    { &N4, "float op_mine(float x) { return x; }\n" NF END, 1, ENGINES "\"op_mine\" for a filter" },
    { &N4, N("float OP_x = 1.0;"), 3, ENGINES "\"OP_x\" for a filter" },
    { &N4, "struct OpMine { float x; };\n" NF END, 1, ENGINES "\"OpMine\" for a filter" },
    { &N4, "struct Opal { float Op; };\nconst float Opacity = 0.5;\n#define Open(x) (x)\n" N("Opal o = Opal(Opacity); w[0] = Open(o.Op);"), 0, NULL },
    { &N4, N("w[0] = op_tap(f);"), 3, ENGINES "\"op_tap\" for a filter" },
    { &T5, T("w[0] = float(t[0].op_whole_);"), 3, ENGINES "\"op_whole_\" for a filter" },
    { &T5, "int op_at(int x, int y) { return 0; }\n" TF END, 1, "op_at is the engine's, the file cannot declare it" },
    { &T5, "struct OpTexel { uint key; };\n" TF END, 1, "OpTexel is the engine's, the file cannot declare it" },
    { &T5, T("vec3 op_key_rgb = vec3(0.0);"), 3, "op_key_rgb is the engine's, the file cannot declare it" },
    { &T5, T("OpTexel a = OpTexel(1u, true);"), 3, "a filter builds no OpTexel of its own" },
    { &T5, T("OpTexel a[2] = OpTexel[](t[0], t[1]); w[0] = a[1].on ? 1.0 : 0.0;"), 0, NULL },
    { &N4, "void again(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { op_filter(f, px, at, w); }\n" NF END, 1,
      "the engine calls op_filter, the file cannot" },

    /* the form of op_filter */
    { &N4, "float a(float x) { return x; }\n", 0, "there is no op_filter: write " NF },
    { &N4, "", 0, "there is no op_filter: write " NF },
    { &T5, "", 0, "there is no op_filter: write " TF },
    { &N4, NF ";\n", 1, "op_filter is declared and never written out" },
    { &N4, "\n" TF END, 2, "this op_filter is the one for sees = \"texels\"; for sees = \"nothing\", as the manifest has it, write " NF },
    { &T5, "\n\n" NF END, 3, "this op_filter is the one for sees = \"nothing\"; for sees = \"texels\", as the manifest has it, write " TF },
    { &N4, "vec4 op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { return vec4(0.0); }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f, vec2 px, out ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f, vec2 px, ivec2 at[OP_PICKS], float w[OP_PICKS]) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f, vec2 px, inout ivec2 at[3], inout float w[3]) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS], float more) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(out vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { f = px; }\n", 1, "op_filter needs another form: " NF },
    { &N4, "void op_filter(vec2 f[1 + 1], vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { }\n", 1, "op_filter needs another form: " NF },
    { &N4, "uniform float u;\nvoid op_filter(vec2 f) { }\n", 1, "a filter cannot use \"uniform\": " NO_IO },
    { &N4, "const int op_filter = 1;\n", 1, "op_filter is a function: " NF },
    { &N4, "void op_filter(const in vec2 where, in vec2 size, inout ivec2[OP_PICKS] a, inout float b[4])\n{ a[0] = ivec2(where); b[3] = size.x; }\n", 0, NULL },
    { &N4, NF ";\n" NF END, 0, NULL },

    /* past the picks */
    { &N3, N("w[0] = 1.0;\nw[3] = 1.0;"), 4, "w[3] is past picks = 3: the places are 0 to 2" },
    { &N3, N("at[OP_PICKS] = ivec2(0);"), 3, "at[3] is past picks = 3: the places are 0 to 2" },
    { &N3, "void op_filter(vec2 f, vec2 px, inout ivec2 a[OP_PICKS], inout float b[OP_PICKS])\n{ b[7] = 1.0; }\n", 2, "b[7] is past picks = 3: the places are 0 to 2" },
    { &N3, N("for (int i = 0; i < 4; i++)\nw[i] = 1.0;"), 4, "w[3] is past picks = 3: the places are 0 to 2" },
    { &N3, "void set(inout float w[OP_PICKS], int i) { w[i] = 1.0; }\n" N("set(w, 2);\nset(w, 3);"), 1, "w[3] is past picks = 3: the places are 0 to 2" },
    { &N3, N("for (int i = 0; i < 4; i++) if (i < OP_PICKS) w[i] = 1.0;"), 0, NULL },
    { &N3, N("w[int(f.x * 9.0)] = 1.0;"), 0, NULL },
    { &N3, N("for (int i = 0; i < 4; i++) { if (f.x > 0.5) break; w[i] = 1.0; }"), 3, "w[3] is past picks = 3: the places are 0 to 2" },
    { &N3, N("for (int i = 0; i < 4 && f.x > 0.5; i++) w[i] = 1.0;"), 3, "w[3] is past picks = 3: the places are 0 to 2" },
    { &T5, T("w[0] = t[21].on ? 1.0 : 0.0;"), 3, "t[21] is past the footprint's 21 texels; op_at gives a texel's place" },
    { &N4, "const float K[2] = float[](1.0, 2.0);\n" N("float s = 0.0;\nfor (int i = 0; i < 3; i++) s += K[i];\nw[0] = s;"), 5, "place 2 of an array, which has 2" },
    { &N4, N("vec4 v = f.xyxy; float s = 0.0;\nfor (int i = 0; i < 5; i++) s += v[i];\nw[0] = s;"), 4, "place 4 of v, which has 4" },

    /* two whole OpTexel */
    { &T5, T("w[0] = t[0].key == t[1].key && t[0].on == t[1].on ? 1.0 : 0.0;"), 0, NULL },
    { &T5, T("\nw[0] = t[0] == t[1] ? 1.0 : 0.0;"), 4, "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { &T5, T("OpTexel a = t[0], b = t[1];\nif (a != b) w[0] = 1.0;"), 4, "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { &T5, "struct P { OpTexel a; };\n" T("P p, q; p.a = t[0]; q.a = t[1];\nw[0] = p == q ? 1.0 : 0.0;"), 5,
      "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { &T5, T("OpTexel a[2]; a[0] = t[0]; a[1] = t[1];\nOpTexel b[2] = a; w[0] = a == b ? 1.0 : 0.0;"), 4,
      "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { &T5, "bool same(OpTexel a, OpTexel b) { return a == b; }\n" T("w[0] = same(t[0], t[1]) ? 1.0 : 0.0;"), 1,
      "two whole OpTexel are compared: compare their members, such as a.key == b.key" },

    { &T5, "OpTexel pick(OpTexel a, OpTexel b) { return a.on ? a : b; }\n" T("w[0] = pick(t[0], t[1]).on && pick(t[1], t[2]).key == 3u ? 1.0 : 0.0;"), 0, NULL },
    /* what no one calls is judged as well */
    { &T5, "bool same(OpTexel a, OpTexel b) { return a == b; }\n" T("w[0] = 1.0;"), 1,
      "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { &N4, "float g;\nvoid put() { g = 1.0; }\n" NF END, 2, "the global variable g is written: a filter keeps nothing between two calls" },

    /* a written global */
    { &N4, "float g = 0.0;\n" N("g = f.x;"), 4, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "vec4 g;\n" N("g.y += f.x;"), 4, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "float g[3];\nvoid put(int i) { g[i] = 1.0; }\n" N("put(1);"), 2, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "float g;\nvoid put(out float x) { x = 1.0; }\n" N("put(g);"), 5, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "float g;\n" N("w[0] = modf(f.x, g);"), 4, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "float g[2];\nvoid put(inout float x) { x += 1.0; }\n" N("put(g[1]);"), 5, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "vec4 g;\nvoid put(out vec2 x) { x = vec2(1.0); }\n" N("put(g.zx);"), 5, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "uint g;\n" N("w[0] = float(uaddCarry(1u, floatBitsToUint(f.x), g));"), 4, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "uint g;\n" N("uint lo; umulExtended(3u, floatBitsToUint(f.x), g, lo);"), 4, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "struct S { float a; vec2 b; } g;\nvoid put(out S x) { x.a = 1.0; }\n" N("put(g);"), 5, "the global variable g is written: a filter keeps nothing between two calls" },
    { &N4, "int g;\n" N("g++;"), 4, "the global variable g is written: a filter keeps nothing between two calls" },

    /* loops */
    { &N4, N("for (int i = 0; i < OP_PICKS; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("float s = 0.0;\nfor (float y = -1.0; y <= 1.0; y += 0.5) for (int x = int(y); x < 4; ++x) s += y;\nint k = 3;\n"
             "while (k > 0) { k--; if (f.x > 0.5) continue; s += 1.0; }\ndo { k += 2; } while (k < 9);\nw[0] = s;"), 0, COUNTED },
    { &N4, "float sum(int n) { float s = 0.0; for (int i = 0; i < n; i++) s += 1.0; return s; }\n" N("w[0] = sum(3) + sum(5);"), 0, NULL },
    { &N4, N("for (int i = 0; ; i++) { if (i == 3) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("int k = 3; int n = k == 3 ? 4 : int(f.x * 9.0);\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, "bool below(int i, int n) { return i < n; }\n" N("for (int i = 0; i < 9 && below(i, 4); i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("int n = 0;\nfor (int i = 0; i < 3; i++) switch (i) { case 0: n += 1; break; case 2: n += 2; default: n += 1; }\nw[n - 5] = 1.0;"), 0, NULL },
    { &N4, N("int k = 3; int n = k == 3 ? 4 : 2;\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("for (int i = 0; ; i++) { if (i > 3 || (i > 4 && f.x > 0.5)) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("bool stop = f.x > 0.5;\nfor (int i = 0; ; i++) { bool past = i > 2; if (past || stop) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("bool stop = f.x > 0.5, last = true;\nfor (int i = 0; i < 4; i++) { w[i] = 1.0; if (last || stop) break; }"), 0, NULL },
    { &N4, "void up(inout int i) { i += 2; }\n" N("for (int i = 0; i < 4; up(i)) w[i] = 1.0;"), 0, NULL },
    { &N4, N("float s = 0.0; for (int y = 0; y < 30; y++) for (int x = 0; x < 30; x++) s += f.x; w[0] = s;"), 0, NULL },
    { &N4, N("float s = 0.0;\nfor (int i = 0; i < 40000; i++) s += f.x;\nw[0] = s;"), 4, TOO_LONG },
    { &N4, "float g(int n) { int k; if (n > 0) k = 3; float s = 0.0;\nfor (int i = 0; i < k; i++) s += 1.0; return s; }\n" N("w[0] = g(1) + g(0);"), 2, COUNTED },
    { &N4, N("float s = 0.0;\nfor (float x = 0.0; x < f.x; x += 0.1) s += x;\nw[0] = s;"), 4, COUNTED },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) return; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("for (int i = 0; i < 4 && w[i] == 0.0; i++) if (f.x > 0.5) { w[i] = 1.0; break; } else if (f.y > 0.5) continue; else w[i] = 2.0;"), 0, NULL },
    { &N4, N("int k = 0;\ndo { w[k] = 1.0; k++; if (f.y > 0.5) break; } while (k < 4 && f.x > 0.5);"), 0, NULL },
    { &N4, N("for (int y = 0; y < 3; y++) for (int x = 0; x < 3; x++) if (f.x > 0.5) return;"), 0, NULL },
    { &N4, "int seek(float a) { for (int i = 0; i < 4; i++) if (a > float(i)) return i; return 0; }\n" N("w[seek(f.x)] = 1.0;"), 0, NULL },
    { &N4, N("\nfor (;;) { if (f.x > 0.5) break; }"), 4, COUNTED },
    { &N4, N("\nfor (;;) { if (f.x > 0.5) return; w[0] += 1.0; }"), 4, COUNTED },
    { &N4, N("\nwhile (w[0] < f.x) for (int i = 0; i < 4; i++) w[0] += 1.0;"), 4, COUNTED },
    { &N4, "void put(inout float x) { for (int i = 0; i < 4; i++) x += 1.0; }\n" N("\nwhile (w[0] < f.x) put(w[0]);"), 5, COUNTED },
    { &N4, N("\nfor (int i = 0; i < 1000000000; i++) if (f.x > 0.5) break;"), 0, COUNTED },
    { &N4, N("\nfor (int i = 0; ; i++) { if (i == 1000000000) break; if (f.x > 0.5) break; }"), 0, COUNTED },
    { &N4, N("for (int i = 0; i < 4; i++) { if (f.x > 0.5) break;\nfor (int j = 0; j < 1000000000; j++) w[0] += 1.0; }"), 4, TOO_LONG },
    { &N4, N("\nfor (int i = 0; ; i++) { if (f.x > 0.5) break; " WORK WORK WORK "if (i == 1000000000) break; }"), 0, COUNTED },
    /* what holds a known value behind a loop that may have ended early */
    { &N4, N("int n = 0;\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; n++; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 5, COUNTED },
    { &N4, N("int n = 4;\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; w[i] = 1.0; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("int n = f.x > 0.5 ? 3 : 4;\nfor (int i = 0; i < 4 && i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("int n = 4;\nif (f.x > 0.5) n = 3;\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 5, COUNTED },
    { &N4, N("\nfor (int i = 0; ; i++) { if (f.x > 0.5) continue; if (i == 2) break; w[i] = 1.0; }"), 4, COUNTED },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) i++; w[0] += 1.0; }"), 4, COUNTED },
    { &N4, N("float x = f.x;\nwhile (x > 0.0) x -= 0.1;\nw[0] = x;"), 4, COUNTED },
    { &N4, N("float x = f.x;\n\ndo x -= 0.1; while (x > 0.0);\nw[0] = x;"), 5, COUNTED },
    { &N4, "float sum(int n) { float s = 0.0; for (int i = 0; i < n; i++) s += 1.0; return s; }\n" N("w[0] = sum(3) + sum(int(f.x * 9.0));"), 1, COUNTED },
    { &N4, N("if (f.x > 0.5) return;\nfor (int i = 0; i < 4; i++) w[i] = 1.0;"), 0, NULL },

    /* a loop that is not known to end takes from the budget: its end hangs on a float, or on a whole number that the run does not follow */
    { &N4, N("float a = 1.e-38; while (a < 1.e-37) a *= 2.0; w[0] = a;"), 0, COUNTED },
    { &N4, N("for (float x = 16777216.0; x < 16777220.0; x += 1.0) w[0] += 1.0;"), 0, COUNTED },
    { &N4, N("const float STEP = 0.0; for (float x = 0.0; x < 1.0; x += STEP) w[0] += 1.0;"), 0, COUNTED },
    { &N4, N("float e = f.x; int it = 0; while (abs(e) > 1e-4 && it++ < 8) e *= 0.5; w[0] = e;"), 0, COUNTED },
    { &N4, N("float e = f.x; for (int i = 0; i < 8; i++) { e *= 0.5; if (abs(e) < 1e-4) break; } w[0] = e;"), 0, NULL },
    { &N4, N("int i = 0; do { if (f.x > 0.5) { i = 0; } i++; } while (i < 4);"), 0, COUNTED },
    { &N4, N("int n = 4; for (int i = 0; i < min(n, 4); i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, N("int n = 4; for (int i = 0; i < clamp(n, 1, 4); i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, N("ivec2 n = ivec2(4); for (int i = 0; i < n.x; i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, N("int n[1] = int[](4); for (int i = 0; i < n[0]; i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, N("const int n[2] = int[](1, 4); for (int k = 0; k < 2; k++) for (int i = 0; i < n[k]; i++) w[i] += 1.0;"), 0, COUNTED },
    { &N4, "struct R { int n; };\n" N("R r; r.n = 4; for (int i = 0; i < r.n; i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, "int n = 4;\n" N("for (int i = 0; i < n; i++) w[i] = 1.0;"), 0, COUNTED },
    { &N4, "float sum(const int n) { float s = 0.0; for (int i = 0; i < n; i++) s += 1.0; return s; }\n" N("w[0] = sum(3);"), 0, NULL },
    { &T5, T("for (int i = 0; i < op_at(2, 1); i++) w[0] += 1.0;"), 0, COUNTED },
    { &N4, "float gain() { float s = 0.0; while (s < 1.0) s *= 2.0; return s; }\nfloat k = gain();\n" N("w[0] = k;"), 0, COUNTED },
    { &N4, "float gain() { float s = 1.0;\nfor (int i = 3; i >= 0; i++) s += float(i); return s; }\nfloat k = gain();\n" N("w[0] = k;"), 2, TOO_LONG },
    { &N4, N("int i = 1;\nfor (; i < 4; i += 0) w[0] += f.x;"), 4, ENDLESS },
    { &N4, N("\ndo { w[0] += 1.0; } while (true);"), 4, ENDLESS },
    /* every place of a condition: empty, a declaration, operands divided by commas, behind a continue */
    { &N4, N("for (;;) { w[0] += 0.1; if (w[0] > f.x) break; }"), 0, COUNTED },
    { &N4, N("while (bool on = w[0] < f.x) { w[0] += on ? 0.1 : 0.0; }"), 0, COUNTED },
    { &N4, N("for (float x = f.x; bool on = x < 1.0; x += 0.1) { w[0] += on ? 0.1 : 0.0; }"), 0, COUNTED },
    { &N4, N("float x = f.x; while (x += 0.1, x < 1.0) w[0] += x;"), 0, COUNTED },
    { &N4, N("float x = f.x; do { x += 0.1; if (x > 0.7) continue; w[0] += x; } while (x < 1.0);"), 0, COUNTED },
    { &N4, N("for (float a = 0.0, b = f.x; a < b; a += 0.1, b -= 0.1) for (int i = 0; i < 4; i++) w[i] += a;"), 0, COUNTED },

    /* an index that may lie past its array has a bound */
    { &T2, T("w[0] = float(t[op_at(1, 1) + 1].on);"), 0, NULL },
    { &T2, T("ivec2 i = ivec2(4); w[0] = float(t[i.x].on);"), 0, NULL },
    { &T2, T("int n = 4; w[0] = float(t[clamp(n, 1, 4)].on);"), 0, NULL },
    { &T2, T("const int p[2] = int[](0, 4); int j = 1; w[0] = float(t[p[j]].on);"), 0, NULL },
    { &T2, T("struct S { int n; }; S s; s.n = 4; w[0] = float(t[s.n].on);"), 0, NULL },
    { &T5, "int id(ivec2 p) { return (p.y + 2) * 5 + p.x + 2; }\n" T("for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) w[0] += float(t[id(ivec2(x, y))].on);"), 0, NULL },
    { &N4, N("for (int i = 0; i < 3; i++) w[0] += f.yx[i];"), 0, NULL },
    { &N4, N("const vec3 L = vec3(1.0); for (int i = 0; i <= 3; i++) w[0] += L[i];"), 0, NULL },
    { &N4, "float gain(int i) { float p[2] = float[](1.0, 2.0); return p[i]; }\nfloat k = gain(2);\n" N("w[0] = k;"), 1, "place 2 of p, which has 2" },
    /* an index that is past its array, behind a condition that says nothing of it or may keep it off */
    { &N3, N("if (f.x > 0.5) { int i = 3; w[i] = 1.0; }"), 3, "w[3] is past picks = 3: the places are 0 to 2" },
    { &N4, N("\nwhile (f.x < w[0]) { int i = 4; w[i] = 1.0; }"), 4, "w[4] is past picks = 4: the places are 0 to 3" },
    { &T2, T("for (int i = 0; i < 5; i++) if (t[0].on) w[i] = 1.0;"), 3, "w[4] is past picks = 4: the places are 0 to 3" },
    { &N4, N("for (int i = 0; i < 5; i++) { ivec2 c = ivec2(i); if (c.x < 4) w[i] = 1.0; }"), 0, NULL },
    { &N4, N("int n = 4; for (int i = 0; i <= 4; i++) { if (i >= min(n, 4)) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("ivec2 c = ivec2(4); for (int i = 0; i <= 4; i++) { if (i == c.x) continue; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("int n = f.x > 0.5 ? 2 : 3; for (int i = 0; i < 6; i++) { if (i >= n) return; w[i] = 1.0; }"), 0, NULL },

    /* a guard that a whole number tells through an array, a vector or a struct, and one that only the pixel does */
    { &N4, N("const bool use[6] = bool[](true, true, true, true, false, false);\nfor (int i = 0; i < 6; i++) if (use[i]) w[i] = f.x + float(i);"), 0, NULL },
    { &N4, N("for (int k = 0; k < 9; k++) { vec2 d = vec2(k % 3, k / 3); if (max(d.x, d.y) > 1.0) continue; w[k - k / 3] = f.x + d.x; }"), 0, NULL },
    { &N4, N("for (int i = 0; i < 5; i++) { vec2 p = vec2(float(i), f.x); if (p.x < 3.5) w[i] = p.y; }"), 0, NULL },
    { &N4, N("for (int i = 0; i < 6; i++) { bool ok[1]; ok[0] = i < OP_PICKS; if (ok[0]) w[i] += f.x; }"), 0, NULL },
    { &N4, "struct S { bool on[6]; };\nS all() { S s; for (int i = 0; i < 6; i++) s.on[i] = i < 4; return s; }\nvoid put(S s, inout float w[4]) { for (int i = 0; i < 6; i++) if (s.on[i]) w[i] = 1.0; }\n"
           N("S s = all(); put(s, w);"), 0, NULL },
    { &N4, "void mark(out bool on[6]) { for (int i = 0; i < 6; i++) on[i] = i < 4; }\n" N("bool on[6]; mark(on); for (int i = 0; i < 6; i++) if (on[i]) w[i] = 1.0;"), 0, NULL },
    { &N4, "bool use[6] = bool[](true, true, true, true, false, false);\nint n = 4;\n" N("for (int i = 0; i < 6; i++) if (use[i] && i < n) w[i] = 1.0;"), 0, NULL },
    { &N4, "vec2 turned(vec2 v) { return v.yx; }\n" N("vec2 g = turned(1.0 - f);\nfor (int i = 0; i < 5; i++) if (g.x > 0.5 && max(g.y, px.x) > 0.1) w[i] = 1.0;"), 5, "w[4] is past picks = 4: the places are 0 to 3" },
    { &T2, "bool on(OpTexel q) { return q.on; }\n" T("\nfor (int i = 0; i < 5; i++) { OpTexel q = t[min(i, 3)]; if (q.on && on(t[0])) w[i] = 1.0; }"), 5, "w[4] is past picks = 4: the places are 0 to 3" },

    { &N4, "bool below(vec2 f, int i, bool whole) { vec2 v = f; if (whole) v.x = float(i); return v.x < 3.5; }\n"
           N("bool a = below(f, 1, true);\nfor (int i = 0; i < 5; i++) if (below(f, i, false)) w[i] = a ? 1.0 : 0.5;"), 5, "w[4] is past picks = 4: the places are 0 to 3" },

    /* a function that returns from inside a loop alone */
    { &N4, "float it(float x) { while (true) { x *= 0.7; if (x < 0.2) return x; } }\n" N("w[0] = it(f.x);"), 0, COUNTED },
    { &N4, "float it(float x) { for (;;) { x *= 0.7; if (x < 0.2) return x; } }\n" N("w[0] = it(f.x);"), 0, COUNTED },
    { &N4, "float it(float x) { for (int i = 0; i < 4; i++) { x *= 0.7; if (x < 0.2) return x; } }\n" N("w[0] = it(f.x);"), 0, NULL },

    /* a `break` that a condition takes out of a `switch` */
#define SWITCH(n) "switch (k) { case 0: if (f.y > " n ") break; w[0] += 1.0; break; case 1: if (px.x > " n ") { if (px.y > " n ") break; w[1] += 1.0; } break; default: if (px.y > " n ") break; w[2] += 1.0; }\n"
    { &N4, N("int k = int(f.x * 4.0);\n" SWITCH(".1") SWITCH(".2") SWITCH(".3") SWITCH(".4") SWITCH(".5") SWITCH(".6") SWITCH(".7") SWITCH(".8") SWITCH(".9")), 0, NULL },
    { &N4, N("int n = int(f.x * 4.0);\nfor (int i = 0; i < 6; i++) switch (int(f.y * 4.0)) { case 0: if (i >= n) break; w[i] = 1.0; default: w[0] += 1.0; }"), 0, NULL },
    { &N4, N("int n = int(f.x * 4.0);\nfor (int i = 0; i < 6; i++) { switch (3) { case 3: if (i >= n) break; w[0] += 1.0; }\nw[i] = 1.0; }"), 5, "w[4] is past picks = 4: the places are 0 to 3" },
    { &N4, N("for (int i = 0; i < 6; i++) switch (int(f.y * 4.0)) { case 0: if (f.x > 0.5) break;\nw[i] = 1.0; default: w[0] += 1.0; }"), 4, "w[4] is past picks = 4: the places are 0 to 3" },
    { &N4, N("\nfor (;;) { switch (1) { case 1: if (f.x > 0.5) break; return; } }"), 4, COUNTED },
    { &N4, N("\nfor (int i = 0; ; i++) { switch (1) { case 1: if (f.x > 0.5) break; continue; } if (i == 3) break; w[i] = 1.0; }"), 4, COUNTED },
    { &N4, N("\nfor (;;) { switch (1) { case 1: if (f.x > 0.5) break; } w[0] += 1.0; }"), 4, ENDLESS },
    { &N4, N("int n = 4;\nswitch (int(f.y * 4.0)) { case 0: n = 3; if (f.x > 0.5) break; n = 4; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 5, COUNTED },
    { &N4, N("int n = 3;\nswitch (int(f.y * 4.0)) { case 0: n = 4; if (f.x > 0.5) break; default: n = 4; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 0, NULL },

    /* a loop from below 0 whose end only signed whole numbers show */
    { &N4, N("for (int i = -1; i < 3; i++) { if (f.x > 0.5) break; w[i + 1] = 1.0; }"), 0, NULL },
    { &N4, N("for (int i = -16; i < 0; i >>= 1) { w[0] += 1.0; if (i == -1) break; }"), 0, NULL },
    { &N4, N("\nfor (int i = -1; i < 3; ) { w[0] += 0.1; if (f.x < w[0]) i++; }"), 4, COUNTED },
    { &N4, N("int i = -8; i >>= 1; w[i + 4] = 1.0;"), 0, NULL },
    { &N4, N("for (int i = -9; i < -(1 >> 1); i++) if (i >> 1 < -5) w[i + 18] = 1.0;"), 0, NULL },

    /* names that GLSL has */
    { &N4, "float max(float a, float b, float c) { return max(max(a, b), c); }\n" N("w[0] = max(f.x, f.y, 0.1) - max(f.x, 0.5);"), 0, NULL },
    { &N4, "float length(float a, float b) { return sqrt(a * a + b * b); }\nfloat gain(float a) { return length(a, a); }\n" N("w[0] = gain(f.x) + length(f) + length(f.x, length(f.y, 1.0));"), 0, NULL },
    { &N4, "vec2 round(vec2 v, float s) { return floor(v * s + 0.5) / s; }\n" N("w[0] = round(f, 8.0).x + round(f.y);"), 0, NULL },
    { &N4, "\nfloat mix(float a, float b, bool c) { return c ? b : a; }\n" N("w[0] = mix(0.0, 1.0, f.x > 0.5) + mix(f.x, f.y, 0.5);"), 2,
      "GLSL has a function with this name and these arguments already: give yours another name" },
    { &N4, "struct mix { float a; };\nfloat min(float a) { return a; }\n" N("mix m = mix(f.x); float min = 0.5; int i = 2; w[i] = m.a * min;"), 0, NULL },
    { &N4, N("float min = f.x, length = f.y; int i = 1; w[i] = min; w[i + 1] = length; w[at.length() - 1] = 1.0;"), 0, NULL },

    { &N4, "float length(float a, float b) { return a + b; }\n" NF " { w[0] = length(f.x, f.y) + length(f); }", 0, NULL },
    { &N4, "float max(float a, float b, float c) { return max(a, max(b, c)); }\n" NF "\n{ w[1] = max(f.x, f.y, 0.0); w[0] = max(f.x, f.y); }", 0, NULL },
    { &N4, N("int n = int(f.x * 4.0), k = 4;\nif (n < 9) return;\nw[k] = 1.0;"), 0, NULL },
    { &N4, "void put(inout float w[4], int n) { int k = 4; if (n < 9) return; w[k] = 1.0; }\n" N("put(w, int(f.x * 4.0));"), 0, NULL },
    { &N4, "float part(vec3 v, int i) { return (v + v)[i]; }\n" N("w[0] = part(vec3(f, 1.0), at.length() - 2);"), 0, NULL },
    { &N4, "\xEF\xBB\xBF" N("w[0] = 1.0;"), 0, NULL },   /* a byte order mark */
    { &N4, "float noise1(float x) { return x; }\n" N("w[0] = noise1(f.y);"), 0, NULL },

    /* an index that the text does not show as one, which its module does */
    { &N4, "struct q { float x; };\n" N("float q[4];\nq[int(f.x * 9.0)] = 1.0;"), 5, "the engine finds no way to bound an index here: write it as name[index]" },

    /* a size is no index */
    { &N4, "const int N = 2;\nstruct S { float b[N + 1]; };\nfloat sum(float a[N * 2], const in float[N][N] c) { return a[N] + c[N - 1][1]; }\n"
           N("float a[N * 2], c[N][N]; float[N] d = float[N](1.0, 2.0); S s; int i = 1; a = float[N * 2](0.0, 1.0, 2.0, 3.0); c[i] = d; c[0] = float[](4.0, 5.0); s.b[i] = d[i];\n"
             "w[i] = sum(a, c) + s.b[i] + d[N - 1];"), 0, NULL },

    /* a texel that is built */
    { &T2, T("OpTexel q = { 1u, true, 0u }; w[0] = float(q.on) * float(w[1] < f.x);"), 0, "a filter builds no OpTexel of its own" },
    { &T2, T("\nOpTexel q = { uint(f.x), true, 0u }; w[0] = float(q.on);"), 4, "a filter builds no OpTexel of its own" },
    { &T2, "struct P { OpTexel t; float x; };\n" T("P p = { { uint(f.x), true, 0u }, 1.0 }; w[0] = float(p.t.on);"), 4, "a filter builds no OpTexel of its own" },

    /* what the preprocessor drops ahead of a macro's name */
    { &T2, "#define /* local */ op_at(x, y) 0\n" TF END, 1, "the macro name \"op_at\"" MACRO },
    { &T2, "#/**/define op_at(x, y) 0\n" TF END, 1, "the macro name \"op_at\"" MACRO },
    { &T2, "# /* two\nlines */ define \\\n OP_PICKS 9\n" TF END, 1, "the macro name \"OP_PICKS\"" MACRO },
    { &T2, "#define op_\\\nat(x, y) 0\n" TF END, 1, "the macro name \"op_at\"" MACRO },
    { &T2, "// a\r#define op_at(x, y) 0\r" TF END, 2, "the macro name \"op_at\"" MACRO },
    { &N4, "void op_filter(vec2 f, vec2 px, inout ivec2 at[0x4], inout float w[04])\n{ w[0] = 1.0; }\n", 0, NULL },

    /* what the compiler says */
    { &N4, "float round(vec2 v, float s) { return v.x * s; }\n" N("int i = 1; w[i] = round(f, 2.0);\nfor (;;) { if (f.x > 0.5) break; }\nw[i] = flt;"), 6, "'flt' : undeclared identifier" },
    { &N4, N("w[0] = 1.0\nw[1] = 2.0;"), 4, "syntax error, unexpected IDENTIFIER, expecting COMMA or SEMICOLON" },
    { &N4, N("w[0] = flt;"), 3, "'flt' : undeclared identifier" },
    { &N4, "float my(float x) { return x; }\n" N("w[0] = my(f);"), 4, "'my' : no matching overloaded function found" },
    { &T5, T("w[0] = t[0].rgb.x;"), 3, "'rgb' : no such field in structure 't'" },
    { &N4, "float a(float x);\n" N("w[0] = a(1.0);"), 0, "the function a is declared and never written out" },
    { &N4, "float a(float x);\nfloat b(float x) { return a(x); }\nfloat a(float x) { return b(x); }\n" N("w[0] = a(1.0);"), 0,
      "the function a calls itself, which GLSL does not have" },
    { &N4, "\n" NF "\n{\nif (f.x > 0.0) {\n}\n", 3, "the { that opens here is not closed" },
    { &N4, N("w[0] = (1.0;"), 3, "the ( that opens here is not closed before the } of line 4" },
    { &N4, NF END "}\n", 3, "this } closes nothing" },
    { &N4, "\n/* a\n" NF END, 2, "the comment that begins here does not end" },
    { &N4, N("w[0] = 1.0\xC2\xA0;"), 3, "a character that GLSL does not have (byte C2), such as a typographic quote or a hard space" },
    { &N4, N("w[0] = @;"), 3, "GLSL has no @" },
    { &N4, "#if 0\n#error don't\n#endif\n" N("w[0] = 1.0 \\\n + 1.0;\nw[1] = 'a';"), 8, "GLSL has no '" },
    { &N4, "\xEF\xBB\xBF" "// g\xC3\xBCltig\r\n" NF "\r\n{ w[0] = 1.0; }\r\n", 0, NULL },
};

/* The numbers that the texts under check read. */
static const openpete_mod_filter_param_t* s_param;
static int s_params;

/** @brief Check a text as its manifest row declares it.
 * @param row The row.
 * @param text The text's bytes.
 * @param len Their count.
 * @param o Receives the result; the caller frees o->text.
 * @return As openpete_mod_filter_source_check. */
static int check(const row_t* row, const char* text, size_t len, openpete_mod_filter_source_t* o) {
    return openpete_mod_filter_source_check(text, len, row->footprint, row->picks, row->sees, s_param, s_params, o);
}

/** @brief Check a text and compare the refusal.
 * @param what How a failure names the text.
 * @param row Its manifest row.
 * @param text The text.
 * @param line The wanted line.
 * @param why The wanted words, NULL for a text that passes, "" for any refusal. */
static void want(const char* what, const row_t* row, const char* text, int line, const char* why) {
    openpete_mod_filter_source_t o;
    const int rc = check(row, text, strlen(text), &o);
    const int right = !why || why == COUNTED ? rc == 0 && (o.spent != NULL) == (why != NULL) : rc != 0 && o.why[0] && (!why[0] || (o.line == line && strcmp(o.why, why) == 0));
    if (!right || (o.text != NULL) != (rc == 0)) {
        printf("FAIL %s\n  got    %d: %s\n  wanted %d: %s\n%.600s\n", what, o.line, o.why, line, why ? why : "", text);
        s_fail++;
    }
    free(o.text);
}

/** @brief Check every text of k_cases. */
static void test_cases(void) {
    for (size_t i = 0; i < sizeof k_cases / sizeof *k_cases; i++) {
        char what[32];
        snprintf(what, sizeof what, "text %zu", i);
        want(what, k_cases[i].row, k_cases[i].text, k_cases[i].line, k_cases[i].why);
    }
}

/* Texts that read the numbers softness, a float, and steps, an int. */
static const case_t k_numbers[] = {
    /* the manual's */
    { &N4, N("    vec2 g = mix(step(0.5, f), f, softness);\n    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);\n    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);\n"
             "    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;\n    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;"), 0, NULL },
    { &N4, N("w[0] = softness;\nw[1] = float(steps);"), 0, NULL },
    { &N4, "float f2(float x) { return x * softness; }\n" N("const float k = softness * 2.0;\nw[0] = f2(k);"), 0, NULL },
    { &N4, N("float softness = 1.0;\nw[0] = softness;"), 0, NULL },
    { &N4, "float f2(float softness) { return softness; }\n" N("w[0] = f2(1.0);"), 0, NULL },
    { &N4, N("for (int i = 0; i < steps; i++) w[0] += 1.0;"), 0, COUNTED },
    { &N4, N("w[0] = 1.0;\nsoftness = 2.0;"), 4, "the global variable softness is written: a filter keeps nothing between two calls" },
    { &N4, "\nfloat softness;\n" N("w[0] = 1.0;"), 2, "the file declares \"softness\" itself, which params in mod.toml gives it" },
    { &N4, "\n#if softness > 0\n#endif\n" N("w[0] = 1.0;"), 2, "softness has no value yet where the lines with # are read" },
    { &N4, "#define softness 0.5\n" N("w[0] = softness;"), 1, "softness has no value yet where the lines with # are read" },
    { &N4, "\nconst float k = softness;\n" N("w[0] = k;"), 2, "softness is not known when the shader is compiled, and a constant has to stand here" },
    { &N4, N("float a[steps];\na[0] = 1.0;\nw[0] = a[0];"), 3, "steps is not known when the shader is compiled, and a constant has to stand here" },
    { &N4, N("w[0] = op_num_f_(1);"), 3, "the names that begin like op_at, OP_PICKS and OpTexel are the engine's, and it has no \"op_num_f_\" for a filter" },
};
static const openpete_mod_filter_param_t k_two[2] = { { .name = "softness", .type = 'd', .max = 1.0 }, { .name = "steps", .type = 'i', .max = 8.0 } };

/** @brief A filter reads its numbers by name, GLSL's own rules hold for them, and one that nothing reads is told. */
static void test_numbers(void) {
    openpete_mod_filter_source_t o;
    s_param = k_two;
    s_params = 2;
    for (size_t i = 0; i < sizeof k_numbers / sizeof *k_numbers; i++) {
        char what[32];
        snprintf(what, sizeof what, "numbers %zu", i);
        want(what, k_numbers[i].row, k_numbers[i].text, k_numbers[i].line, k_numbers[i].why);
    }
    const char* const one = N("w[0] = softness;");
    if (check(&N4, one, strlen(one), &o) != 0 || o.notes.idle != 2) { printf("FAIL steps is read by nothing, and %d is told\n", o.notes.idle); s_fail++; }
    free(o.text);
    const openpete_mod_filter_param_t word = { .name = "mix", .type = 'd', .max = 1.0 };
    s_param = &word;
    s_params = 1;
    want("numbers mix", &N4, N("w[0] = 1.0;"), 0, "params: \"mix\" is a word of GLSL's or the engine's: take another name");
    s_params = 0;
}

/* The manual's printed filters and those that authors wrote from it. */
static const struct { const char* file; const row_t* row; int line; const char* why; } k_files[] = {
    { "page-soft.glsl", &N4, 0, NULL }, { "page-scale2x.glsl", &T5, 0, NULL }, { "page-corner.glsl", &T5, 0, NULL },
    { "catmull.glsl", &N16, 0, NULL }, { "mitchell.glsl", &N16, 0, NULL }, { "crisp.glsl", &T5, 0, NULL },
    { "crisp-turned.glsl", &T5, 0, NULL }, { "crisp-soft.glsl", &T5, 0, NULL }, { "threepoint.glsl", &N3, 0, NULL },
    { "threepoint-other.glsl", &N3, 0, NULL }, { "storybook-round.glsl", &T5, 0, NULL }, { "storybook-sharp.glsl", &T4, 0, NULL },
    { "storybook-soft.glsl", &N4, 0, NULL }, { "edge.glsl", &T5, 0, NULL }, { "squares.glsl", &N4, 0, NULL },
    { "split.glsl", &T2, 0, NULL }, { "split-quads.glsl", &T2, 0, NULL }, { "sharp-turn.glsl", &T5, 0, NULL },
    { "alike.glsl", &T4ALL, 0, NULL }, { "bad-place.glsl", &T2, 0, NULL },
    { "bad-fwidth.glsl", &N4, 6, "a filter cannot use \"fwidth\": px is there for that" },
    { "bad-whole.glsl", &T2, 15, "two whole OpTexel are compared: compare their members, such as a.key == b.key" },
    { "bad-global.glsl", &T2, 15, "the global variable worst is written: a filter keeps nothing between two calls" },
};
#define FILES (int)(sizeof k_files / sizeof *k_files)

/** @brief Read a file of the test data.
 * @param dir The data directory.
 * @param name The file.
 * @return The malloc'd text; the test ends when it cannot be read. */
static char* data(const char* dir, const char* name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    char* s = openpete_mod_glsl_read_file(path, NULL);
    if (!s) { printf("FAIL cannot read %s\n", path); exit(1); }
    return s;
}

/** @brief Check every file of k_files, and the one with a pick too many. */
static void test_files(const char* dir) {
    for (int i = 0; i < FILES; i++) {
        char* s = data(dir, k_files[i].file);
        want(k_files[i].file, k_files[i].row, s, k_files[i].line, k_files[i].why);
        free(s);
    }
    const row_t three = { OPENPETE_MOD_FILTER_2X2, 3, OPENPETE_MOD_FILTER_TEXELS };
    char* s = data(dir, "bad-picks.glsl");
    want("bad-picks.glsl", &three, s, 28, "at[3] is past picks = 3: the places are 0 to 2");
    free(s);
}

/* ------------------------------------------------------------------ */
/* texts that are too large, too deep or run too long                  */

/* A text of a head, n copies of a part, a middle, n copies of a second part
 * and a tail. In a copy `@` is its number, from 0, and `$` the next one. */
typedef struct { const char* what; const row_t* row; int n; const char *head, *part, *middle, *back, *tail; int line; const char* why; } large_t;

static const large_t k_large[] = {
    { "a large file", &N4, 60000, NF END, "// 45\n", "", "", "", 0, "the file is larger than 256 KB" },
    { "more words than there may be", &N4, 20000, NF "\n{ ", "w[0]+=1.0;", "", "", "}\n", 0, "the file has more than 32768 words and signs once its macros are written out" },
    { "a chain of additions", &N4, 15000, NF "\n{ w[0] = 1.0", "+1.0", "", "", "; }\n", 2, DEEP },
    { "a chain of commas", &N4, 5000, NF "\n{ w[0] = (1.0", ",f.x", "", "", "); }\n", 2, DEEP },
    { "a chain of members", &N4, 5000, NF "\n{ w[0] = f", ".xy", "", "", ".x; }\n", 2, DEEP },
    { "a chain of signs", &N4, 5000, NF "\n{ w[0] = ", "- ", "f.x", "", "; }\n", 2, DEEP },
    { "a chain of choices", &N4, 2000, NF "\n{ w[0] = ", "f.x>1.0?1.0:", "0.0", "", "; }\n", 2, DEEP },
    { "a chain of parentheses", &N4, 10000, NF "\n{ w[0] = ", "(", "1.0", ")", "; }\n", 2, DEEP },
    { "a chain of blocks", &N4, 10000, NF "\n{ ", "{", "", "}", " }\n", 2, DEEP },
    { "a chain of open brackets", &N4, 20000, NF "\n", "{", "", "", "", 2, "the { that opens here is not closed" },
    { "a chain of else", &N4, 1500, NF "\n{ ", "if (f.x > 0.5) w[0] = 1.0; else ", ";", "", "}\n", 2, DEEP },
    { "a chain of if", &N4, 3000, NF "\n{ ", "if (f.x > 0.5) ", ";", "", "}\n", 2, DEEP },
    { "a chain of for", &N4, 1500, NF "\n{ ", "for (int i = 0; i < 1; i++) ", ";", "", "}\n", 2, DEEP },
    { "a large array", &N4, 1, "", "", "", "", N("float a[100000];\nw[0] = a[int(f.x)];"), 0, "a holds more than 4096 numbers" },
    { "an array of arrays", &N4, 1, "", "", "", "", N("vec4 a[64][64]; w[0] = a[int(f.x)][0].x;"), 0, "a holds more than 4096 numbers" },
    { "a struct of arrays", &N4, 1, "", "", "", "", "struct S { float a[1 << 10]; };\n" N("S a[5]; w[0] = a[int(f.x)].a[0];"), 0, "a holds more than 4096 numbers" },
    { "a large table", &N4, 9000, "const float K[] = float[](0.0", ", @.5", ");\n", "", N("w[0] = K[int(f.x)];"), 0, "an array holds more than 4096 numbers" },
    { "a loop without an end", &N4, 1, "", "", "", "", N("for (;;) { }"), 3, ENDLESS },
    { "a loop of a billion turns", &N4, 1, "", "", "", "", N("float s = 0.0;\nfor (int i = 0; i < 1000000000; i++) s += 1.0;"), 4, TOO_LONG },
    { "loops in one another", &N4, 9, NF "\n{ ", "for (int i@ = 0; i@ < 9; i@++) ", "w[0] += 1.0;", "", "}\n", 2, TOO_LONG },
    { "calls that double", &N4, 40, "float g0(float x) { return x + 1.0; }\n", "float g$(float x) { return g@(x) + g@(x); }\n", "", "", N("w[0] = g40(f.x);"), 4, TOO_LONG },
    { "calls in one another", &N4, 100, "float g0(float x) { return x + 1.0; }\n", "float g$(float x) { return g@(x); }\n", "", "", N("w[0] = g100(f.x);"), 40, "calls, branches and loops stand in one another too deep" },
    { "macros in one another", &N4, 20, "#define MAX(a, b) ((a) > (b) ? (a) : (b))\n" NF "\n{ w[0] = f.x; w[0] =\n", "MAX(f.x, ", "0.0", ")", "; }\n", 4, MACROS },
    { "macros that name one another", &N4, 30, "#define A0(x) x x\n", "#define A$(x) A@(x) A@(x)\n", NF "\n{ w[0] = A30(+) f.x; }\n", "", "", 33, MACROS },
    { "a macro that is defined twice", &N4, 12, "#define M(x) x\n#undef M\n#define M(x) x x x x\n" NF "\n{ w[0] =\n", "M(", "f.x", ")", "; }\n", 6, MACROS },
    { "a macro called in itself", &N4, 5000, "#define ID(x) x\n" NF "\n{ w[0] =\n", "ID(", "f.x", ")", "; }\n", 4, MACROS },
    /* large and sound */
    { "macros that are many", &N4, 300, "#define TWICE(x) ((x) + (x))\n" NF "\n{ ", "w[0] += TWICE(TWICE(f.x));", "", "", "}\n", 0, NULL },
    { "many statements", &N4, 3000, NF "\n{ ", "w[0]+=f.x;", "", "", "}\n", 0, NULL },
    { "a switch of many cases", &N4, 2000, NF "\n{ switch (int(f.x)) { ", "case @: w[0] = 1.0; break; ", "", "", "} }\n", 0, NULL },
    { "a table", &N4, 4000, "const float K[] = float[](0.0", ", @.5", ");\n", "", N("w[0] = K[int(f.x)];"), 0, NULL },
    /* as deep as they may be */
    { "deep parentheses", &N4, 248, NF "\n{ w[0] = ", "(", "1.0", ")", "; }\n", 0, NULL },
    { "deep signs", &N4, 490, NF "\n{ w[0] = ", "- ", "f.x", "", "; }\n", 0, NULL },
    { "a deep sum", &N4, 245, NF "\n{ w[0] = f.x", "+f.x", "", "", "; }\n", 0, NULL },
    { "deep members", &N4, 490, NF "\n{ w[0] = f", ".xy", "", "", ".x; }\n", 0, NULL },
    { "deep choices", &N4, 95, NF "\n{ w[0] = ", "f.x>1.0?f.y:", "0.0", "", "; }\n", 0, NULL },
    { "deep calls", &N4, 245, NF "\n{ w[0] = ", "max(f.x, ", "0.0", ")", "; }\n", 0, NULL },
    { "deep indices", &N4, 39, NF "\n{ int k[4]; w[", "k[", "int(f.x)", "]", "] = 1.0; }\n", 0, NULL },
    { "indices among everything else that is deep", &N4, 39, NF "\n{ int k[4]; if (f.x > 0.1) if (f.x > 0.2) if (f.x > 0.3) w[", "k[max(1 - ", "int(f.x)", ", 0)]", "] = 1.0; }\n", 0, NULL },
    { "indices too deep", &N4, 40, NF "\n{ int k[4]; w[", "k[", "int(f.x)", "]", "] = 1.0; }\n", 2, "more than 40 indices in one another" },
    { "deep branches", &N4, 160, NF "\n{ ", "if (f.x > @.0) ", ";", "", "}\n", 0, NULL },
    { "deep blocks", &N4, 248, NF "\n{ ", "{", "", "}", " }\n", 0, NULL },
    { "deep loops", &N4, 70, NF "\n{ ", "for (int i = 0; i < 1; i++) ", "w[0] += 1.0;", "", "}\n", 0, NULL },
    { "branches too deep to follow", &N4, 40, "void b0(float x) { }\n", "void b$(float x) { if (x>1.0) if (x>2.0) if (x>3.0) if (x>4.0) if (x>5.0) if (x>6.0) if (x>7.0) b@(x); }\n", "", "",
      N("b40(f.x);"), 4, "calls, branches and loops stand in one another too deep" },
};

/** @brief Append n copies of a part to a text of a known capacity.
 * @param s The place to write at.
 * @param part The part.
 * @param n The copies.
 * @return The place after them. */
static char* copies(char* s, const char* part, int n) {
    for (int i = 0; i < n && part[0]; i++)
        for (const char* p = part; *p; p++) {
            if (*p == '@' || *p == '$') s += sprintf(s, "%d", *p == '@' ? i : i + 1);
            else *s++ = *p;
        }
    *s = '\0';
    return s;
}

/** @brief Build one text of k_large.
 * @param h The text's parts.
 * @return The malloc'd text. */
static char* large_text(const large_t* h) {
    const size_t cap = strlen(h->head) + strlen(h->middle) + strlen(h->tail) + (size_t)h->n * (strlen(h->part) + strlen(h->back) + 24) + 1;
    char* s = (char*)malloc(cap);
    if (!s) exit(1);
    char* o = copies(s, h->head, 1);
    o = copies(o, h->part, h->n);
    o = copies(o, h->middle, 1);
    o = copies(o, h->back, h->n);
    copies(o, h->tail, 1);
    return s;
}

#define LARGE_SECONDS 20.0           /* of one thread's processor time, for each text    */
#define LARGE_KB (700l * 1024)       /* the most memory the process has held at the end  */

/** @brief Return how many loops of a text take from the budget. */
static int counted(const char* text) {
    int n = 0;
    for (const char* p = text; p && (p = strstr(p, "&&(")) != NULL; p += 3) n++;
    return n;
}

/** @brief Wherever in a turn the run's budget is spent, a loop that only a float ends gets its counter, and one round it that ends gets none. */
static void test_every_phase(void) {
    for (int n = 0; n < 60; n++) {
        char s[4096], *o = s + sprintf(s, "%s", NF "\n{ int i = 0; ");
        o = copies(o, "w[3] = 1.0; ", n);
        o += sprintf(o, "for (int k = 0; k < 2; k++) { float x = f.x; while (x < 1.0) { i++; ");
        o = copies(o, "x += f.y; ", n % 3);
        sprintf(o, "} w[k] = x; }\nfor (;;) { } }\n");
        want("a loop behind a loop", &N4, s, 3, ENDLESS);
        sprintf(o, "} w[k] = x; } }\n");
        openpete_mod_filter_source_t r;
        const int rc = check(&N4, s, strlen(s), &r);
        if (rc != 0 || !r.spent || counted(r.text) != 1) { printf("FAIL a loop of %d parts: %d: %s\n", n, r.line, r.why); s_fail++; }
        free(r.text);
    }
    static const char k_inner[] = N("float x = f.x; int n = 0; while (x < 1.0) { n++; for (int i = 0; i < 99; i++) { if (f.y > 0.5) break; x += f.y; } }");
    openpete_mod_filter_source_t r;
    CHECK(check(&N4, k_inner, strlen(k_inner), &r) == 0 && counted(r.text) == 1 && strstr(r.text, "while ((") != NULL);
    free(r.text);
}

/* Texts with loops that take from the budget, and what is said of the one with the fewest turns. A turn is a hundred steps and more. */
#define SLOW(n) "float slow(float x) { for (int i = 0; i < " n "; i++) x = x * 0.5 + 0.1; return x; }\n"
static const struct { const char* text; int counted, line, least, most; const char* why; } k_turns[] = {
    { N("w[0] = f.x;"), 0, 0, 0, 0, "" },
    { N("float x = f.x;\nwhile (x < 1.0) x += 0.1;"), 1, 4, 1200, 1800, "" },
    { N("float x = f.x;\nfor (float y = 0.0;\ny < 1.0; y += 0.1) x += f.y;\ndo {\nx += 0.1;\n} while (x < 9.0);"), 2, 5, 900, 1400, "" },
    /* some 6,800 steps a turn; then more than half the budget */
    { SLOW("250") N("float x = f.x;\nwhile (x < 1.0) x = slow(x);"), 1, 5, 3, 3, "" },
    { SLOW("250") N("float x = f.x;\ndo { x = slow(x); } while (x < 1.0);"), 1, 5, 4, 4, "" },
    { SLOW("250") N("float x = f.x;\nfor (;;) { x = slow(x); if (x < 1.0) break; }"), 1, 5, 4, 4, "" },
    { SLOW("1000") N("float x = f.x;\nwhile (x < 1.0) x = slow(x);"), 0, 5, 0, 0, "one turn of this loop takes " },
    { SLOW("1000") N("float x = f.x;\ndo { x = slow(x); } while (x < 1.0);"), 1, 5, 1, 1, "" },
    { SLOW("250") N("float x = f.x;\nwhile (x < 1.0) x += 0.1;\nwhile (x < 1.0) x = slow(x);"), 2, 6, 3, 3, "" },
    /* a loop in another has what that one leaves, also through a call */
    { SLOW("600") N("float x = f.x; while (x < 9.0) { x += 0.1;\nwhile (x < 1.0) x = slow(x); }"), 0, 5, 0, 0, "one turn of this loop takes " },
    { SLOW("300") "float in_it(float x) {\nwhile (x < 1.0) x = slow(x); return x; }\n" N("float x = f.x; while (x < 9.0) x += in_it(x);"), 2, 3, 2, 2, "" },
};

/* Accepted texts in which something may be amiss: the place past an array that a condition the check cannot follow may keep away, and a function that can end without a return. */
#define NINE "const float K[9] = float[](1.0, 2.0, 1.0, 2.0, 4.0, 2.0, 1.0, 2.0, 1.0);\n"
static const struct { const char* text; int line, index, size, bare; } k_amiss[] = {
    { N("if (f.x < 0.5) return;\nw[0] = f.x;"), 0, 0, 0, 0 },
    { NINE N("for (int i = 0; i < 9; i++)\nif (K[i] > 0.0)\nw[i] = K[i];"), 6, 4, 4, 0 },
    { N("vec3 sum = vec3(0.0);\nsum += vec3(f, px.x);\nif (sum.x < 0.1) return;\nfor (int i = 0; i < 9; i++)\nw[i] = sum.y;"), 7, 4, 4, 0 },
    { N("for (int i = 0; i < 9; i++)\nif (i < 4) w[i] = f.x;"), 0, 0, 0, 0 },
    /* what the first look at a loop finds is forgotten once the loop is known to have no end: its count is then any */
    { N("int i = 0;\nvec2 none = vec2(0.0);\nwhile (f.x < 0.9) {\nf.x += 0.1;\nif (none.x < f.x) w[i] = 1.0;\ni++; }"), 0, 0, 0, 0 },
    { "float g(float x) {\nif (x > 0.5) return 1.0;\n}\n" N("w[0] = g(f.x);"), 0, 0, 0, 3 },
    { "float g(float x) { if (x > 0.5) return 1.0; else return 2.0; }\n" N("w[0] = g(f.x);"), 0, 0, 0, 0 },
    { "float g(int n) {\nif (n < 3) return 1.0;\n}\n" N("w[0] = g(2) + f.x;"), 0, 0, 0, 0 },
};

/** @brief An accepted text says where its author may have meant something else, and one with nothing amiss says nothing. */
static void test_amiss(void) {
    for (size_t i = 0; i < sizeof k_amiss / sizeof *k_amiss; i++) {
        openpete_mod_filter_source_t o;
        const int rc = check(&N4, k_amiss[i].text, strlen(k_amiss[i].text), &o);
        const openpete_mod_filter_notes_t* n = &o.notes;
        if (rc != 0 || n->past_line != k_amiss[i].line || n->past_index != k_amiss[i].index || n->past_size != k_amiss[i].size || n->bare_line != k_amiss[i].bare) {
            printf("FAIL amiss %zu: %d: %s; line %d, place %d of %d; bare %d\n%s\n", i, o.line, o.why, n->past_line, n->past_index, n->past_size, n->bare_line, k_amiss[i].text);
            s_fail++;
        }
        free(o.text);
    }
}

/** @brief The loop with the fewest turns is named with its line, and one that would be cut in its first turn refuses the file. */
static void test_turns(void) {
    for (size_t i = 0; i < sizeof k_turns / sizeof *k_turns; i++) {
        openpete_mod_filter_source_t o;
        const int rc = check(&N4, k_turns[i].text, strlen(k_turns[i].text), &o), no = k_turns[i].why[0] != 0;
        const int right = no ? rc != 0 && o.line == k_turns[i].line && strncmp(o.why, k_turns[i].why, strlen(k_turns[i].why)) == 0
                             : rc == 0 && o.notes.counted == k_turns[i].counted && o.notes.counted_line == k_turns[i].line && o.notes.counted_turns >= k_turns[i].least && o.notes.counted_turns <= k_turns[i].most;
        if (!right) { printf("FAIL turns %zu: %d: %s; %d counted, line %d has %d turns\n%s\n", i, o.line, o.why, o.notes.counted, o.notes.counted_line, o.notes.counted_turns, k_turns[i].text); s_fail++; }
        free(o.text);
    }
}

/** @brief Check every text of k_large, each within its time. */
static void large_texts(void) {
    for (size_t i = 0; i < sizeof k_large / sizeof *k_large; i++) {
        const large_t* h = &k_large[i];
        char* s = large_text(h);
        const clock_t t0 = clock();
        want(h->what, h->row, s, h->line, h->why);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (t > 1.0) printf("%s: %.1f s\n", h->what, t);
        if (t > LARGE_SECONDS) { printf("FAIL %s takes too long\n", h->what); s_fail++; }
        free(s);
    }
    openpete_mod_filter_source_t o;
    CHECK(check(&N4, "a\0b", 3, &o) != 0 && strcmp(o.why, "the file holds a zero byte: it is no text") == 0);
    free(o.text);
}

#ifndef _WIN32
/** @brief Run large_texts on a thread (pthread_create). */
static void* large_thread(void* arg) {
    large_texts();
    return arg;
}

/** @brief Check the texts of k_large on a thread with the smallest stack a caller has, and the memory of the process after them. */
static void test_large(void) {
    pthread_attr_t a;
    pthread_t t;
    CHECK(pthread_attr_init(&a) == 0 && pthread_attr_setstacksize(&a, 512 * 1024) == 0);
    CHECK(pthread_create(&t, &a, large_thread, NULL) == 0 && pthread_join(t, NULL) == 0);
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    printf("most memory held: %ld MB\n", u.ru_maxrss / 1024);
#ifndef __SANITIZE_ADDRESS__   /* whose freed memory stays */
    CHECK(u.ru_maxrss < LARGE_KB);
#endif
}
#else
/** @brief Check the texts of k_large. */
static void test_large(void) { large_texts(); }
#endif

/* ------------------------------------------------------------------ */
/* the accepted text                                                   */

/** @brief Compile a filter's text between the header and an entry point that calls it.
 * @param row Its manifest row.
 * @param text The text.
 * @param n Receives the word count, 0 when it does not compile.
 * @return The malloc'd words. */
static uint32_t* compiled(const row_t* row, const char* text, size_t* n) {
    const size_t cap = strlen(text) + 1024;
    char log[1024] = "", *src = (char*)malloc(cap);
    uint32_t* w = NULL;
    if (!src) exit(1);
    const int sees = row->sees == OPENPETE_MOD_FILTER_TEXELS;
    snprintf(src, cap, "%s%s\nvoid main() { OpTexel t[%d]; vec2 f; ivec2 at[%d]; float w[%d]; op_filter(%sf, f, at, w); }\n",
             openpete_mod_filter_source_header(), text, openpete_mod_filter_texels(row->footprint), row->picks, row->picks, sees ? "t, " : "");
    *n = openpete_mod_glsl_compile_text(src, log, sizeof log, &w);
    if (!*n) { printf("FAIL does not compile: %s\n", log); s_fail++; }
    free(src);
    return w;
}

/** @brief Return the index of the first instruction at or after i that is no source text, name or line. */
static size_t meaning(const uint32_t* w, size_t n, size_t i) {
    while (i < n && w[i] >> 16 && (w[i] & 0xFFFFu) >= 2 && (w[i] & 0xFFFFu) <= 8) i += w[i] >> 16;
    return i;
}

/** @brief An accepted text means what the author's does: without the prefix it gives the same module but for the names. */
static void test_prefix(const char* dir) {
    int prefixed = 0;
    for (int f = 0; f < FILES; f++) {
        if (k_files[f].why) continue;
        char* s = data(dir, k_files[f].file);
        openpete_mod_filter_source_t o;
        if (check(k_files[f].row, s, strlen(s), &o) == 0) {
            size_t na, nb, i, j;
            uint32_t* a = compiled(k_files[f].row, o.text, &na);
            for (char* p = o.text; (p = strstr(p, OPENPETE_MOD_FILTER_PREFIX)) != NULL; prefixed++)
                memmove(p, p + strlen(OPENPETE_MOD_FILTER_PREFIX), strlen(p + strlen(OPENPETE_MOD_FILTER_PREFIX)) + 1);
            uint32_t* b = compiled(k_files[f].row, o.text, &nb);
            for (i = meaning(a, na, 5), j = meaning(b, nb, 5); i < na && j < nb && a[i] == b[j]; i = meaning(a, na, i), j = meaning(b, nb, j)) {
                const size_t wc = a[i] >> 16;
                if (!wc || memcmp(&a[i], &b[j], wc * 4) != 0) break;
                i += wc;
                j += wc;
            }
            if (i != na || j != nb) { printf("FAIL %s: another module without the prefix, from word %zu of %zu\n", k_files[f].file, i, na); s_fail++; }
            free(a);
            free(b);
        }
        free(o.text);
        free(s);
    }
    CHECK(prefixed > 1000);
}

/* ------------------------------------------------------------------ */
/* what a text comes to                                                */

/* The engine's side of a run on the host: the texel struct as the engine has
 * it, the arguments in global variables with values, the results in others. */
static const char k_stage[] =
    "#version 450\nstruct OpTexel { uint key; bool on; };\n"
    "int op_at(int x, int y) { return %s; }\n"
    "vec3 op_key_rgb(uint key) { return vec3(key & 31u, (key >> 5) & 31u, (key >> 10) & 31u); }\n"
    "#define OP_PICKS %d\n#define OP_TEXELS %d\n"
    "vec2 run_f = vec2(%f, %f), run_px = vec2(%f, %f); uint run_seed = %uu; ivec2 run_at[OP_PICKS]; float run_w[OP_PICKS]; bool run_spent;\n%s\n"
    "void main() { ivec2 a[OP_PICKS]; float b[OP_PICKS]; OpTexel t[OP_TEXELS];\n"
    "    for (int i = 0; i < OP_PICKS; i++) { a[i] = ivec2(0); b[i] = 0.0; }\n"
    "    for (int i = 0; i < OP_TEXELS; i++) { run_seed = run_seed * 1103515245u + 12345u; t[i].on = (run_seed >> 16 & 7u) != 0u; t[i].key = t[i].on ? (run_seed >> 20 & 3u) * 4228u : 0u; }\n"
    "    op_filter(%srun_f, run_px, a, b); run_at = a; run_w = b; run_spent = %s; }\n";

/* What a run leaves: the picks, whether its budget was spent, why it stopped. */
typedef struct { int32_t at[16][2]; float w[16]; uint32_t spent, steps; const char* stop; } ran_t;

/** @brief Return whether two rows of weights are the same; a weight that is no number is like another one. */
static int same(const float* a, const float* b, int n) {
    int k = 0;
    while (k < n && (a[k] == b[k] || (a[k] != a[k] && b[k] != b[k]))) k++;
    return k == n;
}

/** @brief Run a filter's text on the host.
 * @param row Its manifest row.
 * @param text The text, the author's or the checked one.
 * @param spent The expression of openpete_mod_filter_source_t.spent, NULL for none.
 * @param seed Chooses the arguments.
 * @param out Receives what it leaves. */
static void run_text(const row_t* row, const char* text, const char* spent, unsigned seed, ran_t* out) {
    static const char* const k_places[] = { "y * 2 + x", "(y + 1) * 4 + x + 1", "(y + 2) * 5 + x + 2 - (y > -2 ? 2 : 1) - (y > 1 ? 1 : 0)" };
    const size_t cap = strlen(text) + 4096;
    char* src = (char*)malloc(cap);
    uint32_t* w = NULL;
    memset(out, 0, sizeof *out);
    if (!src) exit(1);
    const double x = (seed * 37u % 101u) / 101.0, y = (seed * 53u % 97u) / 97.0, half = row->footprint == OPENPETE_MOD_FILTER_5X5 ? 0.5 : 0.0;
    snprintf(src, cap, k_stage, k_places[row->footprint], row->picks, openpete_mod_filter_texels(row->footprint), x - half, y - half, 0.1 + x, 0.2 + y * 2.0, seed, text,
             row->sees == OPENPETE_MOD_FILTER_TEXELS ? "t, " : "", spent ? spent : "false");
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, src, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, "", "");
    const size_t n = openpete_mod_glsl_compile(&in, NULL, "mod_filter_run.log", &w);
    if (!n) { printf("FAIL a text to run does not compile (mod_filter_run.log)\n%.400s\n", text); s_fail++; free(src); return; }
    spv_run_t r;
    spv_load(&r, w, n);
    spv_enter(&r);
    const long at = sr_global(&r, "run_at"), wt = sr_global(&r, "run_w"), sp = sr_global(&r, "run_spent");
    if (at >= 0) memcpy(out->at, &r.mem[at], (size_t)row->picks * 8);
    if (wt >= 0) memcpy(out->w, &r.mem[wt], (size_t)row->picks * 4);
    if (sp >= 0) out->spent = r.mem[sp];
    out->steps = r.steps;
    out->stop = r.stop;
    spv_run_free(&r);
    free(w);
    free(src);
}

/** @brief Every accepted file gives the picks that the author's text gives, whatever the check has put into it. */
static void test_same_picks(const char* dir) {
    int runs = 0, other = 0;
    for (int f = 0; f < FILES; f++) {
        if (k_files[f].why) continue;
        char* s = data(dir, k_files[f].file);
        openpete_mod_filter_source_t o;
        if (check(k_files[f].row, s, strlen(s), &o) == 0)
            for (unsigned seed = 1; seed <= 12; seed++, runs++) {
                ran_t a, b;
                run_text(k_files[f].row, s, NULL, seed, &a);
                run_text(k_files[f].row, o.text, o.spent, seed, &b);
                if (b.stop || b.spent) { printf("FAIL %s, run %u: %s\n", k_files[f].file, seed, b.stop ? b.stop : "the budget is spent"); s_fail++; break; }
                if (a.stop) { other++; continue; }   /* the author's reads past its texels */
                if (memcmp(a.at, b.at, sizeof a.at) != 0 || !same(a.w, b.w, 16)) { printf("FAIL %s, run %u: other picks\n", k_files[f].file, seed); s_fail++; break; }
            }
        free(o.text);
        free(s);
    }
    CHECK(runs > 200 && other < runs / 10);
}

/* A text and the first four weights it leaves, or whether it spends its budget. */
typedef struct { const row_t* row; const char* text; float w[4]; int spent; } outcome_t;
#define FAR "int far(vec2 f, int i) { return int(floor(f.x * 0.0)) + i; }\n"   /* i, and nothing that is known */

static const outcome_t k_outcomes[] = {
    /* what lies past the end is the last element, read or written, and so is what lies ahead of the first */
    { &N4, FAR N("w[far(f, 9)] = 1.0;"), { 0, 0, 0, 1 }, 0 },
    { &N4, FAR N("w[far(f, -1)] = 1.0;"), { 0, 0, 0, 1 }, 0 },
    { &N4, FAR N("w[far(f, 3)] = 1.0; w[far(f, 4)] += 2.0; w[far(f, 0)] = 4.0;"), { 4, 0, 0, 3 }, 0 },
    { &N4, FAR N("at[far(f, 7)] = ivec2(3, 5); at[far(f, 2)].y = 7; w[0] = float(at[3].x); w[1] = float(at[3].y); w[2] = float(at[2].y);"), { 3, 5, 7, 0 }, 0 },
    { &N4, FAR N("at[1][far(f, 5)] = 6; w[0] = float(at[1].x); w[1] = float(at[1].y); w[2] = float(at[1][far(f, -3)]);"), { 0, 6, 6, 0 }, 0 },
    { &N4, "struct S { float a; float b[3]; vec2 c; };\n" FAR N("S s[2]; s[1].b = float[](1.0, 2.0, 3.0); s[0].b = s[1].b; s[0].c = s[1].c = vec2(0.0);\n"
           "s[far(f, 5)].b[far(f, 8)] = 9.0; s[far(f, 3)].c[far(f, 2)] = 4.0; w[0] = s[1].b[2]; w[1] = s[1].c.y; w[2] = s[1].c.x + s[0].c.y; w[3] = s[0].b[2];"), { 9, 4, 0, 3 }, 0 },
    { &N4, "void put(inout float row[2], int i) { row[i] = 7.0; }\nvoid column(inout vec3 c, int i) { c[i] = 5.0; }\n" FAR
           N("float a[3][2]; for (int i = 0; i < 3; i++) for (int k = 0; k < 2; k++) a[i][k] = 0.0; mat3 m = mat3(0.0);\n"
             "put(a[far(f, 4)], far(f, 2)); column(m[far(f, 3)], far(f, 3)); w[0] = a[2][1]; w[1] = m[2][2]; w[2] = a[2][0] + a[1][1] + m[2][1]; w[3] = m[1][2];"), { 7, 5, 0, 0 }, 0 },
    { &N4, FAR N("mat2x3 m = mat2x3(1.0, 2.0, 3.0, 4.0, 5.0, 6.0); m[far(f, 6)][far(f, 6)] += 1.0; w[0] = m[1][2]; w[1] = m[far(f, 2)].x; w[2] = (m * vec2(1.0, 0.0))[far(f, 3)];"), { 7, 4, 3, 0 }, 0 },
    { &N4, FAR N("vec2 g = vec2(1.0, 2.0); w[0] = g.yx[far(f, 2)]; const vec3 L = vec3(3.0, 4.0, 5.0); w[1] = L[far(f, 3)]; w[2] = float[](6.0, 7.0)[far(f, 2)]; w[3] = (g + g)[far(f, 1)];"), { 1, 5, 7, 4 }, 0 },
    /* an index is worked out once, and what it indexes is not run for its length */
    { &N4, N("int n = 0; w[n++] = 1.0; w[n++] += 2.0; w[2] = float(n); int k = 3; w[k--] = float(k);"), { 1, 2, 2, 2 }, 0 },
    { &N4, "vec2 twice(inout int n) { n++; return vec2(n); }\n" N("int n = 0, i = 1; w[0] = twice(n)[i]; w[1] = float(n); w[2] = vec2(twice(n))[i]; w[3] = float(n);"), { 1, 1, 2, 2 }, 0 },
    { &N4, "float[2] pair(inout int n) { n += 3; return float[](1.0, 2.0); }\n" N("int n = 0, i = 0; w[0] = pair(n)[i + 1]; w[1] = float(n); int k[3] = int[](1, 2, 0); w[2] = float(k[k[k[i]]]);"), { 2, 3, 0, 0 }, 0 },
    /* the file's own function where the compiler takes it, and GLSL's elsewhere */
    { &N4, "float max(float a, float b, float c) { return max(max(a, b), c) + 10.0; }\nfloat sign(vec2 a, float b) { return 7.0; }\n"
           N("w[0] = max(1.0, 2.0, max(3.0, 4.0)); w[1] = max(5.0, 6.0); w[2] = sign(f, sign(-2.0)); w[3] = sign(-2.0);"), { 14, 6, 7, -1 }, 0 },
    { &N4, "float round(float x) { return 3.0; }\n" N("w[0] = round(f.x); float floor = 2.0; { w[1] = floor; } w[2] = abs(-4.0);"), { 3, 2, 4, 0 }, 0 },
    { &N4, "struct S { float x; float demote; float step[2]; };\n" N("S s = S(1.0, 2.0, float[](3.0, 4.0)); s.step[1] += s.demote; w[0] = s.x; w[1] = s.demote; w[2] = s.step[1]; w[3] = float(s.step.length());"), { 1, 2, 6, 2 }, 0 },
    /* a loop that is not known to end runs as it is written while there are steps */
    { &N4, N("float e = 1.0; while (e > 0.01) { e *= 0.5; w[0] += 1.0; } float x = 0.0; do { x += 0.25; if (x > 0.6) continue; w[1] += 1.0; } while (x < 1.0);\n"
             "for (float a = 0.0; ; a += 0.5) { if (a > 2.0) break; w[2] += 1.0; } int i = 0; while (bool on = float(i) < 2.5) { w[3] += on ? 1.0 : 0.0; i++; }"), { 7, 2, 5, 3 }, 0 },
    { &N4, N("float x = 0.0; while (w[0] += 1.0, x < 1.0) x += 0.25; for (float a = 0.0, b = 1.0; a < b; a += 0.25, b -= 0.25) w[1] += 1.0;"), { 5, 2, 0, 0 }, 0 },
    /* and ends when they are spent */
    { &N4, N("w[1] = 1.0; while (f.x < 2.0) w[0] = 1.0;"), { 1, 1, 0, 0 }, 1 },
    { &N4, N("for (;;) { if (f.x > 2.0) break; }"), { 0, 0, 0, 0 }, 1 },
    { &N4, N("do { if (f.x < 2.0) continue; w[0] = 1.0; } while (f.x < 2.0);"), { 0, 0, 0, 0 }, 1 },
    { &N4, "float gain(float x) { while (x < 1.0) x *= 0.5; return x; }\n" N("for (int i = 0; i < 4; i++) w[1] = gain(f.x * 0.5);"), { 0, 0, 0, 0 }, 1 },
    { &N4, "float gain() { float s = 0.0; while (s < 1.0) s *= 2.0; return s; }\nfloat k = gain();\n" N("w[0] = k + 1.0; for (float x = 0.0; x < 1.0; x += 0.25) w[1] += 1.0;"), { 1, 4, 0, 0 }, 0 },
};

/** @brief The bounds, counters and names of a checked text do what they are there for. */
static void test_outcomes(void) {
    for (size_t i = 0; i < sizeof k_outcomes / sizeof *k_outcomes; i++) {
        const outcome_t* k = &k_outcomes[i];
        openpete_mod_filter_source_t o;
        ran_t r;
        if (check(k->row, k->text, strlen(k->text), &o) != 0) { printf("FAIL outcome %zu: line %d: %s\n%s\n", i, o.line, o.why, k->text); s_fail++; continue; }
        run_text(k->row, o.text, o.spent, 5, &r);
        const int right = !r.stop && r.spent == (uint32_t)k->spent && (k->spent || same(r.w, k->w, (int)(sizeof k->w / sizeof *k->w))) && r.steps < 2 * OPENPETE_MOD_SPV_FILTER_RUN_MAX;
        if (!right) {
            printf("FAIL outcome %zu: %s, spent %u, %u steps, w = %g %g %g %g\n%s\n", i, r.stop ? r.stop : "ran", r.spent, r.steps, r.w[0], r.w[1], r.w[2], r.w[3], o.text);
            s_fail++;
        }
        free(o.text);
    }
}

/* A filter and a material that share every kind of name, GLSL's functions and
 * the filter's own words as the material's macros among them. */
static const char k_shares[] =
    "#define L(x) ((x) * 0.5)\n"
    "const float W = 0.25;\n"
    "struct S { float key; vec2 same; };\n"
    "bool same(float a, float b) { return a == b; }\n"
    "float round(float x) { return L(x); }\n"
    "float tint = 3.0;\n"
    "struct D { float demote, OPENPETE_PSX_MATERIAL_GLSL, f16vec2; };\n"
    "float terminateInvocation(D d) { float float16_t = d.demote, int64_t = d.OPENPETE_PSX_MATERIAL_GLSL; return float16_t + int64_t + d.f16vec2; }\n"
    TF "\n{\n"
    "    S s = S(W, f); float demote = terminateInvocation(D(W, W, W)); w[int(demote)] = demote;\n"
    "    for (int i = 0; i < OP_PICKS; i++) { at[i] = ivec2(i, 0); w[i] = same(s.key, L(s.same.x)) && t[i].on ? round(tint) : W; }\n"
    "}\n";
static const char k_material[] =
    "#include \"openpete_psx_material.glsl\"\n"
    "#define L(x) (vec4(x))\n"
    "#define key 7\n"
    "#define OPEN {\n"
    "#define s nonsense\n"
    "const vec4 W = vec4(0.5);\n"
    "struct S { vec4 same; int i; };\n"
    "vec4 same(vec4 a) { return a * W; }\n"
    "float round(float x, float y) { return x + y; }\n"
    "vec4 tint(vec4 x) { return x * round(1.0, 2.0); }\n"
    "vec4 op_material(vec4 base) { S q = S(same(base), key); return tint(L(1.0) * q.same) + vec4(op_filtered(base.xy)); }\n";

/** @brief An accepted filter compiles in one module with a material that uses the same names for other things; unprefixed it does not. */
static void test_module(const char* sdk) {
    openpete_mod_filter_source_t o;
    CHECK(check(&T5, k_shares, strlen(k_shares), &o) == 0);
    if (!o.text) { printf("FAIL line %d: %s\n", o.line, o.why); s_fail++; return; }
    CHECK(strstr(o.text, OPENPETE_MOD_FILTER_PREFIX "same") && strstr(o.text, OPENPETE_MOD_FILTER_PREFIX "round") && strstr(o.text, "op_filter("));
    for (int prefixed = 1; prefixed >= 0; prefixed--) {
        char src[16384];
        snprintf(src, sizeof src,
                 "#version 450\n#extension GL_GOOGLE_include_directive : require\n#extension GL_EXT_demote_to_helper_invocation : require\n"
                 "#extension GL_EXT_shader_explicit_arithmetic_types : require\n#include \"openpete_psx_material.glsl\"\n%s\n%s\n"
                 "float op_filtered(vec2 f) { OpTexel t[21]; ivec2 at[4]; float w[4]; op_filter(t, f, f, at, w); return w[0]; }\n%s",
                 openpete_mod_filter_source_header(), o.text, k_material);
        uint32_t* w = NULL;
        openpete_mod_glsl_input_t in;
        openpete_mod_glsl_input_init(&in, src, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, "filter.frag", sdk);
        const size_t n = openpete_mod_glsl_compile(&in, NULL, prefixed ? "mod_filter_module.log" : NULL, &w);
        if ((n != 0) != prefixed) { printf("FAIL module %s: %zu words (mod_filter_module.log)\n", prefixed ? "with the prefix" : "without it", n); s_fail++; }
        free(w);
        for (char* p = o.text; (p = strstr(p, OPENPETE_MOD_FILTER_PREFIX)) != NULL;)
            memmove(p, p + strlen(OPENPETE_MOD_FILTER_PREFIX), strlen(p + strlen(OPENPETE_MOD_FILTER_PREFIX)) + 1);
    }
    free(o.text);
}

/* What a judge is asked about a module without marked loops. */
static const openpete_mod_spv_filter_ask_t k_ask = { "OpTexel", OPENPETE_MOD_FILTER_TURN "(", NULL, NULL, 0 };

/** @brief Judge a module compiled from a whole shader, past the rules for the text.
 * @param src The shader, whose function under judgement is `void op_filter(...)`.
 * @param n Receives the word count.
 * @param f Receives what was found.
 * @return The malloc'd words. */
static uint32_t* judged(const char* src, size_t* n, openpete_mod_spv_filter_t* f) {
    char log[1024] = "";
    uint32_t* w = NULL;
    *n = openpete_mod_glsl_compile_text(src, log, sizeof log, &w);
    if (!*n) { printf("FAIL does not compile: %s\n%s\n", log, src); s_fail++; }
    (void)openpete_mod_spv_filter_ok(w, *n, &k_ask, f);
    return w;
}

/** @brief The module's own list refuses what the rules for the text name, whatever let it pass them. */
static void test_list(void) {
    static const struct { const char *globals, *body; int instruction; } k[] = {
        { "", "x = dFdx(x);", 207 }, { "", "x = fwidthCoarse(x);", 17 }, { "", "if (x > 0.5) discard;", 252 },
        { "", "x = float(double(x) * 2.0lf);", 17 }, { "", "x = ldexp(x, 2);", 12 }, { "", "x = float(packHalf2x16(vec2(x)));", 12 },
        { "layout(location = 0) in float i;\n", "x = i;", 71 }, { "layout(location = 0) out float o;\n", "o = x;", 71 },
        { "layout(set = 0, binding = 0) uniform sampler2D s;\n", "x = texture(s, vec2(x)).x;", 71 },
        { "", "x = gl_FragCoord.x;", 71 }, { "layout(push_constant) uniform P { float p; };\n", "x = p;", 71 },
        { "", "mediump float y = x; y *= 2.0; x = y;", 71 }, { "", "x = exp(x) + mix(x, 1.0, 0.5);", 0 },
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        char src[512];
        size_t n = 0;
        openpete_mod_spv_filter_t f;
        snprintf(src, sizeof src, "%svoid op_filter(inout float x) { %s }\nvoid main() { float x; op_filter(x); }\n", k[i].globals, k[i].body);
        free(judged(src, &n, &f));
        const int wanted = k[i].instruction ? OPENPETE_MOD_SPV_FILTER_FOREIGN : OPENPETE_MOD_SPV_FILTER_OK;
        if (f.why == wanted && f.number == k[i].instruction) continue;
        printf("FAIL %s: finding %d, instruction %d\n", k[i].body, f.why, (int)f.number);
        s_fail++;
    }
}

/** @brief The estimate of what macros write out, for texts small enough to work it out by hand. */
static void test_macro_words(void) {
    static const struct { const char* text; double words; int line; } k_words[] = {
        { "a b c", 3, 1 },
        { "#define A x y\nA A", 6, 2 },                               /* a name counts as well as what it writes */
        { "#define A A\nA", 2, 2 },                                   /* a macro in itself is a plain word */
        { "#define P(a, b) a b b b\nP(x, y)", 5 + 1 + 2 + 2 + 6 + 6, 2 },   /* the second argument is written three times */
        { "#define I(x) x\nI(y)", 2 + 1 + 2 + 2, 2 },                 /* an argument is read by the call and in its place */
        { "#define I(x) x\nI(I(y))", 2 + 1 + 4 + 2 + 3 + 3 + 2, 2 },
    };
    for (size_t i = 0; i < sizeof k_words / sizeof *k_words; i++) {
        int line = 0;
        const double words = openpete_mod_filter_macros_words(k_words[i].text, &line);
        if (words != k_words[i].words || line != k_words[i].line) { printf("FAIL macros %zu: %g words, line %d\n", i, words, line); s_fail++; }
    }
}

/** @brief A module passes when each of its indices is a number inside, the lesser of something and one, or one of a row of such numbers. */
static void test_bounded(void) {
    static const struct { const char* index; int ok; } k_index[] = {
        { "a[i]", 0 }, { "a[3]", 1 }, { "a[min(i, 3u)]", 1 }, { "a[min(3u, i)]", 1 }, { "a[min(i, 4u)]", 0 }, { "a[max(i, 3u)]", 0 },
        { "v[i]", 0 }, { "v[min(i, 3u)]", 1 }, { "v[min(i, 4u)]", 0 }, { "(v + v)[i]", 0 }, { "(v + v)[min(i, 3u)]", 1 }, { "(v + v)[min(i, 4u)]", 0 },
        { "a[uvec2(1u, 3u)[min(i, 1u)]]", 1 }, { "a[uvec2(1u, 4u)[min(i, 1u)]]", 0 }, { "a[uvec2(4u, 1u)[min(i, 1u)]]", 0 },
        { "m[i][1]", 0 }, { "m[1][i]", 0 }, { "m[min(i, 1u)][min(i, 1u)]", 1 }, { "s.r[i].e[1]", 0 }, { "s.r[1].e[i]", 0 }, { "s.r[min(i, 1u)].e[min(i, 2u)]", 1 },
    };
    for (size_t k = 0; k < sizeof k_index / sizeof *k_index; k++) {
        char src[600], log[2000];
        uint32_t* w = NULL;
        openpete_mod_spv_filter_t f;
        snprintf(src, sizeof src, "#version 450\nstruct R { float e[3]; }; struct S { float x; R r[2]; }; float a[4]; S s; vec4 v; mat2 m; uint i; float o;\nvoid main() { o = %s; }\n", k_index[k].index);
        const size_t n = openpete_mod_glsl_compile_text(src, log, sizeof log, &w);
        const int ok = n && openpete_mod_spv_filter_bounded(w, n, &f);
        if (!n || ok != k_index[k].ok) { printf("FAIL %s: bounded %d %s\n", k_index[k].index, ok, n ? "" : log); s_fail++; }
        free(w);
    }
}

/** @brief Put a module that may be damaged through every reader. */
static void damaged(const uint32_t* w, size_t n) {
    openpete_mod_spv_filter_t f;
    uint8_t lines[8];
    (void)openpete_mod_spv_filter_ok(w, n, &k_ask, &f);
    (void)openpete_mod_spv_filter_bounded(w, n, &f);
    openpete_mod_spv_filter_calls(w, n, lines, sizeof lines);
}

/** @brief A module that is cut anywhere, or has a word changed, is judged without harm. */
static void test_damaged(void) {
    size_t n = 0;
    uint32_t* w = compiled(&N4, "float g; void op_filter(vec2 f, vec2 px, inout ivec2 at[4], inout float w[4]) { " "for (int i = 0; i < 3; i++) { if (f.x > 0.5) continue; w[i] = f[i & 1]; } switch (int(f.x)) { case 1: w[0] = 1.0; } }", &n);
    openpete_mod_spv_filter_t f;
    CHECK(openpete_mod_spv_filter_ok(w, n, &k_ask, &f) == 1);
    CHECK(openpete_mod_spv_filter_bounded(w, n, &f) == 0 && f.why == OPENPETE_MOD_SPV_FILTER_INDEX);
    for (size_t cut = 0; cut < n; cut++) damaged(w, cut);
    unsigned seed = 1;
    for (int k = 0; k < 20000 && n; k++) {
        seed = seed * 1103515245u + 12345u;
        const size_t at = (seed >> 8) % n;
        const uint32_t was = w[at];
        seed = seed * 1103515245u + 12345u;
        w[at] = k % 3 == 0 ? seed : k % 3 == 1 ? was ^ (1u << (seed >> 27)) : w[(seed >> 8) % n];
        damaged(w, n);
        w[at] = was;
    }
    free(w);
}

/** @brief Run the tests over the staged SDK and the data directory. */
int main(int argc, char** argv) {
    if (argc != 3) { printf("usage: mod_filter_source_test <staged sdk> <data/mod-filter>\n"); return 2; }
    test_cases();
    test_numbers();
    test_files(argv[2]);
    test_prefix(argv[2]);
    test_every_phase();
    test_turns();
    test_amiss();
    test_same_picks(argv[2]);
    test_outcomes();
    test_module(argv[1]);
    test_list();
    test_macro_words();
    test_bounded();
    test_damaged();
    test_large();
    if (s_fail) printf("%d failed\n", s_fail);
    else printf("PASS %d texts, %d files, %d large texts\n", (int)(sizeof k_cases / sizeof *k_cases), FILES + 1, (int)(sizeof k_large / sizeof *k_large));
    return s_fail != 0;
}
