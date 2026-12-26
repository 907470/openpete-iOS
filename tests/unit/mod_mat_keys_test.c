// tests/unit/mod_mat_keys_test.c - the keys of a manifest's [[material]] row
// (core/mods/mod_mat_keys.c): the list against the Modding page's table, a
// manifest that uses every key, and the report of the unknown ones.
// Usage: mod_mat_keys_test <docs/src/modding/shaders.md>

#include "mod_mat_keys.h"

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

/* The reports of one manifest, as "row:key>nearest " each. */
static char s_told[512];

/** @brief Append one report to s_told (mod_mat_unknown_fn). */
static void note(void* user, int row, const char* key, const char* nearest) {
    (void)user;
    const size_t at = strlen(s_told);
    snprintf(s_told + at, sizeof s_told - at, "%d:%s>%s ", row, key, nearest ? nearest : "-");
}

/** @brief Report the unknown material keys of a manifest into s_told.
 * @param text The manifest.
 * @return What mod_mat_keys_unknown returned, or -1 when the text does not parse. */
static int told(const char* text) {
    char buf[2048], err[200];
    snprintf(buf, sizeof buf, "%s", text);
    s_told[0] = '\0';
    toml_table_t* root = toml_parse(buf, err, sizeof err);
    if (!root) { printf("toml: %s\n", err); return -1; }
    const int n = mod_mat_keys_unknown(toml_array_in(root, "material"), note, NULL);
    toml_free(root);
    return n;
}

/** @brief A manifest that uses every listed key reports none, whatever the values' types. */
static void test_known(void) {
    CHECK(told("[[material]]\nfrag = 'a.frag'\nvert = 'a.vert'\nchannel = 'moby'\nident = 1\nclass = 2\n"
               "texture = 3\nlevel = 4\ntier = 'hp'\ntextured = true\nenv_anim = false\nparams = [1.0, 2]\n"
               "exclusive = true\nenabled = false\ngame = ['spyro-1', 'spyro-2']\n"
               "[[material]]\nfrag = 'b.frag'\ngame = 'spyro-3'\n") == 0);
    CHECK(s_told[0] == '\0');
}

/** @brief Each unknown key is reported once, at its first row, whether a value, an array or a table. */
static void test_unknown(void) {
    CHECK(told("[[material]]\nfrag = 'a.frag'\nchanel = 'moby'\n"
               "[[material]]\nfrag = 'b.frag'\nchanel = 'sky'\nparam = [1.0]\n"
               "[[material]]\nfrag = 'c.frag'\n[material.zzzz]\nx = 1\n") == 3);
    CHECK(strcmp(s_told, "0:chanel>channel 1:param>params 2:zzzz>- ") == 0);
    if (s_fail) printf("told: %s\n", s_told);
}

/** @brief The hint for misspellings, and none for a word that is no key misspelt. */
static void test_nearest(void) {
    static const char* const k[][2] = {
        { "txture", "texture" },   { "Frag", "frag" },         { "env-anim", "env_anim" },
        { "moby_class", "class" }, { "enable", "enabled" },    { "levels", "level" },
        { "games", "game" },       { "exlusive", "exclusive" }, { "glow", NULL },
        { "x", NULL },             { "a_key_of_more_than_thirty_two_characters", NULL },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        const char* near = mod_mat_key_nearest(k[i][0]);
        const int ok = k[i][1] ? near && strcmp(near, k[i][1]) == 0 : !near;
        if (!ok) printf("nearest(%s) = %s\n", k[i][0], near ? near : "-");
        CHECK(ok);
    }
}

/** @brief Count one key named by the page; a word that is no key fails.
 * @param word The word between the page's commas.
 * @param seen Per key, how often the page named it. */
static void page_word(const char* word, int seen[MOD_MAT_KEY_COUNT]) {
    int at = 0;
    while (at < MOD_MAT_KEY_COUNT && strcmp(word, mod_mat_key_name((mod_mat_key_t)at)) != 0) at++;
    if (at == MOD_MAT_KEY_COUNT) printf("the page names %s\n", word);
    CHECK(at < MOD_MAT_KEY_COUNT);
    if (at < MOD_MAT_KEY_COUNT) seen[at]++;
}

/** @brief Read the keys in the first column of the page's key table.
 * @param f The page.
 * @param seen Per key, receives how often the column names it.
 * @return The rows of the table. */
static int page_keys(FILE* f, int seen[MOD_MAT_KEY_COUNT]) {
    static char line[4096];
    int rows = 0;
    while (fgets(line, sizeof line, f)) {
        if (!rows && strncmp(line, "| `frag`, `vert` |", 18) != 0) continue;   /* ahead of the table */
        if (line[0] != '|') break;
        rows++;
        char* end = strchr(line + 1, '|');
        if (end) *end = '\0';
        for (char* w = strtok(line + 1, " `,"); w; w = strtok(NULL, " `,")) page_word(w, seen);
    }
    return rows;
}

/** @brief The Modding page's table of keys names every key of the list and no other.
 * @param path The page. */
static void test_page(const char* path) {
    int seen[MOD_MAT_KEY_COUNT] = { 0 };
    FILE* f = fopen(path, "r");
    CHECK(f != NULL);
    if (!f) return;
    CHECK(page_keys(f, seen) > 0);
    fclose(f);
    for (int i = 0; i < MOD_MAT_KEY_COUNT; i++) {
        if (seen[i] != 1) printf("the page names %s %d times\n", mod_mat_key_name((mod_mat_key_t)i), seen[i]);
        CHECK(seen[i] == 1);
    }
}

int main(int argc, char** argv) {
    test_known();
    test_unknown();
    test_nearest();
    if (argc > 1) test_page(argv[1]);
    else CHECK(!"usage: mod_mat_keys_test <docs/src/modding/shaders.md>");
    printf(s_fail ? "mod_mat_keys_test: %d failures\n" : "mod_mat_keys_test: ok\n", s_fail);
    return s_fail != 0;
}
