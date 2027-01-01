/* mod_filter_module_test - puts together the fragment modules that draw with a
 * mod's texture filter and compiles each through the compile-on-boot front end
 * (core/mods/mod_glsl.c) against the staged SDK.
 *
 * A module is, in this order: `#version` and the GLSL include extension; the
 * profile's defines; the filter's defines (psx_tap_form.glsl lists them);
 * openpete_psx_material.glsl, or openpete_psx_decal.glsl for a drop shadow, which
 * includes the filter's text at its end under the name
 * openpete_filter_text.glsl; the material's text, or none with OP_FORM_STOCK 1
 * for a face no material stands on.
 *
 * A face no material stands on is drawn by the engine's own stage: its source
 * (mod_filter_stages.h), compiled with the stage's defines and the filter's ahead
 * of it, the filter's text under the same name.
 *
 * Checked: every profile with every filter below, under a material and without
 * one, written out and as loops, compiles, passes spirv-val when a validator is
 * given, and holds op_filter(), the material exactly where it has one, and the
 * question whether the filter was cut short exactly where the filter has it. The
 * same for every stage of the engine; and the list of these has a row for each
 * filtered twin the engine was built with. A material may use a name the filter's
 * text uses. Defines that contradict one another are refused, each by its own
 * #error.
 *
 * A face without a material is drawn on the host besides, by the walked scene's
 * module of the header and by the engine's scene stage (mod_filter_face.h): its
 * class is the one of its texels, though divisions err, and no texel is read past
 * the image.
 *
 * A filter that sees no texel draws in place of the engine's bilinear
 * (psx_filter_mix.glsl). On the ground, on a walked face and on a drop shadow the
 * bilinear filter of mods/filter-example, also times a number, draws every pixel as
 * the engine's own module does, reads the images as often on each, and has as many
 * instructions that read one; weights that leave no sum whatever the texels draw what
 * weights of 0 draw (mod_filter_same.h); and the colours of mods/n64-three-point and
 * of filters with weights under 0, or without a sum on some pixels, are those the
 * rules give (mod_filter_straight.h).
 *
 * Usage: mod_filter_module_test <sdk-dir> <engine-spv-dir> <mods-dir> [<spirv-val>]
 * Exit 0 when all of it holds, 1 otherwise. */
#include "mod_filter_stages.h"
#include "mod_filter_face.h"
#include "mod_filter_same.h"
#include "mod_filter_straight.h"
#include "mod_glsl.h"
#include "mod_spv_reflect.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The values OP_FILTER_FOOTPRINT and OP_FILTER_SEES take, as
 * psx_tap_form.glsl names them. */
enum { FOOT_2X2, FOOT_4X4, FOOT_5X5 };
enum { SEES_NOTHING, SEES_TEXELS };

/* What a module needs to know of a filter. */
typedef struct {
    const char* name;
    const char* text;
    const char* spent;      /* NULL for a filter that cannot be cut short */
    int         footprint, picks, sees, light, turned;
    double      hold;       /* 0 for none */
    int         numbers;    /* whether it reads numbers of the mod's settings */
} filter_t;

/* The weights of the bilinear filter, ahead of what a filter below does with them. */
#define BILINEAR_TEXT \
    "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n" \
    "{\n" \
    "    for (int i = 0; i < 4; i++) {\n" \
    "        at[i] = ivec2(i & 1, i >> 1);\n" \
    "        w[i] = ((i & 1) == 0 ? 1.0 - f.x : f.x) * (i < 2 ? 1.0 - f.y : f.y);\n" \
    "    }\n"

static const filter_t k_filters[] = {
    { .name = "plain", .footprint = FOOT_2X2, .picks = 4, .sees = SEES_NOTHING, .text = BILINEAR_TEXT "}\n" },
    { .name = "nothing", .footprint = FOOT_2X2, .picks = 4, .sees = SEES_NOTHING, .light = 1,
      .text = BILINEAR_TEXT "}\n" },
    { .name = "ring", .footprint = FOOT_4X4, .picks = 16, .sees = SEES_TEXELS, .hold = 0.5,
      .text = "float flt_a_(float d) { return max(1.0 - 0.5 * abs(d), 0.0); }\n"
              "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
              "{\n"
              "    for (int i = 0; i < OP_TEXELS; i++) {\n"
              "        at[i] = ivec2(i & 3, i >> 2) - 1;\n"
              "        w[i] = t[i].on ? flt_a_(float(at[i].x) - f.x) * flt_a_(float(at[i].y) - f.y) : 0.0;\n"
              "    }\n"
              "}\n" },
    { .name = "turned", .footprint = FOOT_5X5, .picks = 2, .sees = SEES_TEXELS, .turned = 1,
      .text = "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
              "{\n"
              "    const bool cut = t[op_at(1, 0)].key == t[op_at(0, 1)].key && t[op_at(0, 0)].key != t[op_at(1, 0)].key;\n"
              "    at[1] = ivec2(1, 0);\n"
              "    w[1] = cut ? clamp((f.x + f.y - 0.5) / max(px.x + px.y, 1e-4) + 0.5, 0.0, 1.0) : 0.0;\n"
              "    w[0] = 1.0 - w[1];\n"
              "}\n" },
    { .name = "spent", .footprint = FOOT_2X2, .picks = 1, .sees = SEES_TEXELS, .spent = "flt_left_ < 0",
      .text = "int flt_left_ = 0;\n"
              "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
              "{\n"
              "    flt_left_ = 8;\n"
              "    int i = 0;\n"
              "    while (!t[i & 3].on && --flt_left_ >= 0) i++;\n"
              "    at[0] = ivec2(i & 1, (i >> 1) & 1);\n"
              "    w[0] = 1.0;\n"
              "}\n" },
    { .name = "numbers", .footprint = FOOT_2X2, .picks = 4, .sees = SEES_NOTHING, .numbers = 1,
      .text = "float soft = op_num_f_(0); int steps = op_num_i_(1); bool hard = op_num_b_(7); "
              BILINEAR_TEXT "    if (hard) w[steps & 3] *= soft;\n}\n" },
};

/* The profiles that draw a filtered face, each with its contract header and what the engine defines for it. */
static const struct { const char* name; const char* header; const char* defines; } k_profiles[] = {
    { "terrain", "openpete_psx_material.glsl", OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE },
    { "scene",   "openpete_psx_material.glsl", "#define OP_SCENE_FILT 1\n" },
    { "portal",  "openpete_psx_material.glsl", OPENPETE_MOD_GLSL_PORTAL_PREAMBLE "#define OP_SCENE_FILT 1\n" },
    { "actor",   "openpete_psx_material.glsl", OPENPETE_MOD_GLSL_ACTOR_PREAMBLE "#define OP_SCENE_FILT 1\n" },
    { "shadow",  "openpete_psx_decal.glsl",    "#define OP_SCENE_FILT 1\n" },
};

/* A material that uses a name of the filters above for something else. */
static const char k_material[] =
    "layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint; };\n"
    "#define f 0.5\n"
    "vec4 op_material(vec4 base) { return vec4(mix(base.rgb, tint.rgb, f), base.a); }\n";

/* Where a run of the test compiles. */
typedef struct {
    const char* sdk;
    const char* spirv_val;  /* NULL for none */
    char        dir[64];
    int         modules, drawn, failed;
} bench_t;

/** @brief Write a file of the test's directory.
 *
 * @param b The test's directory.
 * @param name The file's name in it.
 * @param data The bytes.
 * @param len Their count.
 * @param path Receives the path.
 * @param cap Its size.
 * @return 0, or -1 when the write failed. */
static int put_file(const bench_t* b, const char* name, const void* data, size_t len, char* path, size_t cap) {
    snprintf(path, cap, "%s/%s", b->dir, name);
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    const size_t put = fwrite(data, 1, len, f);
    return fclose(f) == 0 && put == len ? 0 : -1;
}

/** @brief Write what the engine defines for a filter, ahead of the header.
 *
 * @param f The filter.
 * @param material Whether a material stands on the face.
 * @param loops Whether the passes stay loops.
 * @param out Receives the lines.
 * @param cap Its size. */
static void filter_defines(const filter_t* f, int material, int loops, char* out, size_t cap) {
    char hold[48] = "", spent[96] = "";
    if (f->hold > 0.0) snprintf(hold, sizeof hold, "#define OP_FILTER_HOLD %.9g\n", f->hold);
    if (f->spent) snprintf(spent, sizeof spent, "#define OP_FILTER_SPENT (%s)\n", f->spent);
    snprintf(out, cap,
             "#define OP_FILTER_FORM 1\n#define OP_FILTER_FOOTPRINT %d\n#define OP_FILTER_SEES %d\n"
             "#define OP_PICKS %d\n#define OP_FILTER_LIGHT %d\n#define OP_FILTER_TURNED %d\n%s%s%s"
             "#define OP_FORM_STOCK %d\n#define OP_FORM_LOOPS %d\n",
             f->footprint, f->sees, f->picks, f->light, f->turned, hold, spent, f->numbers ? "#define OP_FILTER_NUMBERS 1\n" : "", !material, loops);
}

/** @brief Compile the module of a profile and a filter.
 *
 * @param b Where to compile; its directory receives the filter's text under the
 *        name the header includes.
 * @param header The contract header.
 * @param profile The profile's defines.
 * @param defines The filter's defines.
 * @param text The filter's text.
 * @param material The material's text, "" for none.
 * @param words Receives the module.
 * @param log Receives the path of the compiler's log.
 * @param cap Its size.
 * @return The word count, 0 on failure. */
static size_t module_compile(const bench_t* b, const char* header, const char* profile, const char* defines,
                             const char* text, const char* material, uint32_t** words, char* log, size_t cap) {
    char path[128], source[4096];
    if (put_file(b, "openpete_filter_text.glsl", text, strlen(text), path, sizeof path) != 0) return 0;
    snprintf(source, sizeof source,
             "#version 450\n#extension GL_GOOGLE_include_directive : require\n%s%s"
             "#include \"%s\"\n%s", profile, defines, header, material);
    snprintf(path, sizeof path, "%s/module.frag", b->dir);
    snprintf(log, cap, "%s/module.log", b->dir);
    remove(log);
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, source, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, path, b->sdk);
    return openpete_mod_glsl_compile(&in, NULL, log, words);
}

/** @brief Run spirv-val on a module.
 *
 * @param b The test; without a validator nothing is run.
 * @param w The module.
 * @param n Its word count.
 * @return 1 when it validates or nothing ran, else 0. */
static int validates(const bench_t* b, const uint32_t* w, size_t n) {
    char path[128], cmd[1024];
    if (!b->spirv_val) return 1;
    if (put_file(b, "module.spv", w, n * sizeof *w, path, sizeof path) != 0) return 0;
    snprintf(cmd, sizeof cmd, "\"%s\" --target-env vulkan1.0 \"%s\"", b->spirv_val, path);
    return system(cmd) == 0;
}

/** @brief Draw a face without a material on the host with a compiled module (mod_filter_face.h) and count one that fails.
 *
 * @param b The test; its counts move.
 * @param name What the module is, for the line.
 * @param f The filter.
 * @param w The module.
 * @param n Its word count, 0 for a failed compile, which is counted elsewhere.
 * @param select STP_SELECT of a stage that has it, else 0. */
static void check_drawn(bench_t* b, const char* name, const filter_t* f, const uint32_t* w, size_t n, int select) {
    char what[96];
    if (!n) return;
    snprintf(what, sizeof what, "%s, %s", name, f->name);
    b->drawn++;
    b->failed += face_check(w, n, what, select);
}

/** @brief Return whether a module names a function. */
static int has(const uint32_t* w, size_t n, const char* name) {
    return openpete_mod_spv_has_name(w, n, name, strlen(name));
}

/** @brief Check what a compiled module holds; prints a line for one that fails, and frees it.
 *
 * @param b The test; its counts move.
 * @param name What the module is, for the line.
 * @param f The filter.
 * @param material Whether a material stands on the face.
 * @param loops Whether the passes stay loops.
 * @param w The module.
 * @param n Its word count, 0 for a failed compile.
 * @param log The path of the compiler's log. */
static void judge(bench_t* b, const char* name, const filter_t* f, int material, int loops, uint32_t* w, size_t n,
                  const char* log) {
    b->modules++;
    const char* why = !n                                                     ? "does not compile"
                      : !has(w, n, "op_filter(")                             ? "holds no op_filter()"
                      : has(w, n, "op_material(") != material                ? "holds op_material() and should not, or the reverse"
                      : has(w, n, "op_form_spent_(") != (f->spent != NULL)   ? "asks whether the filter was cut short and should not, or the reverse"
                      : !validates(b, w, n)                                  ? "does not validate"
                                                                             : NULL;
    if (why) {
        b->failed++;
        printf("FAIL %s, %s, %s, %s: %s\n", name, f->name, material ? "material" : "no material",
               loops ? "loops" : "written out", why);
        char* txt = n ? NULL : openpete_mod_glsl_read_file(log, NULL);
        if (txt) fputs(txt, stdout);
        free(txt);
    }
    if (n) free(w);
}

/** @brief Compile and check the module of a profile of the material header.
 *
 * @param b The test; its counts move.
 * @param profile The index of the profile.
 * @param f The filter.
 * @param material Whether a material stands on the face.
 * @param loops Whether the passes stay loops. */
static void check_module(bench_t* b, size_t profile, const filter_t* f, int material, int loops) {
    char defines[1024], log[128];
    uint32_t* w = NULL;
    filter_defines(f, material, loops, defines, sizeof defines);
    const size_t n = module_compile(b, k_profiles[profile].header, k_profiles[profile].defines, defines, f->text,
                                    material ? k_material : "", &w, log, sizeof log);
    if (!material && profile == 1) check_drawn(b, k_profiles[profile].name, f, w, n, 0);
    judge(b, k_profiles[profile].name, f, material, loops, w, n, log);
}

/** @brief Compile a stage of the engine with a filter: its source as it is staged, everything else ahead of it.
 *
 * @param b Where to compile.
 * @param s The stage.
 * @param f The filter.
 * @param loops Whether the passes stay loops.
 * @param words Receives the module.
 * @param log Receives the path of the compiler's log.
 * @param cap Its size.
 * @return The word count, 0 on failure. */
static size_t stage_compile(const bench_t* b, const openpete_mod_filter_stage_t* s, const filter_t* f, int loops, uint32_t** words,
                            char* log, size_t cap) {
    char defines[1024], preamble[1280], path[512];
    snprintf(log, cap, "%s/module.log", b->dir);
    remove(log);
    filter_defines(f, 0, loops, defines, sizeof defines);
    snprintf(preamble, sizeof preamble, "%s%s", s->defines, defines);
    snprintf(path, sizeof path, "%s/shaders/%s", b->sdk, s->source);
    char* source = openpete_mod_glsl_read_file(path, NULL);
    const int put = put_file(b, "openpete_filter_text.glsl", f->text, strlen(f->text), path, sizeof path);
    snprintf(path, sizeof path, "%s/module.frag", b->dir);
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, source, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, path, b->sdk);
    in.preamble = preamble;
    const size_t n = source && put == 0
        ? openpete_mod_glsl_compile(&in, NULL, log, words) : 0;
    free(source);
    return n;
}

/** @brief Compile and check a stage of the engine with a filter.
 *
 * @param b The test; its counts move.
 * @param s The stage.
 * @param f The filter.
 * @param loops Whether the passes stay loops. */
static void check_stage(bench_t* b, const openpete_mod_filter_stage_t* s, const filter_t* f, int loops) {
    char log[128];
    uint32_t* w = NULL;
    const size_t n = stage_compile(b, s, f, loops, &w, log, sizeof log);
    for (int select = 0; select < 3 && strcmp(s->stock, "psx_scene.frag.spv") == 0; select++) check_drawn(b, s->stock, f, w, n, select);
    judge(b, s->stock, f, 0, loops, w, n, log);
}

/* The stages a filter in place is drawn on, and the engine's own module of each. */
static const struct { const char *stock, *engine; uint32_t kinds; } k_places[SAME_STAGES] = {
    [SAME_SCENE]  = { "psx_scene.frag.spv",        "psx_scene_filt.frag.spv",        SAME_OF_SCENE },
    [SAME_GROUND] = { "terrain.frag.spv",          "terrain.frag.spv",               SAME_OF_GROUND },
    [SAME_SHADOW] = { "shadow_decal_tex.frag.spv", "shadow_decal_tex_filt.frag.spv", SAME_OF_SHADOW },
};
enum { PLACE_PIXELS = 1500, ODD_PIXELS = 400, STRAIGHT_PIXELS = 2500 };

/* The bilinear weights times a number: the engine's picture. */
static const char* const k_scaled[] = {
    BILINEAR_TEXT "    for (int i = 0; i < 4; i++) w[i] = -w[i];\n}\n",
    BILINEAR_TEXT "    for (int i = 0; i < 4; i++) w[i] *= 536870912.0;\n}\n",           /* 2^29 */
    BILINEAR_TEXT "    for (int i = 0; i < 4; i++) w[i] *= 8.0779357e-28;\n}\n",         /* 2^-90 */
};

/* Weights that leave no sum on any pixel. */
static const char k_zero[] = "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { }\n";
static const struct { const char *text, *spent; } k_odd[] = {
    { BILINEAR_TEXT "    w[2] = (f.x - f.x) / (f.y - f.y);\n}\n", NULL },
    { BILINEAR_TEXT "    w[1] = 1.0 / (f.x - f.x);\n}\n", NULL },
    { BILINEAR_TEXT "    w[3] = 3e9;\n}\n", NULL },
    { BILINEAR_TEXT "    for (int i = 0; i < 4; i++) { at[i] = ivec2(0, 1); w[i] = (i & 1) == 0 ? 0.5 : -0.5; }\n}\n", NULL },
    { "int flt_left_ = 0;\n" BILINEAR_TEXT "    flt_left_ = -1;\n}\n", "flt_left_ < 0" },
};

/** @brief Give the weights of mods/n64-three-point (straight_weights_t). */
static void weights_n64(const double f[2], double v[4]) {
    const int beyond = f[0] + f[1] > 1.0;
    v[0] = beyond ? 0.0 : 1.0 - f[0] - f[1];
    v[1] = beyond ? 1.0 - f[1] : f[0];
    v[2] = beyond ? 1.0 - f[0] : f[1];
    v[3] = beyond ? f[0] + f[1] - 1.0 : 0.0;
}

/** @brief Give the bilinear weights stretched about a quarter, some of them under 0 (straight_weights_t). */
static void weights_lobe(const double f[2], double v[4]) {
    for (int i = 0; i < 4; i++) v[i] = (i & 1 ? f[0] : 1.0 - f[0]) * (i >> 1 ? f[1] : 1.0 - f[1]) * 5.0 - 1.0;
}

/** @brief Give no weight (straight_weights_t). */
static void weights_zero(const double f[2], double v[4]) {
    (void)f;
    for (int i = 0; i < 4; i++) v[i] = 0.0;
}

/** @brief Give two weights that cancel where both their texels count (straight_weights_t). */
static void weights_cancel(const double f[2], double v[4]) {
    (void)f;
    v[0] = 0.5;
    v[1] = -0.5;
    v[2] = v[3] = 0.0;
}

/** @brief Give bilinear weights times 2^-99, whose sizes pass 1e-30 only where most of them count (straight_weights_t). */
static void weights_tiny(const double f[2], double v[4]) {
    for (int i = 0; i < 4; i++) v[i] = (i & 1 ? f[0] : 1.0 - f[0]) * (i >> 1 ? f[1] : 1.0 - f[1]) * ldexp(1.0, -99);
}

/* Filters held against the rules; the first one's text is a mod's. */
static const struct { const char *name, *text; int picks; straight_weights_t* weights; } k_straight[] = {
    { "n64-three-point", NULL, 3, weights_n64 },
    { "weights under 0", BILINEAR_TEXT "    for (int i = 0; i < 4; i++) w[i] = w[i] * 5.0 - 1.0;\n}\n", 4, weights_lobe },
    { "weights of 0", k_zero, 4, weights_zero },
    { "two that cancel", "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
                         "{ w[0] = 0.5; at[1] = ivec2(1, 0); w[1] = -0.5; }\n", 4, weights_cancel },
    { "bilinear times 2^-99", BILINEAR_TEXT "    for (int i = 0; i < 4; i++) w[i] *= 1.5777218e-30;\n}\n", 4, weights_tiny },
};

/** @brief Read a module of the engine's build.
 *
 * @param dir The directory of its .spv files.
 * @param name The file.
 * @param n Receives the word count, 0 when it cannot be read.
 * @return The malloc'd words, or NULL. */
static uint32_t* engine_module(const char* dir, const char* name, size_t* n) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = fopen(path, "rb");
    *n = 0;
    if (!f) return NULL;
    const long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
    rewind(f);
    uint32_t* w = size > 0 ? (uint32_t*)malloc((size_t)size) : NULL;
    if (w && fread(w, 1, (size_t)size, f) == (size_t)size) *n = (size_t)size / 4u;
    fclose(f);
    return w;
}

/** @brief Compile a filter without t into a stage.
 *
 * @param b The test; a failed compile is counted.
 * @param stage SAME_*.
 * @param text The filter's text.
 * @param picks How many places it returns.
 * @param spent Its OP_FILTER_SPENT, NULL for none.
 * @param words Receives the module.
 * @return The word count, 0 on failure. */
static size_t place_compile(bench_t* b, int stage, const char* text, int picks, const char* spent, uint32_t** words) {
    const filter_t f = { .name = "in place", .text = text, .spent = spent, .footprint = FOOT_2X2, .picks = picks, .sees = SEES_NOTHING };
    char log[128];
    *words = NULL;
    const size_t n = stage_compile(b, openpete_mod_filter_stage_find(k_places[stage].stock), &f, 0, words, log, sizeof log);
    b->modules++;
    if (!n) { b->failed++; printf("FAIL %s with a filter in place does not compile:\n%s\n", k_places[stage].stock, text); }
    return n;
}

/** @brief Count the instructions of a module that read an image. */
static int image_reads(const uint32_t* w, size_t n) {
    int reads = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) reads += (w[i] & 0xFFFFu) >= 87 && (w[i] & 0xFFFFu) <= 98;   /* samples, a fetch, gathers, a read */
    return reads;
}

/** @brief Compile a filter, draw pixels with it and with another module of the stage, and count a pixel that differs as a failure.
 *
 * @param b The test; its counts move.
 * @param stage SAME_*.
 * @param text The filter's text.
 * @param spent Its OP_FILTER_SPENT, NULL for none.
 * @param w The other module.
 * @param n Its word count.
 * @param pixels How many.
 * @param t Receives the counts.
 * @return How many instructions of its module read an image. */
static int check_same(bench_t* b, int stage, const char* text, const char* spent, uint32_t* w, size_t n, int pixels, same_t* t) {
    uint32_t* own = NULL;
    memset(t, 0, sizeof *t);
    const size_t len = place_compile(b, stage, text, 4, spent, &own);
    if (!len) return 0;
    const int sites = image_reads(own, len);
    same_compare(w, n, own, len, stage, pixels, t);
    free(own);
    b->drawn++;
    if (t->differ == 0 && t->reads == 0 && t->stopped == 0 && t->drawn > 0) return sites;
    b->failed++;
    printf("FAIL %s: of %d pixels drawn %d differ, %d read the images another number of times, %d stopped%s%s; the filter:\n%s\n", k_places[stage].stock,
           t->drawn, t->differ, t->reads, t->stopped, t->why ? ", " : "", t->why ? t->why : "", text);
    return sites;
}

/** @brief Check a stage's filters in place against the engine's module and against one another.
 *
 * @param b The test; its counts move.
 * @param stage SAME_*.
 * @param dir The directory of the engine's .spv files.
 * @param smooth The text of mods/filter-example. */
static void check_place(bench_t* b, int stage, const char* dir, const char* smooth) {
    size_t n;
    same_t t;
    uint32_t* engine = engine_module(dir, k_places[stage].engine, &n);
    if (!n) { b->failed++; printf("FAIL %s/%s cannot be read\n", dir, k_places[stage].engine); return; }
    const int sites = check_same(b, stage, smooth, NULL, engine, n, PLACE_PIXELS, &t), stock = image_reads(engine, n);
    if (sites != stock) {
        b->failed++;
        printf("FAIL %s: %d instructions read an image under a filter in place, %d in the engine's module\n", k_places[stage].stock, sites, stock);
    }
    for (int k = 0; k < SAME_KINDS; k++) {
        if (!(k_places[stage].kinds >> k & 1u) || t.seen[k]) continue;
        b->failed++;
        printf("FAIL %s: no pixel %s was drawn\n", k_places[stage].stock, k_same_kinds[k]);
    }
    for (size_t k = 0; k < sizeof k_scaled / sizeof k_scaled[0]; k++) check_same(b, stage, k_scaled[k], NULL, engine, n, ODD_PIXELS, &t);
    free(engine);
    uint32_t* zero = NULL;
    n = place_compile(b, stage, k_zero, 4, NULL, &zero);
    for (size_t k = 0; n && k < sizeof k_odd / sizeof k_odd[0]; k++) check_same(b, stage, k_odd[k].text, k_odd[k].spent, zero, n, ODD_PIXELS, &t);
    free(zero);
}

/** @brief Check a stage's filters in place against the rules, and that each kind of pixel came up.
 *
 * @param b The test; its counts move.
 * @param stage SAME_GROUND or SAME_SCENE.
 * @param n64 The text of mods/n64-three-point. */
static void check_straight(bench_t* b, int stage, const char* n64) {
    const uint32_t joins = 1u << STRAIGHT_JOINED | 1u << STRAIGHT_JOINED_CLASS, bound = 1u << STRAIGHT_BOUNDED, full = 1u << STRAIGHT_FULL;
    const uint32_t under = 1u << STRAIGHT_NEGATIVE | 1u << STRAIGHT_BOUND_COLOUR, none = 1u << STRAIGHT_NO_SUM;
    const uint32_t all = ((1u << STRAIGHT_KINDS) - 1u) & ~(stage == SAME_GROUND ? bound : joins | full);
    uint32_t came = 0;
    for (size_t k = 0; k < sizeof k_straight / sizeof k_straight[0]; k++) {
        straight_t s = { 0 };
        uint32_t *w, seen = 0;
        const size_t n = place_compile(b, stage, k_straight[k].text ? k_straight[k].text : n64, k_straight[k].picks, NULL, &w);
        if (!n) continue;
        straight_compare(w, n, stage, STRAIGHT_PIXELS, k_straight[k].weights, &s);
        free(w);
        b->drawn++;
        for (int i = 0; i < STRAIGHT_KINDS; i++) seen |= (uint32_t)(s.seen[i] > 0) << i;
        came |= seen;
        /* The three-point filter by itself shows everything that weights of 0 and more can show. */
        const uint32_t want = k == 0 ? all & ~(under | none) : 0;
        if (s.looked && !s.wrong && !s.stopped && (seen & want) == want) continue;
        b->failed++;
        printf("FAIL %s, %s: %d of %d pixels are not what the rules give, %d stopped%s%s; kinds %03x, wanted %03x\n", k_places[stage].stock,
               k_straight[k].name, s.wrong, s.looked, s.stopped, s.why ? ", " : "", s.why ? s.why : "", (unsigned)seen, (unsigned)want);
    }
    for (int i = 0; i < STRAIGHT_KINDS; i++)
        if (all >> i & ~came >> i & 1u) { b->failed++; printf("FAIL %s: no pixel %s was looked at\n", k_places[stage].stock, k_straight_kinds[i]); }
}

/** @brief Check the filters that draw in place on the ground, a walked face and a drop shadow.
 *
 * @param b The test; its counts move.
 * @param dir The directory of the engine's .spv files.
 * @param mods The directory of the mods. */
static void check_places(bench_t* b, const char* dir, const char* mods) {
    char path[512];
    snprintf(path, sizeof path, "%s/filter-example/shaders/smooth.glsl", mods);
    char* smooth = openpete_mod_glsl_read_file(path, NULL);
    snprintf(path, sizeof path, "%s/n64-three-point/shaders/three_point.glsl", mods);
    char* n64 = openpete_mod_glsl_read_file(path, NULL);
    if (smooth && n64) {
        for (int stage = 0; stage < SAME_STAGES; stage++) check_place(b, stage, dir, smooth);
        check_straight(b, SAME_GROUND, n64);
        check_straight(b, SAME_SCENE, n64);
    } else {
        b->failed++;
        printf("FAIL %s holds no filter-example or no n64-three-point\n", mods);
    }
    free(smooth);
    free(n64);
}

/** @brief Check that the list of stages has each filtered twin of the engine's build, the censuses' left out.
 *
 * @param b The test; its counts move.
 * @param dir The directory of the engine's .spv files. */
static void check_list(bench_t* b, const char* dir) {
    static const char k_end[] = "_filt.frag.spv";
    int twins = 0;
    DIR* d = opendir(dir);
    for (struct dirent* e; d && (e = readdir(d)) != NULL;) {
        char stock[256];
        const char* end = strstr(e->d_name, k_end);
        if (!end || strstr(e->d_name, "_census")) continue;
        snprintf(stock, sizeof stock, "%.*s.frag.spv", (int)(end - e->d_name), e->d_name);
        twins++;
        if (openpete_mod_filter_stage_find(stock)) continue;
        b->failed++;
        printf("FAIL %s: a filtered twin that mod_filter_stages.c does not list\n", stock);
    }
    if (d) closedir(d);
    if (!twins) { b->failed++; printf("FAIL %s holds no filtered twin\n", dir); }
}

/** @brief Check that defines which contradict one another are refused by the #error that names the reason.
 *
 * @param b The test; its counts move.
 * @param header The contract header.
 * @param profile The profile's defines.
 * @param f The filter.
 * @param want A part of the message. */
static void check_refused(bench_t* b, const char* header, const char* profile, const filter_t* f, const char* want) {
    char defines[1024], log[128];
    uint32_t* w = NULL;
    filter_defines(f, 1, 0, defines, sizeof defines);
    const size_t n = module_compile(b, header, profile, defines, k_filters[0].text, k_material, &w, log, sizeof log);
    char* txt = n ? NULL : openpete_mod_glsl_read_file(log, NULL);
    b->modules++;
    if (n || !txt || !strstr(txt, want)) {
        b->failed++;
        printf("FAIL %s: %s, wanted the refusal \"%s\"\n", f->name, n ? "compiles" : "is refused for another reason", want);
        if (txt) fputs(txt, stdout);
    }
    free(txt);
    free(w);
}

/** @brief Check every refusal.
 *
 * @param b The test. */
static void check_refusals(bench_t* b) {
    const char *scene = k_profiles[1].defines, *header = k_profiles[1].header;
    const filter_t f = k_filters[0];
    filter_t g = f;
    g.name = "nothing, 4x4", g.footprint = FOOT_4X4;
    check_refused(b, header, scene, &g, "a filter that sees nothing has the footprint 2x2");
    g = f, g.name = "nothing, hold", g.hold = 0.5;
    check_refused(b, header, scene, &g, "OP_FILTER_HOLD goes with a filter that sees the texels");
    g = f, g.name = "17 picks", g.picks = 17;
    check_refused(b, header, scene, &g, "OP_PICKS is 1 to 16");
    g = f, g.name = "footprint 3", g.footprint = 3;
    check_refused(b, header, scene, &g, "OP_FILTER_FOOTPRINT is none of OP_FOOT_*");
    g = f, g.name = "sees 2", g.sees = 2;
    check_refused(b, header, scene, &g, "OP_FILTER_SEES is none of OP_SEES_*");
    g = f, g.name = "2x2, turned", g.sees = SEES_TEXELS, g.turned = 1;
    check_refused(b, header, scene, &g, "OP_FILTER_TURNED goes with the footprint 5x5 alone");
    g = f, g.name = "walked without OP_SCENE_FILT";
    check_refused(b, header, "", &g, "a walked profile draws with OP_FILTER_FORM only under OP_SCENE_FILT");
    check_refused(b, "openpete_psx_decal.glsl", "", &g, "a shadow draws with OP_FILTER_FORM only under OP_SCENE_FILT");
}

int main(int argc, char** argv) {
    if (argc < 4 || argc > 5) {
        fprintf(stderr, "usage: %s <sdk-dir> <engine-spv-dir> <mods-dir> [<spirv-val>]\n", argv[0]);
        return 1;
    }
    bench_t b = { .sdk = argv[1], .spirv_val = argc == 5 && argv[4][0] ? argv[4] : NULL,
                  .dir = "/tmp/mod_filter_module_test.XXXXXX" };
    if (!mkdtemp(b.dir)) { perror("mkdtemp"); return 1; }
    for (size_t p = 0; p < sizeof k_profiles / sizeof k_profiles[0]; p++)
        for (size_t i = 0; i < sizeof k_filters / sizeof k_filters[0]; i++)
            for (int way = 0; way < 4; way++) check_module(&b, p, &k_filters[i], way & 1, way >> 1);
    for (int i = 0; openpete_mod_filter_stage(i); i++)
        for (size_t k = 0; k < sizeof k_filters / sizeof k_filters[0]; k++)
            check_stage(&b, openpete_mod_filter_stage(i), &k_filters[k], (i + (int)k) & 1);
    check_list(&b, argv[2]);
    check_refusals(&b);
    check_places(&b, argv[2], argv[3]);
    static const char* const k_left[] = { "openpete_filter_text.glsl", "module.log", "module.spv" };
    for (size_t i = 0; i < sizeof k_left / sizeof k_left[0]; i++) {
        char path[128];
        snprintf(path, sizeof path, "%s/%s", b.dir, k_left[i]);
        remove(path);
    }
    rmdir(b.dir);
    printf("mod_filter_module: %d module(s), %d drawn on the host, %d failed%s\n", b.modules, b.drawn, b.failed,
           b.spirv_val ? ", each compiled one validated" : " (no validator)");
    return b.failed ? 1 : 0;
}
