/* tests/unit/mod_filter_state_test.c - what each channel is drawn with, over
 * the steps a mod goes through: read, armed, switched off and on, reloaded
 * and gone (core/mods/mod_filter_state.c, mod_filter_store.c and
 * mod_filter_pick.c). A made-up loader holds the mods; their manifests are
 * texts and their filters files in a folder of the test's own. A table is
 * compared as one line: for each channel the footprint and the picks of its
 * filter, which every filter here has its own of, or a dash for the nearest
 * texel. */
#include "mod_filter_state.h"

#include "mod_filter_mark.h"
#include "mod_glsl.h"
#include "mod_filter_store.h"
#include "openpete_crash.h"
#include "openpete_mod_api.h"
#include "openpete_native_render.h"
#include "openpete_paths.h"
#include "../../third_party/tomlc99/toml.h"

#include <SDL3/SDL.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif

static int s_failed, s_checked;
#define CHECK(c, ...) \
    do { \
        s_checked++; \
        if (!(c)) { \
            s_failed++; \
            fprintf(stderr, "FAIL line %d: ", __LINE__); \
            fprintf(stderr, __VA_ARGS__); \
            fputc('\n', stderr); \
        } \
    } while (0)

/* ---- the engine's side ---- */

static char s_dir[1024];
static int  s_native, s_native_calls;
void openpete_native_set_texture_filter(int bilinear) { s_native = bilinear; s_native_calls++; }
int  openpete_native_get_texture_filter(void) { return s_native; }
/* Results are kept on the disk (mod_filter_result.h) in the cases about them alone, so that the others check their files. */
static int s_keep;
static const char* s_checker = "a checker";
const char* openpete_mod_filter_checker(void) { return s_checker; }
void openpete_mods_shader_cache_path(const char* dir, const char* path, const char* suffix, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s%s%s", dir, s_keep || strcmp(suffix, ".log") == 0 ? "" : "nowhere/", path, suffix);
}
/* The breadcrumbs the checks of the files left, those naming no file, and those still up. */
static atomic_int s_crumbs, s_crumbs_blank, s_crumbs_up;
/** @brief Count a breadcrumb.
 *
 * @param text The line. */
void openpete_crash_crumb_set(const char* text) {
    static const char k_head[] = "compiling mod texture filter ";
    atomic_fetch_add(&s_crumbs, 1);
    atomic_fetch_add(&s_crumbs_up, 1);
    if (strncmp(text, k_head, sizeof k_head - 1) != 0 || !strchr(text + sizeof k_head - 1, '/')) atomic_fetch_add(&s_crumbs_blank, 1);
}
/** @brief Count a breadcrumb's end. */
void openpete_crash_crumb_clear(void) { atomic_fetch_sub(&s_crumbs_up, 1); }

/** @brief Send stderr to a file, or with 0 back to where it went, and return how many of the file's lines hold a text.
 *
 * @param on Whether the file is to take it. */
static int log_lines(int on, const char* text) {
    static int back = -1;
    char path[1400], line[1200];
    snprintf(path, sizeof path, "%s/log.txt", s_dir);
    fflush(stderr);
    if (on) {
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        back = dup(2);
        if (fd < 0 || back < 0 || dup2(fd, 2) < 0) { perror(path); exit(1); }
        close(fd);
        return 0;
    }
    dup2(back, 2);
    close(back);
    int n = 0;
    FILE* f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) n += strstr(line, text) != NULL;
    if (f) fclose(f);
    return n;
}

/* ---- the made-up loader ---- */

enum { A, B, MODS };
static struct { const char* id; int there, enabled; openpete_mod_filter_own_t own; } s_mod[MODS] = { { "one", 0, 0, { 0 } }, { "two", 0, 0, { 0 } } };

/** @brief Return the slot of the i-th mod that is there. */
static int slot(int i) {
    int m = 0;
    for (; m < MODS; m++)
        if (s_mod[m].there && i-- == 0) break;
    return m;
}
/** @brief Count the mods. */
static int count(void) { return s_mod[A].there + s_mod[B].there; }
/** @brief Name one mod. */
static openpete_mod_filter_mod_t at(int i) {
    const int m = slot(i);
    return (openpete_mod_filter_mod_t){ &s_mod[m], s_mod[m].id, s_mod[m].enabled, &s_mod[m].own };
}
static const openpete_mod_filter_loader_t k_loader = { count, at };

/** @brief Write a file of a mod. */
static void put(int m, const char* name, const char* text) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", s_dir, s_mod[m].id);
    SDL_CreateDirectory(path);
    snprintf(path, sizeof path, "%s/%s/%s", s_dir, s_mod[m].id, name);
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

/** @brief Read a small file of a mod.
 * @return The text, or "" for a file that is not there. */
static const char* get(int m, const char* name) {
    static char text[1024];
    char path[1400];
    snprintf(path, sizeof path, "%s/%s/%s", s_dir, s_mod[m].id, name);
    FILE* f = fopen(path, "rb");
    const size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = '\0';
    if (f) fclose(f);
    return text;
}

/** @brief Read a mod's manifest, as the loader does ahead of its rows. */
static void read_manifest(int m, const char* manifest) {
    char err[200], *copy = strdup(manifest);
    toml_table_t* root = toml_parse(copy, err, sizeof err);
    if (!root) { fprintf(stderr, "the test's manifest: %s\n", err); exit(1); }
    openpete_mods_filters_read(&s_mod[m].own, root, s_mod[m].id, s_mod[m].id, "mod.toml");
    toml_free(root);
    free(copy);
}

/** @brief Register a mod's rows. */
static void arm(int m) {
    char dir[1200];
    snprintf(dir, sizeof dir, "%s/%s", s_dir, s_mod[m].id);
    openpete_mods_filters_arm(&s_mod[m].own, s_mod[m].id, dir);
}

/** @brief Load a mod that is switched on, or reload it. */
static void load(int m, const char* manifest) {
    if (s_mod[m].there) openpete_mods_filters_strip(&s_mod[m].own);
    openpete_mods_filters_free(&s_mod[m].own);
    s_mod[m].there = s_mod[m].enabled = 1;
    read_manifest(m, manifest);
    arm(m);
}

/** @brief Switch a mod on or off. */
static void enable(int m, int on) {
    s_mod[m].enabled = on;
    openpete_texture_filter_touch();
}

/** @brief End a tick and return the table as a line: terrain, player, moby, flame, particle, shadow, tracer. */
static const char* tick(openpete_texture_filter_table_t* t) {
    static const int k_order[] = { OP_CHAN_TERRAIN, OP_CHAN_PLAYER, OP_CHAN_MOBY, OP_CHAN_FLAME, OP_CHAN_PARTICLE, OP_CHAN_SHADOW, OP_CHAN_TRACER };
    static char line[200];
    openpete_mods_filters_sync(&k_loader);
    openpete_texture_filter_table(t);
    size_t n = (size_t)snprintf(line, sizeof line, "%s", t->by_mod ? "" : "built-in");
    for (int i = 0; t->by_mod && i < 7; i++) {
        const int f = t->channel[k_order[i]];
        if (f < 0) n += (size_t)snprintf(line + n, sizeof line - n, "%s-", i ? " " : "");
        else n += (size_t)snprintf(line + n, sizeof line - n, "%s%d.%d", i ? " " : "", t->filter[f]->footprint, t->filter[f]->picks);
    }
    return line;
}
#define TICK(want) \
    do { \
        const char* line = tick(&t); \
        CHECK(strcmp(line, want) == 0, "the table is \"%s\", want \"%s\"", line, want); \
    } while (0)

/* ---- the mods ---- */

#define FILTER(name, file, foot, picks, sees) "[[filter]]\nname = '" name "'\nshader = '" file "'\nfootprint = '" foot "'\npicks = " picks "\nsees = '" sees "'\n"
#define SOFT  FILTER("soft", "soft.glsl", "2x2", "4", "nothing")
#define EDGE  FILTER("edge", "edge.glsl", "5x5", "1", "texels")
#define WIDE  FILTER("wide", "wide.glsl", "4x4", "2", "texels")
#define TABLE "[texture_filter]\n[texture_filter.channels]\n"
#define SOFT_TEXT(a) "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    at[0] = ivec2(" a ", 0);\n    w[0] = f.x;\n}\n"
#define TEXELS_TEXT "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = t[0].on ? 1.0 : 0.5;\n}\n"

/** @brief Write the files that every mod here has. */
static void files(int m) {
    put(m, "soft.glsl", m == A ? SOFT_TEXT("0") : SOFT_TEXT("1"));
    put(m, "edge.glsl", TEXELS_TEXT);
    put(m, "wide.glsl", TEXELS_TEXT);
}

/** @brief A built-in, then two mods in turn: each decides every channel alone, and nothing of what was before stays. */
static void one_source(void) {
    openpete_texture_filter_table_t t;
    TICK("built-in");
    CHECK(openpete_texture_filter_choose("bilinear") == 0 && s_native == 1, "bilinear goes to the renderer at once");
    load(A, SOFT TABLE "terrain = 'soft'\n");
    load(B, EDGE TABLE "terrain = 'edge'\n");
    TICK("built-in");
    CHECK(openpete_texture_filter_choose("mod:one") == 0 && s_native == 1, "the old filter stands until the tick ends");
    TICK("0.4 - - - - - -");
    CHECK(s_native == 0, "a mod leaves no bilinear filter in force");
    CHECK(t.mod == &s_mod[A] && t.filters == 1 && t.widest == OPENPETE_FILTER_2X2, "one's own table");
    CHECK(t.filter[0]->sees == OPENPETE_FILTER_NOTHING && strstr(t.filter[0]->text, "op_filter(") && t.filter[0]->len == strlen(t.filter[0]->text) && strlen(t.filter[0]->key) == 64, "the filter is ready");
    CHECK(openpete_texture_filter_choose("mod:two") == 0, "two");
    TICK("2.1 - - - - - -");
    CHECK(t.mod == &s_mod[B] && t.widest == OPENPETE_FILTER_5X5, "two's own table");
    CHECK(openpete_texture_filter_choose("nearest") == 0, "nearest");
    TICK("built-in");
    char now[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    CHECK(openpete_texture_filter_choose("trilinear") == -1 && openpete_texture_filter_choose("mod:") == -1 && openpete_texture_filter_choose("mod:a/b") == -1 &&
          openpete_texture_filter_choose("one") == -1 && openpete_texture_filter_choose(NULL) == -1 && openpete_texture_filter_choose("mod:0123456789012345678901234567890123456789012345678901234567890123") == -1, "texts that are no choice");
    openpete_texture_filter_chosen(now, sizeof now);
    CHECK(strcmp(now, "nearest") == 0, "a refused text changes nothing, it is \"%s\"", now);
    CHECK(openpete_texture_filter_choose("mod:012345678901234567890123456789012345678901234567890123456789012") == 0, "the longest id");
    openpete_texture_filter_chosen(now, sizeof now);
    CHECK(strlen(now) == 67, "the longest id is kept whole: %s", now);
}

/** @brief any, none and several filters; the table lists what is in use, once each. */
static void channels(void) {
    openpete_texture_filter_table_t t;
    load(A, SOFT EDGE WIDE TABLE "any = 'soft'\nplayer = 'none'\nmoby = 'wide'\ntracer = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:one");
    TICK("0.4 - 1.2 0.4 0.4 0.4 0.4");
    CHECK(t.filters == 2 && t.widest == OPENPETE_FILTER_4X4, "edge is declared and not in use: %d filters, widest %d", t.filters, t.widest);
    CHECK(t.channel[OP_CHAN_SKY] == -1 && t.channel[OP_CHAN_PORTAL] == -1 && t.channel[0] == -1, "a channel that takes no filter");
    load(A, TABLE);
    TICK("- - - - - - -");
    CHECK(t.mod == &s_mod[A] && t.filters == 0 && t.widest == -1, "a table that names nothing is a choice all the same");
}

/** @brief A table changes once a tick, whatever happened in it, and not when nothing did. */
static void once_a_tick(void) {
    openpete_texture_filter_table_t t;
    load(A, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:one");
    TICK("0.4 - - - - - -");
    const uint32_t was = t.serial;
    CHECK(openpete_texture_filter_serial() == was, "the serial alone");
    TICK("0.4 - - - - - -");
    CHECK(t.serial == was, "nothing happened");
    enable(A, 0);
    enable(A, 1);
    (void)openpete_texture_filter_choose("mod:two");
    (void)openpete_texture_filter_choose("mod:one");
    TICK("0.4 - - - - - -");
    CHECK(t.serial == was, "what was undone within the tick is no change");
    load(A, SOFT EDGE TABLE "terrain = 'edge'\n");
    enable(B, 0);
    TICK("2.1 - - - - - -");
    CHECK(t.serial == was + 1, "one change, %u after %u", t.serial, was);
    enable(B, 1);
}

/** @brief One name in two mods is two filters, an edited file is another one, and an unchanged one is the same over a reload. */
static void by_content(void) {
    openpete_texture_filter_table_t t;
    static const char k_soft[] = SOFT TABLE "terrain = 'soft'\n";
    load(A, k_soft);
    load(B, k_soft);
    const unsigned checks = openpete_mod_filter_checks();
    (void)openpete_texture_filter_choose("mod:one");
    TICK("0.4 - - - - - -");
    const openpete_filter_t* one = t.filter[0];
    const uint32_t loaded = t.load, serial = t.serial;
    (void)openpete_texture_filter_choose("mod:two");
    TICK("0.4 - - - - - -");
    CHECK(t.filter[0] != one && strcmp(t.filter[0]->key, one->key) != 0, "two's soft is one's");
    (void)openpete_texture_filter_choose("mod:one");
    load(A, k_soft);
    TICK("0.4 - - - - - -");
    CHECK(t.filter[0] == one && t.load != loaded && t.serial > serial, "a reload of an unchanged file: the filter stays, the load is another");
    CHECK(openpete_mod_filter_checks() == checks, "an unchanged file was checked again");
    put(A, "soft.glsl", SOFT_TEXT("0") "// a remark\n");
    load(A, k_soft);
    TICK("0.4 - - - - - -");
    CHECK(t.filter[0] == one && openpete_mod_filter_checks() == checks + 1, "a remark makes no other filter");
    put(A, "soft.glsl", SOFT_TEXT("1 - 1"));
    load(A, k_soft);
    TICK("0.4 - - - - - -");
    CHECK(t.filter[0] != one, "an edited file draws the old filter");
    load(A, "[[filter]]\nname = 'soft'\nshader = 'soft.glsl'\nfootprint = '2x2'\npicks = 4\nsees = 'nothing'\nsum = 'light'\n" TABLE "terrain = 'soft'\n");
    const openpete_filter_t* plain = t.filter[0];
    TICK("0.4 - - - - - -");
    CHECK(t.filter[0] != plain && t.filter[0]->light == 1, "another sum is another filter");
    files(A);
}

/** @brief The choice outlives its mod: switched off, gone, of another game, with a mistake in a file or the manifest, and back. */
static void kept(void) {
    openpete_texture_filter_table_t t;
    static const char k_edge[] = EDGE SOFT TABLE "moby = 'edge'\n";
    char now[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    load(A, k_edge);
    (void)openpete_texture_filter_choose("mod:one");
    TICK("- - 2.1 - - - -");
    enable(A, 0);
    TICK("- - - - - - -");
    CHECK(t.mod == NULL && strcmp(t.id, "one") == 0, "switched off");
    enable(A, 1);
    TICK("- - 2.1 - - - -");
    s_mod[A].there = 0;
    openpete_texture_filter_touch();
    TICK("- - - - - - -");
    s_mod[A].there = 1;
    openpete_texture_filter_touch();
    TICK("- - 2.1 - - - -");
    put(A, "soft.glsl", "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = fwidth(f.x);\n}\n");
    load(A, k_edge);
    TICK("- - - - - - -");
    CHECK(strncmp(get(A, "soft.glsl.log"), "soft.glsl:3: ", 13) == 0 && strstr(get(A, "soft.glsl.log"), "fwidth"), "the log of a filter in no channel: %s", get(A, "soft.glsl.log"));
    load(A, SOFT EDGE TABLE "moby = 'edge'\n");
    TICK("- - - - - - -");
    files(A);
    load(A, k_edge);
    TICK("- - 2.1 - - - -");
    CHECK(get(A, "soft.glsl.log")[0] == '\0', "the log of a file that is right now");
    load(A, FILTER("soft", "gone.glsl", "2x2", "4", "nothing") TABLE "moby = 'soft'\n");
    TICK("- - - - - - -");
    CHECK(strstr(get(A, "gone.glsl.log"), "not there"), "a file that is not there: %s", get(A, "gone.glsl.log"));
    load(A, SOFT TABLE "moby = 'edge'\n");
    TICK("- - - - - - -");
    load(A, k_edge);
    openpete_mods_filters_strip(&s_mod[A].own);
    TICK("- - - - - - -");
    arm(A);
    TICK("- - 2.1 - - - -");
    openpete_texture_filter_chosen(now, sizeof now);
    CHECK(strcmp(now, "mod:one") == 0, "the choice is kept, it is \"%s\"", now);
}

/** @brief How each choice stands, by itself. */
static void states(void) {
    openpete_texture_filter_table_t t;
    openpete_mod_filters_t manifest = { .n = 0 };
    openpete_mod_filter_choice_clear(&manifest.choice);
    openpete_mod_filter_source_mod_t m = { .mod = &t, .id = "x", .enabled = 1, .manifest = &manifest };
    CHECK(openpete_mod_filter_pick(&m, 1, "x", OPENPETE_MOD_FILTER_OTHER_GAME, &t) == OPENPETE_MOD_FILTER_DRAWN, "drawn");
    CHECK(openpete_mod_filter_pick(&m, 1, "X", OPENPETE_MOD_FILTER_OTHER_GAME, &t) == OPENPETE_MOD_FILTER_OTHER_GAME, "what the loader says of one that is not loaded");
    m.refused = 1;
    CHECK(openpete_mod_filter_pick(&m, 1, "x", OPENPETE_MOD_FILTER_OTHER_GAME, &t) == OPENPETE_MOD_FILTER_SHADER_ERROR, "shader error");
    m.manifest = NULL;
    CHECK(openpete_mod_filter_pick(&m, 1, "x", OPENPETE_MOD_FILTER_OTHER_GAME, &t) == OPENPETE_MOD_FILTER_NO_FILTER, "no filter");
    static const char* const k_why[] = { "no [texture_filter]", "was refused", "did not finish" };
    for (int i = 0; i < 3; i++) {
        char text[400];
        m.none = (openpete_mod_filter_none_t)i;
        openpete_mod_filter_table_text(&t, OPENPETE_MOD_FILTER_NO_FILTER, &m, text, sizeof text);
        CHECK(strstr(text, ", NO FILTER (") && strstr(text, k_why[i]), "the log's reason: %s", text);
    }
    m.enabled = 0;
    CHECK(openpete_mod_filter_pick(&m, 1, "x", OPENPETE_MOD_FILTER_OTHER_GAME, &t) == OPENPETE_MOD_FILTER_SWITCHED_OFF, "switched off");
}

/** @brief Every part of a table that a reader can see makes it another one. */
static void differs(void) {
    static openpete_filter_t f[2];
    openpete_texture_filter_table_t a, b[7];
    memset(&a, 0, sizeof a);
    a.by_mod = 1;
    a.filters = 1;
    a.filter[0] = &f[0];
    for (int i = 0; i < 7; i++) b[i] = a;
    CHECK(openpete_mod_filter_table_same(&a, &b[0]), "a copy is the same");
    b[0].by_mod = 0;
    b[1].mod = &b[1];
    b[2].load = 1;
    b[3].id[0] = 'x';
    b[4].channel[2] = 1;
    b[5].filter[0] = &f[1];
    b[6].widest = 2;
    for (int i = 0; i < 7; i++) CHECK(!openpete_mod_filter_table_same(&a, &b[i]), "difference %d is not seen", i);
}

/** @brief A block's keys are part of a filter: over one file each of them that is another gives another filter. */
static void keys(void) {
#define KEYS FILTER("k", "edge.glsl", "2x2", "4", "texels")
    static const char* const k_rows[] = { FILTER("k", "edge.glsl", "2x2", "5", "texels"), FILTER("k", "edge.glsl", "2x2", "4", "texels"), KEYS "hold = 0.5\n", KEYS "hold = 0.25\n", KEYS "sum = 'light'\n",
                                         FILTER("k", "edge.glsl", "4x4", "4", "texels"), FILTER("k", "edge.glsl", "5x5", "4", "texels"), FILTER("k", "edge.glsl", "5x5", "4", "texels") "turned = true\n" };
    enum { ROWS = sizeof k_rows / sizeof *k_rows };
    const openpete_filter_t* f[ROWS];
    openpete_texture_filter_table_t t;
    (void)openpete_texture_filter_choose("mod:one");
    for (int i = 0; i < ROWS; i++) {
        char manifest[400];
        snprintf(manifest, sizeof manifest, "%s%s", k_rows[i], TABLE "terrain = 'k'\n");
        load(A, manifest);
        (void)tick(&t);
        f[i] = t.filters ? t.filter[0] : NULL;
        CHECK(f[i] != NULL, "row %d is not drawn", i);
        for (int k = 0; k < i; k++) CHECK(f[i] != f[k], "rows %d and %d share a filter", i, k);
    }
    /* The file fits one way of `sees` alone, whichever is asked for first. */
    load(A, FILTER("k", "edge.glsl", "2x2", "4", "nothing") TABLE "terrain = 'k'\n");
    (void)tick(&t);
    CHECK(t.filters == 0, "a file for texels is drawn without them");
}

/** @brief Two blocks over one file, one refused and one not, in either order: the refusal stays in the file's log until a load without one. */
static void one_log(void) {
#define NARROW FILTER("narrow", "three.glsl", "2x2", "2", "nothing")
#define THREE  FILTER("three", "three.glsl", "2x2", "3", "nothing")
    static const char* const k_both[] = { NARROW THREE TABLE "terrain = 'three'\n", THREE NARROW TABLE "terrain = 'three'\n" };
    put(A, "three.glsl", "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[2] = f.x;\n}\n");
    for (int i = 0; i < 2; i++) {
        load(A, k_both[i]);
        load(A, k_both[i]);
        const char* log = get(A, "three.glsl.log");
        CHECK(strncmp(log, "three.glsl:3: ", 14) == 0 && strchr(log, '\n') == strrchr(log, '\n'), "order %d: the log is \"%s\"", i, log);
    }
    load(A, NARROW FILTER("one", "three.glsl", "2x2", "1", "nothing") TABLE "terrain = 'narrow'\n");
    const char* log = get(A, "three.glsl.log");
    CHECK(strstr(log, "picks = 2") && strstr(log, "picks = 1"), "two refusals: the log is \"%s\"", log);
    load(A, THREE TABLE "terrain = 'three'\n");
    CHECK(!get(A, "three.glsl.log")[0], "the log of an earlier load stays");
}

/** @brief What an accepted file may not mean is one line of the log at each load: a loop that the budget may cut short, with its line and its turns, and a place past an array; a loop that is known to end is none. */
static void one_note(void) {
#define LOOP FILTER("loop", "loop.glsl", "2x2", "1", "nothing")
    static const struct { const char *loop, *says; int want; } k[] = {
        { "while (w[0] < f.x) w[0] += 0.1;", "one/loop.glsl:3: nothing in the file shows that this loop ends, so the engine cuts it after ", 2 },
        { "for (int i = 0; i < 3; i++) w[0] += 0.1;", "loop.glsl", 0 },
        /* a refusal is all there is to say of its file */
        { "for (float y = 0.0; y < f.x; y += 0.1) for (int i = 0; i < 9000; i++) w[0] += 0.1;", "so the engine cuts it", 0 },
        { "vec2 none = vec2(0.0); if (none.x < f.x) for (int i = 0; i < 3; i++) w[i] = f.y;", "one/loop.glsl:3: place 1 of an array that has 1: when no condition keeps this line from it, the engine takes place 0 instead", 2 },
        { "w[0] = f.x; }\nfloat unused(float x) { if (x > 0.5) return 1.0;", "one/loop.glsl", 0 } };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        char text[300];
        snprintf(text, sizeof text, "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    %s\n}\n", k[i].loop);
        put(A, "loop.glsl", text);
        (void)log_lines(1, NULL);
        load(A, LOOP TABLE "terrain = 'loop'\n");
        load(A, LOOP TABLE "terrain = 'loop'\n");
        const int n = log_lines(0, k[i].says);
        CHECK(n == k[i].want, "%s: %d lines", k[i].loop, n);
    }
}

/** @brief A manifest with filters that asks for an engine from before them, or for none, gets a line of the log; one without filters does not. */
static void old_api(void) {
    static const struct { const char* manifest; int want; } k[] = {
        { "[mod]\napi = 13\n" SOFT TABLE "terrain = 'soft'\n", 1 }, { "[mod]\n" SOFT TABLE "terrain = 'soft'\n", 1 },
        { "[mod]\napi = 14\n" SOFT TABLE "terrain = 'soft'\n", 0 }, { "[mod]\napi = 15\n" SOFT TABLE "terrain = 'soft'\n", 0 }, { "[mod]\napi = 13\n", 0 },
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        (void)log_lines(1, NULL);
        load(A, k[i].manifest);
        const int n = log_lines(0, "mod.toml: texture filters came with api 14: write api = 14");
        CHECK(n == k[i].want, "manifest %zu: %d lines", i, n);
    }
}

/* What the threads of racing() share. */
static SDL_AtomicInt s_stop, s_seen;

/** @brief Take tables and read all that they and the one before point to, as the renderer does, until the loader stops. */
static int SDLCALL race_draw(void* arg) {
    openpete_texture_filter_table_t t[2];
    unsigned last = 0, read = 0;
    memset(t, 0, sizeof t);
    while (!SDL_GetAtomicInt(&s_stop)) {
        if (openpete_texture_filter_serial() != t[last].serial) {
            last ^= 1u;
            openpete_texture_filter_table(&t[last]);
            openpete_texture_filter_drawing(&t[last]);
            (void)SDL_AddAtomicInt(&s_seen, 1);
        }
        for (int k = 0; k < OPENPETE_MOD_FILTER_MARK_PRESENTS; k++) openpete_texture_filter_presented(t[last].serial);
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < t[k].filters; i++) read += strlen(t[k].filter[i]->text) == t[k].filter[i]->len;
    }
    (void)arg;
    return read != 0;
}

/** @brief Check files of a mod, as the prepare worker does, until the loader stops. */
static int SDLCALL race_check(void* arg) {
    static const openpete_mod_filter_t k_row = { .shader = "wide.glsl", .footprint = OPENPETE_FILTER_4X4, .picks = 2, .sees = OPENPETE_FILTER_TEXELS };
    char dir[1200];
    openpete_mod_filter_report_t said;
    snprintf(dir, sizeof dir, "%s/%s", s_dir, s_mod[A].id);
    while (!SDL_GetAtomicInt(&s_stop)) {
        (void)openpete_mod_filter_load(dir, &k_row, &said);
        SDL_Delay(1);
    }
    (void)arg;
    return 0;
}

/** @brief Read what the row shows and press it, as the menus do, until the loader stops. */
static int SDLCALL race_menu(void* arg) {
    char label[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    openpete_texture_filter_offer_t o;
    while (!SDL_GetAtomicInt(&s_stop)) {
        for (int i = 0; openpete_texture_filter_offer(i, &o); i++) { }
        (void)openpete_texture_filter_standing(label, sizeof label);
        (void)openpete_texture_filter_try(1);
    }
    (void)arg;
    return 0;
}

/** @brief Set and unset a channel, as a mod's C code does from a thread of its own, until the loader stops. */
static int SDLCALL race_code(void* arg) {
    while (!SDL_GetAtomicInt(&s_stop)) {
        (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, "wide");
        (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, NULL);
        SDL_Delay(1);
    }
    (void)arg;
    return 0;
}

/** @brief Ask for tables with a made-up filter each and present them, then stop the others. */
static int SDLCALL race_mark(void* arg) {
    static openpete_filter_t s_filter[40];
    openpete_texture_filter_table_t t = { .serial = 1000000, .by_mod = 1, .id = "made-up", .filters = 1 };
    for (int k = 0; k < 400; k++) {
        openpete_filter_t* f = &s_filter[k % 40];
        snprintf(f->key, sizeof f->key, "%064x", k % 40);
        t.filter[0] = f;
        t.serial++;
        openpete_texture_filter_drawing(&t);
        for (int i = 0; i < 30; i++) openpete_texture_filter_presented(t.serial);
    }
    SDL_SetAtomicInt(&s_stop, 1);
    (void)arg;
    return 0;
}

/** @brief Find one mod after another held and press the row. */
static int SDLCALL race_try(void* arg) {
    openpete_texture_filter_offers_t o = { .words = "", .held = 1 };
    for (int k = 0; !SDL_GetAtomicInt(&s_stop); k++) {
        snprintf(o.now.choice, sizeof o.now.choice, "mod:m%d", k % 100);
        openpete_texture_filter_offers_put(&o);
        (void)openpete_texture_filter_choose(o.now.choice);
        (void)openpete_texture_filter_try(1);
    }
    (void)arg;
    return 0;
}

/** @brief Return the mark's file. */
static const char* mark_path(void) {
    static char path[1400];
    snprintf(path, sizeof path, "%s/texture-filter.mark", s_dir);
    return path;
}

/** @brief The loader changes mods and the choice while the other threads run, one filter is held at first, and the mark is written; what it proves it proves under ThreadSanitizer. */
static void racing(void) {
    openpete_texture_filter_table_t t;
    SDL_SetAtomicInt(&s_stop, 0);
    load(A, SOFT WIDE TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:one");
    (void)tick(&t);
    FILE* m = t.filters ? fopen(mark_path(), "w") : NULL;
    if (m) fprintf(m, "new %s\n", t.filter[0]->key);
    CHECK(m && fclose(m) == 0, "a held filter");
    openpete_mod_filter_mark_boot(mark_path());
    load(A, SOFT WIDE TABLE "terrain = 'soft'\n");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    SDL_Thread* run[4] = { SDL_CreateThread(race_draw, "draw", NULL), SDL_CreateThread(race_check, "check", NULL), SDL_CreateThread(race_code, "code", NULL),
                           SDL_CreateThread(race_menu, "menu", NULL) };
    for (int k = 0; k < 120; k++) {
        char text[300];
        snprintf(text, sizeof text, SOFT_TEXT("%d"), k);
        if (k % 7 == 3) put(A, "soft.glsl", text);
        if (k % 3 == 0) load(A, SOFT WIDE TABLE "terrain = 'soft'\n");
        if (k % 5 == 0) enable(B, k & 1);
        (void)openpete_texture_filter_choose(k % 4 == 0 ? "mod:two" : k % 11 == 0 ? "bilinear" : "mod:one");
        (void)tick(&t);
    }
    SDL_SetAtomicInt(&s_stop, 1);
    for (int i = 0; i < 4; i++) SDL_WaitThread(run[i], NULL);
    CHECK(SDL_GetAtomicInt(&s_seen) > 2, "%d tables were seen", SDL_GetAtomicInt(&s_seen));
    /* The mark by itself: the renderer, the sim thread's tick and question, and a menu whose presses each let another mod go. */
    SDL_SetAtomicInt(&s_stop, 0);
    run[0] = SDL_CreateThread(race_mark, "mark", NULL);
    run[1] = SDL_CreateThread(race_try, "try", NULL);
    while (!SDL_GetAtomicInt(&s_stop)) {
        openpete_mod_filter_mark_tick();
        (void)openpete_mod_filter_mark_holds(&t);
    }
    for (int i = 0; i < 2; i++) SDL_WaitThread(run[i], NULL);
    openpete_mod_filter_mark_close();
    openpete_mod_filter_mark_boot(NULL);
    (void)openpete_texture_filter_choose("nearest");
}

/** @brief A choice that stands another way is told once, the table being as empty as before. */
static void told(void) {
    openpete_texture_filter_table_t t;
    load(A, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:one");
    enable(A, 0);
    (void)tick(&t);
    const uint32_t off = t.serial;
    s_mod[A].there = 0;
    openpete_texture_filter_touch();
    (void)tick(&t);
    CHECK(t.serial == off + 1, "switched off, then gone: %u after %u", t.serial, off);
    static const struct { const char* id; openpete_mod_filter_found_t what; unsigned news; } k_scans[] = {
        { "two", OPENPETE_MOD_FILTER_FOUND, 0 }, { "one", OPENPETE_MOD_FILTER_FOUND_FOR_OTHER, 1 }, { "one", OPENPETE_MOD_FILTER_FOUND_FOR_OTHER, 0 },
        { "one", OPENPETE_MOD_FILTER_FOUND, 1 }, { "one", OPENPETE_MOD_FILTER_FOUND_FOR_OTHER, 0 }, { "one", OPENPETE_MOD_FILTER_FOUND_TO_LOAD, 1 },
        { "one", OPENPETE_MOD_FILTER_FOUND, 0 }, { NULL, OPENPETE_MOD_FILTER_FOUND_FOR_OTHER, 1 } };
    for (size_t i = 0, serial = t.serial; i < sizeof k_scans / sizeof *k_scans; i++, serial = t.serial) {
        openpete_mods_filters_scanned(k_scans[i].id, k_scans[i].what);
        openpete_texture_filter_touch();
        (void)tick(&t);
        CHECK(t.serial == serial + k_scans[i].news, "found in the folder %zu: %u after %zu", i, t.serial, serial);
    }
    s_mod[A].there = 1;
}

/** @brief Return what the menus are offered beside the built-ins, each value with its label behind a slash. */
static const char* offers(void) {
    static char all[600];
    openpete_texture_filter_offer_t o;
    size_t n = 0;
    all[0] = '\0';
    for (int i = 2; openpete_texture_filter_offer(i, &o); i++) n += (size_t)snprintf(all + n, sizeof all - n, "%s%s/%s", i > 2 ? " " : "", o.choice, o.label);
    return all;
}
#define OFFERS(want) \
    do { \
        (void)tick(&t); \
        CHECK(strcmp(offers(), want) == 0, "offered is \"%s\", want \"%s\"", offers(), want); \
    } while (0)

/** @brief The row offers the mods that are on and have a table, and the value in force; labels that read the same give way to ids; the hint says how the choice stands. */
static void offered(void) {
    openpete_texture_filter_table_t t;
    char label[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    load(A, SOFT "[texture_filter]\nlabel = 'Soft Ground'\n");
    load(B, SOFT "[texture_filter]\nlabel = 'EDGES'\n");
    (void)openpete_texture_filter_choose("nearest");
    OFFERS("mod:one/Soft Ground mod:two/EDGES");
    load(B, SOFT "[texture_filter]\nlabel = 'SOFT-GROUND'\n");
    OFFERS("mod:one/one mod:two/two");
    load(B, SOFT "[texture_filter]\nlabel = 'bilinear'\n");
    OFFERS("mod:one/Soft Ground mod:two/two");
    load(A, SOFT "[texture_filter]\nlabel = 'two'\n");
    OFFERS("mod:one/mod:one mod:two/mod:two");
    load(B, SOFT "[texture_filter]\nlabel = 'one'\n");
    OFFERS("mod:one/two mod:two/one");
    s_mod[B].id = "Nearest";
    load(B, SOFT "[texture_filter]\nlabel = 'NEAREST'\n");
    files(B);
    load(B, SOFT "[texture_filter]\nlabel = 'NEAREST'\n");
    OFFERS("mod:one/two mod:Nearest/mod:Nearest");
    s_mod[B].id = "two";
    load(B, "");
    load(A, SOFT "[texture_filter]\nlabel = 'Soft Ground'\n");
    OFFERS("mod:one/Soft Ground");
    (void)openpete_texture_filter_choose("mod:one");
    enable(A, 0);
    OFFERS("mod:one/Soft Ground");
    CHECK(strcmp(openpete_texture_filter_standing(label, sizeof label), "SWITCHED OFF") == 0 && strcmp(label, "Soft Ground") == 0, "off: %s", label);
    (void)openpete_texture_filter_choose("mod:gone");
    OFFERS("mod:gone/gone");
    CHECK(strcmp(openpete_texture_filter_standing(label, sizeof label), "NOT INSTALLED") == 0, "gone: %s", label);
    enable(A, 1);
    (void)openpete_texture_filter_choose("mod:two");
    OFFERS("mod:one/Soft Ground mod:two/two");
    CHECK(strcmp(openpete_texture_filter_standing(label, sizeof label), "NO FILTER") == 0, "no table: %s", label);
}

/** @brief What the options hold is the choice a run starts with. */
static void at_the_start(void) {
    openpete_texture_filter_table_t t;
    openpete_options_t o;
    memset(&o, 0, sizeof o);
    o.texture_filter_mod = "mod:two";
    load(B, EDGE TABLE "flame = 'edge'\n");
    openpete_texture_filter_boot(&o);
    TICK("- - - 2.1 - - -");
    o.texture_filter_mod = NULL;
    o.texture_filter = OPENPETE_TEXTURE_FILTER_BILINEAR;
    openpete_texture_filter_boot(&o);
    TICK("built-in");
    char now[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    openpete_texture_filter_chosen(now, sizeof now);
    CHECK(strcmp(now, "bilinear") == 0, "the start's choice is \"%s\"", now);
}

/** @brief A table is one line of the log, however many ticks pass and however often something is touched that leaves it as it is. */
static void one_line(void) {
    openpete_texture_filter_table_t t;
    load(A, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:one");
    (void)tick(&t);
    for (int touched = 0; touched < 2; touched++)
        for (int on = 1; on >= 0; on--) {
            (void)log_lines(1, NULL);
            enable(A, on);
            for (int i = 0; i < 100; i++) {
                if (touched) openpete_texture_filter_touch();
                (void)tick(&t);
            }
            const int n = log_lines(0, "texture filter table"), want = !on || touched;   /* it is on already the first time */
            CHECK(n == want, "%d lines, want %d: mod %s, %s", n, want, on ? "on" : "off", touched ? "touched at every tick" : "left alone");
        }
    enable(A, 1);
}

/** @brief Set a channel from a mod's C code and end the tick.
 * @return The table's line, "!" ahead of it when the call was refused. */
static const char* set(int gate, int channel, const char* name) {
    static char line[220];
    openpete_texture_filter_table_t t;
    const int rc = openpete_mods_filters_set(&s_mod[A].own, "one", gate, channel, name);
    snprintf(line, sizeof line, "%s%s", rc ? "!" : "", tick(&t));
    return line;
}
#define SET(gate, channel, name, want) \
    do { \
        const char* got_ = set(gate, channel, name); \
        CHECK(strcmp(got_, want) == 0, "set %d to %s: \"%s\", want \"%s\"", channel, name ? name : "NULL", got_, want); \
    } while (0)

/** @brief What a mod's C code sets stands over the manifest, outlives a switch off, and goes with a reload. */
static void from_code(void) {
    openpete_texture_filter_table_t t;
    static const char k_two[] = SOFT WIDE TABLE "terrain = 'soft'\n";
    load(A, k_two);
    (void)openpete_texture_filter_choose("mod:one");
    SET(1, OP_CHAN_MOBY, "wide", "0.4 - 1.2 - - - -");
    SET(1, OP_CHAN_TERRAIN, "none", "- - 1.2 - - - -");
    SET(1, -1, "soft", "- 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, OP_CHAN_TERRAIN, NULL, "0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(0, -1, NULL, "0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(0, OP_CHAN_SKY, "gone", "0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(-1, -1, NULL, "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, OP_CHAN_SKY, "soft", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, OP_CHAN_PORTAL, "soft", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, 0, "soft", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, 99, "soft", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, -2, "soft", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    SET(1, OP_CHAN_MOBY, "gone", "!0.4 0.4 1.2 0.4 0.4 0.4 0.4");
    enable(A, 0);
    (void)tick(&t);
    SET(1, OP_CHAN_PLAYER, "wide", "- - - - - - -");
    enable(A, 1);
    TICK("0.4 1.2 1.2 0.4 0.4 0.4 0.4");
    load(A, k_two);
    TICK("0.4 - - - - - -");
    load(A, "");
    SET(1, OP_CHAN_MOBY, "soft", "!- - - - - - -");
}

#ifndef _WIN32   /* fork, link, and an fsync of the test's own */
/* How often a file was forced to the disk, and what runs while it is. */
static int s_syncs;
static void (*s_at_sync)(void);
int fsync(int fd) {
    (void)fd;
    s_syncs++;
    if (s_at_sync) s_at_sync();
    return 0;
}

/* A game that is played in a process of its own. */
typedef enum { KILLED, ENDED, LOST } end_t;
typedef struct {
    const char* what;
    int         drawing;    /* the renderer takes filters             */
    int         presents;   /* with the table of mod one              */
    int         others;     /* with a table that is not the one drawn */
    end_t       end;
    int         held;       /* what the next start does with mod one  */
    int         tried;      /* the player presses the row             */
} game_t;

/** @brief Start a game: read the mark and draw with a mod.
 * @return What tick returns. */
static const char* start(const char* choice, openpete_texture_filter_table_t* t) {
    openpete_mod_filter_mark_boot(mark_path());
    (void)openpete_texture_filter_choose(choice);
    openpete_texture_filter_touch();
    return tick(t);
}

/** @brief Play a game in a process of its own and wait for its end. */
static void play(const game_t* g, const char* choice) {
    openpete_mod_filter_mark_boot(NULL);   /* the game before has ended */
    const pid_t pid = fork();
    if (pid < 0) { perror("fork"); exit(1); }
    if (pid > 0) { waitpid(pid, NULL, 0); return; }
    openpete_texture_filter_table_t t;
    (void)start(choice, &t);
    if (g->tried) {
        (void)openpete_texture_filter_try(1);
        (void)tick(&t);
    }
    if (g->drawing) openpete_texture_filter_drawing(&t);
    for (int i = 0; i < g->presents; i++) openpete_texture_filter_presented(t.serial);
    for (int i = 0; i < g->others; i++) openpete_texture_filter_presented(t.serial + 1u);
    if (g->end == LOST) openpete_texture_filter_device_lost();
    (void)tick(&t);
    if (g->end == KILLED) (void)raise(SIGKILL);
    openpete_mod_filter_mark_close();
    _exit(0);
}

/** @brief Return whether the choice stands as stopped, with its hint and with nothing drawn. */
static int is_held(const openpete_texture_filter_table_t* t) {
    char label[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    return t->by_mod && t->filters == 0 && strncmp(openpete_texture_filter_standing(label, sizeof label), "STOPPED THE GAME", 16) == 0;
}

/** @brief Return how many lines a mark's file has for a filter. */
static int lines_in(const char* path, const openpete_filter_t* f) {
    char line[128];
    int n = 0;
    FILE* m = fopen(path, "r");
    while (m && fgets(line, sizeof line, m)) n += strstr(line, f->key) != NULL;
    if (m) fclose(m);
    return n;
}

/** @brief Return whether the mark's file has a line for a filter. */
static int in_file(const openpete_filter_t* f) { return lines_in(mark_path(), f); }

/** @brief Hand presents of a table to the screen and end the tick. */
static void present(const openpete_texture_filter_table_t* t, int n) {
    openpete_texture_filter_table_t now;
    while (n-- > 0) openpete_texture_filter_presented(t->serial);
    (void)tick(&now);
}

/** @brief Choose another table and ask for its pipelines. */
static void ask(const char* choice, openpete_texture_filter_table_t* t) {
    (void)openpete_texture_filter_choose(choice);
    (void)tick(t);
    openpete_texture_filter_drawing(t);
}

/** @brief A filter that the game stopped with is not drawn at the next start, and one that was drawn, or that the player ended the game with, is. */
static void marked(void) {
    static const game_t k_games[] = {
        { "killed before the first present", 1, 0, 0, KILLED, 1, 0 },
        { "killed one present too early", 1, OPENPETE_MOD_FILTER_MARK_PRESENTS - 1, 0, KILLED, 1, 0 },
        { "killed later", 1, OPENPETE_MOD_FILTER_MARK_PRESENTS, 0, KILLED, 0, 0 },
        { "killed, the presents another table's", 1, 5, 500, KILLED, 1, 0 },
        { "killed, and no renderer draws filters", 0, 0, 0, KILLED, 0, 0 },
        { "ended by the player at once", 1, 3, 0, ENDED, 0, 0 },
        { "the graphics device lost late", 1, OPENPETE_MOD_FILTER_MARK_PRESENTS, 0, LOST, 1, 0 },
        { "the graphics device lost", 1, 3, 0, LOST, 1, 0 },
    };
    openpete_texture_filter_table_t t;
    load(A, SOFT TABLE "terrain = 'soft'\n");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    for (size_t i = 0; i < sizeof k_games / sizeof *k_games; i++) {
        remove(mark_path());
        play(&k_games[i], "mod:one");
        (void)start("mod:one", &t);
        CHECK(is_held(&t) == k_games[i].held, "%s: held %d", k_games[i].what, is_held(&t));
        CHECK((access(mark_path(), F_OK) == 0) == k_games[i].held, "%s: the file", k_games[i].what);
    }
    /* The last of them left one held: it stays over an orderly game with
     * another mod, whose own filter is drawn, until the player chooses. */
    const game_t other = { "another mod", 1, 3, 0, ENDED, 0, 0 };
    play(&other, "mod:two");
    CHECK(strcmp(start("mod:two", &t), "1.2 - - - - - -") == 0, "the other mod draws");
    (void)start("mod:one", &t);
    CHECK(is_held(&t), "held after a game with another mod");
    char now[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    openpete_texture_filter_chosen(now, sizeof now);
    CHECK(strcmp(now, "mod:one") == 0, "the choice is kept: %s", now);
    /* No choice lets it go, the player's neither: not nearest, not another
     * mod, not the same one again. */
    static const char* const k_steps[] = { "nearest", "bilinear", "mod:two", "mod:one" };
    for (int i = 0; i < 4; i++) {
        (void)openpete_texture_filter_choose(k_steps[i]);
        (void)tick(&t);
        CHECK(is_held(&t) == (i == 3) && openpete_texture_filter_try(0) == (i == 3), "%s: held %d, waits %d", k_steps[i], is_held(&t), openpete_texture_filter_try(0));
        CHECK(access(mark_path(), F_OK) == 0, "%s: the file is gone", k_steps[i]);
    }
    CHECK(strcmp(start("mod:two", &t), "1.2 - - - - - -") == 0 && !openpete_texture_filter_try(1), "a press on a mod that is drawn");
    CHECK(start("mod:one", &t) && is_held(&t), "the press on another mod let it go");
    /* Nor does one that comes between a choice and the tick that looks at it, also where the new choice is held too. */
    load(B, SOFT TABLE "terrain = 'soft'\n");
    put(B, "soft.glsl", SOFT_TEXT("0"));
    load(B, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:two");
    CHECK(!openpete_texture_filter_try(1), "a press on a choice that no tick has looked at");
    (void)tick(&t);
    CHECK(is_held(&t), "that press let the other mod go");
    files(B);
    load(B, WIDE TABLE "terrain = 'wide'\n");
    CHECK(start("mod:one", &t) && is_held(&t), "held after it");
    /* The press does, for the run; the file keeps it until it has drawn. */
    CHECK(openpete_texture_filter_try(1) == 1, "the press");
    TICK("0.4 - - - - - -");
    CHECK(!openpete_texture_filter_try(0) && in_file(t.filter[0]) == 1, "pressed: waits %d, %d lines", openpete_texture_filter_try(0), in_file(t.filter[0]));
    static const game_t k_tried[] = {
        { "tried, and killed at once", 1, 0, 0, KILLED, 1, 1 },
        { "tried, and ended by the player at once", 1, 3, 0, ENDED, 1, 1 },
        { "tried, and the device lost", 1, 3, 0, LOST, 1, 1 },
        { "tried, and killed later", 1, OPENPETE_MOD_FILTER_MARK_PRESENTS, 0, KILLED, 0, 1 },
    };
    for (size_t i = 0; i < sizeof k_tried / sizeof *k_tried; i++) {
        play(&k_tried[i], "mod:one");
        (void)start("mod:one", &t);
        CHECK(is_held(&t) == k_tried[i].held, "%s: held %d", k_tried[i].what, is_held(&t));
    }
    CHECK(access(mark_path(), F_OK) != 0, "the file after it was drawn");
    /* Another content is another filter. */
    play(&k_games[0], "mod:one");
    (void)start("mod:one", &t);
    CHECK(is_held(&t), "held again");
    put(A, "soft.glsl", SOFT_TEXT("1"));
    load(A, SOFT TABLE "terrain = 'soft'\n");
    TICK("0.4 - - - - - -");
    files(A);
    load(A, SOFT TABLE "terrain = 'soft'\n");
    (void)tick(&t);
    CHECK(is_held(&t), "held with its old text");
    /* A filter that this run has drawn is not marked again. */
    (void)openpete_texture_filter_try(1);
    (void)tick(&t);
    for (int round = 0; round < 2; round++) {
        openpete_texture_filter_drawing(&t);
        CHECK((access(mark_path(), F_OK) == 0) == !round, "round %d: marked", round);
        for (int i = 0; i < OPENPETE_MOD_FILTER_MARK_PRESENTS; i++) openpete_texture_filter_presented(t.serial);
        (void)tick(&t);
        CHECK(access(mark_path(), F_OK) != 0, "round %d: the mark stayed", round);
    }
    /* The presents of the filter before it do not count for the next one. */
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    for (int i = 1; i < OPENPETE_MOD_FILTER_MARK_PRESENTS; i++) openpete_texture_filter_presented(t.serial);
    ask("mod:two", &t);
    openpete_texture_filter_presented(t.serial);
    (void)tick(&t);
    CHECK(access(mark_path(), F_OK) == 0, "another filter after one present");
    openpete_mod_filter_mark_close();
    CHECK(access(mark_path(), F_OK) != 0, "the mark after the end");
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief Write a mark's file that holds one filter. */
static void f_hold(const openpete_filter_t* f) {
    FILE* m = fopen(mark_path(), "w");
    if (!m || fprintf(m, "new %s\n", f->key) < 0 || fclose(m) != 0) { perror(mark_path()); exit(1); }
}

/** @brief A mark speaks of every filter of a table, and of each by itself. */
static void two_marked(void) {
    static const char k_two[] = SOFT WIDE TABLE "terrain = 'soft'\nmoby = 'wide'\n";
    openpete_texture_filter_table_t t;
    load(A, k_two);
    load(B, SOFT TABLE "terrain = 'soft'\n");
    remove(mark_path());
    CHECK(strcmp(start("mod:one", &t), "0.4 - 1.2 0.4 0.4 0.4 0.4") == 0 || t.filters == 2, "two filters: %d", t.filters);
    const openpete_texture_filter_table_t both = t;
    openpete_texture_filter_drawing(&t);
    CHECK(in_file(both.filter[0]) == 1 && in_file(both.filter[1]) == 1, "the file has %d and %d lines", in_file(both.filter[0]), in_file(both.filter[1]));
    /* Either of them holds the table at the next start. */
    for (int i = 0; i < 2; i++) {
        f_hold(both.filter[i]);
        (void)start("mod:one", &t);
        CHECK(is_held(&t), "filter %d alone is marked: drawn", i);
    }
    /* One of them that has drawn its presents, the other not: only that one goes. */
    remove(mark_path());
    (void)start("mod:one", &t);
    const openpete_texture_filter_table_t now = t;
    CHECK(openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, "none") == 0, "one of two");
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    present(&t, 60);
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, NULL);
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    present(&t, 60);
    CHECK(in_file(now.filter[0]) == 0 && in_file(now.filter[1]) == 1, "after 120 and 60 presents: %d and %d lines", in_file(now.filter[0]), in_file(now.filter[1]));
    present(&t, 59);
    CHECK(in_file(now.filter[1]) == 1, "after 119 presents");
    present(&t, 1);
    CHECK(access(mark_path(), F_OK) != 0, "after 120 presents of both");
    /* Presents speak of the filters of their table alone, also late ones. */
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, "none");
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    const openpete_texture_filter_table_t soft = t;
    present(&t, 60);
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, NULL);
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    present(&soft, 60);
    present(&t, 60);
    CHECK(in_file(now.filter[0]) == 0 && in_file(now.filter[1]) == 1, "120 presents without the second filter, 60 with it: %d and %d lines", in_file(now.filter[0]), in_file(now.filter[1]));
    /* The press on one mod is none on another with a held filter. */
    f_hold(both.filter[0]);
    (void)start("mod:one", &t);
    (void)openpete_texture_filter_try(1);
    (void)tick(&t);
    CHECK(t.filters == 2, "tried: %d filters", t.filters);
    put(B, "soft.glsl", SOFT_TEXT("0"));
    load(B, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:two");
    (void)tick(&t);
    CHECK(is_held(&t), "another mod with the held filter is drawn");
    files(B);
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief A mod that changes its table all the time loses its mark as any other does, and the file is not written at each change. */
static void changing(void) {
    static const char* const k_flip[2][2] = { { "wide", "wide" }, { "wide", "soft" } };   /* one filter on more or fewer channels; one filter or the other */
    openpete_texture_filter_table_t t;
    load(A, SOFT WIDE TABLE "terrain = 'wide'\n");
    for (int way = 0; way < 2; way++) {
        remove(mark_path());
        (void)start("mod:one", &t);
        const int syncs = s_syncs;
        int left = 0, tables = 0;
        uint32_t serial = 0;
        for (int k = 0; k < 60 && (left = access(mark_path(), F_OK) == 0 || !k) != 0; k++) {
            (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, way ? OP_CHAN_TERRAIN : OP_CHAN_MOBY, k & 1 ? k_flip[way][1] : way ? k_flip[way][0] : "none");
            (void)tick(&t);
            tables += t.serial != serial;
            serial = t.serial;
            openpete_texture_filter_drawing(&t);
            present(&t, 10);
        }
        /* Forced to the disk: the file and its folder, at each turn between two filters only until both were left often. */
        CHECK(!left && tables > 10 && tables < 30, "way %d: %d tables, the mark %s", way, tables, left ? "stays" : "goes");
        CHECK(s_syncs > syncs && s_syncs - syncs <= (way ? 22 : 4), "way %d: %d syncs", way, s_syncs - syncs);
        (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_TERRAIN, NULL);
        (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, NULL);
    }
    /* A table with the same filters whose presents come after the next one was announced. */
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 1);
    openpete_texture_filter_table_t late = t;
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, "wide");
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    CHECK(t.serial != late.serial, "the same table");
    present(&late, OPENPETE_MOD_FILTER_MARK_PRESENTS);
    CHECK(access(mark_path(), F_OK) != 0, "presents of the table before with the same filters");
    /* Without new filters nothing is left in the file. */
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 1);
    ask("nearest", &t);
    CHECK(access(mark_path(), F_OK) == 0, "nearest is not presented yet");
    present(&t, 1);
    CHECK(access(mark_path(), F_OK) != 0, "nearest leaves the mark");
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief The filters of the table in the picture and of the one asked for have lines, and no other. */
static void left(void) {
    openpete_texture_filter_table_t t;
    load(A, SOFT TABLE "terrain = 'soft'\n");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    remove(mark_path());
    /* A step over mod one to mod two, which is then drawn for ten minutes. */
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 20);
    const openpete_texture_filter_table_t one = t;
    ask("mod:two", &t);
    const openpete_filter_t *soft = one.filter[0], *wide = t.filter[0];
    CHECK(in_file(soft) == 1 && in_file(wide) == 1, "asked for: %d and %d lines", in_file(soft), in_file(wide));
    present(&one, 20);
    CHECK(in_file(soft) == 1 && in_file(wide) == 1, "while the pipelines are made: %d and %d lines", in_file(soft), in_file(wide));
    present(&t, 1);
    CHECK(in_file(soft) == 0 && in_file(wide) == 1, "one present: %d and %d lines", in_file(soft), in_file(wide));
    for (int i = 0; i < 600; i++) present(&t, 60);
    CHECK(access(mark_path(), F_OK) != 0, "36000 presents later");
    /* What mod one had counts when it comes back: 40 and 80 presents. */
    ask("mod:one", &t);
    CHECK(in_file(soft) == 1, "asked for again: %d lines", in_file(soft));
    present(&t, 79);
    CHECK(in_file(soft) == 1, "after 119 presents");
    present(&t, 1);
    CHECK(access(mark_path(), F_OK) != 0, "after 120 presents");
    ask("nearest", &t);
    present(&t, 1);
    ask("mod:one", &t);
    CHECK(access(mark_path(), F_OK) != 0, "a filter that this run has drawn is new again");
    /* One that is left again and again keeps its line for a while, and no longer. */
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    for (int i = 0; i < 3; i++) {
        CHECK(in_file(soft) == 1, "turn %d: %d lines", i, in_file(soft));
        present(&t, 1);
        ask("nearest", &t);
        present(&t, 1);
        CHECK(in_file(soft) == (i == 2), "left for the %d. time: %d lines", i + 1, in_file(soft));
        if (i < 2) ask("mod:one", &t);
    }
    present(&t, OPENPETE_MOD_FILTER_MARK_PRESENTS - 2);
    CHECK(in_file(soft) == 1, "119 presents without it");
    present(&t, 1);
    CHECK(access(mark_path(), F_OK) != 0, "120 presents without it");
    /* A table that is announced twice counts once, and a present of no table is none. */
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 60);
    openpete_texture_filter_drawing(&t);
    openpete_texture_filter_presented(0);
    present(&t, 59);
    CHECK(in_file(soft) == 1, "119 presents of a table announced twice: %d lines", in_file(soft));
    /* What is announced after the device was lost changes nothing. */
    openpete_texture_filter_device_lost();
    ask("nearest", &t);
    present(&t, 1);
    ask("mod:two", &t);
    CHECK(in_file(soft) == 1 && in_file(wide) == 0, "after the device was lost: %d and %d lines", in_file(soft), in_file(wide));
    remove(mark_path());
    /* The filter in the picture has its last presents while the next pipelines are made. */
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 100);
    const openpete_texture_filter_table_t shown = t;
    ask("mod:two", &t);
    present(&shown, 20);
    CHECK(in_file(soft) == 0 && in_file(wide) == 1, "120 presents meanwhile: %d and %d lines", in_file(soft), in_file(wide));
    /* A crash now is that of mod two's, not of mod one's. */
    (void)start("mod:one", &t);
    CHECK(!is_held(&t), "mod one is held");
    ask("mod:two", &t);
    CHECK(is_held(&t), "mod two is drawn");
    /* One asked for and replaced before its first present leaves nothing. */
    load(A, SOFT WIDE EDGE TABLE "terrain = 'soft'\n");
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 1);
    const openpete_texture_filter_table_t first = t;
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_TERRAIN, "wide");
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_MOBY, "edge");
    ask("mod:one", &t);
    const openpete_filter_t *w = t.filter[t.channel[OP_CHAN_TERRAIN]], *e = t.filter[t.channel[OP_CHAN_MOBY]];
    CHECK(in_file(soft) == 1 && in_file(w) == 1 && in_file(e) == 1, "three filters: %d, %d, %d lines", in_file(soft), in_file(w), in_file(e));
    (void)openpete_mods_filters_set(&s_mod[A].own, "one", 1, OP_CHAN_TERRAIN, "none");
    ask("mod:one", &t);
    CHECK(in_file(soft) == 1 && in_file(w) == 0 && in_file(e) == 1, "the third table: %d, %d, %d lines", in_file(soft), in_file(w), in_file(e));
    present(&first, 1);
    CHECK(in_file(soft) == 1 && in_file(e) == 1, "the first one is still in the picture: %d, %d lines", in_file(soft), in_file(e));
    present(&t, 1);
    CHECK(in_file(soft) == 0 && in_file(e) == 1, "the third is: %d, %d lines", in_file(soft), in_file(e));
    openpete_mod_filter_mark_close();
    CHECK(access(mark_path(), F_OK) != 0, "the end");
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief A mark of a game that still runs holds nothing, and games that run at once keep each other's lines. */
static void games_at_once(void) {
    openpete_texture_filter_table_t t;
    char other[1500], byte = 0;
    int up[2], down[2];
    load(A, EDGE TABLE "terrain = 'edge'\n");
    (void)start("mod:one", &t);
    const openpete_filter_t* edge = t.filter[0];
    FILE* m = fopen(mark_path(), "w");
    CHECK(m && fprintf(m, "new %s\n", edge->key) > 0 && fclose(m) == 0, "a filter that stopped an earlier game");
    load(A, SOFT TABLE "terrain = 'soft'\n");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    openpete_mod_filter_mark_boot(NULL);
    const pid_t pid = pipe(up) == 0 && pipe(down) == 0 ? fork() : -1;
    if (pid < 0) { perror("fork"); exit(1); }
    if (!pid) {   /* it draws mod one until it is killed */
        (void)start("mod:one", &t);
        openpete_texture_filter_drawing(&t);
        present(&t, 5);
        (void)!write(up[1], &byte, 1);
        close(down[1]);
        (void)!read(down[0], &byte, 1);   /* or until this test ends without killing it */
        _exit(1);
    }
    CHECK(read(up[0], &byte, 1) == 1, "the other game");
    close(up[0]);
    close(up[1]);
    close(down[0]);
    (void)start("mod:one", &t);
    CHECK(!is_held(&t) && t.filters == 1, "the mark of a game that runs is taken for a crash");
    const openpete_filter_t* soft = t.filter[0];
    snprintf(other, sizeof other, "%s.2", mark_path());
    ask("mod:two", &t);
    CHECK(in_file(soft) == 1 && in_file(t.filter[0]) == 0 && lines_in(other, t.filter[0]) == 1, "one file: %d and %d lines", in_file(soft), in_file(t.filter[0]));
    CHECK(in_file(edge) == 1 && lines_in(other, edge) == 0, "a filter that the other game holds: %d and %d lines", in_file(edge), lines_in(other, edge));
    load(A, EDGE TABLE "terrain = 'edge'\n");
    (void)openpete_texture_filter_choose("mod:one");
    (void)tick(&t);
    CHECK(is_held(&t), "a filter that the other game holds is drawn");
    load(A, SOFT TABLE "terrain = 'soft'\n");
    (void)openpete_texture_filter_choose("mod:two");
    (void)tick(&t);
    openpete_texture_filter_drawing(&t);
    present(&t, OPENPETE_MOD_FILTER_MARK_PRESENTS);
    CHECK(in_file(soft) == 1 && access(other, F_OK) != 0, "this game took the other's line away");
    ask("mod:one", &t);
    openpete_mod_filter_mark_close();
    CHECK(in_file(soft) == 1 && access(other, F_OK) != 0, "the end of this game took the other's line away");
    /* Both were killed: the next start holds both filters and makes one file of the two. */
    const game_t g = { "beside another game", 1, 3, 0, KILLED, 0, 0 };
    play(&g, "mod:two");
    CHECK(access(other, F_OK) == 0, "the second game's file");
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, NULL, 0);
    close(down[1]);
    (void)start("mod:one", &t);
    CHECK(is_held(&t), "the killed game's filter is drawn");
    ask("mod:two", &t);
    CHECK(is_held(&t) && access(other, F_OK) != 0 && in_file(soft) == 1, "the second killed game's filter is drawn");
    (void)start("mod:two", &t);
    CHECK(is_held(&t), "its line was lost on the way into one file");
    char lock[1600];
    intptr_t place;
    snprintf(lock, sizeof lock, "%s.lock", other);
    const int free_ = openpete_paths_lock(lock, &place) == 0;
    CHECK(free_, "this game keeps the second place too");
    if (free_) openpete_paths_unlock(place);
    remove(mark_path());
    openpete_mod_filter_mark_boot(NULL);
}

/* What waits() lets run while the mark is written, and the table in the picture then. */
static SDL_AtomicInt s_done;
static uint32_t s_picture;
static openpete_texture_filter_table_t s_met;

/** @brief Look at a choice anew and copy the table, as the sim thread and a reader do. */
static int SDLCALL meanwhile(void* arg) {
    openpete_texture_filter_touch();
    (void)tick(&s_met);
    SDL_SetAtomicInt(&s_done, 1);
    return arg != NULL;
}

/** @brief Let that run while the disk is busy, for two seconds at most. */
static void at_sync(void) {
    s_at_sync = NULL;
    for (int i = 0; i < OPENPETE_MOD_FILTER_MARK_PRESENTS; i++) openpete_texture_filter_presented(s_picture);
    SDL_DetachThread(SDL_CreateThread(meanwhile, "meanwhile", NULL));
    for (int i = 0; i < 2000 && !SDL_GetAtomicInt(&s_done); i++) SDL_Delay(1);
    CHECK(SDL_GetAtomicInt(&s_done), "the sync and a reader of the table wait for the disk");
}

/** @brief Neither the sync nor a reader of the table waits while the mark is written, also when presents are to be taken in. */
static void waits(void) {
    openpete_texture_filter_table_t t;
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    present(&t, 1);
    s_picture = t.serial;
    (void)openpete_texture_filter_choose("mod:two");
    (void)tick(&t);
    (void)openpete_texture_filter_choose("mod:one");
    s_at_sync = at_sync;
    openpete_texture_filter_drawing(&t);
    CHECK(!s_at_sync, "nothing was written");
    while (!s_at_sync && !SDL_GetAtomicInt(&s_done)) SDL_Delay(1);
    s_at_sync = NULL;
    CHECK(s_met.filters == 1 && s_met.serial != t.serial, "the table made meanwhile");
    openpete_mod_filter_mark_close();
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief A file that cannot be written costs one line in the log, and the run goes on without a mark. */
static void unwritable(void) {
    openpete_texture_filter_table_t t;
    char gone[1500];
    snprintf(gone, sizeof gone, "%s/gone", s_dir);
    SDL_CreateDirectory(gone);
    snprintf(gone, sizeof gone, "%s/gone/texture-filter.mark", s_dir);
    openpete_mod_filter_mark_boot(gone);
    snprintf(gone, sizeof gone, "%s/gone/texture-filter.mark.lock", s_dir);
    remove(gone);
    snprintf(gone, sizeof gone, "%s/gone", s_dir);
    CHECK(rmdir(gone) == 0, "the folder stays");
    (void)log_lines(1, NULL);
    for (int i = 0; i < 6; i++) {
        ask(i & 1 ? "mod:two" : "mod:one", &t);
        present(&t, 1);
    }
    const int n = log_lines(0, "cannot be written");
    CHECK(n == 1 && t.filters == 1, "%d lines about a file that cannot be written", n);
    openpete_mod_filter_mark_close();
    openpete_mod_filter_mark_boot(NULL);
}

/** @brief The file is written beside the old one and forced to the disk before it takes its place, so a card that stops in between leaves the old one. */
static void not_in_place(void) {
    openpete_texture_filter_table_t t;
    char kept[1400], line[128] = "";
    load(A, SOFT TABLE "terrain = 'soft'\n");
    remove(mark_path());
    (void)start("mod:one", &t);
    openpete_texture_filter_drawing(&t);
    const openpete_filter_t* soft = t.filter[0];
    snprintf(kept, sizeof kept, "%s/kept.mark", s_dir);
    remove(kept);
    CHECK(link(mark_path(), kept) == 0, "a second name for the file");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    (void)openpete_texture_filter_choose("mod:two");
    (void)tick(&t);
    const int syncs = s_syncs;
    openpete_texture_filter_drawing(&t);
    CHECK(s_syncs > syncs && in_file(t.filter[0]) == 1, "written: %d syncs", s_syncs - syncs);
    FILE* f = fopen(kept, "r");
    const int read = f && fgets(line, sizeof line, f) && strstr(line, soft->key) && !fgets(line, sizeof line, f);
    if (f) fclose(f);
    CHECK(read, "the old file was written over: %s", line);
    openpete_mod_filter_mark_boot(NULL);
}
#endif

#ifndef _WIN32   /* fork */
/* What a start of the game did with the file of mod one. */
typedef struct { unsigned checked, remembered, texts; int drawn, line, logged, turns; char key[65], text[600], spent[80]; } start_t;

/** @brief Return the turns that the log of the last load gives a loop, 0 for no such line. */
static int turns_logged(void) {
    char path[1400], line[1200];
    int n = 0;
    snprintf(path, sizeof path, "%s/log.txt", s_dir);
    FILE* f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        const char* at = strstr(line, "cuts it after ");
        if (at) n = atoi(at + strlen("cuts it after "));
    }
    if (f) fclose(f);
    return n;
}

/** @brief Load mod one in a process of its own, which has no result in memory. */
static start_t start_of(const char* manifest) {
    start_t got;
    int fd[2];
    memset(&got, 0, sizeof got);
    fflush(NULL);
    const pid_t pid = pipe(fd) == 0 ? fork() : -1;
    if (pid < 0) { perror("fork"); exit(1); }
    if (pid > 0) {
        close(fd[1]);
        const ssize_t n = read(fd[0], &got, sizeof got);
        CHECK(n == (ssize_t)sizeof got, "the start says nothing");
        close(fd[0]);
        waitpid(pid, NULL, 0);
        return got;
    }
    const unsigned checked = openpete_mod_filter_checks(), remembered = openpete_mod_filter_remembered(), texts = openpete_mod_glsl_texts();
    openpete_texture_filter_table_t t;
    (void)log_lines(1, NULL);
    load(A, manifest);
    got.logged = log_lines(0, "one/kept.glsl:3: ");
    got.turns = turns_logged();
    (void)openpete_texture_filter_choose("mod:one");
    (void)tick(&t);
    got.checked = openpete_mod_filter_checks() - checked;
    got.remembered = openpete_mod_filter_remembered() - remembered;
    got.texts = openpete_mod_glsl_texts() - texts;
    got.drawn = t.filters;
    if (t.filters) {
        snprintf(got.key, sizeof got.key, "%s", t.filter[0]->key);
        snprintf(got.text, sizeof got.text, "%s", t.filter[0]->text);
        snprintf(got.spent, sizeof got.spent, "%s", t.filter[0]->spent ? t.filter[0]->spent : "none");
        got.line = (int)t.filter[0]->len;
    }
    _exit(write(fd[1], &got, sizeof got) == (ssize_t)sizeof got ? 0 : 1);
}

/** @brief Return whether a start checked the file, and nothing was remembered. */
static int fresh(const start_t* s) { return s->checked == 1 && s->remembered == 0 && s->texts > 0; }

/** @brief Return whether a start took the result from the disk and gave glslang nothing. */
static int known(const start_t* s) { return s->checked == 0 && s->remembered == 1 && s->texts == 0; }

/** @brief Return whether two starts came to the same filter. */
static int alike(const start_t* a, const start_t* b) {
    return a->drawn == b->drawn && a->line == b->line && a->turns == b->turns && strcmp(a->key, b->key) == 0 && strcmp(a->text, b->text) == 0 && strcmp(a->spent, b->spent) == 0;
}

/** @brief Read a whole file of mod one into a buffer. */
static size_t whole(const char* name, char* buf, size_t cap) {
    char path[1400];
    snprintf(path, sizeof path, "%s/one/%s", s_dir, name);
    FILE* f = fopen(path, "rb");
    const size_t n = f ? fread(buf, 1, cap, f) : 0;
    if (f) fclose(f);
    return n;
}

/** @brief Write a file of mod one. */
static void put_whole(const char* name, const char* buf, size_t n) {
    char path[1400];
    snprintf(path, sizeof path, "%s/one/%s", s_dir, name);
    FILE* f = fopen(path, "wb");
    if (!f || fwrite(buf, 1, n, f) != n || fclose(f) != 0) { perror(path); exit(1); }
}

#define KEPT "kept.glsl.0-4-0.filter"
#define KEPT_ROW(picks, more) "[[filter]]\nname = 'soft'\nshader = 'kept.glsl'\nfootprint = '2x2'\npicks = " picks "\nsees = 'nothing'\n" more TABLE "terrain = 'soft'\n"
#define LOOP_TEXT(a) "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    while (f.x < " a ") f.x += 0.3;\n    w[0] = f.x;\n}\n"

/** @brief What a start checked the next one knows, unless the file, a key that the check reads, the checker or the result itself is another. */
static void remembered(void) {
    static const char k_row[] = KEPT_ROW("4", ""), k_three[] = KEPT_ROW("3", ""), k_light[] = KEPT_ROW("4", "sum = 'light'\n");
    static char kept[4096], cut[4096];
    char path[1400];
    s_keep = 1;
    snprintf(path, sizeof path, "%s/one/" KEPT, s_dir);
    remove(path);
    put(A, "kept.glsl", LOOP_TEXT("0.9"));
    const start_t first = start_of(k_row), second = start_of(k_row);
    CHECK(fresh(&first) && first.drawn == 1 && strcmp(first.spent, "none") != 0, "the first start: %u checked, %u remembered", first.checked, first.remembered);
    CHECK(known(&second), "the second start: %u checked, %u remembered, %u texts", second.checked, second.remembered, second.texts);
    CHECK(alike(&first, &second), "the second start has another filter: %s, not %s", second.text, first.text);
    CHECK(first.logged == 1 && second.logged == 1 && first.turns > 0, "the loop that may be cut short is logged %d times, then %d", first.logged, second.logged);
    /* A key that the check does not read makes another filter of the same result. */
    const start_t light = start_of(k_light);
    CHECK(known(&light) && strcmp(light.key, first.key) != 0, "another sum: %u checked", light.checked);
    /* A changed byte. */
    put(A, "kept.glsl", LOOP_TEXT("0.8"));
    const start_t byte = start_of(k_row), byte2 = start_of(k_row);
    CHECK(fresh(&byte) && strstr(byte.text, "0.8") && known(&byte2) && alike(&byte, &byte2), "a changed byte: %u checked, then %u", byte.checked, byte2.checked);
    /* A changed key; the result under the old one goes. */
    const start_t three = start_of(k_three);
    CHECK(fresh(&three) && access(path, F_OK) != 0, "another picks: %u checked, the old result %s", three.checked, access(path, F_OK) ? "went" : "stayed");
    /* A result under the name of another key. */
    snprintf(cut, sizeof cut, "%s", "kept.glsl.0-3-0.filter");
    const size_t of3 = whole(cut, kept, sizeof kept);
    (void)start_of(k_row);
    put_whole(KEPT, kept, of3);
    const start_t renamed = start_of(k_row);
    CHECK(of3 > 200 && fresh(&renamed), "the result of 3 picks for 4: %u remembered", renamed.remembered);
    /* Another checker. */
    (void)start_of(k_row);
    s_checker = "another checker";
    const start_t other = start_of(k_row), other2 = start_of(k_row);
    CHECK(fresh(&other) && known(&other2), "another checker: %u checked, then %u", other.checked, other2.checked);
    s_checker = "a checker";
    const start_t back = start_of(k_row);
    CHECK(fresh(&back), "the first checker again: %u remembered", back.remembered);
    /* A damaged result: cut at every length, and with one byte changed. */
    const size_t n = whole(KEPT, kept, sizeof kept);
    CHECK(n > 200 && n < sizeof kept, "a result of %zu bytes", n);
    for (size_t at = 0; at < n; at += at < 140 ? 13 : 37)
        for (int how = 0; how < 2; how++) {
            memcpy(cut, kept, n);
            cut[at] ^= 1;
            put_whole(KEPT, cut, how ? n : at);
            const start_t s = start_of(k_row);
            CHECK(fresh(&s) && alike(&s, &back), "a result %s at %zu: %u checked", how ? "changed" : "cut", at, s.checked);
            CHECK(whole(KEPT, cut, sizeof cut) == n && memcmp(cut, kept, n) == 0, "a result %s at %zu is not made anew", how ? "changed" : "cut", at);
        }
    /* A refusal, which each start logs. */
    put(A, "kept.glsl", "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = fwidth(f.x);   // kept\n}\n");
    const start_t no = start_of(k_row);
    char log[1200];
    snprintf(log, sizeof log, "%s", get(A, "kept.glsl.log"));
    put(A, "kept.glsl.log", "");
    const start_t no2 = start_of(k_row);
    CHECK(fresh(&no) && known(&no2) && no.drawn == 0 && no2.drawn == 0, "a refusal: %u checked, %u remembered, %u texts, then %u, %u, %u", no.checked, no.remembered, no.texts, no2.checked, no2.remembered, no2.texts);
    CHECK(no.logged == 1 && no2.logged == 1, "a refusal is logged %d times, then %d", no.logged, no2.logged);
    CHECK(strncmp(log, "kept.glsl:3: ", 13) == 0 && strcmp(log, get(A, "kept.glsl.log")) == 0, "a refusal's log: %s, then %s", log, get(A, "kept.glsl.log"));
    /* All there is to say of an accepted file, in one line of it: its end without a return, a place past an array, a loop. */
    put(A, "kept.glsl", "float g(float x) {\nif (x > 0.5) return 1.0;\n} void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]) { w[0] = g(f.x); vec2 none = vec2(0.0); "
                        "if (none.x < f.x) for (int i = 0; i < 9; i++) w[i] = f.y; while (f.x < 0.9) f.x += 0.3; }\n");
    const start_t says = start_of(k_row), says2 = start_of(k_row);
    CHECK(fresh(&says) && known(&says2) && says.drawn == 1 && says.logged == 3 && says2.logged == 3, "an accepted file has %d lines in the log, then %d", says.logged, says2.logged);
    /* One that the check may not come to again, here since an edited text does not compile and the author's does, is not kept. */
    put(A, "kept.glsl", "float max(float a, float b, float c) { return max(max(a, b), c); }\nvoid op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = f.x;\n    return;\n    w[1] = max(f.x, f.y, 1.0);\n}\n");
    const start_t unsure = start_of(k_row), unsure2 = start_of(k_row);
    CHECK(fresh(&unsure) && fresh(&unsure2) && unsure2.drawn == 0 && strstr(get(A, "kept.glsl.log"), "cannot put its guards"), "a refusal without a cause: %u remembered, %s", unsure2.remembered, get(A, "kept.glsl.log"));
    /* A folder that cannot be written. */
    s_keep = 0;
    put(A, "kept.glsl", LOOP_TEXT("0.7"));
    const start_t lost = start_of(k_row), lost2 = start_of(k_row);
    CHECK(fresh(&lost) && fresh(&lost2) && lost2.drawn == 1, "no folder: %u checked, then %u", lost.checked, lost2.checked);
}
#endif

/** @brief Print the count and return the exit status. */
static int finish(void) {
    CHECK(atomic_load(&s_crumbs) > 0 && !atomic_load(&s_crumbs_blank) && !atomic_load(&s_crumbs_up),
          "%d breadcrumbs, %d naming no file, %d left up", atomic_load(&s_crumbs), atomic_load(&s_crumbs_blank), atomic_load(&s_crumbs_up));
    for (int m = 0; m < MODS; m++) openpete_mods_filters_free(&s_mod[m].own);
    printf("mod_filter_state_test: %d checks, %d failed\n", s_checked, s_failed);
    return s_failed ? 1 : 0;
}

/** @brief Run every case in the folder given, or the one with threads. */
int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: mod_filter_state_test FOLDER [threads]\n"); return 2; }
    snprintf(s_dir, sizeof s_dir, "%s", argv[1]);
    SDL_CreateDirectory(s_dir);
    files(A);
    files(B);
    openpete_mod_filter_mark_boot(NULL);
    if (argc > 2) {
        racing();
        return finish();
    }
    states();
    one_source();
    channels();
    once_a_tick();
    by_content();
    kept();
    differs();
    keys();
    one_log();
    one_note();
    old_api();
    told();
    offered();
    one_line();
    from_code();
#ifndef _WIN32
    marked();
    two_marked();
    changing();
    left();
    games_at_once();
    waits();
    unwritable();
    not_in_place();
    remembered();
#endif
    at_the_start();
    racing();
    return finish();
}
