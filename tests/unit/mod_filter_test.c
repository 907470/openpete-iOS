// tests/unit/mod_filter_test.c - a mod's texture filters as its manifest
// declares them (core/mods/mod_filter.c): for each rule of the manual's
// sections "Which surfaces" and "The manifest" a manifest that keeps it and
// one that breaks it, with the line the log gets; and the order in which a
// channel finds its filter.
// Usage: mod_filter_test <data/mod-filter>

#include "mod_filter.h"
#include "openpete_mod_api.h"
#include "../../third_party/tomlc99/toml.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        s_fail++; \
    } \
} while (0)

#define NEAREST OPENPETE_MOD_FILTER_NEAREST
#define UNSET OPENPETE_MOD_FILTER_UNSET

/** @brief Read the filters of a manifest's text.
 * @param text The manifest.
 * @param name The mod's name.
 * @param id The mod's id.
 * @param f Receives the table.
 * @return What openpete_mod_filters_read returned, or -9 when the text does not parse. */
static int read_named(const char* text, const char* name, const char* id, openpete_mod_filters_t* f) {
    char buf[8192], err[200];
    snprintf(buf, sizeof buf, "%s", text);
    memset(f, 0, sizeof *f);
    toml_table_t* root = toml_parse(buf, err, sizeof err);
    if (!root) { printf("toml: %s\n", err); return -9; }
    const int rc = openpete_mod_filters_read(root, name, id, f);
    toml_free(root);
    return rc;
}

/* Blocks the cases are put together from. F5 and F2 are a sound filter "a"
 * with whatever keys a case adds, C the choice with its channels. */
#define HEAD(name, shader) "[[filter]]\nname = " name "\nshader = " shader "\n"
#define BARE HEAD("'a'", "'s/a.glsl'")
#define REST "footprint = '2x2'\npicks = 1\nsees = 'nothing'\n"
#define F5(more) BARE "footprint = '5x5'\npicks = 3\nsees = 'texels'\n" more "\n"
#define F2(more) BARE "footprint = '2x2'\npicks = 4\nsees = 'nothing'\n" more "\n"
#define C(channels) "[texture_filter]\n[texture_filter.channels]\n" channels "\n"
#define T(lines) F5("") "[texture_filter]\n" lines "\n"
#define KEYS(footprint, picks, sees) BARE "footprint = " footprint "\npicks = " picks "\nsees = " sees "\n" C("any = 'a'")

#define FOOTPRINTS "filter \"a\": footprint is \"2x2\", \"4x4\" or \"5x5\""
#define PICKS "filter \"a\": picks is a whole number from 1 to 16"
#define SEES "filter \"a\": sees is \"nothing\" or \"texels\""
#define SHADER "filter \"a\": shader is the path of a file in the mod's folder, not "
#define HOLD "filter \"a\": hold is a number from 0 to 1"
#define LABEL "[texture_filter]: label is 1 to 12 letters, digits, spaces and hyphens, not "
#define CHANNELS "[texture_filter.channels]: "
#define LIST ", they are terrain, player, moby, flame, particle, shadow, tracer and any"
#define BLOCK "a filter is a block that begins with [[filter]], in double brackets"

typedef struct { const char* text; const char* why; } case_t;

/* Manifests that are read, why NULL, and manifests that are refused with exactly this line. */
static const case_t k_cases[] = {
    /* the required keys and their values */
    { KEYS("'2x2'", "1", "'nothing'"), NULL },
    { KEYS("'4x4'", "16", "'texels'"), NULL },
    { KEYS("'5x5'", "1", "'texels'"), NULL },
    { "[[filter]]\nshader = 'a'\n" REST C(""), "[[filter]] block 1 has no name" },
    { "[[filter]]\nname = 'a'\n" REST C(""), "filter \"a\" has no shader" },
    { BARE "picks = 1\nsees = 'nothing'\n" C(""), "filter \"a\" has no footprint" },
    { BARE "footprint = '2x2'\nsees = 'nothing'\n" C(""), "filter \"a\" has no picks" },
    { BARE "footprint = '2x2'\npicks = 1\n" C(""), "filter \"a\" has no sees" },
    { KEYS("'3x3'", "1", "'texels'"), FOOTPRINTS ", not \"3x3\"" },
    { KEYS("5", "1", "'texels'"), FOOTPRINTS },
    { KEYS("'5x5'", "0", "'texels'"), PICKS },
    { KEYS("'5x5'", "17", "'texels'"), PICKS },
    { KEYS("'5x5'", "4.0", "'texels'"), PICKS },
    { KEYS("'5x5'", "'4'", "'texels'"), PICKS },
    { KEYS("'5x5'", "4294967297", "'texels'"), PICKS },
    { KEYS("'5x5'", "1", "'texture'"), SEES ", not \"texture\"" },
    { KEYS("'5x5'", "1", "true"), SEES },
    /* the names */
    { HEAD("''", "'a'") REST C(""), "[[filter]] block 1: name is empty" },
    { HEAD("3", "'a'") REST C(""), "[[filter]] block 1: name is a text in quotes" },
    { HEAD("'none'", "'a'") REST C(""), "[[filter]] block 1: no filter can have the name \"none\": none, nearest and bilinear are the engine's" },
    { HEAD("'nearest'", "'a'") REST C(""), "[[filter]] block 1: no filter can have the name \"nearest\": none, nearest and bilinear are the engine's" },
    { HEAD("'bilinear'", "'a'") REST C(""), "[[filter]] block 1: no filter can have the name \"bilinear\": none, nearest and bilinear are the engine's" },
    { HEAD("\"a\\nb\"", "'a'") REST C(""), "[[filter]] block 1: the text of name holds a control character" },
    { HEAD("\"a\\u0000b\"", "'a'") REST C(""), "[[filter]] block 1: the text of name holds a control character" },
    { HEAD("\"a\\\\u0000b\"", "'a'") REST C(""), NULL },
    { HEAD("'a\\u0000b'", "'a'") REST C(""), NULL },
    { HEAD("'a'", "\"a\\u007F\"") REST C(""), "filter \"a\": the text of shader holds a control character" },
    { KEYS("'5x5'", "1", "\"texels\\u0000X\""), "filter \"a\": the text of sees holds a control character" },
    { F5("") C("terrain = \"a\\U00000000b\""), CHANNELS "the text of terrain holds a control character" },
    { T("label = \"A\\tB\""), "[texture_filter]: the text of label holds a control character" },
    { F5("") F2("") C(""), "two [[filter]] blocks have the name \"a\"" },
    { F5("") HEAD("'A'", "'a'") REST C("any = 'A'\nmoby = 'a'"), NULL },
    /* the file */
    { HEAD("'a'", "''") REST C(""), SHADER "\"\"" },
    { HEAD("'a'", "'/etc/a.glsl'") REST C(""), SHADER "\"/etc/a.glsl\"" },
    { HEAD("'a'", "'s/../../b.glsl'") REST C(""), SHADER "\"s/../../b.glsl\"" },
    { HEAD("'a'", "'C:b.glsl'") REST C(""), SHADER "\"C:b.glsl\"" },
    { HEAD("'a'", "'s/a..b.glsl'") REST C(""), NULL },
    { HEAD("'a'", "'./s/a.glsl'") REST C(""), NULL },
    { HEAD("'a'", "'shaders\\soft.glsl'") REST C(""), "filter \"a\": shader divides its folders with /, not with \\ as \"shaders\\soft.glsl\" does" },
    { HEAD("'a'", "'.'") REST C(""), SHADER "\".\"" },
    { HEAD("'a'", "'s/.'") REST C(""), SHADER "\"s/.\"" },
    { HEAD("'a'", "'shaders/'") REST C(""), SHADER "\"shaders/\"" },
    { HEAD("'a'", "['a']") REST C(""), "filter \"a\": shader is the path of a file, in quotes" },
    /* the optional keys */
    { F5("sum = 'light'\nturned = true") C(""), NULL },
    { KEYS("'5x5'", "4", "'texels'\nsum = 'light'\nhold = 1\nturned = true"), NULL },
    { KEYS("'2x2'", "4", "'texels'\nsum = 'plain'\nhold = 0.8\nturned = false"), NULL },
    { F5("sum = 'gamma'") C(""), "filter \"a\": sum is \"plain\" or \"light\", not \"gamma\"" },
    { F5("hold = 1.5") C(""), HOLD },
    { F5("hold = -1") C(""), HOLD },
    { F5("hold = nan") C(""), HOLD },
    { F5("hold = true") C(""), HOLD },
    { F5("turned = 1") C(""), "filter \"a\": turned is true or false" },
    { F5("turned = 'yes'") C(""), "filter \"a\": turned is true or false" },
    /* what does not go together */
    { KEYS("'4x4'", "1", "'nothing'"), "filter \"a\": sees = \"nothing\" goes with footprint = \"2x2\" alone" },
    { KEYS("'5x5'", "1", "'nothing'"), "filter \"a\": sees = \"nothing\" goes with footprint = \"2x2\" alone" },
    { F2("hold = 0.5") C(""), "filter \"a\": hold does not go with sees = \"nothing\"" },
    { F2("hold = 0\nturned = false\nsum = 'light'") C(""), NULL },
    { F5("hold = 0.8") C(""), "filter \"a\": hold goes with picks = 4 or more, the four texels round the pixel" },
    { F5("hold = 0") C(""), NULL },
    { F2("turned = true") C(""), "filter \"a\": turned goes with footprint = \"5x5\" alone" },
    /* the keys the manual does not name */
    { F5("corners = false") C(""), "filter \"a\": unknown key \"corners\"" },
    { BARE "foot_print = '2x2'\npicks = 1\n" C(""), "filter \"a\": unknown key \"foot_print\" (did you mean \"footprint\"?)" },
    { "[[filter]]\nnam = 'a'\n" C(""), "[[filter]] block 1: unknown key \"nam\" (did you mean \"name\"?)" },
    { F5("[filter.sum]\nx = 1") C(""), "filter \"a\": sum is \"plain\" or \"light\"" },
    { T("lable = 'X'"), "[texture_filter]: unknown key \"lable\" (did you mean \"label\"?)" },
    { T("terrain = 'a'"), "[texture_filter]: the channel terrain stands in [texture_filter.channels]" },
    /* the channels */
    { F5("") C("terrain = 'a'\nplayer = 'a'\nmoby = 'a'\nflame = 'a'\nparticle = 'a'\nshadow = 'a'\ntracer = 'a'\nany = 'none'"), NULL },
    { F5("") C("sky = 'a'"), CHANNELS "there is no channel \"sky\"" LIST },
    { F5("") C("Terrain = 'a'"), CHANNELS "there is no channel \"Terrain\"" LIST },
    { F5("") C("terrain = 'b'"), CHANNELS "terrain = \"b\", and no [[filter]] has that name" },
    { F5("") C("terrain = 'bilinear'"), CHANNELS "terrain = \"bilinear\", and no [[filter]] has that name" },
    { F5("") C("terrain = ''"), CHANNELS "terrain = \"\", and no [[filter]] has that name" },
    { F5("") C("terrain = false"), CHANNELS "terrain takes the name of a filter, in quotes" },
    { T("channels = 'a'"), "[texture_filter]: channels is a table, [texture_filter.channels]" },
    { T(""), NULL },
    /* the label */
    { T("label = 'N64 LOOK-2ab'"), NULL },
    { T("label = 'THIRTEEN CHAR'"), LABEL "\"THIRTEEN CHAR\"" },
    { T("label = 'A_B'"), LABEL "\"A_B\"" },
    { T("label = 'Größe'"), LABEL "\"Größe\"" },
    { T("label = ' '"), LABEL "\" \"" },
    { T("label = 7"), "[texture_filter]: label is a text in quotes" },
    /* the tables themselves */
    { F5(""), "[[filter]] without a [texture_filter]: the mod is no choice of the TEX FILTER row" },
    { "[filter]\nname = 'a'\n" C(""), BLOCK },
    { "filter = ['a']\n" C(""), BLOCK },
    { F5("") "[[texture_filter]]\nlabel = 'A'\n", "[texture_filter] is one table, in single brackets" },
};

/** @brief Read every manifest of k_cases and compare its line. */
static void test_cases(void) {
    for (size_t i = 0; i < sizeof k_cases / sizeof *k_cases; i++) {
        openpete_mod_filters_t f;
        const int rc = read_named(k_cases[i].text, "Name", "id", &f);
        const char* want = k_cases[i].why ? k_cases[i].why : "";
        if (rc != (k_cases[i].why ? -1 : 1) || strcmp(f.why, want) != 0) {
            printf("FAIL manifest %zu: rc %d\n  line:   %s\n  wanted: %s\n%s\n", i, rc, f.why, want, k_cases[i].text);
            s_fail++;
        }
        openpete_mod_filters_free(&f);
    }
}

/** @brief The values of a read manifest stand in the table, defaults included. */
static void test_values(void) {
    openpete_mod_filters_t f;
    CHECK(read_named(F2("") HEAD("'b'", "'c.glsl'") "footprint = '5x5'\npicks = 16\nsees = 'texels'\nsum = 'light'\nhold = 0.25\nturned = true\n"
                     "[texture_filter]\nlabel = 'Two'\n[texture_filter.channels]\nmoby = 'b'\nplayer = 'none'\nany = 'a'\n", "N", "i", &f) == 1);
    CHECK(f.n == 2);
    if (f.n == 2) {
        const openpete_mod_filter_t *a = &f.filter[0], *b = &f.filter[1];
        CHECK(strcmp(a->name, "a") == 0 && strcmp(a->shader, "s/a.glsl") == 0);
        CHECK(a->footprint == OPENPETE_MOD_FILTER_2X2 && a->picks == 4 && a->sees == OPENPETE_MOD_FILTER_NOTHING);
        CHECK(!a->light && !a->turned && a->hold == 0.0f);
        CHECK(b->footprint == OPENPETE_MOD_FILTER_5X5 && b->picks == 16 && b->sees == OPENPETE_MOD_FILTER_TEXELS);
        CHECK(b->light && b->turned && b->hold == 0.25f);
    }
    CHECK(strcmp(f.label, "Two") == 0);
    CHECK(f.choice.channel[OP_CHAN_MOBY] == 1 && f.choice.channel[OP_CHAN_PLAYER] == NEAREST);
    CHECK(f.choice.channel[OP_CHAN_TERRAIN] == UNSET && f.choice.any == 0);
    CHECK(openpete_mod_filter_find(&f, "b") == 1 && openpete_mod_filter_find(&f, "none") == NEAREST);
    CHECK(openpete_mod_filter_find(&f, "c") == UNSET);
    openpete_mod_filters_free(&f);
    CHECK(read_named("[mod]\nid = 'x'\n", "N", "i", &f) == 0 && f.n == 0 && !f.why[0]);
    CHECK(openpete_mod_filter_texels(OPENPETE_MOD_FILTER_2X2) == 4 && openpete_mod_filter_texels(OPENPETE_MOD_FILTER_4X4) == 16);
    CHECK(openpete_mod_filter_texels(OPENPETE_MOD_FILTER_5X5) == 21);
}

/** @brief Without a label the mod's name stands in, cut and without what the menu cannot draw; the id where nothing is left. */
static void test_label(void) {
    static const struct { const char *name, *id, *want; } k[] = {
        { "Soft Ground", "x", "Soft Ground" }, { "A name that is too long", "x", "A name that" }, { "N64_Look!", "x", "N64 Look" },
        { "\xE3\x82\xB9\xE3\x83\x91", "spyro-jp", "spyro-jp" }, { "  A  B", "x", "A B" }
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        openpete_mod_filters_t f;
        CHECK(read_named(F5("") C(""), k[i].name, k[i].id, &f) == 1);
        if (strcmp(f.label, k[i].want) != 0) { printf("FAIL label of %s: \"%s\"\n", k[i].name, f.label); s_fail++; }
        openpete_mod_filters_free(&f);
    }
}

/** @brief A channel takes the first that is set: C's value, the manifest's, the same of the channel it was split from, C's any, the manifest's any. */
static void test_resolve(void) {
    openpete_mod_filter_choice_t code, manifest;
    openpete_mod_filter_choice_clear(&code);
    openpete_mod_filter_choice_clear(&manifest);
    int parent[OPENPETE_MOD_FILTER_CHANNELS] = { 0 };
    parent[OP_CHAN_FLAME] = OP_CHAN_PARTICLE;
    const int ch = OP_CHAN_FLAME;
#define NOW openpete_mod_filter_resolve(parent, &code, &manifest, ch)
    CHECK(NOW == NEAREST);
    manifest.any = 1;
    CHECK(NOW == 1);
    code.any = 2;
    CHECK(NOW == 2);
    manifest.channel[OP_CHAN_PARTICLE] = 3;
    CHECK(NOW == 3);
    code.channel[OP_CHAN_PARTICLE] = 4;
    CHECK(NOW == 4);
    manifest.channel[ch] = 5;
    CHECK(NOW == 5);
    code.channel[ch] = NEAREST;
    CHECK(NOW == NEAREST);
    code.channel[ch] = UNSET;
    CHECK(NOW == 5);
    CHECK(openpete_mod_filter_resolve(parent, NULL, &manifest, OP_CHAN_MOBY) == 1);
    CHECK(openpete_mod_filter_resolve(openpete_mod_filter_parents, NULL, &manifest, ch) == 5);
    manifest.channel[ch] = UNSET;
    CHECK(openpete_mod_filter_resolve(openpete_mod_filter_parents, NULL, &manifest, ch) == 1);
    parent[OP_CHAN_PARTICLE] = OP_CHAN_FLAME;   /* a ring ends */
    openpete_mod_filter_choice_clear(&code);
    openpete_mod_filter_choice_clear(&manifest);
    CHECK(NOW == NEAREST);
#undef NOW
}

/** @brief Read a manifest file of the test data.
 * @param dir The data directory.
 * @param name The file.
 * @param f Receives the table.
 * @return As read_named. */
static int read_file(const char* dir, const char* name, openpete_mod_filters_t* f) {
    char path[1024], buf[8192];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* fp = fopen(path, "rb");
    const size_t n = fp ? fread(buf, 1, sizeof buf - 1, fp) : 0;
    if (fp) fclose(fp);
    buf[n] = '\0';
    CHECK(n > 0);
    return read_named(buf, "Name", "id", f);
}

/* A manifest whose filter reads numbers: the rows of its settings, and the value of params. */
#define ROW(key, type, more) "[[config]]\nkey = '" key "'\ntype = '" type "'\n" more "\n"
#define SOFT ROW("look.softness", "float", "default = 0.5\nmin = 0.0\nmax = 1.0")
#define P(rows, value) rows F2("params = " value) C("any = 'a'")
#define PARAMS "filter \"a\": params"

static const case_t k_params[] = {
    { P(SOFT, "{ softness = 'look.softness' }"), NULL }, { P(SOFT, "{}"), NULL },
    { P(SOFT, "{ a = 'look.softness', _b2 = 'look.softness' }"), NULL },
    { P(ROW("n", "int", "min = -3\nmax = 4") ROW("on", "bool", "default = true"), "{ n = 'n', on = 'on' }"), NULL },
    { P(ROW("n", "float", "min = 0\nmax = 2"), "{ n = 'n' }"), NULL },
    { P(ROW("n", "int", "min = -2147483648\nmax = 2147483647"), "{ n = 'n' }"), NULL },
    { P(SOFT, "3"), PARAMS " is a table from names in the shader to settings, such as { softness = \"look.softness\" }" },
    { P(SOFT, "[1.0, 2.0]"), PARAMS " is a table from names in the shader to settings, such as { softness = \"look.softness\" }" },
    { P(SOFT, "{ s = 0.3 }"), PARAMS ": s names no setting: write the key of a [[config]] row in quotation marks" },
    { P(SOFT, "{ 'edge-soft' = 'look.softness' }"), PARAMS ": \"edge-soft\" is no name for a shader: letters, digits and _, no digit first" },
    { P(SOFT, "{ '2x' = 'look.softness' }"), PARAMS ": \"2x\" is no name for a shader: letters, digits and _, no digit first" },
    { P(SOFT, "{ s = 'look.softnes' }"), PARAMS ": s = \"look.softnes\": no [[config]] row has this key (did you mean \"look.softness\"?)" },
    { P("", "{ s = 'x' }"), PARAMS ": s = \"x\": no [[config]] row has this key" },
    { P(SOFT SOFT, "{ s = 'look.softness' }"), PARAMS ": s = \"look.softness\": two [[config]] rows have this key" },
    { P(ROW("m", "string", ""), "{ s = 'm' }"), PARAMS ": s = \"m\" is a string; a filter reads float, int and bool" },
    { P("[prepare]\nconfig = ['m', 'look.softness']\n" SOFT, "{ s = 'look.softness' }"), PARAMS ": s = \"look.softness\" stands in [prepare] config too, whose files are made for one value" },
#define FLOATS PARAMS ": s = \"n\" needs min and max, two numbers, min below max"
#define INTS PARAMS ": s = \"n\" needs min and max, two whole numbers of at most 32 bits, min below max"
    { P(ROW("n", "float", "max = 1.0"), "{ s = 'n' }"), FLOATS }, { P(ROW("n", "float", "min = 0.0"), "{ s = 'n' }"), FLOATS },
    { P(ROW("n", "float", "min = 1.0\nmax = 1.0"), "{ s = 'n' }"), FLOATS }, { P(ROW("n", "float", "min = 1.0\nmax = 1.00000001"), "{ s = 'n' }"), FLOATS },
    { P(ROW("n", "float", "min = 0.0\nmax = 1e300"), "{ s = 'n' }"), FLOATS },
    { P(ROW("n", "int", "min = 0\nmax = 2147483648"), "{ s = 'n' }"), INTS }, { P(ROW("n", "int", "min = 0.5\nmax = 4"), "{ s = 'n' }"), INTS },
    { P(SOFT, "{ a = 'look.softness', b = 'look.softness', c = 'look.softness', d = 'look.softness', e = 'look.softness', f = 'look.softness', g = 'look.softness', h = 'look.softness', i = 'look.softness' }"),
      PARAMS " has more than 8 names" },
};

/** @brief The numbers a filter reads from the settings: what is refused, and what a shader gets for a value. */
static void test_params(void) {
    openpete_mod_filters_t f;
    for (size_t i = 0; i < sizeof k_params / sizeof *k_params; i++) {
        const int rc = read_named(k_params[i].text, "Name", "id", &f), good = k_params[i].why == NULL;
        if (rc != (good ? 1 : -1) || strcmp(f.why, good ? "" : k_params[i].why) != 0) {
            printf("FAIL numbers %zu: %d, \"%s\"\n  wanted \"%s\"\n", i, rc, f.why, good ? "" : k_params[i].why);
            s_fail++;
        }
        openpete_mod_filters_free(&f);
    }
    CHECK(read_named(k_params[3].text, "Name", "my-mod", &f) == 1 && f.filter[0].params == 2 && strcmp(f.filter[0].owner, "my-mod") == 0);
    const openpete_mod_filter_param_t* const p = f.filter[0].param;
    CHECK(p[0].type == 'i' && p[0].def == -3.0 && p[1].type == 'b' && p[1].def == 1.0);
    CHECK(openpete_mod_filter_param_word(&p[0], 9.0) == 4u && openpete_mod_filter_param_word(&p[0], -1.7) == 0xFFFFFFFFu);
    CHECK(openpete_mod_filter_param_word(&p[0], NAN) == (uint32_t)-3 && openpete_mod_filter_param_word(&p[1], 0.0) == 0u && openpete_mod_filter_param_word(&p[1], 5.0) == 1u);
    openpete_mod_filters_free(&f);
    const openpete_mod_filter_param_t soft = { .type = 'd', .max = 1.0, .def = 0.5 };
    CHECK(openpete_mod_filter_param_word(&soft, 0.5) == 0x3F000000u && openpete_mod_filter_param_word(&soft, INFINITY) == 0x3F800000u);
    CHECK(openpete_mod_filter_param_word(&soft, -1.0) == 0u && openpete_mod_filter_param_word(&soft, NAN) == 0x3F000000u);
}

/** @brief Manifests that authors wrote from the manual. */
static void test_files(const char* dir) {
    openpete_mod_filters_t f;
    CHECK(read_file(dir, "page-soft.toml", &f) == 1 && f.n == 1 && strcmp(f.label, "SOFT GROUND") == 0);
    CHECK(f.choice.channel[OP_CHAN_TERRAIN] == 0 && f.choice.any == UNSET);
    openpete_mod_filters_free(&f);
    CHECK(read_file(dir, "storybook.toml", &f) == 1 && f.n == 3 && f.choice.channel[OP_CHAN_PLAYER] == NEAREST);
    CHECK(openpete_mod_filter_resolve(openpete_mod_filter_parents, NULL, &f.choice, OP_CHAN_SHADOW) == 2);
    openpete_mod_filters_free(&f);
    CHECK(read_file(dir, "corner.toml", &f) == 1 && f.n == 1 && f.filter[0].turned);
    openpete_mod_filters_free(&f);
    CHECK(read_file(dir, "bad-hold.toml", &f) == -1 && strcmp(f.why, "filter \"crisp\": hold does not go with sees = \"nothing\"") == 0);
    openpete_mod_filters_free(&f);
}

/** @brief Run the tests over the data directory given as the one argument. */
int main(int argc, char** argv) {
    if (argc != 2) { printf("usage: mod_filter_test <data/mod-filter>\n"); return 2; }
    test_cases();
    test_values();
    test_label();
    test_resolve();
    test_params();
    test_files(argv[1]);
    if (s_fail) printf("%d failed\n", s_fail);
    else printf("PASS %d manifests\n", (int)(sizeof k_cases / sizeof *k_cases));
    return s_fail != 0;
}
