/* mod_roots_test - the asset roots of mods (core/mods/mod_services.c): a set's
 * order, the file found among one mod's roots, a mod switched off, and a set
 * that takes the place of a retired one. The texture registry and the mod
 * table are stubs. */
#include "openpete_mods.h"
#include "game_extras.h"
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

static int s_fail, s_off, s_scans;
#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); s_fail++; } \
} while (0)

/** @brief Stub: "a" is on unless the test switched it off, every other mod is on. */
int openpete_mods_is_enabled(const char* id) { return strcmp(id, "a") != 0 || !s_off; }
/** @brief Stub: any thread passes. */
void op_role__assert_sim(op_role_site_t* site) { (void)site; }
/** @brief Stub: count the scans, and check that the root being added is not visible yet. */
int openpete_mods_texture_scan_root(const char* dir, const char* owner) {
    /* A root is asked for by its index only once it is whole. */
    CHECK(openpete_mods_asset_root_count() == s_scans && !openpete_mods_asset_root(s_scans, NULL));
    (void)dir;
    (void)owner;
    s_scans++;
    return 0;
}
/** @brief Stub: no game runs. */
int game_is_gameplay_live(CPUState* cpu) { (void)cpu; return 0; }
/** @brief Stub: no game runs. */
int game_read_player_pose(CPUState* cpu, int32_t* x, int32_t* y, int32_t* z, int32_t* yaw, int32_t* level) {
    (void)cpu; (void)x; (void)y; (void)z; (void)yaw; (void)level;
    return 0;
}

/** @brief Create a file below the working directory, with its directories. */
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

/** @brief Return whether the file a root's mod gives for a path is `want`, NULL for none. */
static int gives(int root, const char* rel, const char* want) {
    char out[OPENPETE_PATH_MAX] = "";
    const int at = openpete_mods_asset_find(root, rel, out, sizeof out);
    return want ? at >= 0 && strcmp(out, want) == 0 : at < 0;
}

int main(void) {
    static const openpete_mod_asset_dirs_t k_first = { { "mrt/own", "mrt/made1" }, 2 }, k_b = { { "mrt/b" }, 1 },
                                           k_next = { { "mrt/own", "mrt/made2" }, 2 };
    static const char* const k_files[] = { "mrt/own/x", "mrt/made1/x", "mrt/made1/y", "mrt/made2/z", "mrt/b/y" };
    const char* owner = NULL;
    for (size_t i = 0; i < sizeof k_files / sizeof *k_files; i++) put(k_files[i]);

    CHECK(openpete_mods_register_asset_roots(&k_first, "a") == 0 && openpete_mods_register_asset_roots(&k_b, "b") == 0);
    CHECK(openpete_mods_asset_root_count() == 3 && s_scans == 3);
    const char* const kept = openpete_mods_asset_root(1, &owner);
    CHECK(kept && !strcmp(kept, "mrt/own") && !strcmp(owner, "a") && !strcmp(openpete_mods_asset_root(0, NULL), "mrt/made1"));
    CHECK(gives(0, "x", "mrt/own/x") && gives(1, "x", "mrt/own/x"));
    CHECK(gives(1, "y", "mrt/made1/y") && gives(2, "y", "mrt/b/y") && gives(2, "x", NULL));

    s_off = 1;
    CHECK(!openpete_mods_asset_root_serves(0) && !openpete_mods_asset_root_serves(1) && openpete_mods_asset_root_serves(2));
    s_off = 0;
    CHECK(openpete_mods_asset_root_serves(0) && !openpete_mods_asset_root_serves(3) && !openpete_mods_asset_root_serves(-1));

    CHECK(openpete_mods_register_asset_roots(&k_next, "a") == 0 && openpete_mods_asset_root_count() == 5);
    CHECK(openpete_mods_asset_root_serves(1) && openpete_mods_asset_root_serves(4));
    openpete_mods_retire_asset_roots("a", 3);
    CHECK(!openpete_mods_asset_root_serves(0) && !openpete_mods_asset_root_serves(1) && openpete_mods_asset_root_serves(2));
    CHECK(!openpete_mods_asset_root(0, NULL) && !openpete_mods_asset_root(1, NULL) && openpete_mods_asset_root_serves(4));
    CHECK(gives(4, "x", "mrt/own/x") && gives(4, "z", "mrt/made2/z") && gives(4, "y", NULL));

    char name[32];
    openpete_mod_asset_dirs_t one = { { "" }, 1 };
    for (int i = 0; i < 300; i++) {
        snprintf(name, sizeof name, "mrt/n%d", i);
        snprintf(one.dir[0], sizeof one.dir[0], "%s", name);
        CHECK(openpete_mods_register_asset_roots(&one, "c") == 0);
    }
    CHECK(openpete_mods_asset_root_count() == 305 && !strcmp(openpete_mods_asset_root(304, NULL), "mrt/n299"));
    CHECK(!strcmp(kept, "mrt/own"));
    printf("mod_roots_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
