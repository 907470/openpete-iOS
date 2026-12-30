/* mod_files_test - where a mod's files are looked for (core/mods/mod_files.c). */
#include "mod_files.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir((p), 0755)
#endif

static int s_fail;
#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); s_fail++; } \
} while (0)

/** @brief Create an empty file below the working directory, with its directories. */
static void put(const char* path) {
    char part[256];
    for (const char* s = strchr(path, '/'); s; s = strchr(s + 1, '/')) {
        snprintf(part, sizeof part, "%.*s", (int)(s - path), path);
        (void)make_dir(part);
    }
    FILE* f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) fclose(f);
}

/** @brief The folder's file first, the made one only when there is none, the folder's path when there is neither. */
static void test_find(void) {
    const openpete_mod_files_t both = { "mft/own", "mft/made", 1 }, alone = { "mft/own", "", 0 };
    char out[OPENPETE_PATH_MAX];
    CHECK(openpete_mod_files_find(&both, "shaders/a.frag", out, sizeof out) == 0 && !strcmp(out, "mft/own/shaders/a.frag"));
    CHECK(openpete_mod_files_find(&both, "shaders/b.frag", out, sizeof out) == 1 && !strcmp(out, "mft/made/shaders/b.frag"));
    CHECK(openpete_mod_files_find(&alone, "shaders/b.frag", out, sizeof out) == -1 && !strcmp(out, "mft/own/shaders/b.frag"));
}

/** @brief One directory without a prepare step, and with one both of the folder's forms before the made files'. */
static void test_assets(void) {
    const openpete_mod_files_t plain = { "mft/own", NULL, 0 }, with = { "mft/own", "mft/made", 1 };
    openpete_mod_asset_dirs_t d;
    char out[OPENPETE_PATH_MAX];
    openpete_mod_files_asset_dirs(&plain, "g", &d);
    CHECK(d.n == 1 && !strcmp(d.dir[0], "mft/own/assets/g"));
    openpete_mod_files_asset_dirs(&plain, "other", &d);
    CHECK(d.n == 1 && !strcmp(d.dir[0], "mft/own/assets"));
    openpete_mod_files_asset_dirs(&with, "g", &d);
    CHECK(d.n == 3 && !strcmp(d.dir[0], "mft/own/assets/g") && !strcmp(d.dir[1], "mft/own/assets") &&
          !strcmp(d.dir[2], "mft/made/assets"));
    CHECK(openpete_mod_files_asset_find(&d, "sfx/x.wav", out, sizeof out) == 1);
    CHECK(openpete_mod_files_asset_find(&d, "sfx/y.wav", out, sizeof out) == 2);
    CHECK(openpete_mod_files_asset_find(&d, "sfx/z.wav", out, sizeof out) == -1);
}

/** @brief A made asset is overridden from either form, a shader by its path, a file the mod opens itself never. */
static void test_overridden(void) {
    char by[OPENPETE_PATH_MAX];
    CHECK(openpete_mod_files_overridden("mft/own", "assets/sfx/x.wav", "g", by, sizeof by) && !strcmp(by, "assets/sfx/x.wav"));
    CHECK(openpete_mod_files_overridden("mft/own", "assets/g/sfx/x.wav", "g", by, sizeof by));
    CHECK(openpete_mod_files_overridden("mft/own", "assets/t.png", "g", by, sizeof by) && !strcmp(by, "assets/g/t.png"));
    CHECK(!openpete_mod_files_overridden("mft/own", "assets/sfx/y.wav", "g", by, sizeof by));
    CHECK(openpete_mod_files_overridden("mft/own", "shaders/a.frag", "g", by, sizeof by));
    CHECK(!openpete_mod_files_overridden("mft/own", "model.bin", "g", by, sizeof by));
    CHECK(openpete_mod_files_overridden("mft/own", "shaders/c.frag", "g", by, sizeof by) && !strcmp(by, "shaders/c.frag.spv"));
    CHECK(!openpete_mod_files_overridden("mft/own", "shaders/b.frag", "g", by, sizeof by));
}

int main(void) {
    (void)make_dir("mft");
    static const char* const k_files[] = { "mft/own/shaders/a.frag", "mft/own/model.bin", "mft/own/shaders/c.frag.spv", "mft/own/assets/sfx/x.wav",
        "mft/own/assets/g/t.png", "mft/made/shaders/a.frag", "mft/made/shaders/b.frag", "mft/made/assets/sfx/x.wav",
        "mft/made/assets/sfx/y.wav" };
    for (size_t i = 0; i < sizeof k_files / sizeof *k_files; i++) put(k_files[i]);
    test_find();
    test_assets();
    test_overridden();
    printf("mod_files_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
