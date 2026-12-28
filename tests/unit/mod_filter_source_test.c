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
#include "mod_filter_source.h"
#include "mod_glsl.h"
#include "mod_spv_filter.h"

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
#define NO_END "nothing fixed in the file ends this loop: count from a number to a number; what depends on the pixel may only end it earlier"
#define NO_TEXTURE "a filter reads no texture, its texels come in t"
#define NO_IO "a filter has no inputs, outputs or buffers"
#define UNLISTED "it is not among the words and functions of GLSL that a filter may use"
#define MACRO " begins like op_at, OP_PICKS and OpTexel, which are the engine's"
#define TOO_LONG "the filter takes more than 262144 steps for one pixel, every turn of its loops and every call counted"
#define DEEP "more than 500 operators, brackets and branches in one another"
#define ENGINES "the names that begin like op_at, OP_PICKS and OpTexel are the engine's, and it has no "

typedef struct { const row_t* row; const char* text; int line; const char* why; } case_t;

/* Texts that pass, why NULL, and texts that are refused in exactly this line with exactly these words. */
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
    { &N4, "#ver\\\nsion 450\n" NF END, 1, "#ver cannot be used here" },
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
    /* what no one calls is not in the module */
    { &T5, "bool same(OpTexel a, OpTexel b) { return a == b; }\n" T("w[0] = 1.0;"), 0, NULL },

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
             "while (k > 0) { k--; if (f.x > 0.5) continue; s += 1.0; }\ndo { k += 2; } while (k < 9);\nw[0] = s;"), 0, NULL },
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
    { &N4, N("float s = 0.0; for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) s += f.x; w[0] = s;"), 0, NULL },
    { &N4, N("float s = 0.0;\nfor (int i = 0; i < 40000; i++) s += f.x;\nw[0] = s;"), 4, TOO_LONG },
    { &N4, "float g(int n) { int k; if (n > 0) k = 3; float s = 0.0;\nfor (int i = 0; i < k; i++) s += 1.0; return s; }\n" N("w[0] = g(1) + g(0);"), 2, NO_END },
    { &N4, N("float s = 0.0;\nfor (float x = 0.0; x < f.x; x += 0.1) s += x;\nw[0] = s;"), 4, NO_END },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) return; w[i] = 1.0; }"), 0, NULL },
    { &N4, N("for (int i = 0; i < 4 && w[i] == 0.0; i++) if (f.x > 0.5) { w[i] = 1.0; break; } else if (f.y > 0.5) continue; else w[i] = 2.0;"), 0, NULL },
    { &N4, N("int k = 0;\ndo { w[k] = 1.0; k++; if (f.y > 0.5) break; } while (k < 4 && f.x > 0.5);"), 0, NULL },
    { &N4, N("for (int y = 0; y < 3; y++) for (int x = 0; x < 3; x++) if (f.x > 0.5) return;"), 0, NULL },
    { &N4, "int seek(float a) { for (int i = 0; i < 4; i++) if (a > float(i)) return i; return 0; }\n" N("w[seek(f.x)] = 1.0;"), 0, NULL },
    { &N4, N("\nfor (;;) { if (f.x > 0.5) break; }"), 4, NO_END },
    { &N4, N("\nfor (;;) { if (f.x > 0.5) return; w[0] += 1.0; }"), 4, NO_END },
    { &N4, N("\nwhile (w[0] < f.x) for (int i = 0; i < 4; i++) w[0] += 1.0;"), 4, NO_END },
    { &N4, "void put(inout float x) { for (int i = 0; i < 4; i++) x += 1.0; }\n" N("\nwhile (w[0] < f.x) put(w[0]);"), 5, NO_END },
    { &N4, N("\nfor (int i = 0; i < 1000000000; i++) if (f.x > 0.5) break;"), 4, TOO_LONG },
    { &N4, N("\nfor (int i = 0; ; i++) { if (i == 1000000000) break; if (f.x > 0.5) break; }"), 4, TOO_LONG },
    { &N4, N("for (int i = 0; i < 4; i++) { if (f.x > 0.5) break;\nfor (int j = 0; j < 1000000000; j++) w[0] += 1.0; }"), 4, TOO_LONG },
    { &N4, N("\nfor (int i = 0; ; i++) { if (f.x > 0.5) break; " WORK WORK WORK "if (i == 1000000000) break; }"), 4, TOO_LONG },
    /* what holds a known value behind a loop that may have ended early */
    { &N4, N("int n = 0;\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; n++; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 5, NO_END },
    { &N4, N("int n = 4;\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) break; w[i] = 1.0; }\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("int n = f.x > 0.5 ? 3 : 4;\nfor (int i = 0; i < 4 && i < n; i++) w[i] = 1.0;"), 0, NULL },
    { &N4, N("int n = 4;\nif (f.x > 0.5) n = 3;\nfor (int i = 0; i < n; i++) w[i] = 1.0;"), 5, NO_END },
    { &N4, N("\nfor (int i = 0; ; i++) { if (f.x > 0.5) continue; if (i == 2) break; w[i] = 1.0; }"), 4, NO_END },
    { &N4, N("\nfor (int i = 0; i < 4; i++) { if (f.x > 0.5) i++; w[0] += 1.0; }"), 4, NO_END },
    { &N4, N("float x = f.x;\nwhile (x > 0.0) x -= 0.1;\nw[0] = x;"), 4, NO_END },
    { &N4, N("float x = f.x;\n\ndo x -= 0.1; while (x > 0.0);\nw[0] = x;"), 5, NO_END },
    { &N4, "float sum(int n) { float s = 0.0; for (int i = 0; i < n; i++) s += 1.0; return s; }\n" N("w[0] = sum(3) + sum(int(f.x * 9.0));"), 1, NO_END },
    { &N4, N("if (f.x > 0.5) return;\nfor (int i = 0; i < 4; i++) w[i] = 1.0;"), 0, NULL },

    /* what the compiler says */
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

/** @brief Check a text as its manifest row declares it.
 * @param row The row.
 * @param text The text's bytes.
 * @param len Their count.
 * @param o Receives the result; the caller frees o->text.
 * @return As openpete_mod_filter_source_check. */
static int check(const row_t* row, const char* text, size_t len, openpete_mod_filter_source_t* o) {
    return openpete_mod_filter_source_check(text, len, row->footprint, row->picks, row->sees, o);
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
    const int right = !why ? rc == 0 : rc != 0 && o.why[0] && (!why[0] || (o.line == line && strcmp(o.why, why) == 0));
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
    { "a loop without an end", &N4, 1, "", "", "", "", N("for (;;) { }"), 3, TOO_LONG },
    { "a loop of a billion turns", &N4, 1, "", "", "", "", N("float s = 0.0;\nfor (int i = 0; i < 1000000000; i++) s += 1.0;"), 4, TOO_LONG },
    { "loops in one another", &N4, 9, NF "\n{ ", "for (int i@ = 0; i@ < 9; i@++) ", "w[0] += 1.0;", "", "}\n", 2, TOO_LONG },
    { "calls that double", &N4, 40, "float g0(float x) { return x + 1.0; }\n", "float g$(float x) { return g@(x) + g@(x); }\n", "", "", N("w[0] = g40(f.x);"), 1, TOO_LONG },
    { "calls in one another", &N4, 100, "float g0(float x) { return x + 1.0; }\n", "float g$(float x) { return g@(x); }\n", "", "", N("w[0] = g100(f.x);"), 39, "calls, branches and loops stand in one another too deep" },
    /* large and sound */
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
    CHECK(pthread_attr_init(&a) == 0 && pthread_attr_setstacksize(&a, 1024 * 1024) == 0);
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

/* A filter and a material that share every kind of name, GLSL's functions and
 * the filter's own words as the material's macros among them. */
static const char k_shares[] =
    "#define L(x) ((x) * 0.5)\n"
    "const float W = 0.25;\n"
    "struct S { float key; vec2 same; };\n"
    "bool same(float a, float b) { return a == b; }\n"
    "float round(float x) { return L(x); }\n"
    "float tint = 3.0;\n"
    TF "\n{\n"
    "    S s = S(W, f);\n"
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
    openpete_mod_glsl_include_t inc;
    openpete_mod_glsl_include_init(&inc, "filter.frag", sdk);
    for (int prefixed = 1; prefixed >= 0; prefixed--) {
        char src[16384];
        snprintf(src, sizeof src,
                 "#version 450\n#extension GL_GOOGLE_include_directive : require\n#include \"openpete_psx_material.glsl\"\n%s\n%s\n"
                 "float op_filtered(vec2 f) { OpTexel t[21]; ivec2 at[4]; float w[4]; op_filter(t, f, f, at, w); return w[0]; }\n%s",
                 openpete_mod_filter_source_header(), o.text, k_material);
        uint32_t* w = NULL;
        const size_t n = openpete_mod_glsl_compile(src, OPENPETE_MOD_GLSL_STAGE_FRAG, &inc, NULL, prefixed ? "mod_filter_module.log" : NULL, &w);
        if ((n != 0) != prefixed) { printf("FAIL module %s: %zu words (mod_filter_module.log)\n", prefixed ? "with the prefix" : "without it", n); s_fail++; }
        free(w);
        for (char* p = o.text; (p = strstr(p, OPENPETE_MOD_FILTER_PREFIX)) != NULL;)
            memmove(p, p + strlen(OPENPETE_MOD_FILTER_PREFIX), strlen(p + strlen(OPENPETE_MOD_FILTER_PREFIX)) + 1);
    }
    free(o.text);
}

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
    (void)openpete_mod_spv_filter_ok(w, *n, "op_filter(", "OpTexel", f);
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

/** @brief A module that is cut anywhere, or has a word changed, is judged without harm. */
static void test_damaged(void) {
    size_t n = 0;
    uint32_t* w = compiled(&N4, "float g; void op_filter(vec2 f, vec2 px, inout ivec2 at[4], inout float w[4]) { " "for (int i = 0; i < 3; i++) { if (f.x > 0.5) continue; w[i] = f[i & 1]; } switch (int(f.x)) { case 1: w[0] = 1.0; } }", &n);
    openpete_mod_spv_filter_t f;
    CHECK(openpete_mod_spv_filter_ok(w, n, "op_filter(", "OpTexel", &f) == 1);
    CHECK(openpete_mod_spv_filter_ok(w, n, "op_nothing(", "OpTexel", &f) == 0 && f.why == OPENPETE_MOD_SPV_FILTER_NO_FN);
    for (size_t cut = 0; cut < n; cut++) (void)openpete_mod_spv_filter_ok(w, cut, "op_filter(", "OpTexel", &f);
    unsigned seed = 1;
    for (int k = 0; k < 20000 && n; k++) {
        seed = seed * 1103515245u + 12345u;
        const size_t at = (seed >> 8) % n;
        const uint32_t was = w[at];
        seed = seed * 1103515245u + 12345u;
        w[at] = k % 3 == 0 ? seed : k % 3 == 1 ? was ^ (1u << (seed >> 27)) : w[(seed >> 8) % n];
        (void)openpete_mod_spv_filter_ok(w, n, "op_filter(", "OpTexel", &f);
        w[at] = was;
    }
    free(w);
}

/** @brief Run the tests over the staged SDK and the data directory. */
int main(int argc, char** argv) {
    if (argc != 3) { printf("usage: mod_filter_source_test <staged sdk> <data/mod-filter>\n"); return 2; }
    test_cases();
    test_files(argv[2]);
    test_prefix(argv[2]);
    test_module(argv[1]);
    test_list();
    test_damaged();
    test_large();
    if (s_fail) printf("%d failed\n", s_fail);
    else printf("PASS %d texts, %d files, %d large texts\n", (int)(sizeof k_cases / sizeof *k_cases), FILES + 1, (int)(sizeof k_large / sizeof *k_large));
    return s_fail != 0;
}
