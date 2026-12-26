/* state_stores_test - the id that names a state file to the host stores, and
 * the rows that hear of a save and a load. The rows' own functions are
 * stubbed; the game's table is one row that notes the id. */
#include "openpete_state_stores.h"
#include "game_extras.h"

#include <SDL3/SDL_thread.h>
#include <string.h>

static uint64_t s_saved, s_loaded, s_fb_saved, s_fb_loaded;
static int s_order, s_core_at, s_game_at;
void openpete_mods_registry_state_loaded(uint64_t id) { (void)id; s_core_at = ++s_order; }
void sfx_pack_state_loaded(uint64_t id) { (void)id; }
void openpete_fb_snapshot_state_saved(uint64_t id) OP_REQUIRES(sim) { s_fb_saved = id; }
void openpete_fb_snapshot_state_loaded(uint64_t id) OP_REQUIRES(sim) { s_fb_loaded = id; }
void openpete_native_scene_state_loaded(uint64_t id) OP_REQUIRES(sim) { (void)id; }
static void row_saved(uint64_t id) OP_REQUIRES(sim) { s_saved = id; }
static void row_loaded(uint64_t id) OP_REQUIRES(sim) { s_loaded = id; s_game_at = ++s_order; }
static const openpete_state_store_t k_row = { "row", OPENPETE_STORE_REBUILD, row_loaded, row_saved };
const openpete_state_store_t* game_state_stores(int* n) { *n = 1; return &k_row; }

static int s_fail;
static void check(const char* what, int ok) {
    if (ok) return;
    s_fail++;
    printf("FAIL %s\n", what);
}

/* A state file's bytes: guest RAM first, then VRAM. */
#define RAM 0x200000u
#define LEN (RAM + 0x100000u + 77u)
static unsigned char s_img[LEN];

/** @brief Write the image to a temporary file and return the id read from it, 0 when it could not be read. */
static uint64_t file_id(void) OP_REQUIRES(sim) {
    uint64_t id = 0;
    FILE* f = tmpfile();
    if (!f || fwrite(s_img, 1, LEN, f) != LEN || openpete_state_file_id(f, &id) != 0) id = 0;
    if (f) fclose(f);
    return id;
}

/** @brief The cases, on a thread that holds the sim role. */
static int cases_main(void* arg) {
    (void)arg;
    OP_ROLE_BIND(sim);
    for (size_t i = 0; i < LEN; i++) s_img[i] = (unsigned char)(i * 31u >> 3);
    const uint64_t a = openpete_state_image_id(s_img, LEN);
    check("a file read back has the id it was saved under", file_id() == a);
    s_img[RAM + 5] ^= 1;    /* the same guest RAM, one texel of VRAM other */
    const uint64_t b = openpete_state_image_id(s_img, LEN);
    check("the same RAM with other VRAM is another state", b != a);
    check("in the file too", file_id() == b);

    openpete_state_stores_saved(a);
    check("a save reaches the rows that ask for it", s_saved == a && s_fb_saved == a);
    openpete_state_stores_loaded(b);
    check("a load reaches the rows", s_loaded == b && s_fb_loaded == b);
    check("core's rows first", s_core_at == 1 && s_game_at == 2);
    return 0;
}

int main(void) {
    SDL_WaitThread(SDL_CreateThread(cases_main, "sim", NULL), NULL);
    printf("state_stores_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
