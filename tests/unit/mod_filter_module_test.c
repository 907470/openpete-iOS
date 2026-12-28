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
 * Usage: mod_filter_module_test <sdk-dir> <engine-spv-dir> [<spirv-val>]
 * Exit 0 when all of it holds, 1 otherwise. */
#include "mod_filter_stages.h"
#include "mod_filter_face.h"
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
} filter_t;

static const filter_t k_filters[] = {
    { .name = "nothing", .footprint = FOOT_2X2, .picks = 4, .sees = SEES_NOTHING, .light = 1,
      .text = "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
              "{\n"
              "    for (int i = 0; i < 4; i++) {\n"
              "        at[i] = ivec2(i & 1, i >> 1);\n"
              "        w[i] = ((i & 1) == 0 ? 1.0 - f.x : f.x) * (i < 2 ? 1.0 - f.y : f.y);\n"
              "    }\n"
              "}\n" },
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
             "#define OP_PICKS %d\n#define OP_FILTER_LIGHT %d\n#define OP_FILTER_TURNED %d\n%s%s"
             "#define OP_FORM_STOCK %d\n#define OP_FORM_LOOPS %d\n",
             f->footprint, f->sees, f->picks, f->light, f->turned, hold, spent, !material, loops);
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

/** @brief Compile and check a stage of the engine with a filter: its source as it is staged, everything else ahead of it.
 *
 * @param b The test; its counts move.
 * @param s The stage.
 * @param f The filter.
 * @param loops Whether the passes stay loops. */
static void check_stage(bench_t* b, const openpete_mod_filter_stage_t* s, const filter_t* f, int loops) {
    char defines[1024], preamble[1280], path[512], log[128];
    uint32_t* w = NULL;
    snprintf(log, sizeof log, "%s/module.log", b->dir);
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
        ? openpete_mod_glsl_compile(&in, NULL, log, &w) : 0;
    for (int select = 0; select < 3 && strcmp(s->stock, "psx_scene.frag.spv") == 0; select++) check_drawn(b, s->stock, f, w, n, select);
    judge(b, s->stock, f, 0, loops, w, n, log);
    free(source);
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
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: %s <sdk-dir> <engine-spv-dir> [<spirv-val>]\n", argv[0]);
        return 1;
    }
    bench_t b = { .sdk = argv[1], .spirv_val = argc == 4 && argv[3][0] ? argv[3] : NULL,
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
