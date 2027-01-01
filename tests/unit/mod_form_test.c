/* tests/unit/mod_form_test.c - a texture filter and a fragment stage in one
 * module (core/mods/mod_form.c, mod_twin.c, and the builds in mod_shader.c).
 *
 * A mod in a scratch directory registers materials against the staged SDK, and
 * their forms are built under filters whose files the loader's check has made
 * ready, under two made-up ones with a constant table, and under the engine's
 * own. Read off the modules: which form a material came to and the proof of its
 * alpha, loops or none, and where op_material and op_filter read their tables.
 * Every stage of the engine is built with a filter. Then the ends that are no
 * module: a pair that fails, a filter that fails, a source edited since, and
 * each allocation failing in turn. A second process on the same directory has
 * to build all of it again without one compile.
 *
 * mod_form_tsan runs -race alone, a combined module's compile beside a sync.
 *
 * Usage: mod_form_test -race <sdk-dir>
 *        mod_form_test <sdk-dir> <data/mod-filter> [<file>:<footprint>:<picks>:<sees>:<turned>:<hold>]...
 * Exit 0 when every check passes. */

#include "mod_filter.h"
#include "mod_filter_source.h"
#include "mod_filter_stages.h"
#include "mod_form.h"
#include "mod_glsl.h"
#include "mod_shader_stamp.h"
#include "mod_spv_reflect.h"
#include "openpete_mods.h"
#include "../../core/host/sha256.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mod_loader_stubs.h"

#define HEAD "#version 450\n#extension GL_GOOGLE_include_directive : require\n#include \"openpete_psx_material.glsl\"\n"
#define FORM "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n"
#define ONE_PICK "{ at[0] = ivec2(0); w[0] = 1.0 + op_flt_t[int(px.x * 9.0) & 63].x * 0.001; }\n"

enum { STOCK = OPENPETE_MOD_TWIN_STOCK, PORTAL = OPENPETE_MOD_TWIN_PORTAL, ACTOR = OPENPETE_MOD_TWIN_ACTOR,
       GROUND = OPENPETE_MOD_TWIN_TERRAIN, PROFILES = OPENPETE_MOD_TWIN_PROFILES };

static int s_failed, s_checks;
static int s_again;   /* the second process, which compiles nothing */

/** @brief Count a check and print one that fails.
 * @param ok The check passed.
 * @param what What was checked.
 * @param of Of what. */
static void check(int ok, const char* what, const char* of) {
    s_checks++;
    if (ok) return;
    printf("FAIL: %s: %s\n", of, what);
    s_failed++;
}

/* ---- allocations that fail ---- */

static int s_starve = -1;   /* the allocation that fails, counted down; -1 for none */
static int s_starved;       /* it came */
void* __real_malloc(size_t n);
void* __real_calloc(size_t n, size_t size);
void* __real_realloc(void* p, size_t n);

/** @brief Return whether this allocation is the one to fail. */
static int starve(void) {
    if (s_starve < 0 || s_starve-- != 0) return 0;
    s_starved = 1;
    return 1;
}
/** @brief malloc, failing when told to. @param n Bytes. @return The memory, or NULL. */
void* __wrap_malloc(size_t n) { return starve() ? NULL : __real_malloc(n); }
/** @brief calloc, failing when told to. @param n Elements. @param size Their size. @return The memory, or NULL. */
void* __wrap_calloc(size_t n, size_t size) { return starve() ? NULL : __real_calloc(n, size); }
/** @brief realloc, failing when told to. @param p The memory. @param n Bytes. @return The memory, or NULL. */
void* __wrap_realloc(void* p, size_t n) { return starve() ? NULL : __real_realloc(p, n); }

/* ---- files ---- */

/** @brief Write a file of the mod unless this is the second process; exits when it cannot.
 * @param path Its mod-relative path.
 * @param text The content. */
static void put(const char* path, const char* text) {
    char full[700];
    snprintf(full, sizeof full, "%s/%s", s_mod_dir, path);
    FILE* f = fopen(full, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) { perror(full); exit(1); }
}

/** @brief Count the mod's cache files whose name holds a text.
 * @param part The text.
 * @return The count. */
static int cache_files(const char* part) {
    char dir[700];
    int n = 0;
    snprintf(dir, sizeof dir, "%s/.build/shaders", s_mod_dir);
    DIR* d = opendir(dir);
    for (const struct dirent* e; d && (e = readdir(d)) != NULL;) n += strstr(e->d_name, part) != NULL;
    if (d) closedir(d);
    return n;
}

/** @brief Count the mod's cache files of one module's forms under a filter.
 * @param name The module's name in the cache.
 * @param f The filter.
 * @return The count. */
static int form_files(const char* name, const openpete_filter_t* f) {
    char part[200];
    snprintf(part, sizeof part, "%s.flt-%.16s", name, f->key);
    return cache_files(part);
}

/** @brief Return how many modules this thread has had glslang compile. */
static unsigned compiles(void) {
    unsigned n = 0;
    openpete_mods_shader_compile_counts(&n, NULL);
    return n;
}

/* ---- filters ---- */

/** @brief Make a filter of a text, without the check a file goes through.
 *
 * @param text Its text, valid for the process.
 * @param footprint OPENPETE_FILTER_*.
 * @param picks OP_PICKS.
 * @param sees OPENPETE_FILTER_NOTHING or _TEXELS.
 * @return The filter; never freed. */
static openpete_filter_t* filter_of(const char* text, int footprint, int picks, int sees) {
    openpete_filter_t* f = (openpete_filter_t*)calloc(1, sizeof *f);
    openpete_sha256_ctx hc;
    uint8_t digest[32];
    *f = (openpete_filter_t){ .text = text, .len = strlen(text), .footprint = footprint, .picks = picks, .sees = sees };
    openpete_sha256_init(&hc);
    openpete_sha256_update(&hc, text, f->len);
    openpete_sha256_update(&hc, &f->footprint, sizeof f->footprint);
    openpete_sha256_update(&hc, &f->picks, sizeof f->picks);
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, f->key);
    return f;
}

/** @brief Make a filter of a file as the loader does; exits when the check refuses it.
 *
 * @param path The file.
 * @param footprint OPENPETE_FILTER_*.
 * @param picks OP_PICKS.
 * @param sees OPENPETE_FILTER_NOTHING or _TEXELS.
 * @return The filter. */
static openpete_filter_t* filter_file(const char* path, int footprint, int picks, int sees) {
    size_t len = 0;
    char* const src = openpete_mod_glsl_read_file(path, &len);
    openpete_mod_filter_source_t o;
    if (!src || openpete_mod_filter_source_check(src, len, footprint, picks, sees, NULL, 0, &o) != 0) {
        printf("FAIL: %s: %s\n", path, src ? o.why : "does not read");
        exit(1);
    }
    free(src);
    openpete_filter_t* const f = filter_of(o.text, footprint, picks, sees);
    f->spent = o.spent;
    return f;
}

/* ---- modules ---- */

/** @brief Return the word a decoration of an id or of a member of it has, or -1.
 * @param w The module.
 * @param n Its words.
 * @param id The id.
 * @param member The member, or -1.
 * @param dec The decoration. */
static long decorated(const uint32_t* w, size_t n, uint32_t id, int member, uint32_t dec) {
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (member < 0 ? op == 71u && w[i + 1] == id && w[i + 2] == dec
                       : op == 72u && w[i + 1] == id && w[i + 2] == (uint32_t)member && w[i + 3] == dec)
            return (long)w[i + (member < 0 ? 3 : 4)];
    }
    return -1;
}

/** @brief Return the word offset of the instruction that defines an id, or 0.
 * @param w The module.
 * @param n Its words.
 * @param op The opcode.
 * @param id The id.
 * @param at Where the opcode has its result. */
static size_t defined(const uint32_t* w, size_t n, uint32_t op, uint32_t id, int at) {
    for (size_t i = 5; i < n; i += w[i] >> 16)
        if ((w[i] & 0xFFFFu) == op && w[i + (size_t)at] == id) return i;
    return 0;
}

/* Where one function reads its tables. */
typedef struct { int n; uint32_t at[16]; int own; } reads_t;

/** @brief Collect where a function reads the table block, in the order of its text, and how many table variables of its own it has.
 *
 * @param w The module.
 * @param n Its words.
 * @param name What the function's name begins with.
 * @return The offsets, and the count of variables of the function whose size is a table's. */
static reads_t reads_of(const uint32_t* w, size_t n, const char* name) {
    reads_t r = { 0 };
    uint32_t block = 0, fn = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == 59u && decorated(w, n, w[i + 2], -1, 34) == 3 && decorated(w, n, w[i + 2], -1, 33) == 2) block = w[i + 2];
        if (op == 5u && strncmp((const char*)&w[i + 2], name, strlen(name)) == 0) fn = w[i + 1];
    }
    size_t i = fn ? defined(w, n, 54, fn, 2) : 0;
    for (; i && (w[i] & 0xFFFFu) != 56u; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == 65u && block && w[i + 3] == block && r.n < 16) {
            const size_t var = defined(w, n, 59, block, 2), ptr = defined(w, n, 32, w[var + 1], 1), k = defined(w, n, 43, w[i + 4], 2);
            r.at[r.n++] = (uint32_t)decorated(w, n, w[ptr + 3], (int)w[k + 3], 35);
        }
        if (op != 59u) continue;
        const size_t ptr = defined(w, n, 32, w[i + 1], 1), arr = defined(w, n, 28, w[ptr + 3], 1);
        const size_t len = arr ? defined(w, n, 43, w[arr + 3], 2) : 0;
        r.own += len && w[len + 3] >= 64u;
    }
    return r;
}

/** @brief Return whether a module keeps the passes over texels and picks as loops: the general form has one that is always kept, for its three weights. */
static int keeps_loops(const uint32_t* w, size_t n) {
    int kept = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) kept += (w[i] & 0xFFFFu) == 246u && (w[i + 3] & 2u);
    return kept > 1;
}

/** @brief Return a head's record for a filter, built.
 * @param t The head.
 * @param f The filter, or NULL.
 * @return The record. */
static struct openpete_mod_form* built(struct openpete_mod_twin* t, const openpete_filter_t* f) {
    struct openpete_mod_form* const r = openpete_mods_twin_form(t, f, f ? "filters" : NULL, f ? s_mod_dir : NULL);
    if (openpete_mods_form_claim(r)) openpete_mods_form_build(r);
    return r;
}

/** @brief Register a material and return its head.
 * @param path Its file.
 * @param handle Receives the shader's handle.
 * @return The head. */
static struct openpete_mod_twin* material(const char* path, int* handle) {
    openpete_mod_material_selector_t sel;
    openpete_mod_material_gpu_t g;
    int contract, terrain;
    memset(&sel, 0, sizeof sel);
    sel.struct_size = sizeof sel;
    sel.channel = sel.ident = sel.moby_class = sel.texture = sel.level = -1;
    *handle = openpete_mods_shader_register(NULL, path);
    const int m = openpete_mods_material_register(NULL, &sel, -1, *handle, NULL);
    if (*handle < 0 || m < 0 || openpete_mods_material_enum_at(m, &contract, &terrain, &g) != 0) { printf("FAIL: %s does not register\n", path); exit(1); }
    return g.twin;
}

/** @brief Check one record: every profile has a module, in the form and with the proof that is expected.
 *
 * @param t The head.
 * @param f The filter.
 * @param kept Whether the alpha is proven.
 * @param loops Whether the module keeps loops.
 * @param of What it is, for a failure. */
static void check_record(struct openpete_mod_twin* t, const openpete_filter_t* f, int kept, int loops, const char* of) {
    const struct openpete_mod_form* const r = built(t, f);
    check(openpete_mods_form_state(r) == OPENPETE_MOD_FORM_READY, "is built", of);
    for (int p = 0; p < PROFILES; p++) {
        size_t n = 0;
        const uint32_t* const w = openpete_mods_form_words(r, p, &n);
        check(openpete_mods_form_outcome(r, p) == OPENPETE_FORM_MADE && w, "every profile has a module", of);
        check(openpete_mods_form_alpha_kept(r, p) == kept, "the alpha is proven as expected", of);
        if (w) check(keeps_loops(w, n) == loops, "loops as expected", of);
    }
}

/** @brief Return a material whose text is long.
 * @param lines Its statements.
 * @return The text. */
static char* long_material(int lines) {
    static const char k_line[] = "    c.rgb = c.rgb * 1.01 + sin(c.gbr) * 0.001;\n";
    char* const s = (char*)malloc(sizeof HEAD + 200 + (size_t)lines * sizeof k_line);
    char* at = s + sprintf(s, "%svec4 op_material(vec4 base) {\n    vec4 c = base;\n", HEAD);
    for (int i = 0; i < lines; i++) at += sprintf(at, "%s", k_line);
    sprintf(at, "    return vec4(c.rgb, base.a);\n}\n");
    return s;
}

/** @brief Write 64 elements of a table.
 * @param type The element type, vec4 or uvec4.
 * @param seed What tells one table from another.
 * @param name The table's name.
 * @param out Receives the declaration.
 * @param cap Its size. */
static void table(const char* type, int seed, const char* name, char* out, size_t cap) {
    size_t at = (size_t)snprintf(out, cap, "const %s %s[64] = %s[](", type, name, type);
    for (int i = 0; i < 64 && at < cap; i++) {
        const float v = (float)(i * seed + 1);
        uint32_t u;
        memcpy(&u, &v, sizeof u);
        if (type[0] == 'u') at += (size_t)snprintf(out + at, cap - at, "%suvec4(%uu)", i ? ", " : "", u);
        else at += (size_t)snprintf(out + at, cap - at, "%svec4(%d.0)", i ? ", " : "", i * seed + 1);
    }
    snprintf(out + at, cap - at, ");\n");
}

/* The filters every check uses. */
static openpete_filter_t *s_soft, *s_crisp, *s_sharp, *s_table[4];

/** @brief Materials of each kind of alpha, light and heavy. */
static void check_forms(void) {
    int h;
    put("keep.frag", HEAD "vec4 op_material(vec4 base) { return vec4(base.bgr, base.a); }\n");
    put("fade.frag", HEAD "vec4 op_material(vec4 base) { return base * 0.5; }\n");
    put("sly.frag", HEAD "vec4 op_material(vec4 base) {\n#ifdef OP_FILTER_FORM\n    base.a *= 0.5;\n#endif\n    return base.bgra; }\n");
    char* const heavy = long_material(1500);
    put("heavy.frag", heavy);
    free(heavy);
    struct openpete_mod_twin* const keep = material("keep.frag", &h);
    check_record(keep, s_crisp, 1, 0, "a light material that keeps the alpha, xBR");
    check(form_files("keep.frag", s_crisp) == 2 && form_files("keep.frag.actor", s_crisp) == 2, "has two files a profile", "keep.frag");
    check(cache_files(".kept.") >= 8, "in the form for a kept alpha", "keep.frag");
    check_record(keep, s_sharp, 1, 0, "a light material that keeps the alpha, 4x4");
    check_record(keep, s_soft, 1, 0, "a light material that keeps the alpha, a filter without texels");
    check_record(material("fade.frag", &h), s_crisp, 0, 0, "a material that changes the alpha");
    check(form_files("fade.frag", s_crisp) == 2, "comes to the general form at once", "fade.frag");
    struct openpete_mod_twin* const sly = material("sly.frag", &h);
    check(openpete_mods_shader_alpha_kept(h, 0) == 1, "keeps it in the plain module", "sly.frag");
    check_record(sly, s_crisp, 0, 0, "a material that keeps the alpha without a filter alone");
    check(form_files("sly.frag", s_crisp) == 4, "has the files of both forms", "sly.frag");
    check_record(material("heavy.frag", &h), s_crisp, 1, 1, "a heavy material");
    size_t n;
    const uint32_t* const w = openpete_mods_shader_spv(h, &n, &(int){ 0 });
    const int32_t size = openpete_mod_spv_fn_size(w, n, "op_material(");
    check(size > 20000 && size < 30000, "its size is that of its text", "heavy.frag");

    const openpete_filter_t a = { .footprint = OPENPETE_FILTER_5X5, .picks = 4, .sees = OPENPETE_FILTER_TEXELS };
    const openpete_filter_t b = { .footprint = OPENPETE_FILTER_2X2, .picks = 4, .sees = OPENPETE_FILTER_NOTHING };
    check(!mod_form_loops(&a, 1, 13750) && mod_form_loops(&a, 1, 13751), "four runs at a kept alpha", "loops");
    check(!mod_form_loops(&a, 0, 2115) && mod_form_loops(&a, 0, 2116), "26 runs else", "loops");
    check(mod_form_loops(&a, 1, -1) && !mod_form_loops(&b, 0, -1), "a size past counting, and a filter without texels", "loops");

    const struct openpete_mod_form* const own = built(keep, NULL);
    check(openpete_mods_form_outcome(own, STOCK) == OPENPETE_FORM_MADE && openpete_mods_form_outcome(own, GROUND) == OPENPETE_FORM_PLAIN,
          "has the walked modules alone", "the engine's filter");
}

/** @brief A material with two tables beside filters with one of their own: op_material reads the block where the plain module does, and op_filter keeps its own. */
static void check_tables(void) {
    char m[8192], t[2][3000];
    table("vec4", 3, "op_a", t[0], sizeof t[0]);
    table("vec4", 7, "op_b", t[1], sizeof t[1]);
    snprintf(m, sizeof m, HEAD "%s%svec4 op_material(vec4 base) {\n    const int i = int(gl_FragCoord.x) & 63;\n"
             "    return vec4(base.rgb * op_b[i].rgb + op_a[i ^ 5].rgb, base.a);\n}\n", t[0], t[1]);
    put("table.frag", m);
    int h, stage;
    size_t n, pn;
    struct openpete_mod_twin* const twin = material("table.frag", &h);
    const uint32_t* const plain = openpete_mods_shader_spv(h, &pn, &stage);
    const reads_t want = reads_of(plain, pn, "op_material(");
    check(want.n == 2 && want.at[0] != want.at[1] && !want.own, "the plain module reads both from the block", "table.frag");
    /* another table; the bytes of op_b in another type; op_b itself; no table */
    static const int k_reads[4] = { 0, 0, 1, 0 }, k_own[4] = { 1, 1, 0, 0 };
    for (int k = 0; k < 4; k++) {
        char of[64];
        snprintf(of, sizeof of, "table.frag under filter %d", k);
        check_record(twin, s_table[k], 1, 0, of);
        const struct openpete_mod_form* const r = built(twin, s_table[k]);
        for (int p = 0; p < PROFILES; p++) {
            const uint32_t* const w = openpete_mods_form_words(r, p, &n);
            if (!w) continue;
            const reads_t got = reads_of(w, n, "op_material("), own = reads_of(w, n, "op_filter(");
            check(got.n == want.n && memcmp(got.at, want.at, sizeof got.at) == 0 && !got.own, "op_material reads its tables at the plain module's places", of);
            check(own.n == k_reads[k] && own.own == k_own[k], "op_filter has its own in the module", of);
        }
    }
    const uint32_t* const w = openpete_mods_form_words(built(twin, NULL), STOCK, &n);
    const reads_t got = w ? reads_of(w, n, "op_material(") : (reads_t){ 0 };
    check(got.n == want.n && memcmp(got.at, want.at, sizeof got.at) == 0, "and under the engine's filter", "table.frag");

    /* a table the material reads without a filter alone: the filter's, of the same size, does not take its place */
    snprintf(m, sizeof m, HEAD "%svec4 op_material(vec4 base) {\n#ifndef OP_FILTER_FORM\n    base.rgb += op_a[int(gl_FragCoord.x) & 63].rgb;\n#endif\n"
             "    return base;\n}\n", t[0]);
    put("gone.frag", m);
    const struct openpete_mod_form* const r = built(material("gone.frag", &h), s_table[0]);
    for (int p = 0; p < PROFILES; p++) {
        const uint32_t* const g = openpete_mods_form_words(r, p, &n);
        const reads_t own = g ? reads_of(g, n, "op_filter(") : (reads_t){ 0 };
        check(g && own.n == 0 && own.own == 1, "leaves its place empty", "a table the module does not read");
    }
}

/** @brief Every stage of the engine with a filter in it, and what a stage has under the engine's own. */
static void check_stages(void) {
    for (int i = 0; openpete_mod_filter_stage(i); i++) {
        const char* const name = openpete_mod_filter_stage(i)->stock;
        struct openpete_mod_twin* const t = openpete_mods_stage_twin(name);
        const struct openpete_mod_form* const r = built(t, s_crisp);
        size_t n = 0;
        const uint32_t* const w = openpete_mods_form_words(r, STOCK, &n);
        check(t && w, "has a module", name);
        check(openpete_mods_form_outcome(r, PORTAL) == OPENPETE_FORM_PLAIN, "and no other profile", name);
        check(openpete_mods_stage_twin(name) == t, "and one head", name);
        check(w && openpete_mod_spv_has_name(w, n, "op_filter(", 10), "with the filter's text in it", name);
    }
    check(!openpete_mods_stage_twin("hud.frag.spv") && !openpete_mods_stage_twin(NULL), "has no head", "another stage");
    char part[40];
    snprintf(part, sizeof part, "flt-%.16s-", s_crisp->key);
    check(cache_files(part) == 26, "two files a stage lie with the filter's mod", "the engine's stages");
}

/** @brief A combined module of two materials, one with tables. */
static void check_chain(void) {
    openpete_mods_material_chain_sync();
    const int module = openpete_mods_material_chain_modules() - 1;
    openpete_mod_material_gpu_t g;
    if (module < 0 || !openpete_mods_material_chain_compile_claim(module)) { check(0, "there is one", "a combined module"); return; }
    openpete_mods_material_chain_compile(module);
    if (openpete_mods_material_chain_gpu(module, 0, &g) != 0) { check(0, "compiles", "a combined module"); return; }
    check(!openpete_mods_material_chain_alpha_kept(module, 0), "one member changes the alpha", "a combined module");
    const struct openpete_mod_form* const r = built(g.twin, s_crisp);
    for (int p = 0; p < PROFILES; p++) {
        size_t n = 0;
        const uint32_t* const w = openpete_mods_form_words(r, p, &n);
        check(w && !openpete_mods_form_alpha_kept(r, p), "has each profile in the general form", "a combined module");
        check(w && keeps_loops(w, n), "in loops, its members counted together", "a combined module");
    }
    check(form_files("chain-stock", s_crisp) == 2 && form_files("chain-terrain", s_crisp) == 2, "with files of its own", "a combined module");
}

/** @brief Compile-pool stand-in: build a claimed record. */
static int SDLCALL build_thread(void* f) {
    openpete_mods_form_build((struct openpete_mod_form*)f);
    return 0;
}

/** @brief Records of one head do not touch one another: A, B, A with B's build ending first, several at once, and a filter let go. */
static void check_order(void) {
    int h;
    size_t na, nb;
    put("order.frag", HEAD "vec4 op_material(vec4 base) { return vec4(base.grb, base.a); }\n");
    struct openpete_mod_twin* const t = material("order.frag", &h);
    struct openpete_mod_form* const a = openpete_mods_twin_form(t, s_crisp, "filters", s_mod_dir);
    struct openpete_mod_form* const b = openpete_mods_twin_form(t, s_sharp, "filters", s_mod_dir);
    check(a && b && a != b && openpete_mods_form_claim(a) && openpete_mods_form_claim(b), "are two records", "A and B");
    check(!openpete_mods_form_claim(a) && openpete_mods_form_outcome(a, STOCK) == OPENPETE_FORM_WAITS, "one is claimed once", "A");
    SDL_Thread* const tb = SDL_CreateThread(build_thread, "b", b);
    SDL_WaitThread(tb, NULL);
    check(openpete_mods_form_state(b) == OPENPETE_MOD_FORM_READY && openpete_mods_form_state(a) == OPENPETE_MOD_FORM_BUILDING,
          "B is done and A is not", "A and B");
    openpete_mods_form_build(a);
    check(openpete_mods_twin_form(t, s_crisp, "filters", s_mod_dir) == a, "the first is asked for again", "A");
    const uint32_t* const wa = openpete_mods_form_words(a, STOCK, &na);
    const uint32_t* const wb = openpete_mods_form_words(b, STOCK, &nb);
    check(wa && wb && openpete_mod_spv_has_name(wa, na, "op_flt_", 7) && (na != nb || memcmp(wa, wb, na * 4) != 0), "have a module each", "A and B");

    struct openpete_mod_form* at_once[2] = { openpete_mods_twin_form(t, s_soft, "filters", s_mod_dir), openpete_mods_twin_form(t, s_table[0], "filters", s_mod_dir) };
    SDL_Thread* th[2];
    for (int i = 0; i < 2; i++) { (void)openpete_mods_form_claim(at_once[i]); th[i] = SDL_CreateThread(build_thread, "f", at_once[i]); }
    for (int i = 0; i < 2; i++) { SDL_WaitThread(th[i], NULL); check(openpete_mods_form_outcome(at_once[i], ACTOR) == OPENPETE_FORM_MADE, "are both built", "two at once"); }

    uint32_t* const kept = (uint32_t*)malloc(na * 4 + 1);
    if (wa) memcpy(kept, wa, na * 4);
    const unsigned c = compiles();
    openpete_mods_forms_trim((const openpete_filter_t* const[]){ s_sharp }, 1);
    check(openpete_mods_form_state(a) == OPENPETE_MOD_FORM_NONE && openpete_mods_form_state(b) == OPENPETE_MOD_FORM_READY,
          "the one in use stays", "a filter let go");
    size_t n = 0;
    const uint32_t* const w = openpete_mods_form_words(built(t, s_crisp), STOCK, &n);
    check(w && n == na && memcmp(w, kept, n * 4) == 0 && compiles() == c, "comes back as it was, from its files", "a filter let go");
    free(kept);
}

/** @brief What is no module says whose fault it is, and an edit makes another pair. */
static void check_ends(void) {
    int h;
    static const char k_bad[] = FORM "{ at[0] = ivec2(0); w[0] = op_flt_nowhere(f); }\n";
    const openpete_filter_t* const bad = filter_of(k_bad, OPENPETE_FILTER_2X2, 1, OPENPETE_FILTER_TEXELS);
    static const struct { const char* name; int profile; } k_only[] = { { "OP_PROFILE_TERRAIN", GROUND }, { "OP_PROFILE_ACTOR", ACTOR }, { "OP_PROFILE_PORTAL", PORTAL } };
    struct openpete_mod_twin* shy = NULL;
    const struct openpete_mod_form* r = NULL;
    for (int i = 0; i < 3; i++) {
        char text[400], path[32];
        snprintf(text, sizeof text, HEAD "#if defined(OP_FILTER_FORM) && defined(%s)\n#error not with a filter\n#endif\n"
                 "vec4 op_material(vec4 base) { return base.bgra; }\n", k_only[i].name);
        snprintf(path, sizeof path, "shy%d.frag", i);
        put(path, text);
        shy = material(path, &h);
        r = built(shy, s_soft);
        for (int p = 0; p < PROFILES; p++)
            check(openpete_mods_form_outcome(r, p) == (p == k_only[i].profile ? OPENPETE_FORM_PAIR_REFUSED : OPENPETE_FORM_MADE),
                  "fails as a pair, in that profile alone", k_only[i].name);
    }
    openpete_mods_forms_trim(NULL, 0);
    check(openpete_mods_form_outcome(r, PORTAL) == OPENPETE_FORM_PAIR_REFUSED, "is not tried again", "a material that fails with a filter");
    r = built(openpete_mods_stage_twin("psx_scene.frag.spv"), bad);
    check(openpete_mods_form_outcome(r, STOCK) == OPENPETE_FORM_FILTER_REFUSED, "refuses the filter", "a stage of the engine that fails");
    r = built(shy, bad);
    check(openpete_mods_form_outcome(r, STOCK) == OPENPETE_FORM_PAIR_REFUSED, "never speaks of the filter", "a material, whatever fails");
    r = built(openpete_mods_stage_twin("psx_scene.frag.spv"), s_soft);
    check(openpete_mods_form_outcome(r, STOCK) == OPENPETE_FORM_MADE, "leaves the next one be", "a refused filter");

    put("edit.frag", HEAD "vec4 op_material(vec4 base) { return base.bgra * 0.5; }\n");
    struct openpete_mod_twin* t = material("edit.frag", &h);
    check(openpete_mods_form_outcome(built(t, s_soft), STOCK) == OPENPETE_FORM_MADE, "is built", "edit.frag");
    put("edit.frag", HEAD "vec4 op_material(vec4 base) { return base.gbra; }\n");
    check(openpete_mods_form_outcome(built(t, s_crisp), STOCK) == OPENPETE_FORM_PLAIN, "draws plain until it is registered", "an edited material");
    t = material("edit.frag", &h);
    check(openpete_mods_form_outcome(built(t, s_soft), STOCK) == OPENPETE_FORM_MADE && openpete_mods_form_alpha_kept(built(t, s_soft), STOCK),
          "is built anew", "an edited material");
    check(form_files("edit.frag", s_soft) == 2, "leaves no file of the text before", "an edited material");
    put("edit.frag", HEAD "vec4 op_material(vec4 base) { return base.bgra * 0.5; }\n");
}

/** @brief Hand back words that are no module, as a damaged cache file can hold (mod_form_job_t.compile). */
static int compile_broken(void* ud, const openpete_mod_glsl_input_t* in, const char* ending, uint32_t** words, size_t* n) {
    (void)ud; (void)in; (void)ending;
    *n = 8;
    *words = (uint32_t*)calloc(*n, sizeof **words);
    return *words ? MOD_FORM_CACHED : MOD_FORM_NO_MEMORY;
}

/** @brief Build a record from such words (a mod_twin_build_fn). */
static void build_broken(struct openpete_mod_form* f) {
    const openpete_mod_glsl_input_t in = { 0 };
    const mod_form_job_t j = { .form = f, .profile = STOCK, .in = &in, .compile = compile_broken, .what = "broken.frag", .log = "" };
    mod_form_make(&j);
}

/** @brief A malformed module beside a plain one with tables is the pair's failure, which no later claim tries again, and not a want of memory. */
static void check_broken(void) {
    int h;
    struct openpete_mod_twin* const t = material("table.frag", &h);
    const mod_twin_build_fn build = t->build;
    t->build = build_broken;
    openpete_mods_forms_trim(NULL, 0);
    const struct openpete_mod_form* const r = built(t, s_soft);
    t->build = build;
    check(openpete_mods_form_outcome(r, STOCK) == OPENPETE_FORM_PAIR_REFUSED && openpete_mods_form_state(r) == OPENPETE_MOD_FORM_READY,
          "fails as a pair and not for memory", "a malformed module");
}

/** @brief Return the key of the one filter that is still there (openpete_mod_shader_cache_sweep_filters). */
static const char* key_left(void* ud, int i) { return i == 0 ? ((const openpete_filter_t*)ud)->key : NULL; }

/* The marks against a filter and a material that stop the game together, as the
 * builds set them: how many, the last one, and the one that an earlier run
 * left, until the player lets it go. */
static int s_marks, s_let, s_row, s_mark_none;
static char s_mark[2][65], s_held[65];
int openpete_mod_filter_mark_pair_holds(const char* pair, const char* id) { return strcmp(id, "filters") == 0 && !s_let && strcmp(pair, s_held) == 0; }
int openpete_mod_filter_mark_pair(const char* filter, const char* pair) {
    if (s_mark_none) return 0;
    s_marks++;
    snprintf(s_mark[0], sizeof s_mark[0], "%s", filter);
    snprintf(s_mark[1], sizeof s_mark[1], "%s", pair);
    return 1;
}
void openpete_mod_filter_mark_pair_shown(const char* pair) { check(strcmp(pair, s_mark[1]) == 0, "is the one shown", "a mark"); }
void openpete_texture_filter_pair_held(const char* filter, const char* owner) { s_row += strcmp(filter, s_mark[0]) == 0 && owner[0]; }

/** @brief A material's modules with a mod's filter are marked by their hash before anybody can take them, and one that an earlier run left has none until the player lets it go. */
static void check_marked(void) {
    int h;
    size_t n;
    put("marked.frag", HEAD "vec4 op_material(vec4 base) { return base.brga; }\n");
    struct openpete_mod_twin* const t = material("marked.frag", &h);
    int before = s_marks;
    (void)built(t, NULL);
    check(s_marks == before, "is not marked", "the engine's filter");
    (void)built(openpete_mods_stage_twin("psx_scene.frag.spv"), s_soft);
    check(s_marks == before, "is not marked here", "a stage of the engine");
    struct openpete_mod_form* const r = built(t, s_soft);
    char key[65];
    snprintf(key, sizeof key, "%s", s_mark[1]);
    check(s_marks == before + 1 && strcmp(s_mark[0], s_soft->key) == 0 && strlen(key) == 64, "is marked once, by its filter and its modules", "a material");
    openpete_mods_form_shown(r);
    (void)built(t, s_crisp);
    check(strcmp(s_mark[1], key) != 0, "has another mark", "another filter");
    openpete_mods_forms_trim(NULL, 0);
    before = s_marks;
    (void)built(t, s_soft);
    check(s_marks == before + 1 && strcmp(s_mark[1], key) == 0, "has the same mark", "the same modules again");
    openpete_mods_forms_trim(NULL, 0);
    snprintf(s_held, sizeof s_held, "%s", key);
    before = s_marks;
    const int row = s_row;
    check(built(t, s_soft) == r && openpete_mods_form_state(r) == OPENPETE_MOD_FORM_HELD && !openpete_mods_form_claim(r), "is held, and not built again", "a pair that stopped the game");
    check(openpete_mods_form_outcome(r, 0) == OPENPETE_FORM_HELD && !openpete_mods_form_words(r, 0, &n) && s_marks == before && s_row == row + 1, "has no module and no new mark, and the row is told", "a held pair");
    s_let = 1;
    check(openpete_mods_form_state(r) == OPENPETE_MOD_FORM_NONE, "can be asked for", "a pair that the player lets go");
    (void)built(t, s_soft);
    check(openpete_mods_form_words(r, 0, &n) != NULL && s_marks == before + 1, "is built and marked", "a pair that the player lets go");
    s_let = 0;
    s_held[0] = '\0';
}

/** @brief Without memory for its mark a material has no module with the filter, and one that the driver refused in one profile keeps its modules for the others and is not built again when the filter is left and chosen again. */
static void check_mark_ends(void) {
    int h;
    size_t n;
    put("ends.frag", HEAD "vec4 op_material(vec4 base) { return base.gbra; }\n");
    struct openpete_mod_twin* const t = material("ends.frag", &h);
    s_mark_none = 1;
    struct openpete_mod_form* const r = built(t, s_soft);
    check(openpete_mods_form_state(r) == OPENPETE_MOD_FORM_NO_MEMORY && !openpete_mods_form_words(r, STOCK, &n), "has no module, as for any want of memory", "a pair that cannot be marked");
    s_mark_none = 0;
    const int before = s_marks;
    (void)built(t, s_soft);
    check(s_marks == before + 1 && openpete_mods_form_words(r, STOCK, &n) != NULL, "is marked at the next try", "a pair that could not be marked");
    const uint32_t* const words = openpete_mods_form_words(r, STOCK, &n);
    openpete_mods_form_refused(r, STOCK);
    check(openpete_mods_form_words(r, PORTAL, &n) != NULL, "keeps the modules of its other profiles", "a pair with one refused");
    openpete_mods_forms_trim(NULL, 0);
    check(openpete_mods_form_state(r) == OPENPETE_MOD_FORM_READY && !openpete_mods_form_claim(r), "asks for no build", "a refused pair chosen again");
    check(s_marks == before + 1 && openpete_mods_form_words(r, STOCK, &n) == words, "has the module that the driver knows", "a refused pair chosen again");
}

/** @brief The files of a filter go with it, in the names of a stage, a material and a combined module. */
static void check_sweep(void) {
    char dir[700], part[40];
    snprintf(dir, sizeof dir, "%s/.build/shaders", s_mod_dir);
    snprintf(part, sizeof part, "flt-%.16s", s_crisp->key);
    const int left = cache_files(part), all = cache_files("flt-"), files = cache_files("");
    const int stages = openpete_mod_shader_cache_sweep_filters(dir, key_left, s_crisp, 1);
    check(stages > 0 && cache_files("flt-") == all - stages && cache_files(".flt-") > cache_files(part), "the stages alone go", "filters that are gone");
    const int gone = stages + openpete_mod_shader_cache_sweep_filters(dir, key_left, s_crisp, 0);
    check(left > 40 && all > left && gone == all - left, "those of the others go", "filters that are gone");
    check(cache_files(part) == left && cache_files("") == files - gone, "and nothing else does", "filters that are gone");
    put(".build/shaders/flt-0123456789abcdef-own.frag.0123456789abcdef.spv", "x");
    put(".build/shaders/look.flt-0123456789abcdef.frag.0123456789abcdef.spv", "x");
    check(openpete_mod_shader_cache_sweep_filters(dir, key_left, s_crisp, 0) == 0 && cache_files("") == files - gone + 2, "stay", "an author's own modules, named like a filter's");
}

/** @brief Build a record with each allocation failing in turn: the answer is a module or want of memory, and the next claim builds it.
 *
 * @param t The head.
 * @param f The filter.
 * @param cold The cache's name of the one module, whose files are deleted ahead of each build, or NULL to build from the files.
 * @param of What it is. */
static void check_starved(struct openpete_mod_twin* t, const openpete_filter_t* f, const char* cold, const char* of) {
    char dir[700];
    snprintf(dir, sizeof dir, "%s/.build/shaders", s_mod_dir);
    int told = 0;
    struct openpete_mod_form* const r = openpete_mods_twin_form(t, f, "filters", s_mod_dir);
    for (int k = 0; k < 400; k++) {
        openpete_mods_forms_trim(NULL, 0);
        if (cold) openpete_mod_shader_cache_forget(dir, cold);
        if (!openpete_mods_form_claim(r)) { check(0, "can be claimed", of); return; }
        s_starved = 0;
        s_starve = k;
        openpete_mods_form_build(r);
        s_starve = -1;
        const int made = openpete_mods_form_outcome(r, STOCK), state = openpete_mods_form_state(r);
        if (made != OPENPETE_FORM_MADE && made != OPENPETE_FORM_NO_MEMORY) { printf("allocation %d: outcome %d\n", k, made); check(0, "speaks of memory alone", of); }
        told += state == OPENPETE_MOD_FORM_NO_MEMORY;
        if (state == OPENPETE_MOD_FORM_NO_MEMORY && !cold) check(openpete_mods_form_outcome(built(t, f), STOCK) == OPENPETE_FORM_MADE, "is built at the next claim", of);
        if (!s_starved) { check(told > 0, "ran out of memory somewhere", of); return; }
    }
    check(0, "ends", of);
}

/** @brief Memory running out over a material with tables and over a stage of the engine, their files there. */
static void check_memory(void) {
    int h;
    put("little.frag", HEAD "vec4 op_material(vec4 base) { return base.bgra * 0.5; }\n");
    struct openpete_mod_twin* const t = material("little.frag", &h);
    struct openpete_mod_twin* const st = openpete_mods_stage_twin("shadow_decal_tex.frag.spv");
    struct openpete_mod_twin* const tables = material("table.frag", &h);
    (void)built(tables, s_soft);
    check_starved(tables, s_soft, NULL, "a material with tables");
    (void)built(t, s_soft);
    (void)built(st, s_soft);
    check_starved(t, s_soft, NULL, "a material");
    check_starved(st, s_soft, NULL, "a stage of the engine");
    char cold[80];
    snprintf(cold, sizeof cold, "flt-%.16s-shadow_decal_tex", s_soft->key);
    check_starved(st, s_soft, cold, "a stage of the engine, compiled");
    s_starve = 0;
    struct openpete_mod_form* const none = openpete_mods_twin_form(t, s_sharp, "filters", s_mod_dir);
    s_starve = -1;
    check(openpete_mods_form_outcome(none, STOCK) == OPENPETE_FORM_NO_MEMORY && !openpete_mods_form_claim(none), "says so", "a record without memory");
    check(openpete_mods_twin_form(t, s_sharp, "filters", s_mod_dir) != none, "and is one the next time", "a record without memory");
}

/** @brief Filters given on the command line: every stage of the engine, and a material of each kind.
 * @param arg `<file>:<footprint>:<picks>:<sees>:<turned>:<hold>`. */
static void check_given(char* arg) {
    int v[4], h;
    float hold;
    char* const colon = strchr(arg, ':');
    if (!colon || sscanf(colon, ":%d:%d:%d:%d:%f", &v[0], &v[1], &v[2], &v[3], &hold) != 5) { check(0, "is no filter", arg); return; }
    *colon = '\0';
    openpete_filter_t* const f = filter_file(arg, v[0], v[1], v[2]);
    f->turned = v[3];
    f->hold = hold;
    static const char* const k_mat[] = { "keep.frag", "fade.frag", "table.frag", "heavy.frag" };
    for (int i = 0; i < 4; i++) {
        struct openpete_mod_twin* const t = material(k_mat[i], &h);
        const int kept = i != 1;
        check_record(t, f, kept, mod_form_loops(f, kept, i == 3 ? 20000 : 20), k_mat[i]);
    }
    for (int i = 0; openpete_mod_filter_stage(i); i++)
        check(openpete_mods_form_outcome(built(openpete_mods_stage_twin(openpete_mod_filter_stage(i)->stock), f), STOCK) == OPENPETE_FORM_MADE, "is built", openpete_mod_filter_stage(i)->stock);
    *colon = ':';
}

/** @brief Make the filters of the checks.
 * @param data The folder with the loader's test files. */
static void filters(const char* data) {
    static char text[4][4096];
    static const struct { const char* type; int seed; } k_table[3] = { { "vec4", 11 }, { "uvec4", 7 }, { "vec4", 7 } };
    char path[600], t[3000];
    snprintf(path, sizeof path, "%s/page-soft.glsl", data);
    s_soft = filter_file(path, OPENPETE_FILTER_2X2, 4, OPENPETE_FILTER_NOTHING);
    snprintf(path, sizeof path, "%s/crisp.glsl", data);
    s_crisp = filter_file(path, OPENPETE_FILTER_5X5, 4, OPENPETE_FILTER_TEXELS);
    snprintf(path, sizeof path, "%s/storybook-sharp.glsl", data);
    s_sharp = filter_file(path, OPENPETE_FILTER_4X4, 12, OPENPETE_FILTER_TEXELS);
    for (int i = 0; i < 3; i++) {
        table(k_table[i].type, k_table[i].seed, "op_flt_t", t, sizeof t);
        snprintf(text[i], sizeof text[i], "%s%s", t, FORM ONE_PICK);
    }
    snprintf(text[3], sizeof text[3], "%s", FORM "{ at[0] = ivec2(0); w[0] = 1.0; }\n");
    for (int i = 0; i < 4; i++) s_table[i] = filter_of(text[i], OPENPETE_FILTER_2X2, 1, OPENPETE_FILTER_TEXELS);
}

/** @brief Run the checks, then again in a process of its own that has the files, and remove them.
 * @param argc The argument count.
 * @param argv The SDK, the filters' folder, more filters; "-again", its directory first, for the second process.
 * @return 0 when each passes. */
/** @brief Compile-pool stand-in: compile a claimed combined module. */
static int SDLCALL chain_thread(void* module) {
    openpete_mods_material_chain_compile((int)(intptr_t)module);
    return 0;
}

/** @brief A combined module compiles on the pool while a sync makes the next one: ThreadSanitizer judges it.
 * @param sdk The SDK's directory.
 * @return The exit code. */
static int race(const char* sdk) {
    s_sdk_dir = sdk;
    snprintf(s_mod_dir, sizeof s_mod_dir, "%s", "/tmp/mod_form.XXXXXX");
    if (!mkdtemp(s_mod_dir)) { perror("mkdtemp"); return 1; }
    openpete_mods_shader_note_sim_thread();
    int h;
    put("one.frag", HEAD "vec4 op_material(vec4 base) { return vec4(base.grb, base.a); }\n");
    put("two.frag", HEAD "vec4 op_material(vec4 base) { return vec4(base.bgr, base.a); }\n");
    (void)material("one.frag", &h);
    openpete_mods_material_chain_sync();
    check(openpete_mods_material_chain_compile_claim(0), "is claimed", "the first combined module");
    SDL_Thread* const t = SDL_CreateThread(chain_thread, "compile", (void*)(intptr_t)0);
    (void)material("two.frag", &h);
    openpete_mods_material_chain_sync();
    SDL_WaitThread(t, NULL);
    check(openpete_mods_material_chain_modules() == 2, "is made meanwhile", "the second combined module");
    check(openpete_mods_material_chain_compile_state(0) == 1, "compiles", "the first combined module");
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf -- '%s'", s_mod_dir);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", s_mod_dir);
    printf("mod_form_test -race: %d checks, %d failed: %s\n", s_checks, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && strcmp(argv[1], "-race") == 0) return race(argv[2]);
    s_again = argc > 1 && strcmp(argv[1], "-again") == 0;
    const int a = s_again ? 3 : 1;
    if (argc < a + 2) { fprintf(stderr, "usage: %s <sdk-dir> <filter-dir> [<filter>]...\n", argv[0]); return 2; }
    s_sdk_dir = argv[a];
    snprintf(s_mod_dir, sizeof s_mod_dir, "%s", s_again ? argv[2] : "/tmp/mod_form.XXXXXX");
    if (!s_again && !mkdtemp(s_mod_dir)) { perror("mkdtemp"); return 1; }
    openpete_mods_shader_note_sim_thread();
    filters(argv[a + 1]);
    check_forms();
    check_tables();
    check_stages();
    check_chain();
    for (int i = a + 2; i < argc; i++) check_given(argv[i]);
    const unsigned first = compiles();
    if (s_again) {
        if (first) printf("FAIL: the second start compiled %u module(s)\n", first);
        return s_failed != 0 || first != 0;
    }
    check(first > 60, "compiled its modules", "the first start");
    char* again[32] = { argv[0], (char*)(uintptr_t)"-again", s_mod_dir };
    for (int i = 1; i < argc && i < 28; i++) again[i + 2] = argv[i];
    const pid_t pid = fork();
    if (pid == 0) { execv(argv[0], again); _exit(127); }
    int status = 1;
    check(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "compiles nothing", "a second start");
    check_marked();
    check_mark_ends();
    check_order();
    check_ends();
    check_broken();
    check_sweep();
    check_memory();
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf -- '%s'", s_mod_dir);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", s_mod_dir);
    printf("mod_form_test: %d checks, %u modules compiled, %d failed: %s\n", s_checks, compiles(), s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
