/* music_stream_test - which song the host plays while the guest's timeline
 * runs on, is rewound, is speculated on, or is replaced by a state file. The
 * host's side notes what it was told to play. */
#include "music_stream.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL_thread.h>
#include <stdio.h>
#include <string.h>

void openpete_logf(int level, const char* sub, const char* fmt, ...) { (void)level; (void)sub; (void)fmt; }

static char s_heard[64];    /* the song the host plays, "" for none */
static int  s_calls;        /* calls that reached the host */
static int  s_finds;
static int  s_track_lba;    /* the track's start the host was told */
static psyq_music_route_t s_found;    /* what the game's lookup answers */
static void start(const music_guest_t* at, const psyq_music_route_t* r) {
    s_calls++;
    snprintf(s_heard, sizeof s_heard, "%d:%d:%s", at->chan, r->track, r->custom_path ? r->custom_path : "xa");
    s_track_lba = r->track_lba;
}
static void stop(void) { s_calls++; s_heard[0] = '\0'; }
static void find(const music_guest_t* at, psyq_music_route_t* r) { (void)at; s_finds++; *r = s_found; }
static const music_host_t k_host = { start, stop, find };

static int s_fail;
static void heard(const char* what, const char* want) {
    if (strcmp(s_heard, want) == 0) return;
    s_fail++;
    printf("FAIL %s: heard \"%s\", want \"%s\"\n", what, s_heard, want);
}
static void check(const char* what, int got, int want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %d, want %d\n", what, got, want);
}

/* The guest's stream. A snapshot is a copy of it, a restore the copy put back,
 * as the latch pack carries it. */
static music_guest_t s_guest;
static const music_guest_t k_none = {0};
/** @brief The guest begins a stream of file 1 at LBA 60000. */
static void begin(int vbl, int chan, int track, const char* wav, int committed) OP_REQUIRES(sim) {
    const psyq_music_route_t r = {track, wav, 59000};
    s_guest = (music_guest_t){1, 60000, vbl, 1, chan, 0};
    s_guest.song = music_stream_begin(&k_host, &s_guest, &r, committed);
}
static void follow(int committed) OP_REQUIRES(sim) { music_stream_follow(&k_host, &s_guest, committed); }
static void load(music_guest_t file) OP_REQUIRES(sim) {
    s_guest = file;
    s_guest.song = music_stream_loaded(&k_host, &s_guest);
}
/** @brief Silence the host. */
static void reset(void) OP_REQUIRES(sim) {
    s_guest = k_none;
    follow(1);
    s_heard[0] = '\0';
    s_calls = s_finds = 0;
}

/** @brief The track's start reaches the host with the song, also for a restored stream, and places the head in the track. */
static void test_place(void) OP_REQUIRES(sim) {
    reset();
    begin(10, 0, 0, "A.wav", 1);
    check("the track's start of a stream the guest began", s_track_lba, 59000);
    const music_guest_t kept = s_guest;
    reset();
    s_track_lba = 0;
    load(kept);
    follow(1);
    check("the track's start of a restored stream", s_track_lba, 59000);
    check("the head at the track's start, ms", (int)(1000.0 * music_stream_seconds_in(59000, 59000)), 0);
    check("the head 18000 LBA on, ms", (int)(1000.0 * music_stream_seconds_in(77000, 59000)), 120000);
    check("the head before the start, ms", (int)(1000.0 * music_stream_seconds_in(58000, 59000)), 0);
    check("an unknown start, ms", (int)(1000.0 * music_stream_seconds_in(77000, 0)), 0);
}

static void test_branches(void) OP_REQUIRES(sim) {
    /* A rewind's replay and a speculation leave the host alone. */
    reset();
    begin(10, 0, 0, NULL, 1);
    heard("a committed start plays", "0:0:xa");
    s_calls = 0;
    begin(20, 1, 1, NULL, 0);
    check("the decoder is not driven by another stream's head", music_stream_playing(&s_guest), 0);
    follow(0);
    const music_guest_t adopted = s_guest;
    s_guest = k_none;
    follow(0);
    music_stream_stop(&k_host, 0);
    check("calls an uncommitted tick made", s_calls, 0);
    s_guest = adopted;
    follow(1);
    heard("the adopted branch's stream", "1:1:xa");
    follow(1);
    check("one start, one stop", s_calls, 2);

    /* The filter is set for the next stream while this one plays. */
    s_guest.chan = 5;
    follow(1);
    check("a filter alone starts nothing", s_calls, 2);
    s_guest = k_none;
    follow(1);
    heard("the guest reads none", "");
}

/** @brief A branch that is thrown away begins another song at the LBA and VBL of the stream that plays. */
static void test_abandoned(void) OP_REQUIRES(sim) {
    static const struct { const char* what; int chan, track; const char* wav; int committed; } k[] = {
        {"speculated on another channel", 1, 33, "gone.wav", 0},
        {"speculated on the same channel", 0, 32, "gone.wav", 0},
        {"speculated without a file", 0, 32, NULL, 0},
        {"played, then rewound", 1, 33, "gone.wav", 1},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        reset();
        begin(30, 0, 32, "A.wav", 1);
        const music_guest_t snap = s_guest;
        begin(30, k[i].chan, k[i].track, k[i].wav, k[i].committed);
        check(k[i].what, music_stream_playing(&s_guest), k[i].committed);
        s_guest = snap;
        s_calls = 0;
        follow(1);
        heard(k[i].what, "0:32:A.wav");
        check("calls after the restore", s_calls, k[i].committed ? 2 : 0);
        load(snap);
        follow(1);
        heard("and after a state saved there is loaded", "0:32:A.wav");
        check("no lookup", s_finds, 0);
    }
}

static void test_states(void) OP_REQUIRES(sim) {
    /* Another run's state with the start of the stream that plays. */
    reset();
    begin(40, 0, 0, "A.wav", 1);
    s_found = (psyq_music_route_t){0, "B.wav", 58000};
    music_guest_t file = s_guest;
    file.song = 0x1234;   /* an id of a song this run never met */
    load(file);
    follow(1);
    heard("the state's song, not the one that plays", "0:0:B.wav");
    check("looked up once", s_finds, 1);

    /* The same song goes on without a new start. */
    s_calls = 0;
    load(s_guest);
    follow(1);
    check("calls for a state with the song that plays", s_calls, 0);

    /* A state of this run whose level is changing: the lookup would answer
     * with the level that comes, its id has the song that played, however
     * many songs have played since. */
    reset();
    begin(50, 0, 0, "outgoing.wav", 1);
    file = s_guest;
    for (int i = 0; i < 100; i++) {
        char wav[32];
        snprintf(wav, sizeof wav, "later%d.wav", i);
        begin(60 + i, 0, 8, wav, 1);
    }
    s_found = (psyq_music_route_t){0, "incoming.wav", 58000};
    load(file);
    follow(1);
    heard("the song the state was saved with", "0:0:outgoing.wav");
    check("no lookup", s_finds, 0);

    /* A file of a build that wrote no id. */
    file.song = 0;
    load(file);
    follow(1);
    heard("a state without an id", "0:0:incoming.wav");

    load(k_none);
    heard("a state without music", "");
}

/** @brief The cases, on a thread that holds the sim role. */
static int cases_main(void* arg) {
    (void)arg;
    OP_ROLE_BIND(sim);
    test_place();
    test_branches();
    test_abandoned();
    test_states();
    return 0;
}

int main(void) {
    SDL_WaitThread(SDL_CreateThread(cases_main, "sim", NULL), NULL);
    printf("music_stream_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
