/* tests/unit/mod_filter_state_test.c - what each channel is drawn with, over
 * the steps a mod goes through: read, armed, switched off and on, reloaded
 * and gone (core/mods/mod_filter_state.c, mod_filter_store.c and
 * mod_filter_pick.c). A made-up loader holds the mods; their manifests are
 * texts and their filters files in a folder of the test's own. A table is
 * compared as one line: for each channel the footprint and the picks of its
 * filter, which every filter here has its own of, or a dash for the nearest
 * texel. */
#include "mod_filter_state.h"

#include "mod_filter_store.h"
#include "openpete_mod_api.h"
#include "openpete_native_render.h"
#include "../../third_party/tomlc99/toml.h"

#include <SDL3/SDL.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
void openpete_mods_shader_log_path(const char* dir, const char* path, char* out, size_t cap) { snprintf(out, cap, "%s/%s.log", dir, path); }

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
            (void)SDL_AddAtomicInt(&s_seen, 1);
        }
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

/** @brief The loader changes mods and the choice while the other threads run; what it proves it proves under ThreadSanitizer. */
static void racing(void) {
    openpete_texture_filter_table_t t;
    SDL_SetAtomicInt(&s_stop, 0);
    load(A, SOFT WIDE TABLE "terrain = 'soft'\n");
    load(B, WIDE TABLE "terrain = 'wide'\n");
    SDL_Thread* run[3] = { SDL_CreateThread(race_draw, "draw", NULL), SDL_CreateThread(race_check, "check", NULL), SDL_CreateThread(race_code, "code", NULL) };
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
    for (int i = 0; i < 3; i++) SDL_WaitThread(run[i], NULL);
    CHECK(SDL_GetAtomicInt(&s_seen) > 2, "%d tables were seen", SDL_GetAtomicInt(&s_seen));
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

/** @brief Print the count and return the exit status. */
static int finish(void) {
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
    at_the_start();
    racing();
    return finish();
}
