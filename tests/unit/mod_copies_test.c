// tests/unit/mod_copies_test.c - which of several copies of one mod loads
// (core/mods/mod_copies.c): the version order, and the choice by enabled
// set, version and place, in every order of the rows.

#include "mod_copies.h"

#include <stdio.h>
#include <string.h>

static int s_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        s_fail++; \
    } \
} while (0)

/** @brief Check that every order of three copies gives each row the version named for it. */
static void any_order(const mod_copy_t* c, const char* const want[3]) {
    static const int perm[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (int p = 0; p < 6; p++) {
        const mod_copy_t g[3] = {c[perm[p][0]], c[perm[p][1]], c[perm[p][2]]};
        for (int i = 0; i < 3; i++)
            CHECK(strcmp(g[mod_copy_used(g, 3, i, 13, 13)].version, want[perm[p][i]]) == 0);
    }
}

int main(void) {
    CHECK(mod_version_cmp("1.0", "1.0") == 0);
    CHECK(mod_version_cmp("1.9", "1.10") < 0);
    CHECK(mod_version_cmp("1.0.1", "1.0") > 0);
    CHECK(mod_version_cmp("01.2", "1.2") == 0);
    CHECK(mod_version_cmp("0.2.0", "0.2.0-Release") < 0);
    CHECK(mod_version_cmp("", "1") < 0);

    {   /* enabled before version */
        const mod_copy_t c[3] = {{"m", "1", 13, 1}, {"m", "3", 13, 0}, {"m", "2", 13, 1}};
        any_order(c, (const char* const[3]){"2", "2", "2"});
    }
    {   /* no choice beside a mod below api 13 */
        const mod_copy_t c[3] = {{"m", "1", 12, 0}, {"m", "3", 13, 1}, {"m", "2", 13, 1}};
        any_order(c, (const char* const[3]){"1", "3", "2"});
    }
    {   /* an api the engine lacks, and another id */
        const mod_copy_t c[3] = {{"m", "1", 13, 1}, {"m", "3", 14, 1}, {"n", "2", 13, 1}};
        any_order(c, (const char* const[3]){"1", "3", "2"});
    }
    {   /* alike: the later; no id: no copy */
        const mod_copy_t c[2] = {{"m", "1", 13, 1}, {"m", "1", 13, 1}}, none[2] = {{"", "1", 13, 1}, {"", "2", 13, 1}};
        CHECK(mod_copy_used(c, 2, 0, 13, 13) == 1 && mod_copy_used(c, 2, 1, 13, 13) == 1);
        CHECK(mod_copy_used(none, 2, 0, 13, 13) == 0);
    }

    if (s_fail) return 1;
    printf("mod_copies_test: PASS\n");
    return 0;
}
