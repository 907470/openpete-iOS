/* tests/unit/music_override_test.c - where in its WAV a music override starts.
 *
 * The WAV holds a ramp, one step per 100 frames, so the first sample that
 * reaches the render's host stream names the frame playback began at. The
 * cases: the start, a resume inside the file, both sides of the end, by path
 * and by track. */
#include "music_override.h"

#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { RATE = 44100, SECONDS = 10, STEP = 100 };

static int s_first = -1;      /* the first sample of the stream, -1 for none */
static int s_frames;          /* frames the stream was given */
static int s_space;

void PsyX_SPUAL_HostStreamStart(int channels, unsigned int rate) { (void)channels; (void)rate; s_first = -1; s_frames = 0; s_space = 8192; }
void PsyX_SPUAL_HostStreamStop(void) { }
int  PsyX_SPUAL_HostStreamSpace(void) { return s_space; }
/** @brief Take one chunk and report the stream full. */
int PsyX_SPUAL_HostStreamPush(const short* pcm, int frames) {
    if (s_first < 0 && frames > 0) s_first = pcm[0];
    s_frames += frames;
    s_space -= frames;
    return frames;
}
void PsyX_SPUAL_HostStreamSetGain(float gain) { (void)gain; }

static char s_dir[512];       /* the user's assets folder */
int openpete_paths_data_dir(const char* sub, char* out, size_t cap, int create) {
    (void)sub; (void)create;
    snprintf(out, cap, "%s", s_dir);
    return 0;
}
int openpete_mods_asset_root_count(void) { return 0; }
/** @brief Mod registry stub: no root serves. */
int openpete_mods_asset_root_serves(int i) { (void)i; return 0; }
/** @brief Mod registry stub: no mod has the file. */
int openpete_mods_asset_find(int r, const char* rel, char* out, size_t cap) { (void)r; (void)rel; (void)out; (void)cap; return -1; }
const char* openpete_mods_asset_root(int i, const char** owner) { (void)i; (void)owner; return NULL; }
int openpete_mods_is_enabled(const char* id) { (void)id; return 0; }
unsigned openpete_mods_toggle_epoch(void) { return 0; }
void openpete_logf(int level, const char* sub, const char* fmt, ...) { (void)level; (void)sub; (void)fmt; }

static int s_fail;
/** @brief Count and print a check that did not hold. */
static void check(const char* what, int got, int want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %d, want %d\n", what, got, want);
}

/** @brief Write the ramp as a mono 16-bit WAV. */
static int write_wav(const char* path) {
    static int16_t pcm[RATE * SECONDS];
    for (int i = 0; i < RATE * SECONDS; i++) pcm[i] = (int16_t)(i / STEP);
    const uint32_t bytes = (uint32_t)sizeof pcm;
    const uint32_t h[11] = { 0x46464952u, 36u + bytes, 0x45564157u, 0x20746D66u, 16u, 0x00010001u,
                             RATE, RATE * 2u, 0x00100002u, 0x61746164u, bytes };
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    const int ok = fwrite(h, sizeof h, 1, f) == 1 && fwrite(pcm, sizeof pcm, 1, f) == 1;
    return fclose(f) == 0 && ok ? 0 : -1;
}

/** @brief Start the ramp at a time by path and check the first sample and the frames primed. */
static void at(const char* path, double sec, int first, int frames) {
    char what[64];
    check("a start by path", music_override_try_start_path(path, 1000, sec), 1);
    snprintf(what, sizeof what, "first step at %.2f s", sec);
    check(what, s_first, first);
    snprintf(what, sizeof what, "frames primed at %.2f s", sec);
    check(what, s_frames, frames);
    check("active", music_override_is_active(), 1);
}

int main(void) {
    char music[600], path[640];
    snprintf(s_dir, sizeof s_dir, "%smusic_override_test_%llu", SDL_GetBasePath(), (unsigned long long)SDL_GetPerformanceCounter());
    snprintf(music, sizeof music, "%s/music", s_dir);
    snprintf(path, sizeof path, "%s/track_05.wav", music);
    if (!SDL_CreateDirectory(music) || write_wav(path) != 0) {
        printf("FAIL cannot write %s\n", path);
        return 1;
    }
    at(path, 0.0, 0, 8192);
    at(path, 4.0, 4 * RATE / STEP, 8192);
    at(path, 9.9, 99 * RATE / STEP / 10, RATE / 10);
    at(path, 10.0, -1, 0);
    at(path, 100.0, -1, 0);
    check("a start by track", music_override_try_start(5, 1000, 4.0), 1);
    check("first step by track", s_first, 4 * RATE / STEP);
    check("a track without a file", music_override_try_start(6, 1000, 0.0), 0);
    music_override_shutdown();
    SDL_RemovePath(path);
    SDL_RemovePath(music);
    SDL_RemovePath(s_dir);
    printf(s_fail ? "music_override_test: FAILED\n" : "music_override_test: ok\n");
    return s_fail != 0;
}
