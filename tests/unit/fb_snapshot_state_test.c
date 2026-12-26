/* fb_snapshot_state_test - which framebuffer pictures outlive a loaded state.
 *
 * native_fb_snapshot.c is compiled into this TU. A pause copies a window of
 * the frame once and draws the copy on every tick; the picture of that copy
 * is host memory no state file carries. A state loaded in the pause it was
 * saved in keeps the picture, and any other state must not find it. */
#include "../../core/renderer/native_fb_snapshot.c"

#include <SDL3/SDL_thread.h>

unsigned openpete_frame = 1;
unsigned openpete_native_scene_game_frame(void) OP_REQUIRES_SHARED(sim) { return openpete_frame; }
float openpete_native_widescreen_factor(void) { return 1.0f; }
void openpete_native_hold_note_vram(int x, int y, int w, int h, int sx, int sy) OP_REQUIRES_SHARED(sim) {
    (void)x; (void)y; (void)w; (void)h; (void)sx; (void)sy;
}
static uint16_t s_vram[1024 * 512];
uint16_t *openpete_vram_data(void) { return s_vram; }

static int s_fail;
static void check(const char *what, int got, int want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %d, want %d\n", what, got, want);
}

/** @brief Pause: put the draw area without auto-clear, copy the window at VRAM 512,12 and store its picture. */
static void pause_in(unsigned frame) OP_REQUIRES(sim) {
    openpete_frame = frame;
    openpete_fb_snapshot_note_scene_complete();
    openpete_fb_snapshot_note_draw_env(0, 0, 512, 240, 0, 0, 0);
    openpete_fb_snapshot_on_move(128, 60, 256, 108, 512, 12);
    int idx = -1;
    while (openpete_fb_snapshot_take_pending(&idx, NULL, NULL, NULL, NULL, NULL))
        openpete_fb_snapshot_store(idx, (unsigned char *)calloc(16, 4), 4, 4);
}
/** @brief The key of the picture the pause menu's quad draws, 0 when it finds none. */
static int window_key(void) {
    float su, sv, ox, oy;
    int texels, w, h;
    uint64_t key = 0;
    const int i = openpete_fb_snapshot_find(512, 0, 16, 0, 12, 255, 120, &su, &sv, &ox, &oy, &texels);
    return i >= 0 && openpete_fb_snapshot_image(i, &key, &w, &h) ? (int)key : 0;
}
static unsigned area_epoch(void) {
    unsigned e = 0;
    return openpete_fb_snapshot_retained_area(&e) >= 0 ? e : 0;
}

/** @brief The cases, on a thread that holds the sim role. */
static int cases_main(void *arg) {
    (void)arg;
    OP_ROLE_BIND(sim);
    pause_in(100);
    const int a = window_key();
    const unsigned ea = area_epoch();
    check("the pause shows its window", a != 0, 1);
    openpete_fb_snapshot_state_saved(0xA);

    openpete_fb_snapshot_state_loaded(0xA);
    check("a state of this pause keeps the picture", window_key(), a);
    check("and the 2D held for the buffer", (int)area_epoch(), (int)ea);

    openpete_fb_snapshot_state_loaded(0xF);   /* a state of an earlier run */
    check("a state of another run finds no picture", window_key(), 0);
    check("nor the held 2D", area_epoch() != ea, 1);

    pause_in(200);
    openpete_fb_snapshot_state_saved(0xB);
    const int b = window_key();
    pause_in(300);                            /* the same window, another place */
    check("another pause, another picture", window_key() != b && window_key() != 0, 1);
    openpete_fb_snapshot_state_loaded(0xB);
    check("the first pause's state does not show the second", window_key(), 0);

    pause_in(400);
    check("the next copy shows again", window_key() != 0, 1);
    openpete_fb_snapshot_on_move(128, 60, 256, 108, 512, 12);
    openpete_fb_snapshot_state_saved(0xC);    /* saved before the copy's picture is taken */
    int idx = -1;
    while (openpete_fb_snapshot_take_pending(&idx, NULL, NULL, NULL, NULL, NULL))
        openpete_fb_snapshot_store(idx, (unsigned char *)calloc(16, 4), 4, 4);
    openpete_fb_snapshot_state_loaded(0xC);
    check("a picture taken after the save is still that copy's", window_key() != 0, 1);

    return 0;
}

int main(void) {
    SDL_WaitThread(SDL_CreateThread(cases_main, "sim", NULL), NULL);
    printf("fb_snapshot_state_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
