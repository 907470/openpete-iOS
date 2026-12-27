/* music_route_test - which song a Spyro 1 music stream plays.
 *
 * games/spyro-1/music_route.c runs over a RAM array filled the way
 * MusicInitialize fills g_CdMusic's table from the game's own constants. The
 * cases: a stream restored from a savestate finds its track from its start
 * LBA and channel, at the track's start and inside it, without a store; and
 * the retail end returns to a track whose end a savestate brought in moved
 * to a custom song's length. */

#include "music_route.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* D_8006F200 and the first and last rows of D_8006EEDC. */
static const int32_t k_file_start[6] = {0xEA60, 0x14A68, 0x1BB28, 0x23EF0, 0x2D1E8, 0x37450};
enum { TRACKS = 48, TABLE = 0x774B8, CUR = 0x774B0, EASTER = 0x774B0 + 540, LENGTHS = 0x6EEDC,
       NEXT_LEVEL = 0x758B4, LEVEL = 0x7596C, LEN0 = 0x42F8 };

static uint8_t s_ram[2 * 1024 * 1024];
static int s_customs;               /* registered custom levels */
static int s_song_level;            /* the level with a custom song, 0 for none */
int openpete_speculative = 0;
int openpete_replaying = 0;

uint8_t* openpete_psx_get_ram(void) { return s_ram; }
int openpete_mods_custom_count(void) { return s_customs; }
/** @brief Mod registry stub: a 100 s song for s_song_level. */
const char* openpete_mods_custom_music_for(int level_id, double* dur) {
    if (!s_song_level || level_id != s_song_level) return NULL;
    if (dur) *dur = 100.0;
    return "song.wav";
}
void openpete_logf(int level, const char* sub, const char* fmt, ...) { (void)level; (void)sub; (void)fmt; }

static int s_fail;
/** @brief Count and print a check that did not hold. */
static void check(const char* what, long got, long want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %ld, want %ld\n", what, got, want);
}
static int32_t rd(uint32_t off) { int32_t v; memcpy(&v, s_ram + off, 4); return v; }
static void wr(uint32_t off, int32_t v) { memcpy(s_ram + off, &v, 4); }
static uint32_t end_of(int t) { return TABLE + 8u * (uint32_t)t + 4u; }

/** @brief Fill the RAM as MusicInitialize leaves it, in retail level 11. */
static void boot(void) {
    memset(s_ram, 0, sizeof s_ram);
    for (int t = 0; t < TRACKS; t++) {
        const int32_t len = LEN0 + 0x100 * t;
        wr(LENGTHS + 4u * (uint32_t)t, len);
        wr(TABLE + 8u * (uint32_t)t, k_file_start[t / 8]);
        wr(end_of(t), k_file_start[t / 8] + len);
    }
    wr(LEVEL, 11);
    wr(NEXT_LEVEL, 11);
    s_customs = s_song_level = 0;
}

/** @brief A running stream names its track by itself, and the lookup stores nothing. */
static void test_find(void) {
    static uint8_t before[sizeof s_ram];
    psyq_music_route_t r;
    boot();
    wr(CUR, 3);                     /* the game already names another track */
    memcpy(before, s_ram, sizeof s_ram);
    for (int t = 0; t < TRACKS; t++) {
        spyro1_music_route_find(k_file_start[t / 8], t % 8, &r);
        check("track of a stream from its start", r.track, t);
        spyro1_music_route_find(k_file_start[t / 8] + 0x2000, t % 8, &r);
        check("track of a stream resumed inside it", r.track, t);
        check("that track's start", r.track_lba, k_file_start[t / 8]);
        check("no custom song", r.custom_path != NULL, 0);
    }
    spyro1_music_route_find(37, 0, &r);
    check("a stream before every track", r.track, -1);
    check("no track, no start", r.track_lba, 0);
    spyro1_music_route_find(k_file_start[0], 9, &r);
    check("a channel outside the file", r.track, -1);
    s_customs = 1;
    s_song_level = 65;
    wr(NEXT_LEVEL, 65);
    spyro1_music_route_find(k_file_start[0], 0, &r);
    check("the level's custom song", r.custom_path != NULL, 1);
    wr(NEXT_LEVEL, 11);
    check("the lookup stores nothing", memcmp(before, s_ram, sizeof s_ram), 0);
    /* A custom song's track runs on past the start of the next file. */
    boot();
    wr(CUR, 0);
    wr(end_of(0), k_file_start[1] + 5000);
    spyro1_music_route_find(k_file_start[1] + 400, 0, &r);
    check("a stream resumed far inside a stretched track", r.track, 0);
    spyro1_music_route_find(k_file_start[1] + 5000, 0, &r);
    check("a stream behind that track's end", r.track, 8);
    spyro1_music_route_find(k_file_start[1] + 400, 1, &r);
    check("a stream on another channel", r.track, 9);

    boot();
    memset(s_ram + TABLE, 0, 8u * TRACKS);
    spyro1_music_route_find(1000, 0, &r);
    check("a table the game has not filled", r.track, -1);
}

/** @brief A custom song moves the track's end; the retail end returns, also after a state brought it in moved. */
static void test_end(void) {
    psyq_music_route_t r;
    boot();
    const int32_t stock = rd(end_of(8)), start = rd(end_of(8) - 4u);
    wr(CUR, 8);
    s_customs = 1;
    s_song_level = 65;
    wr(LEVEL, 65);
    wr(NEXT_LEVEL, 65);
    spyro1_music_route(start, &r);
    check("the start of the track the game resumes", r.track_lba, start);
    check("the custom song moves the end", rd(end_of(8)), start + 15000);
    /* The state of an earlier run: the first start in this process already
     * finds the end moved. */
    wr(end_of(8), start + 15000);
    spyro1_music_route(start, &r);
    check("track", r.track, 8);
    check("end under the custom song", rd(end_of(8)), start + 15000);
    check("easter-egg timer held", rd(EASTER), 0x7FFFFFFF);
    wr(LEVEL, 11);
    wr(NEXT_LEVEL, 11);
    spyro1_music_route(start, &r);
    check("retail end in the donor level", rd(end_of(8)), stock);

    /* Without a custom level a mod's own edit of the table stands. */
    boot();
    wr(CUR, 8);
    wr(end_of(8), stock + 7);
    spyro1_music_route(start, &r);
    check("no custom level, no store", rd(end_of(8)), stock + 7);
    wr(CUR, 60);
    spyro1_music_route(start, &r);
    check("m_CurrentTrack out of range", r.track, -1);
}

int main(void) {
    test_find();
    test_end();
    printf("music_route_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
