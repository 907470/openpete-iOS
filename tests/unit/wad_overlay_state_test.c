/* wad_overlay_state_test - which file serves a level's WAD entry after a
 * loaded state (games/spyro-1/mods/mod_wad_overlay.c).
 *
 * The disc holds level 10's data entry, two sectors of 'd' at WAD offset
 * 4096. Custom level 65 is a clone of it: its guest TOC entry points at the
 * same sectors with a length of four, the size of the custom file, whose
 * sectors hold 'A', 'B', 'C' and 'D'. A dragon's cutscene reads from the
 * middle of the resident level's entry. */

#include "mods/mod_wad_overlay.h"

#include "game_extras.h"
#include "openpete_disc_image.h"
#include "openpete_mods.h"

#include <stdio.h>
#include <sys/stat.h>
#include <string.h>

enum { WAD = 37, OFF = 4096, FIRST = WAD + OFF / 2048, STOCK = 2 * 2048, CUSTOM = 4 * 2048 };
#define TOC 0x7A6D0u
static uint8_t s_ram[2 * 1024 * 1024];
static char s_dir[512];

static void put(uint8_t* at, uint32_t v) { memcpy(at, &v, 4); }
void* openpete_psx_to_host_span(uint32_t va, uint32_t len) { (void)len; return s_ram + (va & 0x1FFFFF); }
disc_image_t* disc_image_open(const char* path, int mode, int tag) {
    (void)path; (void)mode; (void)tag;
    return (disc_image_t*)(void*)s_ram;
}
int disc_image_read_user(disc_image_t* img, uint32_t lba, uint8_t* out) {
    (void)img;
    memset(out, 'd', 2048);
    if (lba == WAD) { memset(out, 0, 2048); put(out + 72 + 8, OFF); put(out + 72 + 12, STOCK); }
    return 0;
}
const game_disc_layout_t* game_get_disc_layout(void) { return NULL; }
int openpete_mods_is_enabled(const char* id) { (void)id; return 1; }
int openpete_mods_asset_root_count(void) { return 1; }
/** @brief Registry stub: the one root serves. */
int openpete_mods_asset_root_serves(int i) { return i == 0; }
/** @brief Registry stub: the file in the test directory, when it is there. */
int openpete_mods_asset_find(int r, const char* rel, char* out, size_t cap) {
    struct stat st;
    snprintf(out, cap, "%s/%s", s_dir, rel);
    return r == 0 && stat(out, &st) == 0 ? 0 : -1;
}
const char* openpete_mods_asset_root(int i, const char** owner) {
    if (owner) *owner = "m";
    return i == 0 ? s_dir : NULL;
}
int openpete_mods_custom_files_for(int level, const char** dir, const char** stem) {
    *dir = s_dir; *stem = "lv";
    return level == 65;
}
int openpete_mods_custom_asset_path(const char* dir, const char* stem, int ovl, char* out, size_t cap) {
    snprintf(out, cap, "%s/%s.%s", dir, stem, ovl ? "OVL" : "WAD");
    return 0;
}

/** @brief Make a level the resident one, with its TOC entry. */
static void enter(int level) {
    put(s_ram + 0x758B4, (uint32_t)level);
    put(s_ram + 0x7596C, (uint32_t)level);
    put(s_ram + TOC + 72 + 8, OFF);
    put(s_ram + TOC + 72 + 12, STOCK);
    put(s_ram + TOC + 72 + 35 * 16 + 8, OFF);
    put(s_ram + TOC + 72 + 35 * 16 + 12, CUSTOM);
}
/** @brief Read one sector of the entry as the game does, and return its first byte. */
static char game_read(uint32_t sector) {
    uint8_t buf[2048];
    memset(buf, 'd', sizeof buf);   /* what the drive delivered */
    mod_wad_setloc(FIRST + sector);
    mod_wad_apply(buf, 1);
    return (char)buf[0];
}

static int s_fail;
static void check(const char* what, char got, char want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: read '%c', want '%c'\n", what, got, want);
}

int main(int argc, char** argv) {
    if (argc < 2) return 64;
    snprintf(s_dir, sizeof s_dir, "%s", argv[1]);
    char p[600];
    snprintf(p, sizeof p, "%s/lv.WAD", s_dir);
    FILE* f = fopen(p, "wb");
    if (!f) { printf("cannot write %s\n", p); return 1; }
    for (int s = 0; s < 4; s++) for (int i = 0; i < 2048; i++) fputc('A' + s, f);
    fclose(f);
    spyro1_mod_wad_configure("disc.cue");

    enter(65);
    check("the custom level loads its own file", game_read(0), 'A');
    check("and reads on in it", game_read(1), 'B');
    check("past the stock entry's end", game_read(3), 'D');

    enter(10);
    check("the donor loads from the disc", game_read(0), 'd');
    enter(65);                       /* a state saved in the custom level */
    spyro1_mod_wad_state_loaded(0);
    check("a cutscene past the stock entry's end reads the custom file", game_read(3), 'D');
    check("so does one before it", game_read(1), 'B');
    enter(10);                       /* a state saved in the donor */
    spyro1_mod_wad_state_loaded(0);
    check("the donor's cutscene reads the disc", game_read(1), 'd');

    remove(p);
    printf("wad_overlay_state_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
