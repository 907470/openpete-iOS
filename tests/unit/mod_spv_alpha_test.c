/* mod_spv_alpha_test - the alpha trace (core/mods/mod_spv_alpha.c) over
 * material sources compiled by the engine's front end: sources that hand the
 * alpha back by copies alone must be proven, sources that change it, drop the
 * pixel or write another output must be refused for that reason, and a module
 * cut inside its material function must be refused as malformed.
 *
 * Usage: mod_spv_alpha_test <sdk-dir> [--planted]
 * With --planted the program is linked to a trace that keeps the first path
 * into a block and forgets the others; it passes when each case whose answer
 * hangs on a meeting of paths is then called proven, which shows that the
 * cases see such a fault. Exit 0 on a pass, 1 otherwise. */

#include "mod_glsl.h"
#include "mod_spv_alpha.h"
#include "mod_twin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEAD "#version 450\n#extension GL_GOOGLE_include_directive : require\n" \
             "#include \"openpete_psx_material.glsl\"\n"
#define UNIFORMS "layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint; ivec4 pick; };\n"
#define MATERIAL "vec4 op_material(vec4 base) "

typedef struct {
    const char* name;
    const char* body;      /* the source behind HEAD */
    const char* preamble;  /* the profile's define, NULL for the stock profile */
    int         why;       /* the OPENPETE_MOD_ALPHA_* answer wanted */
    int         meets;     /* the answer hangs on a meeting of paths */
} alpha_case_t;

#define SPLIT "#ifdef OP_PROFILE_TERRAIN\n" MATERIAL "{ return vec4(base.rgb, 0.5); }\n" \
              "#else\n" MATERIAL "{ return base; }\n#endif\n"
#define HELPER_DISCARD UNIFORMS "float f(float x) { if (x > tint.x) discard; return x; }\n" \
                       MATERIAL "{ base.r = f(base.r); return base; }\n"

static const alpha_case_t k_cases[] = {
    { "swizzle", MATERIAL "{ return base.bgra; }\n", NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "built by parts", MATERIAL "{ vec4 c; c.a = base.a; c.rgb = base.bgr; return c; }\n", NULL,
      OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "overwritten and restored", UNIFORMS MATERIAL
      "{ vec4 keep = base; base = tint; base.r = keep.g; return vec4(base.rgb, keep.a); }\n", NULL,
      OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "inout helper", "void f(inout vec4 c) { c.rgb *= 0.5; }\n" MATERIAL "{ f(base); return base; }\n", NULL,
      OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "out helper", "void f(vec4 i, out vec4 o) { o = i.bgra; }\n" MATERIAL "{ vec4 r; f(base, r); return r; }\n",
      NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "nested helpers", "vec4 h(vec4 a) { return a; }\nvec4 f(vec4 a) { return h(a).gbra; }\n" MATERIAL
      "{ return f(h(f(base))); }\n", NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "loop over the colour", MATERIAL "{ vec4 c = base; for (int i = 0; i < 4; i++) c.rgb *= 0.9; return c; }\n",
      NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "every case of a switch", UNIFORMS MATERIAL "{ switch (pick.x) { case 0: return base; case 1: return base.bgra; "
      "default: return vec4(0.0, 0.0, 0.0, base.a); } }\n", NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "filtered copy", MATERIAL "{ return vec4(base.rgb * 0.5, base.a); }\n", OPENPETE_MOD_TWIN_PREAMBLE,
      OPENPETE_MOD_ALPHA_KEPT, 0 },

    { "times one", MATERIAL "{ return base * vec4(1.0); }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "another component", MATERIAL "{ return base.rgbr; }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "another argument's alpha", UNIFORMS "vec4 f(vec4 a, vec4 b) { return vec4(a.rgb, b.a); }\n" MATERIAL
      "{ return f(base, tint); }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "an overload keeps it", "vec4 op_material(vec4 a, float k) { return a; }\n" MATERIAL
      "{ return vec4(op_material(base, 1.0).rgb, 1.0); }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "store at a run-time index", UNIFORMS MATERIAL "{ base[pick.x] = 0.0; return base; }\n", NULL,
      OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "one early return", MATERIAL "{ if (base.r > 0.9) return vec4(1.0); return base; }\n", NULL,
      OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "helper changes it on one return", UNIFORMS "void f(inout vec4 c) { if (tint.x > 0.5) return; c.a = 0.5; }\n"
      MATERIAL "{ f(base); return base; }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "changed on one branch", UNIFORMS MATERIAL "{ if (tint.x > 0.0) base.a = 0.5; return base; }\n", NULL,
      OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "set on one branch", UNIFORMS MATERIAL
      "{ float a; if (tint.x > 0.0) a = base.a; return vec4(base.rgb, a); }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "loop scales it", MATERIAL "{ vec4 c = base; for (int i = 0; i < 4; i++) c *= 0.9; return c; }\n", NULL,
      OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "changed from the second turn on", MATERIAL "{ vec4 c = base, d = base; for (int i = 0; i < 4; i++) "
      "{ c = d; d.a = 1.0; } return c; }\n", NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "two values swapped by a loop", UNIFORMS MATERIAL
      "{ float x = base.a, y = base.r; for (int i = 0; i < pick.x; i++) { float t = x; x = y; y = "
      "t; } return vec4(base.rgb, x); }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a change that takes three turns to arrive", UNIFORMS MATERIAL
      "{ float x = base.a, y = base.a, z = base.a; for (int i = 0; i < pick.x; i++) { x = y; y = z; "
      "z = base.r; } return vec4(base.rgb, x); }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "change behind a break of an inner loop", UNIFORMS MATERIAL
      "{ vec4 c = base; for (int i = 0; i < pick.x; i++) { for (int j = 0; j < pick.y; j++) { if (j "
      "== 3) { c.a = 0.5; break; } if (j == 2) continue; } if (i == 1) break; } return c; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a swap in the inner of two loops", MATERIAL
      "{ vec4 c = base; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { vec4 d = c; if (i "
      "== j) d = d.abgr; c = d; } return c; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "return inside do and while", UNIFORMS MATERIAL
      "{ vec4 c = base; do { if (pick.x == 1) return c; c.a = 0.0; } while (pick.y == 1); return "
      "base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a loop left by return alone", UNIFORMS MATERIAL
      "{ for (;;) { if (pick.x > 0) return base; if (pick.y > 0) base.a = 1.0; } }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a case that falls into the next", UNIFORMS MATERIAL
      "{ switch (pick.x) { case 0: base.a = 0.0; case 1: break; default: base.r = 0.0; } return "
      "base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a switch without a default", UNIFORMS MATERIAL
      "{ switch (pick.x) { case 0: base.a = 0.0; break; } return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a constant the pipeline sets", "layout(constant_id = 90) const int OP_CASE = 0;\n" MATERIAL
      "{ if (OP_CASE == 1) base.a = 0.0; return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "a component the pipeline chooses", "layout(constant_id = 90) const int OP_CASE = 0;\n" MATERIAL
      "{ base[OP_CASE] = 0.0; return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "a member of a struct", "struct held { vec4 c; float f; };\n" MATERIAL
      "{ held q; q.c = base; q.c.a = 0.5; return q.c; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "an element of an array", UNIFORMS MATERIAL
      "{ vec4 a[2]; a[0] = base; a[1] = vec4(0.0); return a[pick.x & 1]; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "a column of a matrix", MATERIAL
      "{ mat4 m = mat4(1.0); m[0] = base; m[0].a = 0.0; return m[0]; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "a global changed by a helper", "vec4 held;\nvoid f() { held.a = 0.0; }\n" MATERIAL
      "{ held = base; f(); return held; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "the alpha alone handed to a helper", "void f(inout float x) { x = 0.0; }\n" MATERIAL
      "{ f(base.a); return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "a helper that may leave its result unset", UNIFORMS "void f(out vec4 x) { if (pick.x > 0) x = vec4(0.0); }\n" MATERIAL
      "{ f(base); return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "an instruction that writes through a pointer", MATERIAL
      "{ base.r = modf(base.g, base.a); return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "one helper with two answers", UNIFORMS "vec4 f(vec4 c, bool z) { if (z) c.a = 0.0; return c; }\n" MATERIAL
      "{ vec4 q = f(base, false); return f(q, pick.x > 0); }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "the last argument wins", "void f(inout vec4 x, inout vec4 y) { x.a = 0.0; y.r = 0.0; }\n" MATERIAL
      "{ f(base, base); return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "chosen by a condition", UNIFORMS MATERIAL
      "{ return pick.x > 0 ? base : base.rgbb; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 1 },
    { "mixed by a condition", UNIFORMS MATERIAL
      "{ return mix(base, vec4(0.0), bvec4(pick.x > 0)); }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "a path without a return", UNIFORMS MATERIAL
      "{ if (pick.x > 0) return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "comma", MATERIAL
      "{ return (base.a = 0.0, base); }\n",
      NULL, OPENPETE_MOD_ALPHA_CHANGED, 0 },
    { "writes the sample mask", MATERIAL
      "{ gl_SampleMask[0] = 0; return base; }\n",
      NULL, OPENPETE_MOD_ALPHA_WRITES, 0 },

    { "discard in a helper", HELPER_DISCARD, NULL, OPENPETE_MOD_ALPHA_DROPS, 0 },
    { "discard under the filter", HELPER_DISCARD, OPENPETE_MOD_TWIN_PREAMBLE, OPENPETE_MOD_ALPHA_WRITES, 0 },
    { "writes the depth", MATERIAL "{ gl_FragDepth = 0.0; return base; }\n", NULL, OPENPETE_MOD_ALPHA_WRITES, 0 },

    { "split by profile, stock", SPLIT, NULL, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "split by profile, portal", SPLIT, OPENPETE_MOD_GLSL_PORTAL_PREAMBLE, OPENPETE_MOD_ALPHA_KEPT, 0 },
    { "split by profile, terrain", SPLIT, OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE, OPENPETE_MOD_ALPHA_CHANGED, 0 },
};
#define CASES (sizeof k_cases / sizeof k_cases[0])

/** @brief Compile one case with the engine's front end.
 *
 * @param out Receives the module, the caller's to free.
 * @return Its word count, 0 when it does not compile. */
static size_t compile(const char* sdk, const alpha_case_t* c, uint32_t** out) {
    char src[4096];
    openpete_mod_glsl_input_t in;
    snprintf(src, sizeof src, "%s%s", HEAD, c->body);
    openpete_mod_glsl_input_init(&in, src, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, "case.frag", sdk);
    in.preamble = c->preamble;
    return openpete_mod_glsl_compile(&in, NULL, "/dev/stderr", out);
}

/** @brief Return the word index of the material function's OpFunction and, in end, of the word past its OpFunctionEnd; 0 when missing. */
static size_t material_fn(const uint32_t* w, size_t n, size_t* end) {
    enum { OP_NAME = 5, OP_FUNCTION = 54, OP_FUNCTION_END = 56 };
    uint32_t id = 0;
    size_t at = 0;
    for (size_t i = 5; i < n && (w[i] >> 16); i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == OP_NAME && strcmp((const char*)&w[i + 2], OPENPETE_MOD_SPV_MATERIAL_FN) == 0) id = w[i + 1];
        if (op == OP_FUNCTION && id && w[i + 2] == id) at = i;
        if (op == OP_FUNCTION_END && at) { *end = i + 1; return at; }
    }
    return 0;
}

/** @brief Ask a module cut at every word inside its material function, each cut a block of its exact size.
 *
 * @return The number of cuts not refused as malformed, or 1 when nothing was cut. */
static int cuts_accepted(const uint32_t* w, size_t n) {
    size_t end = 0;
    int bad = 0;
    const size_t at = material_fn(w, n, &end);
    for (size_t k = at + 1; at && k < end; k++) {
        uint32_t* cut = (uint32_t*)malloc(k * sizeof *cut);
        int why = OPENPETE_MOD_ALPHA_KEPT;
        if (!cut) return 1;
        memcpy(cut, w, k * sizeof *cut);
        if (openpete_mod_spv_alpha_kept(cut, k, OPENPETE_MOD_SPV_MATERIAL_FN, &why) ||
            why != OPENPETE_MOD_ALPHA_MALFORMED) {
            printf("FAIL cut at word %zu of %zu: %s\n", k, n, openpete_mod_spv_alpha_reason(why));
            bad++;
        }
        free(cut);
    }
    printf("%s cut inside the material function, %zu lengths\n", at && !bad ? "ok  " : "FAIL", at ? end - at - 1 : 0);
    return at ? bad : 1;
}

/** @brief Compile and ask one case, and cut the first case's module.
 *
 * @param planted Nonzero for the faulty trace: only the cases that hang on a meeting are judged, and must be called proven.
 * @return 0 when the answer is the one wanted. */
static int run_case(const char* sdk, const alpha_case_t* c, int planted) {
    uint32_t* w = NULL;
    const size_t n = compile(sdk, c, &w);
    int why = OPENPETE_MOD_ALPHA_REASONS, bad = 1;
    if (n) {
        const int kept = openpete_mod_spv_alpha_kept(w, n, OPENPETE_MOD_SPV_MATERIAL_FN, &why);
        bad = why != (planted ? OPENPETE_MOD_ALPHA_KEPT : c->why) || kept != (why == OPENPETE_MOD_ALPHA_KEPT);
    }
    printf("%s %s: %s\n", bad ? "FAIL" : "ok  ", c->name, n ? openpete_mod_spv_alpha_reason(why) : "does not compile");
    if (n && !planted && c == k_cases) bad += cuts_accepted(w, n);
    free(w);
    return bad;
}

/** @brief Run the cases. */
int main(int argc, char** argv) {
    const int planted = argc > 2 && strcmp(argv[2], "--planted") == 0;
    int bad = 0, ran = 0;
    if (argc < 2) return 1;
    for (size_t k = 0; k < CASES; k++) {
        if (planted && !k_cases[k].meets) continue;
        bad += run_case(argv[1], &k_cases[k], planted) != 0;
        ran++;
    }
    printf("mod_spv_alpha_test%s: %d of %d cases as wanted\n", planted ? " --planted" : "", ran - bad, ran);
    return bad || !ran;
}
