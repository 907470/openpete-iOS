/* tests/unit/mod_glsl_key_test.c - the build key of a compiled mod shader and
 * the named texts of a compile (core/mods/mod_glsl.c, included here for its
 * table of options).
 *
 * Each thing glslang is given, changed alone, changes the key: the source, the
 * stage, the preamble, each named text's name and text, their number and
 * order, the shader's folder below its mod, glslang's own hash and every
 * option. A text moved from one of them to the next changes it too. Where the
 * mod and the SDK lie does not. A named text answers an include ahead of a
 * file of its name and is not listed among the files read.
 *
 * Usage: mod_glsl_key_test
 * Exit 0 when every check passes. */

#include "mod_glsl.c"

#include <sys/stat.h>
#include <unistd.h>

static int s_fail, s_keys;
static char s_seen[64][65];

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    s_fail += !ok;
}

/** @brief Check that a key is none of those seen before, and keep it.
 * @param hex The key.
 * @param what What was changed for it. */
static void fresh(const char* hex, const char* what) {
    int same = -1;
    for (int i = 0; i < s_keys; i++) if (strcmp(s_seen[i], hex) == 0) same = i;
    char msg[200];
    snprintf(msg, sizeof msg, "a key of its own: %s", what);
    check(same < 0 && strlen(hex) == 64, msg);
    snprintf(s_seen[s_keys++], sizeof s_seen[0], "%s", hex);
}

/** @brief Check that an input has a key of its own.
 * @param in The input.
 * @param what What was changed for it. */
static void fresh_input(openpete_mod_glsl_input_t in, const char* what) {
    char hex[65];
    openpete_mod_glsl_key(&in, hex);
    fresh(hex, what);
}

/** @brief Change each part of an input alone and check the keys. */
static void parts(void) {
    static const openpete_mod_glsl_text_t k_ab[2] = { { "a", "one" }, { "b", "two" } };
    static const openpete_mod_glsl_text_t k_ba[2] = { { "b", "two" }, { "a", "one" } };
    static const openpete_mod_glsl_text_t k_name[2] = { { "c", "one" }, { "b", "two" } };
    static const openpete_mod_glsl_text_t k_text[2] = { { "a", "three" }, { "b", "two" } };
    static const openpete_mod_glsl_text_t k_moved[2] = { { "ao", "ne" }, { "b", "two" } };
    openpete_mod_glsl_input_t base, in;
    openpete_mod_glsl_input_init(&base, "source", OPENPETE_MOD_GLSL_STAGE_FRAG, "/mods/m", "shaders/x.frag", "/sdk");
    base.preamble = "pre";
    base.texts = k_ab;
    base.n_texts = 2;
    fresh_input(base, "the input as it stands");
    in = base; in.src = "source2"; fresh_input(in, "the source");
    in = base; in.stage = OPENPETE_MOD_GLSL_STAGE_VERT; fresh_input(in, "the stage");
    in = base; in.preamble = "pre2"; fresh_input(in, "the preamble");
    in = base; in.preamble = NULL; fresh_input(in, "no preamble");
    in = base; in.preamble = ""; fresh_input(in, "an empty preamble");
    in = base; in.n_texts = 1; fresh_input(in, "one named text less");
    in = base; in.texts = NULL; in.n_texts = 0; fresh_input(in, "no named text");
    in = base; in.texts = k_ba; fresh_input(in, "the named texts in the other order");
    in = base; in.texts = k_name; fresh_input(in, "a named text's name");
    in = base; in.texts = k_text; fresh_input(in, "a named text's text");
    in = base; in.texts = k_moved; fresh_input(in, "a letter moved from a text to its name");
    in = base; in.preamble = "pres"; in.src = "ource"; fresh_input(in, "a letter moved from the source to the preamble");
    in = base; in.preamble = "presource"; in.src = ""; fresh_input(in, "the source moved to the preamble");
    in = base; in.n_texts = 0; in.preamble = "a+b"; in.src = "c"; fresh_input(in, "a preamble with the mark of a text in it");
    in = base; in.n_texts = 0; in.preamble = "a"; in.src = "b+c"; fresh_input(in, "the same letters with the mark in the source");
    openpete_mod_glsl_input_init(&in, "source", OPENPETE_MOD_GLSL_STAGE_FRAG, "/mods/m", "other/x.frag", "/sdk");
    in.preamble = base.preamble; in.texts = k_ab; in.n_texts = 2;
    fresh_input(in, "the shader's folder");

    char want[65], got[65];
    openpete_mod_glsl_key(&base, want);
    openpete_mod_glsl_input_init(&in, "source", OPENPETE_MOD_GLSL_STAGE_FRAG, "/elsewhere/m", "shaders/y.frag", "/other/sdk");
    in.preamble = base.preamble; in.texts = k_ab; in.n_texts = 2;
    openpete_mod_glsl_key(&in, got);
    check(strcmp(want, got) == 0, "the same key for a mod and an SDK that lie elsewhere");
    check(strcmp(in.shader_dir, "/elsewhere/m/shaders") == 0 && strcmp(in.sdk_shader_dir, "/other/sdk/shaders") == 0,
          "the directories are those of the mod and the SDK");
    openpete_mod_glsl_input_init(&in, "", OPENPETE_MOD_GLSL_STAGE_FRAG, "/mods/m", "x.frag", "/sdk");
    check(strcmp(in.shader_dir, "/mods/m") == 0, "a shader without a folder lies in the mod's own");
    openpete_mod_glsl_input_init(&in, "", OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, "/a/b/x.frag", "/sdk");
    check(strcmp(in.shader_dir, "/a/b") == 0, "a whole path gives its own directory");
    in = base; openpete_mod_glsl_input_made(&in, "/made/1", "shaders/x.frag"); fresh_input(in, "a directory of made files");
    check(strcmp(in.made_shader_dir, "/made/1/shaders") == 0, "a shader's directory among the made files");
    in = base; openpete_mod_glsl_input_made(&in, "/made/2", "shaders/x.frag"); fresh_input(in, "another directory of made files");
    in = base; openpete_mod_glsl_input_made(&in, "", "shaders/x.frag");
    openpete_mod_glsl_key(&in, got);
    check(strcmp(want, got) == 0, "without made files the key is what it was");
}

/** @brief Change the compiler's hash and each option alone and check the keys. */
static void compiler(void) {
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, "source", OPENPETE_MOD_GLSL_STAGE_FRAG, "/mods/m", "shaders/z/x.frag", "/sdk");
    char hex[65], whole[65];
    input_key(&in, openpete_glslang_hash, k_options, hex);
    openpete_mod_glsl_key(&in, whole);
    check(strcmp(hex, whole) == 0 && strlen(openpete_glslang_hash) == 64, "the key stands on glslang's hash and the options' table");
    fresh(hex, "the compiler as it stands");
    input_key(&in, "another", k_options, hex);
    fresh(hex, "glslang's hash");
    for (int i = 0; i < OPT_N; i++) {
        int o[OPT_N];
        char what[40];
        memcpy(o, k_options, sizeof o);
        o[i] ^= 1 << 20;
        input_key(&in, openpete_glslang_hash, o, hex);
        snprintf(what, sizeof what, "option %d", i);
        fresh(hex, what);
    }
}

/** @brief Write a file; exits when it cannot.
 * @param dir The directory.
 * @param name The file.
 * @param text Its content. */
static void put(const char* dir, const char* name, const char* text) {
    char p[300];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = fopen(p, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) { perror(p); exit(1); }
}

/** @brief Compile one source with a named text, the file of its name, and neither.
 * @param root A fresh temporary directory. */
static void named(const char* root) {
    static const char k_src[] = "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                                "#include \"colour.glsl\"\nlayout(location = 0) out vec4 o;\nvoid main() { o = colour(); }\n";
    static const char k_outer[] = "#include \"half.glsl\"\nvec4 colour() { return vec4(HALF); }\n";
    static const openpete_mod_glsl_text_t k_texts[2] = { { "colour.glsl", k_outer }, { "half.glsl", "#define HALF 0.5\n" } };
    char dir[200], sub[250];
    snprintf(dir, sizeof dir, "%s/sdk", root); mkdir(dir, 0755);
    snprintf(sub, sizeof sub, "%s/shaders", dir); mkdir(sub, 0755);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    uint32_t *none = NULL, *text = NULL, *file = NULL, *both = NULL;
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, k_src, OPENPETE_MOD_GLSL_STAGE_FRAG, root, "x.frag", dir);
    check(openpete_mod_glsl_compile(&in, deps, NULL, &none) == 0, "without the text or a file the include fails");
    in.texts = k_texts;
    in.n_texts = 2;
    const size_t n_text = openpete_mod_glsl_compile(&in, deps, NULL, &text);
    check(n_text > 0 && deps->n == 0, "a named text and one it includes compile, and no file is listed");
    put(sub, "colour.glsl", "vec4 colour() { return vec4(0.25); }\n");
    const size_t n_both = openpete_mod_glsl_compile(&in, deps, NULL, &both);
    check(both && text && n_both == n_text && deps->n == 0 && memcmp(both, text, n_text * 4) == 0, "a named text goes ahead of the SDK's file of its name");
    in.n_texts = 0;
    const size_t n_file = openpete_mod_glsl_compile(&in, deps, NULL, &file);
    check(file && text && deps->n == 1 && deps->present[0] && (n_file != n_text || memcmp(file, text, n_file * 4) != 0),
          "without it the file compiles, to other words, and is listed");
    free(none); free(text); free(both); free(file); free(deps);
}

/** @brief Compile a source whose include lies among the made files, then beside the shader too.
 * @param root A directory with sdk/ in it. */
static void made(const char* root) {
    static const char k_src[] = "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                                "#include \"part.glsl\"\nlayout(location = 0) out vec4 o;\nvoid main() { o = part(); }\n";
    char sdk[200], gen[200];
    snprintf(sdk, sizeof sdk, "%s/sdk", root);
    snprintf(gen, sizeof gen, "%s/made", root); mkdir(gen, 0755);
    put(gen, "part.glsl", "vec4 part() { return vec4(0.5); }\n");
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    uint32_t *none = NULL, *from_made = NULL, *from_own = NULL;
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, k_src, OPENPETE_MOD_GLSL_STAGE_FRAG, root, "x.frag", sdk);
    check(openpete_mod_glsl_compile(&in, deps, NULL, &none) == 0, "an include that lies among the made files alone fails without them");
    openpete_mod_glsl_input_made(&in, gen, "x.frag");
    const size_t n_made = openpete_mod_glsl_compile(&in, deps, NULL, &from_made);
    check(n_made > 0 && deps->n == 3 && !deps->present[0] && !deps->present[1] && deps->present[2],
          "with them it compiles, and the two places before them are listed as absent");
    put(root, "part.glsl", "vec4 part() { return vec4(0.25); }\n");
    const size_t n_own = openpete_mod_glsl_compile(&in, deps, NULL, &from_own);
    check(n_own > 0 && deps->n == 2 && deps->present[1] && (n_own != n_made || memcmp(from_own, from_made, n_own * 4) != 0),
          "a file beside the shader goes ahead of the made one");
    free(none); free(from_made); free(from_own); free(deps);
}

/** @brief Run every check.
 * @return 0 when each passes. */
int main(void) {
    char root[] = "/tmp/mod_glsl_key_test.XXXXXX", p[300];
    if (!mkdtemp(root)) { perror("mkdtemp"); return 1; }
    parts();
    compiler();
    named(root);
    made(root);
    static const char* const k_made[] = { "part.glsl", "made/part.glsl", "made", "sdk/shaders/colour.glsl", "sdk/shaders", "sdk", "" };
    for (size_t i = 0; i < sizeof k_made / sizeof *k_made; i++) {
        snprintf(p, sizeof p, "%s/%s", root, k_made[i]);
        remove(p);
    }
    printf("mod_glsl_key_test: %d keys, %s\n", s_keys, s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
