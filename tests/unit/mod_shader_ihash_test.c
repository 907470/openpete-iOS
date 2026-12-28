/* mod_shader_ihash_test - the interface hashes of a prebuilt mod shader
 * (core/mods/mod_shader_ihash.c), over an SDK held in memory and served
 * through the file-read hook.
 *
 * Small SDK: a table of edits, each with the interfaces whose hash it must
 * change and no other: none for comments, layout, line endings, line
 * continuations, the engine's own profiles and files no contract file
 * reaches; the contract files that reach the text for a set, a binding, a
 * block's members, a push constant, a specialization constant, a location,
 * an include, a macro or a condition. Its values are pinned: another value
 * refuses every prebuilt shader in the field.
 *
 * Staged SDK (argv[1]), against glslang: each hash reads the files the
 * stock compile of its contract reads; a comment and wider blanks on every
 * line keep it; and for lines all over the SDK, an edit that changes the
 * preprocessed text of a stock compile changes that contract's hash, while
 * an edit to a file outside the interface does not. No condition that names
 * one of the engine's own macros counts towards a hash: a plain `#ifdef` is
 * left out with all it holds, any other form makes the engine's text a part of
 * the interface. A module of each contract is sorted to its interface, with its
 * debug names and without.
 *
 * Releases (argv[2], core/mods/sdk/shader_releases): each record holds the
 * sidecar hashes a release gave out and the declarations its contract files
 * made. Its sidecars are accepted while the staged SDK still makes every one
 * of them, where a block may have gained members at its end; a row of
 * k_released (mod_shader_released.h) that serves an interface which makes one
 * no longer fails, whatever hash it names.
 *
 * Usage: mod_shader_ihash_test <sdk-dir> <records-dir> [<step>]
 *   step  edit every step-th line against glslang (default 23; 1 = all)
 * Exit 0 when every check passes, 1 otherwise. --record <sdk-dir> prints a
 * directory's record (tools/shader_release.py). */

#include "mod_glsl.h"
#include "mod_glsl_tokens.h"
#include "mod_shader_ihash.h"
#include "mod_shader_released.h"
#include "mod_shader_stamp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SDK "mem-sdk"
#define FILES_MAX 64
#define LAYOUTS_MAX 128
#define IFACES OPENPETE_MOD_IFACE_N

static const char* const k_iface[IFACES] = { "post-process", "material", "decal" };

/* One digest per interface. */
typedef struct { char hex[IFACES][65]; } hashes_t;

/* The SDK the hook serves. */
typedef struct {
    char  name[128];
    char* text;
    int   read;      /* reads since reads_clear */
} mem_file_t;
static mem_file_t s_file[FILES_MAX];
static int s_n;
static int s_fail;

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_fail = 1;
}

/** @brief Allocate a buffer; exits when memory runs out.
 * @param n Its size.
 * @return The buffer. */
static char* buf(size_t n) {
    char* const t = (char*)malloc(n);
    if (!t) exit(1);
    return t;
}

/** @brief Copy a string; exits when memory runs out.
 * @param s The string.
 * @return The malloc'd copy. */
static char* copy_text(const char* s) {
    const size_t n = strlen(s) + 1;
    return (char*)memcpy(buf(n), s, n);
}

/** @brief Serve a file of the memory SDK (an openpete_mod_glsl_read_hook_fn).
 * @param path The path asked for.
 * @param len_out Receives the length.
 * @return The malloc'd content, NULL for any other path. */
static char* serve(const char* path, size_t* len_out) {
    static const char k_dir[] = MEM_SDK "/shaders/";
    if (strncmp(path, k_dir, sizeof k_dir - 1) != 0) return NULL;
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_file[i].name, path + sizeof k_dir - 1) != 0) continue;
        s_file[i].read++;
        if (len_out) *len_out = strlen(s_file[i].text);
        return copy_text(s_file[i].text);
    }
    return NULL;
}

/** @brief Add a file to the memory SDK.
 * @param name Its name.
 * @param text Its content; copied. */
static void add(const char* name, const char* text) {
    if (s_n == FILES_MAX) exit(1);
    snprintf(s_file[s_n].name, sizeof s_file[0].name, "%.127s", name);
    s_file[s_n].read = 0;
    s_file[s_n++].text = copy_text(text);
}

/** @brief Empty the memory SDK. */
static void clear(void) {
    while (s_n > 0) free(s_file[--s_n].text);
}

/** @brief Hash the memory SDK's interfaces.
 * @param h Receives the digests. */
static void hash(hashes_t* h) {
    for (int i = 0; i < IFACES; i++)
        if (openpete_mod_shader_interface_hash(MEM_SDK, i, h->hex[i]) != 0) exit(1);
}

/** @brief Return the interfaces whose hash of the memory SDK differs from an earlier one, as a mask.
 * @param base The earlier digests. */
static int turned(const hashes_t* base) {
    hashes_t now;
    int mask = 0;
    hash(&now);
    for (int i = 0; i < IFACES; i++) mask |= (strcmp(now.hex[i], base->hex[i]) != 0) << i;
    return mask;
}

/** @brief Find a file of the memory SDK; exits when absent.
 * @param name Its name.
 * @return The file. */
static mem_file_t* file(const char* name) {
    for (int i = 0; i < s_n; i++)
        if (!strcmp(s_file[i].name, name)) return &s_file[i];
    fprintf(stderr, "no file %s\n", name);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* the small SDK                                                       */

#define API "openpete_shader_api.glsl"
#define MAT "openpete_psx_material.glsl"
#define DEC "openpete_psx_decal.glsl"

static const char* const k_small[][2] = {
    { API, "/* contract */\n#define OP_SET 3\n#define OP_BIAS (x)\n#define OP_MUL(a, b) ((a) * (b))\n"
           "layout(set = 3, binding = 0, std140) uniform op_engine_ubo { float op_time; float op_alpha; };\n"
           "#ifdef OP_POSTFX_STAGE_FRAGMENT\nlayout(location = 0) in vec2 op_uv;\n#else\nconst int op_other = 1;\n#endif\n" },
    { MAT, "#ifndef MAT_GLSL\n#define MAT_GLSL\n#include \"sub//one.glsl\"\n#include \"clut.glsl\"\n#include \"fog.glsl\"\n"
           "layout(set = 1, binding = 0) uniform usampler2D op_vram;\n"
           "layout(push_constant) uniform op_mat { int bpp; vec4 fade; } op_pc;\n"
           "layout(constant_id = 4) const bool OP_SLOT = false;\nlayout(location = 0) in vec2 vUV;\n"
           "#ifdef OP_PROFILE_TERRAIN\n#include \"terrain.glsl\"\nfloat ter(float a) { return a; }\n"
           "#else\nfloat walked(float a) { return a - -a; } // walked half\n#endif\n"
           "#ifndef OP_PROFILE_ACTOR\nfloat stock() { return 1.0e-3; }\n#else\nfloat actor() { return 2.0; }\n#endif\n"
           "#ifdef OP_SCENE_FILT\n#include \"filter.glsl\"\n#if OP_TAPS > 4\nfloat taps5;\n#else\nfloat taps4;\n#endif\n#endif\n"
           "#if OP_LEVEL > 2\nfloat high;\n#elif OP_LEVEL > 1\nfloat mid;\n#endif\n"
           "#ifdef OP_PROFILE_PORTAL\nfloat portal;\n#elif OP_LEVEL > 3\nfloat past;\n#endif\n#endif\n" },
    { DEC, "#include \"clut.glsl\"\nvoid main() { if (op_time < 0.5) discard; }\n" },
    { "clut.glsl", "int clut(int v) {\n    return v & 31;\n}\n#include \"deep.glsl\"\n" },
    { "fog.glsl", "float fog(float z) { return z; }\n" },
    { "deep.glsl", "const float deep = 0.25;\n" },
    { "sub//one.glsl", "float one;\n" },
    { "terrain.glsl", "float terrain;\n" },
    { "filter.glsl", "float filt;\n" },
    { "unreached.glsl", "float unreached;\n" },
};

/* The small SDK's hashes at interface revision 1. */
static const hashes_t k_small_hash = { {
    "426f7602f807f07312c31189dca411322862f1c2584dcb8ae7d084fc29720740",
    "63aaf7bf0518b1033bef102594342dd05d4c6f8d058e6a1b95c4bd72e6bd697c",
    "a1eeaf7995b5cc3b705aab26076878e4b243fb8be4c1e5f6e93a89a3ccaf2dfa",
} };

/* The interfaces an edit turns. */
enum { T_POST = 1 << OPENPETE_MOD_IFACE_POSTFX, T_MAT = 1 << OPENPETE_MOD_IFACE_MATERIAL,
       T_DEC = 1 << OPENPETE_MOD_IFACE_DECAL, T_ALL = T_POST | T_MAT | T_DEC };

/* One edit: the first `from` of a file becomes `to`. */
typedef struct {
    const char *name, *from, *to, *what;
    int turns;
} edit_t;

static const edit_t k_edit[] = {
    { API, "/* contract */", "/* another\n text */", "a block comment's text", 0 },
    { API, "/* contract */\n", "", "a comment's removal", 0 },
    { API, "op_time;", "op_time; /* seconds */", "a comment after a declaration", 0 },
    { API, "float op_time", "float/**/op_time", "a comment in place of a blank", 0 },
    { API, "OP_SET 3\n", "OP_SET 3 // the set \"\n", "a comment after a macro's body, a quote in it", 0 },
    { API, "#define OP_SET 3", "  #  define   OP_SET\t3  ", "blanks in a directive", 0 },
    { API, "#define OP_MUL(a, b) ((a) * (b))", "#define OP_MUL(a,b) \\\n    ((a)*(b))", "a macro continued on a second line", 0 },
    { API, "#define OP_MUL(a, b) ((a) * (b))", "#define OP_MUL(a, b) \\\r\n((a) * (b))", "a macro continued behind a Windows line ending", 0 },
    { API, "float op_time; float op_alpha;", "float op_time;\n\n    float op_alpha ;", "line breaks and indentation", 0 },
    { API, "\n", "\r\n", "a line ending", 0 },
    { MAT, "// walked half", "// walked \\\n half #define X", "a line comment continued on a second line", 0 },
    { MAT, "a - -a", "a- -a", "blanks around operators", 0 },
    { MAT, "return a; }\n#else", "return 2.0 * a; }\n#else", "the terrain profile's group", 0 },
    { MAT, "return 2.0;", "return 3.0;", "the actor profile's group", 0 },
    { MAT, "#include \"filter.glsl\"\n", "", "an include of the filter's twin", 0 },
    { MAT, "OP_TAPS > 4\nfloat taps5;", "OP_TAPS > 5\nfloat taps6;", "a condition inside the filter's twin", 0 },
    { MAT, "float portal;", "float portal2;", "the portal profile's group before an #elif", 0 },
    { "terrain.glsl", "terrain", "terrain2", "a file only the terrain profile includes", 0 },
    { "filter.glsl", "filt", "filt2", "a file only the filter's twin includes", 0 },
    { "unreached.glsl", "unreached", "unreached2", "a file nothing includes", 0 },
    { API, "set = 3", "set = 2", "the engine block's descriptor set", T_ALL },
    { API, "std140", "std430", "the engine block's layout rule", T_ALL },
    { API, "float op_alpha; }", "float op_alpha; vec2 op_more; }", "a member appended to the engine block", T_ALL },
    { API, "op_engine_ubo", "op_engine_block", "the engine block's name", T_ALL },
    { MAT, "set = 1, binding", "set = 2, binding", "a sampler's descriptor set", T_MAT },
    { MAT, "usampler2D", "sampler2D", "a sampler's type", T_MAT },
    { MAT, "int bpp; vec4 fade;", "vec4 fade; int bpp;", "the order of the push constants", T_MAT },
    { MAT, "int bpp;", "uint bpp;", "a push constant's type", T_MAT },
    { MAT, "constant_id = 4", "constant_id = 5", "a specialization constant's id", T_MAT },
    { MAT, "OP_SLOT = false", "OP_SLOT = true", "a specialization constant's default", T_MAT },
    { MAT, "location = 0", "location = 1", "an input's location", T_MAT },
    { MAT, "in vec2 vUV", "flat in vec2 vUV", "an input's interpolation", T_MAT },
    { API, "OP_SET 3", "OP_SET 2", "a macro's value", T_POST },
    { API, "OP_SET 3", "OP_SETS 3", "a macro's name", T_POST },
    { API, "#define OP_BIAS (x)", "#define OP_BIAS(x)", "a constant macro turned function-like", T_POST },
    { API, "OP_MUL(a, b) ((a)", "OP_MUL(b, a) ((a)", "the order of a macro's parameters", T_POST },
    { API, "#define OP_SET 3\n", "#define OP_SET 3 ", "a directive that runs into the next line", T_POST },
    { API, "#define OP_BIAS (x)\n", "// #define OP_BIAS (x)\n", "a macro commented out", T_POST },
    { API, "float op_time; float op_alpha;", "float op_alpha; float op_time;", "the order of the engine block's members", T_ALL },
    { API, "binding = 0", "binding = 1", "the engine block's binding", T_ALL },
    { API, "in vec2 op_uv", "in vec4 op_uv", "a group a mod's own define selects", T_POST },
    { API, "op_other = 1", "op_other = 2", "the other group of that conditional", T_POST },
    { API, "#ifdef OP_POSTFX", "#ifndef OP_POSTFX", "a condition's sense", T_POST },
    { MAT, "#include \"clut.glsl\"\n#include \"fog.glsl\"", "#include \"fog.glsl\"\n#include \"clut.glsl\"", "the order of two includes", T_MAT },
    { MAT, "#include \"fog.glsl\"\n", "", "an include taken out", T_MAT },
    { MAT, "\"fog.glsl\"\n", "\"fog.glsl\"\n#include \"unreached.glsl\"\n", "an include added", T_MAT },
    { MAT, "a - -a", "a--a", "two operators joined", T_MAT },
    { MAT, "1.0e-3", "1.0e-4", "a constant", T_MAT },
    { MAT, "return a - -a", "return a", "the stock profile's group", T_MAT },
    { MAT, "#ifdef OP_PROFILE_TERRAIN", "#ifndef OP_PROFILE_TERRAIN", "which profile a group belongs to", T_MAT },
    { MAT, "OP_LEVEL > 1", "OP_LEVEL > 0", "an #elif's condition", T_MAT },
    { MAT, "float mid", "float middle", "an #elif's group", T_MAT },
    { MAT, "OP_LEVEL > 3", "OP_LEVEL > 4", "the condition of an #elif behind an engine profile's group", T_MAT },
    { MAT, "float past", "float after", "the group of an #elif behind an engine profile's", T_MAT },
    { MAT, "sub//one.glsl", "sub//two.glsl", "an include's name behind a comment mark in its quotes", T_MAT },
    { DEC, "< 0.5", "<= 0.5", "an operator", T_DEC },
    { "clut.glsl", "& 31", "& 15", "an included file", T_MAT | T_DEC },
    { "deep.glsl", "0.25", "0.5", "a file included by an included file", T_MAT | T_DEC },
};

/** @brief Load the small SDK. */
static void small_load(void) {
    clear();
    for (size_t i = 0; i < sizeof k_small / sizeof *k_small; i++) add(k_small[i][0], k_small[i][1]);
}

/** @brief Return a text with the first occurrence of a part replaced; exits when the part is absent.
 * @param text The text.
 * @param from The part.
 * @param to Its replacement.
 * @return The malloc'd result. */
static char* replaced(const char* text, const char* from, const char* to) {
    const char* const at = strstr(text, from);
    if (!at) { fprintf(stderr, "edit does not apply: %s\n", from); exit(1); }
    const size_t cap = strlen(text) + strlen(to) + 1;
    char* const out = buf(cap);
    snprintf(out, cap, "%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
    return out;
}

/** @brief Apply each edit to the small SDK alone and check which hashes it changes.
 * @param base The unedited hashes. */
static void edits(const hashes_t* base) {
    for (size_t i = 0; i < sizeof k_edit / sizeof *k_edit; i++) {
        const edit_t* const e = &k_edit[i];
        mem_file_t* const f = file(e->name);
        char* const orig = f->text;
        f->text = replaced(orig, e->from, e->to);
        const int got = turned(base);
        char msg[200];
        snprintf(msg, sizeof msg, "changes %s%s%s%s: %s", e->turns ? "" : "no hash", e->turns & T_POST ? "post " : "",
                 e->turns & T_MAT ? "material " : "", e->turns & T_DEC ? "decal" : "", e->what);
        check(got == e->turns, msg);
        if (got != e->turns) printf("  changed mask %d, expected %d\n", got, e->turns);
        free(f->text);
        f->text = orig;
    }
}

/** @brief The small SDK's checks. */
static void small_sdk(void) {
    small_load();
    hashes_t base;
    hash(&base);
    for (int i = 0; i < IFACES; i++) {
        printf("small SDK, %s: %s\n", k_iface[i], base.hex[i]);
        check(!strcmp(base.hex[i], k_small_hash.hex[i]), "the small SDK's hash is the pinned value");
    }
    edits(&base);
    check(openpete_mod_shader_interface_serves(base.hex[0], base.hex[0]) &&
              !openpete_mod_shader_interface_serves(base.hex[0], base.hex[1]) &&
              !openpete_mod_shader_interface_serves(k_released[0].sidecar, base.hex[0]),
          "a sidecar serves its own hash alone, and a released one no unknown interface");
    static const int k_digit[] = { 0, 1, 32, 63 };
    int near = 0;
    for (size_t i = 0; i < sizeof k_digit / sizeof *k_digit; i++) {
        char other[65];
        snprintf(other, sizeof other, "%s", base.hex[0]);
        other[k_digit[i]] = other[k_digit[i]] == '0' ? '1' : '0';
        near += openpete_mod_shader_interface_serves(other, base.hex[0]);
    }
    check(near == 0, "a sidecar with one other digit serves nothing");
    snprintf(file("fog.glsl")->name, sizeof s_file[0].name, "gone.glsl");
    check(turned(&base) == T_MAT, "changes material: an included file absent from the SDK");
    clear();
}

/* ------------------------------------------------------------------ */
/* the staged SDK                                                      */

/* The stock compiles, each with its interface; of those with `block` only
 * the engine's block counts, which a material declares itself. The macro names at the end
 * of a line stand for a mod's use of them, which the preprocessor expands. */
#define HEAD "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
static const struct {
    int iface, block;
    const char* text;
} k_stock[] = {
    { OPENPETE_MOD_IFACE_POSTFX, 0, HEAD "#include \"" API "\"\nOP_PREV_PASS_SET OP_DEPTH_SET OP_PREV_FRAME_SET "
                                 "OP_UNIFORM_SET OP_ENGINE_UBO_BINDING OP_MOD_UBO_BINDING\n" },
    { OPENPETE_MOD_IFACE_POSTFX, 0, HEAD "#define OP_POSTFX_STAGE_FRAGMENT 1\n#include \"" API "\"\n" },
    { OPENPETE_MOD_IFACE_MATERIAL, 0, HEAD "#include \"" MAT "\"\nOP_HAS_UV_EXACT\n" },
    { OPENPETE_MOD_IFACE_DECAL, 0, HEAD "#include \"" DEC "\"\nOP_HAS_UV_EXACT\n" },
    { OPENPETE_MOD_IFACE_MATERIAL, 1, HEAD "#include \"" API "\"\n" },
    { OPENPETE_MOD_IFACE_DECAL, 1, HEAD "#include \"" API "\"\n" },
};
#define N_STOCK (sizeof k_stock / sizeof *k_stock)

/** @brief Cut the declaration of the engine's block out of a preprocessed text.
 * @param text The text, freed.
 * @return The malloc'd declaration, a lone `;` when the text has none. */
static char* block_of(char* text) {
    char* const name = strstr(text, "op_engine_ubo");
    char *from = name, *end = name ? strchr(name, '}') : NULL;
    while (from && from > text && strncmp(from, "layout", 6) != 0) from--;
    if (end) end = strchr(end, ';');
    if (end) end[1] = '\0';
    char* const out = copy_text(from ? from : ";");
    free(text);
    return out;
}

/** @brief Preprocess one stock compile over the memory SDK with glslang.
 * @param i Which.
 * @return The malloc'd text, NULL when glslang refuses it. */
static char* stock(size_t i) {
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, k_stock[i].text, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, MEM_SDK "-mod/x.frag", MEM_SDK);
    char* const text = openpete_mod_glsl_preprocess(&in, NULL, NULL);
    return text && k_stock[i].block ? block_of(text) : text;
}

/** @brief Return the index of the next token that is neither blank space nor a `#line`, which glslang writes after an include with a number the layout decides.
 * @param t The tokens.
 * @param i The first index.
 * @return The index, or the count. */
static int solid(const toks_t* t, int i) {
    while (i < t->n && (t->v[i].kind == TK_WS || !strncmp(t->v[i].s, "#line ", 6))) i++;
    return i;
}

/** @brief Return whether two preprocessed texts hold the same tokens; exits on an empty one.
 * @param a A text.
 * @param b A text. */
static int same_tokens(const char* a, const char* b) {
    toks_t ta, tb;
    if (tokenise(a, &ta) != 0 || tokenise(b, &tb) != 0 || !ta.v || !tb.v) exit(1);
    int i = solid(&ta, 0), j = solid(&tb, 0);
    while (i < ta.n && j < tb.n && ta.v[i].len == tb.v[j].len &&
           !memcmp(ta.v[i].s, tb.v[j].s, ta.v[i].len)) {
        i = solid(&ta, i + 1);
        j = solid(&tb, j + 1);
    }
    const int same = i == ta.n && j == tb.n;
    free(ta.v);
    free(tb.v);
    return same;
}

/** @brief Load the staged shaders into the memory SDK.
 * @param sdk The SDK directory. */
static void staged_load(const char* sdk) {
    char dir[700], path[900], names[FILES_MAX][128];
    clear();
    snprintf(dir, sizeof dir, "%.600s/shaders", sdk);
    const int n = openpete_mod_shader_list_dir_sorted(dir, ".glsl", names, FILES_MAX);
    for (int i = 0; i < n; i++) {
        snprintf(path, sizeof path, "%.690s/%.127s", dir, names[i]);
        char* const text = openpete_mod_glsl_read_file(path, NULL);
        if (!text) exit(1);
        add(names[i], text);
        free(text);
    }
}

/** @brief Clear the memory SDK's read counts. */
static void reads_clear(void) {
    for (int i = 0; i < s_n; i++) s_file[i].read = 0;
}

/** @brief Mark the files read since reads_clear with an interface, and clear the counts.
 * @param reached Receives the bit in every file read.
 * @param iface The interface. */
static void reads_take(int reached[FILES_MAX], int iface) {
    for (int i = 0; i < s_n; i++) reached[i] |= (s_file[i].read > 0) << iface;
    reads_clear();
}

/** @brief Check that each hash reads exactly the files its interface's stock compiles read.
 * @param reached Receives, per file, the mask of the interfaces whose compiles read it.
 * @param base Receives the stock compiles' texts. */
static void same_files(int reached[FILES_MAX], char* base[N_STOCK]) {
    int ok = 1, hashed[FILES_MAX] = { 0 };
    reads_clear();
    for (size_t i = 0; i < N_STOCK; i++) {
        ok &= (base[i] = stock(i)) != NULL;
        reads_take(reached, k_stock[i].iface);
    }
    check(ok, "every stock compile preprocesses");
    if (!ok) exit(1);
    for (int k = 0; k < IFACES; k++) {
        char hex[65];
        int n = 0;
        if (openpete_mod_shader_interface_hash(MEM_SDK, k, hex) != 0) exit(1);
        reads_take(hashed, k);
        for (int i = 0; i < s_n; i++) n += (reached[i] >> k) & 1;
        printf("staged SDK, %s: %d of %d files, hash %s\n", k_iface[k], n, s_n, hex);
        check(n >= 1 && n < s_n, "some staged files are outside the interface");
    }
    for (int i = 0; i < s_n; i++) {
        if (hashed[i] == reached[i]) continue;
        printf("  %s: read by the stock compiles of mask %d, by the hashes of mask %d\n", s_file[i].name, reached[i],
               hashed[i]);
        ok = 0;
    }
    check(ok, "each hash reads the files its stock compiles read");
}

/** @brief Return a text with a comment and wider blanks on every line, and Windows line endings.
 * @param text The text.
 * @return The malloc'd result. */
static char* relaid(const char* text) {
    char* const out = buf(strlen(text) * 4 + 64);
    char* w = out;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') w += sprintf(w, " // op_mut_ \"\r\n\n\t");
        else if (*p == ' ') w += sprintf(w, "  ");
        else *w++ = *p;
    }
    *w = '\0';
    return out;
}

/* The edits of one line: a token appended, the line dropped, the line
 * moved behind the next. */
enum { LINE_APPEND, LINE_DROP, LINE_SWAP, LINE_EDITS };

/** @brief Return a text with one line edited.
 * @param text The text.
 * @param at The line's offset.
 * @param kind The LINE_* edit.
 * @return The malloc'd result. */
static char* line_edit(const char* text, size_t at, int kind) {
    const char* const line = text + at;
    const int n = (int)strcspn(line, "\n");
    const char* const next = line[n] ? line + n + 1 : line + n;
    const int m = (int)strcspn(next, "\n");
    const size_t cap = strlen(text) + 32;
    char* const out = buf(cap);
    if (kind == LINE_APPEND) snprintf(out, cap, "%.*s op_mut_%s", (int)at + n, text, line + n);
    else if (kind == LINE_DROP) snprintf(out, cap, "%.*s%s", (int)at, text, line + n);
    else snprintf(out, cap, "%.*s%.*s\n%.*s%s", (int)at, text, m, next, n, line, next + m);
    return out;
}

/* What the line edits did, counted per edit and interface. */
typedef struct {
    int edits, refused, both, neither, hash_only, missed, outside_turned;
} tally_t;

/** @brief Compare one interface of the edited memory SDK with its stock compiles.
 * @param iface The interface.
 * @param base The unedited stock texts.
 * @return 1 when a stock compile's text changed, 0 when none did, -1 when glslang refuses one. */
static int stock_changed(int iface, char* const base[N_STOCK]) {
    int changed = 0;
    for (size_t i = 0; i < N_STOCK && !changed; i++) {
        if (k_stock[i].iface != iface) continue;
        char* const now = stock(i);
        if (!now) return -1;
        changed = !same_tokens(base[i], now);
        free(now);
    }
    return changed;
}

/** @brief Judge the edited memory SDK against the stock compiles and count it.
 * @param t The counts.
 * @param base The unedited stock texts.
 * @param hashes The unedited hashes.
 * @param inside The mask of the interfaces the edited file is part of.
 * @return 1 when a hash misses a change or an outside file turned it. */
static int judge(tally_t* t, char* const base[N_STOCK], const hashes_t* hashes, int inside) {
    const int mask = turned(hashes), bad = t->missed + t->outside_turned;
    for (int k = 0; k < IFACES; k++) {
        const int hashed = (mask >> k) & 1, changed = (inside >> k) & 1 ? stock_changed(k, base) : 0;
        t->edits++;
        t->refused += changed < 0;
        t->both += changed > 0 && hashed;
        t->neither += changed == 0 && !hashed;
        t->hash_only += changed == 0 && hashed;
        t->missed += changed > 0 && !hashed;
        t->outside_turned += !((inside >> k) & 1) && hashed;
    }
    return t->missed + t->outside_turned != bad;
}

/** @brief Edit every step-th line of the staged SDK, one at a time, and compare the hashes with glslang.
 * @param base The unedited stock texts.
 * @param reached Per file, the mask of the interfaces it is part of.
 * @param step The step. */
static void line_edits(char* const base[N_STOCK], const int reached[FILES_MAX], int step) {
    hashes_t hashes;
    hash(&hashes);
    tally_t t;
    memset(&t, 0, sizeof t);
    int count = 0;
    for (int f = 0; f < s_n; f++) {
        char* const orig = s_file[f].text;
        int line = 1;
        for (size_t at = 0; orig[at]; at += strcspn(orig + at, "\n"), at += orig[at] == '\n', line++) {
            if (count++ % step) continue;
            for (int k = 0; k < LINE_EDITS; k++) {
                s_file[f].text = line_edit(orig, at, k);
                if (judge(&t, base, &hashes, reached[f])) printf("  %s:%d edit %d\n", s_file[f].name, line, k);
                free(s_file[f].text);
            }
        }
        s_file[f].text = orig;
    }
    printf("line edits by interface: %d; both changed %d, neither %d, hash alone %d, refused by glslang %d, "
           "missed %d, outside turned %d\n", t.edits, t.both, t.neither, t.hash_only, t.refused, t.missed,
           t.outside_turned);
    check(t.both > 0 && t.neither > 0, "line edits of both kinds ran");
    check(t.missed == 0, "an edit that changes a stock compile's text changes its hash");
    check(t.outside_turned == 0, "an edit outside an interface keeps its hash");
}

/** @brief Return whether a line opens or continues a conditional with a condition that names a macro the engine alone defines.
 * @param line The line. */
static int engine_condition(const char* line) {
    static const char* const k_macro[] = { "OP_PROFILE_TERRAIN", "OP_PROFILE_PORTAL", "OP_PROFILE_ACTOR", "OP_SCENE_FILT", "OP_FILTER_FORM" };
    const char* word = line + strspn(line, " \t");
    if (*word != '#') return 0;
    word += 1 + strspn(word + 1, " \t");
    if (strncmp(word, "if ", 3) && strncmp(word, "if(", 3) && strncmp(word, "elif", 4)) return 0;
    for (size_t i = 0; i < sizeof k_macro / sizeof *k_macro; i++) {
        const char* const at = strstr(word, k_macro[i]);
        if (at && at < word + strcspn(word, "\n")) return 1;
    }
    return 0;
}

/** @brief Check that no condition on the engine's own macros counts towards a hash. */
static void engine_conditions(void) {
    hashes_t hashes;
    int seen = 0, counted = 0;
    hash(&hashes);
    for (int f = 0; f < s_n; f++) {
        char* const orig = s_file[f].text;
        int line = 1;
        for (size_t at = 0; orig[at]; at += strcspn(orig + at, "\n"), at += orig[at] == '\n', line++) {
            if (!engine_condition(orig + at)) continue;
            s_file[f].text = line_edit(orig, at, LINE_APPEND);
            const int mask = turned(&hashes);
            free(s_file[f].text);
            seen++;
            if (!mask) continue;
            counted++;
            printf("  %s:%d counts, with all it holds: nest plain #ifdef of the engine's macros in its place\n", s_file[f].name, line);
        }
        s_file[f].text = orig;
    }
    check(seen > 0, "the staged SDK has conditions on the engine's own macros");
    check(counted == 0, "none of them counts towards a hash");
}

/** @brief Remove a module's OpName and OpMemberName instructions in place, as a debug strip does.
 * @param w The words.
 * @param n The word count.
 * @return The count left. */
static size_t strip_names(uint32_t* w, size_t n) {
    size_t out = 5;
    for (size_t i = 5, wc; i < n && (wc = w[i] >> 16) != 0; i += wc) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == 5u || op == 6u) continue;
        memmove(&w[out], &w[i], wc * sizeof *w);
        out += wc;
    }
    return out;
}

/** @brief Compile a module of each contract against the memory SDK and check the interface it is sorted to. */
static void sorted(void) {
    static const struct {
        int stage, iface, stripped;
        const char *text, *what;
    } k_mod[] = {
        { OPENPETE_MOD_GLSL_STAGE_FRAG, OPENPETE_MOD_IFACE_POSTFX, OPENPETE_MOD_IFACE_POSTFX,
          HEAD "#define OP_POSTFX_STAGE_FRAGMENT 1\n#include \"" API "\"\n"
               "void main() { op_color = texture(op_prev_pass, op_uv) * op_time; }\n", "a post-process pass" },
        { OPENPETE_MOD_GLSL_STAGE_FRAG, OPENPETE_MOD_IFACE_MATERIAL, OPENPETE_MOD_IFACE_MATERIAL,
          HEAD "#include \"" MAT "\"\nvec4 op_material(vec4 base) { return base; }\n", "a material" },
        /* Without names a decal is registered as a material of the scene. */
        { OPENPETE_MOD_GLSL_STAGE_FRAG, OPENPETE_MOD_IFACE_DECAL, OPENPETE_MOD_IFACE_MATERIAL,
          HEAD "#include \"" DEC "\"\nvec4 op_material(vec4 base) { return base; }\n", "a decal material" },
        { OPENPETE_MOD_GLSL_STAGE_FRAG, OPENPETE_MOD_IFACE_MATERIAL, OPENPETE_MOD_IFACE_MATERIAL,
          HEAD "#include \"" MAT "\"\nvec4 op_material(vec4 base) { float OP_DECAL_PC_GAIN = base.a; return base * OP_DECAL_PC_GAIN; }\n",
          "a material with a name that starts like the decal's block" },
        { OPENPETE_MOD_GLSL_STAGE_VERT, OPENPETE_MOD_IFACE_MATERIAL, OPENPETE_MOD_IFACE_MATERIAL,
          HEAD "void main() { gl_Position = vec4(0.0); }\n", "a vertex stage" },
    };
    for (size_t i = 0; i < sizeof k_mod / sizeof *k_mod; i++) {
        openpete_mod_glsl_input_t in;
        openpete_mod_glsl_input_init(&in, k_mod[i].text, k_mod[i].stage, NULL, MEM_SDK "-mod/x.frag", MEM_SDK);
        uint32_t* w = NULL;
        size_t n = openpete_mod_glsl_compile(&in, NULL, NULL, &w);
        char msg[200];
        snprintf(msg, sizeof msg, "sorted to its interface: %s", k_mod[i].what);
        check(n && openpete_mod_shader_interface_of(k_mod[i].stage, w, n) == k_mod[i].iface, msg);
        if (n) n = strip_names(w, n);
        snprintf(msg, sizeof msg, "and without its debug names: %s", k_mod[i].what);
        check(n && openpete_mod_shader_interface_of(k_mod[i].stage, w, n) == k_mod[i].stripped, msg);
        free(w);
    }
}

/* ------------------------------------------------------------------ */
/* the releases                                                        */

/* The declarations of one interface, each with one blank between tokens. */
typedef struct { char* text[LAYOUTS_MAX]; int n; } layouts_t;

/** @brief Add a declaration once.
 * @param l The declarations.
 * @param text The malloc'd text; taken. */
static void layouts_add(layouts_t* l, char* text) {
    int i = 0;
    while (i < l->n && strcmp(l->text[i], text) != 0) i++;
    if (i < l->n) { free(text); return; }
    if (l->n == LAYOUTS_MAX) exit(1);
    l->text[l->n++] = text;
}

/** @brief Free the declarations.
 * @param l The declarations. */
static void layouts_free(layouts_t* l) {
    while (l->n > 0) free(l->text[--l->n]);
}

/** @brief Add the declarations of a preprocessed text: from each `layout` outside braces to the `;` that ends it.
 * @param l The declarations.
 * @param text The text. */
static void layouts_of(layouts_t* l, const char* text) {
    toks_t tk;
    if (tokenise(text, &tk) != 0 || !tk.v) exit(1);
    char* out = NULL;
    size_t len = 0;
    for (int i = solid(&tk, 0), depth = 0; i < tk.n; i = solid(&tk, i + 1)) {
        const tok_t* const t = &tk.v[i];
        if (!out && depth == 0 && tok_is(t, "layout")) { out = buf(strlen(text) * 2 + 1); len = 0; }
        if (out) len += (size_t)sprintf(out + len, "%s%.*s", len ? " " : "", (int)t->len, t->s);
        depth += tok_is(t, "{") - tok_is(t, "}");
        if (out && depth == 0 && tok_is(t, ";")) { layouts_add(l, out); out = NULL; }
    }
    free(out);
    free(tk.v);
}

/** @brief Gather the declarations an interface of the memory SDK makes in the stock profile.
 * @param iface The interface.
 * @param l Receives them. */
static void layouts_now(int iface, layouts_t* l) {
    l->n = 0;
    for (size_t i = 0; i < N_STOCK; i++) {
        if (k_stock[i].iface != iface) continue;
        char* const text = stock(i);
        if (!text) exit(1);
        layouts_of(l, text);
        free(text);
    }
}

/** @brief Return whether a declaration still holds an earlier one: the same, or a block with the same head, members in front and tail.
 * @param now The declaration.
 * @param then The earlier one. */
static int layout_holds(const char* now, const char* then) {
    if (!strcmp(now, then)) return 1;
    const char *const tail = strrchr(then, '}'), *const end = strrchr(now, '}');
    return tail && end && end - now > tail - then && !strncmp(now, then, (size_t)(tail - then)) && !strcmp(end, tail);
}

/* One release's record. */
typedef struct { char name[128], sidecar[IFACES][65]; layouts_t then[IFACES]; } record_t;

/** @brief Read a line of a record: a sidecar's hash or a declaration, each behind its interface's name.
 * @param r The record.
 * @param line The line; a `#` starts a comment.
 * @return 1, or 0 when it is neither. */
static int record_line(record_t* r, const char* line) {
    const int side = !strncmp(line, "sidecar ", 8);
    if (side) line += 8;
    for (int i = 0; i < IFACES; i++) {
        const size_t n = strlen(k_iface[i]);
        if (strncmp(line, k_iface[i], n) != 0 || line[n] != ' ') continue;
        if (side) snprintf(r->sidecar[i], sizeof r->sidecar[i], "%s", line + n + 1);
        else layouts_add(&r->then[i], copy_text(line + n + 1));
        return 1;
    }
    return *line == '#' || *line == '\0';
}

/** @brief Read a record.
 * @param dir The records' directory.
 * @param name The file's name, the release with `.txt`.
 * @param r Receives it.
 * @return 1 when it is whole: a hash and a declaration for each interface. */
static int record_read(const char* dir, const char* name, record_t* r) {
    char path[900];
    memset(r, 0, sizeof *r);
    snprintf(r->name, sizeof r->name, "%.*s", (int)(strlen(name) - 4), name);
    snprintf(path, sizeof path, "%.700s/%.127s", dir, name);
    char* const text = openpete_mod_glsl_read_file(path, NULL);
    int ok = text != NULL;
    for (char *p = text, *next; ok && p; p = next) {
        next = strchr(p, '\n');
        if (next) *next++ = '\0';
        ok = record_line(r, p);
    }
    for (int i = 0; i < IFACES; i++) ok &= strlen(r->sidecar[i]) == 64 && r->then[i].n > 0;
    free(text);
    return ok;
}

/** @brief Return the row of k_released of a release's interface, -1 without one.
 * @param release The release.
 * @param iface The interface. */
static int row_of(const char* release, int iface) {
    for (size_t i = 0; i < sizeof k_released / sizeof *k_released; i++)
        if (k_released[i].iface == iface && !strcmp(k_released[i].release, release)) return (int)i;
    return -1;
}

/** @brief Judge one interface of a release: its row against the declarations the staged SDK makes.
 * @param r The record.
 * @param iface The interface. */
static void release_judge(const record_t* r, int iface) {
    char now[65], msg[300];
    layouts_t l;
    int gone = 0;
    layouts_now(iface, &l);
    for (int i = 0; i < r->then[iface].n; i++) {
        int k = 0;
        while (k < l.n && !layout_holds(l.text[k], r->then[iface].text[i])) k++;
        if (k < l.n) continue;
        printf("  %s, %s: no longer declared: %s\n", r->name, k_iface[iface], r->then[iface].text[i]);
        gone++;
    }
    layouts_free(&l);
    if (openpete_mod_shader_interface_hash(MEM_SDK, iface, now) != 0) exit(1);
    const int at = row_of(r->name, iface), kept = at >= 0 && !strcmp(k_released[at].sidecar, r->sidecar[iface]);
    snprintf(msg, sizeof msg, "%s, %s: a row of k_released holds the record's sidecar", r->name, k_iface[iface]);
    check(kept, msg);
    if (!kept) return;
    const int served = openpete_mod_shader_interface_serves(r->sidecar[iface], now);
    char other[65];
    snprintf(other, sizeof other, "%s", r->sidecar[iface]);
    other[63] = other[63] == '0' ? '1' : '0';
    check(!openpete_mod_shader_interface_serves(other, now), "and one with another last digit is not");
    if (gone) {
        snprintf(msg, sizeof msg, "%s, %s: refused, since a module of it would find another interface", r->name, k_iface[iface]);
        check(!served && !k_released[at].now[0], msg);
        if (served || k_released[at].now[0]) printf("  its row in mod_shader_released.h must name \"\", no hash\n");
        return;
    }
    const int meant = !k_released[at].now[0];
    snprintf(msg, sizeof msg, "%s, %s: %s", r->name, k_iface[iface], meant ? "refused by its row, though all it declared is there"
                                                                           : "a sidecar of it is accepted");
    check(meant || served, msg);
    if (!meant && !served)
        printf("  All it declared is there, so text of functions or macros changed, which a module carries itself. Look at that change:\n"
               "  when old modules still draw what they drew, its row in mod_shader_released.h gets %s\n"
               "  when the engine now means something else by a declaration, it gets \"\".\n", now);
}

/** @brief Judge every record, and that no row is without one.
 * @param dir The records' directory. */
static void releases(const char* dir) {
    char names[FILES_MAX][128];
    const int n = openpete_mod_shader_list_dir_sorted(dir, ".txt", names, FILES_MAX);
    int rows = 0;
    check(n > 0, "the releases have records");
    for (int i = 0; i < n; i++) {
        record_t r;
        const int whole = record_read(dir, names[i], &r);
        check(whole, names[i]);
        for (int k = 0; k < IFACES; k++) {
            if (whole) release_judge(&r, k);
            rows += row_of(r.name, k) >= 0;
            layouts_free(&r.then[k]);
        }
    }
    check(rows == (int)(sizeof k_released / sizeof *k_released), "every row of k_released has a record");
}

/** @brief Check what counts as an earlier declaration held. */
static void holds(void) {
    static const char k_then[] = "layout ( std140 ) uniform b { float a ; float c ; } ;";
    check(layout_holds(k_then, k_then), "a declaration holds itself");
    check(layout_holds("layout ( std140 ) uniform b { float a ; float c ; vec2 d ; } ;", k_then), "a block holds its earlier self when a member is appended");
    check(!layout_holds("layout ( std140 ) uniform b { float c ; float a ; } ;", k_then) &&
              !layout_holds("layout ( std140 ) uniform b { float a ; } ;", k_then) &&
              !layout_holds("layout ( std140 ) uniform b { float a ; vec2 d ; float c ; } ;", k_then) &&
              !layout_holds("layout ( std430 ) uniform b { float a ; float c ; vec2 d ; } ;", k_then) &&
              !layout_holds("layout ( std140 ) uniform b { float a ; float c ; vec2 d ; } pc ;", k_then),
          "and not when one moves, goes, comes between, or the block's rule or name changes");
}

/** @brief Print the memory SDK's record: its hashes and its declarations.
 * @return 0. */
static int record_print(void) {
    hashes_t h;
    hash(&h);
    for (int i = 0; i < IFACES; i++) printf("sidecar %s %s\n", k_iface[i], h.hex[i]);
    for (int i = 0; i < IFACES; i++) {
        layouts_t l;
        layouts_now(i, &l);
        for (int k = 0; k < l.n; k++) printf("%s %s\n", k_iface[i], l.text[k]);
        layouts_free(&l);
    }
    return 0;
}

/** @brief Return whether a text holds a carriage return without a line feed behind it, a line's end to GLSL alone.
 * @param text The text. */
static int lone_cr(const char* text) {
    while ((text = strchr(text, '\r')) != NULL && text[1] == '\n') text++;
    return text != NULL;
}

/** @brief The staged SDK's checks.
 * @param sdk The SDK directory.
 * @param records The releases' records.
 * @param step The line step of the edits. */
static void staged_sdk(const char* sdk, const char* records, int step) {
    staged_load(sdk);
    int reached[FILES_MAX] = { 0 }, plain = 1;
    char* base[N_STOCK];
    char msg[200];
    hashes_t hashes;
    same_files(reached, base);
    sorted();
    releases(records);
    for (int i = 0; i < s_n; i++) plain &= !strstr(s_file[i].text, "__LINE__") && !lone_cr(s_file[i].text);
    check(plain, "no staged file uses __LINE__ or holds a carriage return without a line feed");
    check(strstr(file(API)->text, "layout(set = 3, binding = 0, std140) uniform op_engine_ubo {") != NULL,
          "the engine block's place is written in numbers, as the hash of a material reads no macro of that file");
    engine_conditions();
    line_edits(base, reached, step);
    hash(&hashes);
    for (int i = 0; i < s_n; i++) {
        char* const now = relaid(s_file[i].text);
        free(s_file[i].text);
        s_file[i].text = now;
        snprintf(msg, sizeof msg, "changes no hash: a comment and wider blanks on every line of %.120s", s_file[i].name);
        check(turned(&hashes) == 0, msg);
    }
    for (size_t i = 0; i < N_STOCK; i++) {
        char* const now = stock(i);
        check(now && same_tokens(base[i], now), "and glslang reads the same tokens");
        free(now);
        free(base[i]);
    }
    clear();
}

/** @brief Run the checks, or print a directory's record.
 * @param argc The argument count.
 * @param argv The arguments (see the file comment).
 * @return 0 when every check passes. */
int main(int argc, char** argv) {
    openpete_mod_glsl_read_hook_set(serve);
    if (argc == 3 && !strcmp(argv[1], "--record")) {
        staged_load(argv[2]);
        return record_print();
    }
    const int step = argc > 3 ? atoi(argv[3]) : 23;
    if (argc < 3 || step < 1) { fprintf(stderr, "usage: %s <sdk-dir> <records-dir> [<step>]\n", argv[0]); return 2; }
    small_sdk();
    holds();
    staged_sdk(argv[1], argv[2], step);
    printf("%s\n", s_fail ? "mod_shader_ihash_test: FAIL" : "mod_shader_ihash_test: PASS");
    return s_fail;
}
