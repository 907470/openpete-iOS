/* mod_shader_compile_test - compiles every shipped mod shader against the
 * staged mod SDK, through the compile-on-boot front end (core/mods/
 * mod_glsl.c): the same glslang settings, the same include resolution
 * (<sdk>/shaders, then the shader's own dir) and the same profiles (every
 * stage once; a material fragment a second time under the retained-terrain
 * preamble, a third under the portal preamble and a fourth under the actor
 * preamble; the stock, portal and actor profiles of a material and the one of
 * a decal fragment again with the texture filter's define, core/mods/
 * mod_twin.h).
 *
 * Every fragment profile then goes through the constant-table move the
 * engine applies at registration (core/mods/mod_spv_cdata.c); a module it
 * rewrites is written to a temporary file and checked with spirv-val
 * (--target-env vulkan1.0) when a validator path is given.
 *
 * A walked or decal profile compiled without the filter's define names no
 * part of the filter (its specialization constant, the bound's varying at
 * location 11), and one compiled with it names both, so a run that looks at
 * the wrong decorations fails too. The terrain profile holds its filter behind
 * the constant.
 *
 * A material or decal shader without constants of its own must declare, in
 * each profile, the constant ids the engine hands a mod's stage in that form.
 *
 * Usage: mod_shader_compile_test <mods-dir> <sdk-dir> [<spirv-val> [--expect-moved]]
 * Exit 0 when every profile compiles, every rewritten module validates,
 * and at least one material fragment was compiled; 1 on any compile or
 * validation error, on a missing SDK, when no material fragment was found
 * (a run that compiled no material shader proves nothing about the
 * material contract), or, with --expect-moved, when no table moved. */

#include "mod_glsl.h"
#include "mod_spv_cdata.h"
#include "mod_twin.h"
#include "rhi.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_SHADERS 512

typedef struct {
    char mod[128];
    char path[OPENPETE_MOD_GLSL_PATH_MAX * 2];   /* full path */
} shader_ref_t;

static shader_ref_t s_found[MAX_SHADERS];
static int s_n_found;
static const char* s_spirv_val;   /* validator path, NULL = no validation */
static int s_moved_modules;       /* rewritten modules */
static int s_ids_modules;         /* modules whose constant ids were compared */

static int is_dir(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Every .vert/.frag under `dir`, skipping dot entries (.build holds the
 * engine's own compile cache). */
static void collect(const char* mod, const char* dir) {
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char p[OPENPETE_MOD_GLSL_PATH_MAX * 2];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (is_dir(p)) { collect(mod, p); continue; }
        if (openpete_mod_glsl_stage_from_path(p) < 0) continue;
        if (s_n_found >= MAX_SHADERS) break;
        snprintf(s_found[s_n_found].mod, sizeof s_found[s_n_found].mod, "%s", mod);
        snprintf(s_found[s_n_found].path, sizeof s_found[s_n_found].path, "%s", p);
        s_n_found++;
    }
    closedir(d);
}

static int cmp_ref(const void* a, const void* b) {
    return strcmp(((const shader_ref_t*)a)->path, ((const shader_ref_t*)b)->path);
}

static void print_file(const char* path) {
    char* txt = openpete_mod_glsl_read_file(path, NULL);
    if (txt) { fputs(txt, stdout); free(txt); }
}

/** @brief Write a rewritten module to a temporary file and run spirv-val on it.
 *
 * @return 0 when it validates or no validator was given, 1 otherwise. */
static int validate(const uint32_t* w, size_t n) {
    if (!s_spirv_val) return 0;
    const char* path = "mod_shader_compile_test.spv";
    FILE* f = fopen(path, "wb");
    if (!f) return 1;
    const size_t put = fwrite(w, sizeof *w, n, f);
    fclose(f);
    if (put != n) return 1;
    char cmd[OPENPETE_MOD_GLSL_PATH_MAX * 2];
    snprintf(cmd, sizeof cmd, "\"%s\" --target-env vulkan1.0 %s", s_spirv_val, path);
    const int rc = system(cmd);
    remove(path);
    return rc != 0;
}

/** @brief Run the constant-table move on a fragment profile and validate the module it rewrites.
 *
 * @return 0 when nothing moved or the rewrite validates, 1 otherwise. */
static int move_one(const shader_ref_t* r, const char* profile, const uint32_t* w,
                    size_t n) {
    uint32_t* out = NULL;
    size_t out_n = 0;
    openpete_mod_spv_cdata_t data;
    const int moved = openpete_mod_spv_cdata_extract(w, n, &out, &out_n, &data);
    if (moved < 0) {
        printf("FAIL %s %s [%s] table move: malformed module\n", r->mod, r->path, profile);
        return 1;
    }
    if (moved == 0) return 0;
    const int bad = validate(out, out_n);
    printf("%s %s %s [%s] %d table(s) moved, %zu B, %zu words%s\n", bad ? "FAIL" : "ok  ",
           r->mod, r->path, profile, moved, data.len, out_n,
           s_spirv_val ? (bad ? ", spirv-val FAILED" : ", spirv-val ok") : "");
    s_moved_modules++;
    free(out);
    free(data.bytes);
    return bad;
}

/** @brief Return whether a fragment module names the texture filter: bit 0 its specialization constant (RHI_SPEC_TEX_FILTER), bit 1 an input or output at location 11, the texel bound's.
 *
 * @param w The module.
 * @param n Its word count. */
static int filter_parts(const uint32_t* w, size_t n) {
    enum { OP_DECORATE = 71, DEC_SPEC_ID = 1, DEC_LOCATION = 30 };
    int parts = 0;
    for (size_t i = 5; i < n && (w[i] >> 16) != 0; i += w[i] >> 16) {
        if ((w[i] & 0xFFFFu) != OP_DECORATE || (w[i] >> 16) < 4 || i + 3 >= n) continue;
        if (w[i + 2] == DEC_SPEC_ID && w[i + 3] == RHI_SPEC_TEX_FILTER) parts |= 1;
        if (w[i + 2] == DEC_LOCATION && w[i + 3] == 11u) parts |= 2;
    }
    return parts;
}

/** @brief Fail a material or decal profile that names the texture filter without its define, or lacks a part of it with the define.
 *
 * @param r The shader.
 * @param src Its source.
 * @param profile The profile's name; the terrain profile is not judged.
 * @param preamble Its preamble, or NULL.
 * @param w The module.
 * @param n Its word count.
 * @return 0, or 1 when it fails. */
static int filter_one(const shader_ref_t* r, const char* src, const char* profile, const char* preamble,
                      const uint32_t* w, size_t n) {
    if (!strstr(src, "openpete_psx_material.glsl") && !strstr(src, "openpete_psx_decal.glsl")) return 0;
    if (strcmp(profile, "terrain") == 0) return 0;
    const int want = preamble && strstr(preamble, "OP_SCENE_FILT") ? 3 : 0, have = filter_parts(w, n);
    if (have == want) return 0;
    printf("FAIL %s %s [%s] names filter parts %d, wanted %d\n", r->mod, r->path, profile, have, want);
    return 1;
}

/** @brief Return the specialization constant ids below 32 a module declares, as bits.
 *
 * @param w The module.
 * @param n Its word count. */
static uint32_t spec_ids(const uint32_t* w, size_t n) {
    enum { OP_DECORATE = 71, DEC_SPEC_ID = 1 };
    uint32_t ids = 0;
    for (size_t i = 5; i + 3 < n && (w[i] >> 16) != 0; i += w[i] >> 16)
        if ((w[i] & 0xFFFFu) == OP_DECORATE && w[i + 2] == DEC_SPEC_ID && w[i + 3] < 32u) ids |= 1u << w[i + 3];
    return ids;
}

/** @brief Fail a material or decal profile whose contract declares another set of constant ids than the engine hands a mod's stage in that form.
 *
 * Read from a shader that declares none of its own.
 * @param r The shader.
 * @param src Its source.
 * @param profile The profile's name.
 * @param w The module.
 * @param n Its word count.
 * @return 0, or 1 when it fails. */
static int ids_one(const shader_ref_t* r, const char* src, const char* profile, const uint32_t* w, size_t n) {
    const int decal = strstr(src, "openpete_psx_decal.glsl") != NULL;
    if ((!decal && !strstr(src, "openpete_psx_material.glsl")) || strstr(src, "constant_id")) return 0;
    const uint32_t have = spec_ids(w, n);
    const uint32_t want = strcmp(profile, "terrain") == 0 ? RHI_SPEC_MOD_TERRAIN
                          : strstr(profile, "filt")       ? RHI_SPEC_MOD_TWIN
                                                          : RHI_SPEC_MOD_CONTRACT;
    s_ids_modules++;
    /* The decal contract has a part of the ids: no moby scope, slot rule or source tint. */
    if (decal ? (have & ~want) == 0 && have != 0 : have == want) return 0;
    printf("FAIL %s %s [%s] the contract declares constant ids %#x, a mod's stage is handed %#x (RHI_SPEC_MOD_* in rhi.h)\n",
           r->mod, r->path, profile, (unsigned)have, (unsigned)want);
    return 1;
}

/** @brief Print how many modules' constant ids were compared.
 *
 * @return 0, or 1 when none was. */
static int ids_report(void) {
    printf("%s constant ids compared on %d module(s)\n", s_ids_modules ? "mod_shader_compile:" : "FAIL: VACUOUS -", s_ids_modules);
    return s_ids_modules == 0;
}

/* One profile; prints the verdict line, and the glslang log on failure. */
static int compile_one(const shader_ref_t* r, const char* src, int stage,
                       const openpete_mod_glsl_include_t* inc,
                       const char* profile, const char* preamble,
                       const char* log_path) {
    uint32_t* words = NULL;
    remove(log_path);
    size_t n = openpete_mod_glsl_compile(src, stage, inc, preamble, log_path,
                                         &words);
    if (n == 0) {
        printf("FAIL %s %s [%s]\n", r->mod, r->path, profile);
        print_file(log_path);
        return 1;
    }
    printf("ok   %s %s [%s] %zu words\n", r->mod, r->path, profile, n);
    const int bad = stage == OPENPETE_MOD_GLSL_STAGE_FRAG &&
                    (move_one(r, profile, words, n) | filter_one(r, src, profile, preamble, words, n) |
                     ids_one(r, src, profile, words, n));
    free(words);
    return bad;
}

/* The contract a shader is written against, as a bit. */
enum { CONTRACT_NONE = 1, CONTRACT_MATERIAL = 2, CONTRACT_DECAL = 4 };

/* The profiles the engine compiles, and the contracts that have each. */
static const struct { const char* name; const char* preamble; unsigned contracts; } k_profiles[] = {
    { "stock",       NULL, CONTRACT_NONE | CONTRACT_MATERIAL | CONTRACT_DECAL },
    { "terrain",     OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE, CONTRACT_MATERIAL },
    { "portal",      OPENPETE_MOD_GLSL_PORTAL_PREAMBLE, CONTRACT_MATERIAL },
    { "actor",       OPENPETE_MOD_GLSL_ACTOR_PREAMBLE, CONTRACT_MATERIAL },
    { "filt",        OPENPETE_MOD_TWIN_PREAMBLE, CONTRACT_MATERIAL | CONTRACT_DECAL },
    { "portal filt", OPENPETE_MOD_GLSL_PORTAL_PREAMBLE OPENPETE_MOD_TWIN_PREAMBLE, CONTRACT_MATERIAL },
    { "actor filt",  OPENPETE_MOD_GLSL_ACTOR_PREAMBLE OPENPETE_MOD_TWIN_PREAMBLE, CONTRACT_MATERIAL },
};

/** @brief Return the contract bit of a shader source: a material or a decal fragment, or neither.
 *
 * @param src The source.
 * @param stage Its stage. */
static unsigned shader_contract(const char* src, int stage) {
    if (openpete_mod_glsl_has_terrain_profile(src, stage)) return CONTRACT_MATERIAL;
    return stage == OPENPETE_MOD_GLSL_STAGE_FRAG && strstr(src, "openpete_psx_decal.glsl") ? CONTRACT_DECAL
                                                                                          : CONTRACT_NONE;
}

/** @brief Compile and check every profile a shader's contract has.
 *
 * @param r The shader.
 * @param src Its source.
 * @param stage Its stage.
 * @param contract Its contract bit.
 * @param inc The include resolver, set to the shader's directory.
 * @param log_path The compile log.
 * @param profiles Increased by the number compiled.
 * @return The number that failed. */
static int compile_profiles(const shader_ref_t* r, const char* src, int stage, unsigned contract,
                            const openpete_mod_glsl_include_t* inc, const char* log_path, int* profiles) {
    int failed = 0;
    for (size_t i = 0; i < sizeof k_profiles / sizeof k_profiles[0]; i++) {
        if (!(k_profiles[i].contracts & contract)) continue;
        failed += compile_one(r, src, stage, inc, k_profiles[i].name, k_profiles[i].preamble, log_path);
        ++*profiles;
    }
    return failed;
}

int main(int argc, char** argv) {
    if (argc < 3 || argc > 5) {
        fprintf(stderr, "usage: %s <mods-dir> <sdk-dir> [<spirv-val> [--expect-moved]]\n",
                argv[0]);
        return 1;
    }
    const char* mods_dir = argv[1];
    const char* sdk_dir = argv[2];
    s_spirv_val = argc >= 4 && argv[3][0] ? argv[3] : NULL;
    const int expect_moved = argc == 5 && strcmp(argv[4], "--expect-moved") == 0;
    char probe[OPENPETE_MOD_GLSL_PATH_MAX * 2];
    snprintf(probe, sizeof probe, "%s/shaders/openpete_psx_material.glsl", sdk_dir);
    char* probe_txt = openpete_mod_glsl_read_file(probe, NULL);
    if (!probe_txt) {
        printf("FAIL: no staged SDK shader include at %s\n", probe);
        return 1;
    }
    free(probe_txt);

    DIR* d = opendir(mods_dir);
    if (!d) { printf("FAIL: cannot open %s\n", mods_dir); return 1; }
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char p[OPENPETE_MOD_GLSL_PATH_MAX * 2];
        snprintf(p, sizeof p, "%s/%s", mods_dir, e->d_name);
        if (is_dir(p)) collect(e->d_name, p);
    }
    closedir(d);
    qsort(s_found, (size_t)s_n_found, sizeof s_found[0], cmp_ref);

    const char* log_path = "mod_shader_compile_test.log";
    int failed = 0, profiles = 0, materials = 0;
    char material_mods[1024] = "";
    for (int i = 0; i < s_n_found; i++) {
        const shader_ref_t* r = &s_found[i];
        char* src = openpete_mod_glsl_read_file(r->path, NULL);
        if (!src) { printf("FAIL %s %s: unreadable\n", r->mod, r->path); failed++; continue; }
        int stage = openpete_mod_glsl_stage_from_path(r->path);
        openpete_mod_glsl_include_t inc;
        openpete_mod_glsl_include_init(&inc, r->path, sdk_dir);
        const unsigned contract = shader_contract(src, stage);
        failed += compile_profiles(r, src, stage, contract, &inc, log_path, &profiles);
        if (contract & CONTRACT_MATERIAL) {
            materials++;
            if (!strstr(material_mods, r->mod)) {
                strncat(material_mods, " ", sizeof material_mods - strlen(material_mods) - 1);
                strncat(material_mods, r->mod, sizeof material_mods - strlen(material_mods) - 1);
            }
        }
        free(src);
    }
    remove(log_path);

    printf("mod_shader_compile: %d shader(s), %d profile(s), %d material "
           "fragment(s), %d failed (mods %s, sdk %s)\n",
           s_n_found, profiles, materials, failed, mods_dir, sdk_dir);
    printf("mod_shader_compile: material mods:%s\n",
           material_mods[0] ? material_mods : " (none)");
    printf("mod_shader_compile: %d module(s) had constant tables moved%s\n", s_moved_modules,
           s_spirv_val ? " (each validated)" : " (no validator)");
    failed += ids_report();
    if (materials == 0) {
        printf("FAIL: VACUOUS - no material fragment found under %s\n", mods_dir);
        return 1;
    }
    if (expect_moved && s_moved_modules == 0) {
        printf("FAIL: VACUOUS - no constant table moved under %s\n", mods_dir);
        return 1;
    }
    return failed ? 1 : 0;
}
