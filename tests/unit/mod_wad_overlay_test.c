/* tests/unit/mod_wad_overlay_test.c - a level override is the mod's bytes or
 * the disc's for a whole load, never both (games/spyro-1/mods/mod_wad_overlay.c).
 *
 * The module is compiled into this TU; the case puts one level entry of
 * three sectors in its table and hands it reads the way the game's loader
 * makes them, the first sector on its own and the rest later. Between the
 * two the override file is cut or removed; a file that cannot be read at the
 * first one serves nothing. The mod registry, the disc and guest memory are
 * stubs. POSIX only: chmod. */
#include "../../games/spyro-1/mods/mod_wad_overlay.c"

#include <unistd.h>

enum { LEN = 2 * SEC_DATA + 100, AT = 500, MOD = 0x4D, DISC = 0x44 };

static char s_file[600];
static char s_dir[512];

/** @brief Guest stub: nothing maps, so the load has the retail identity and length. */
void* openpete_psx_to_host_span(uint32_t va, uint32_t n) { (void)va; (void)n; return NULL; }
/** @brief Registry stub: one asset root. */
int openpete_mods_asset_root_count(void) { return 1; }
/** @brief Registry stub: the one root serves. */
int openpete_mods_asset_root_serves(int i) { return i == 0; }
/** @brief Registry stub: the file in the test directory, when it is there. */
int openpete_mods_asset_find(int r, const char* rel, char* out, size_t cap) {
    struct stat st;
    snprintf(out, cap, "%s/%s", s_dir, rel);
    return r == 0 && stat(out, &st) == 0 ? 0 : -1;
}
/** @brief Registry stub: the test directory, owned by mod "m". */
const char* openpete_mods_asset_root(int i, const char** owner) { if (owner) *owner = "m"; return i == 0 ? s_dir : NULL; }
/** @brief Registry stub: every mod is enabled. */
int openpete_mods_is_enabled(const char* id) { (void)id; return 1; }
/** @brief Registry stub: no declared custom level. */
int openpete_mods_custom_files_for(int id, const char** d, const char** s) { (void)id; (void)d; (void)s; return 0; }
/** @brief Registry stub, not reached. */
int openpete_mods_custom_asset_path(const char* d, const char* s, int o, char* out, size_t cap) {
    (void)d; (void)s; (void)o; (void)out; (void)cap; return -1;
}
/** @brief Disc stub, not reached. */
const game_disc_layout_t* game_get_disc_layout(void) { return NULL; }
/** @brief Disc stub, not reached. */
disc_image_t* disc_image_open(const char* p, int m, int t) { (void)p; (void)m; (void)t; return NULL; }
/** @brief Disc stub, not reached. */
int disc_image_read_user(disc_image_t* d, uint32_t s, uint8_t* out) { (void)d; (void)s; (void)out; return -1; }

/** @brief Write the override file, all bytes MOD.
 * @param n Its length.
 * @return 1 when written. */
static int put(size_t n)
{
    char* b = (char*)malloc(n ? n : 1);
    FILE* f = fopen(s_file, "wb");
    int ok = b && f;
    if (b) memset(b, MOD, n);
    ok = ok && fwrite(b, 1, n, f) == n;
    if (f && fclose(f) != 0) ok = 0;
    free(b);
    return ok;
}

/** @brief Hand the module one read of the level entry over a buffer of disc bytes.
 * @param sector The first sector, from the entry's start.
 * @param n The sector count.
 * @param from Bytes of the read that must be the mod's; the rest must be the disc's.
 * @return 1 when they are. */
static int read_is(uint32_t sector, int n, size_t from)
{
    static uint8_t buf[3 * SEC_DATA];
    memset(buf, DISC, sizeof buf);
    mod_wad_setloc(AT + sector);
    mod_wad_apply(buf, n);
    for (size_t i = 0; i < (size_t)n * SEC_DATA; i++)
        if (buf[i] != (i < from ? MOD : DISC)) return 0;
    return 1;
}

/** @brief Return whether the overlay names a file among those it looks for. */
static int looked_for(const char* rel)
{
    char at[64];
    int hits = 0;
    for (int i = 0; spyro1_mod_wad_level_file(i, at, sizeof at) == 0; i++) hits += strcmp(at, rel) == 0;
    return hits == 1;
}

/** @brief Runs the cases.
 * @param argc Two: the program and a directory to work in.
 * @param argv The arguments.
 * @return 0 when all pass. */
int main(int argc, char** argv)
{
    int fail = 0;
    snprintf(s_dir, sizeof s_dir, "%s", argc > 1 ? argv[1] : "/tmp/mod_wad_overlay_test.d");
    snprintf(s_file, sizeof s_file, "%s/wad", s_dir);
    (void)mkdir(s_dir, 0755);
    (void)mkdir(s_file, 0755);
    snprintf(s_file, sizeof s_file, "%s/wad/level10.data.bin", s_dir);
    s_state = 2;
    s_levels[0].data = (wad_seg_t){ .present = 1, .start_sector = AT, .n_sectors = 3, .length = LEN, .live_root = -1 };
#define CHECK(ok, what) do { if (!(ok)) { fprintf(stderr, "FAIL %s\n", what); fail = 1; } } while (0)

    CHECK(looked_for("wad/level10.data.bin") && looked_for("wad/level10.ovl.bin") && looked_for("wad/level65.data.bin"),
          "each level's two files are named");
    CHECK(!looked_for("wad/level16.data.bin") && !looked_for("wad/level70.data.bin") && !looked_for("wad/level10.txt") &&
          !looked_for("wad/level1.data.bin"), "and no other");
    CHECK(put(LEN) && read_is(0, 1, SEC_DATA) && read_is(1, 2, SEC_DATA + 100), "a whole file, its last sector partial");
    CHECK(put(LEN) && read_is(0, 1, SEC_DATA) && put(10) && read_is(1, 2, SEC_DATA + 100), "cut during the load");
    CHECK(put(LEN) && read_is(0, 1, SEC_DATA) && remove(s_file) == 0 && read_is(1, 2, SEC_DATA + 100),
          "removed during the load");
    CHECK(read_is(0, 1, 0) && put(LEN) && read_is(1, 2, 0), "absent at the start of the load, there later");
    if (geteuid() == 0) printf("running as root: an unreadable file is not tested\n");
    else {
        CHECK(chmod(s_file, 0) == 0 && read_is(0, 1, 0) && chmod(s_file, 0600) == 0 && read_is(1, 2, 0),
              "unreadable at the start of the load, readable later");
        CHECK(read_is(0, 3, LEN), "the next load");
    }
    (void)remove(s_file);
    if (fail) return 1;
    printf("mod_wad_overlay_test: OK\n");
    return 0;
}
