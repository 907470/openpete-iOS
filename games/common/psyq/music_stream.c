/* games/common/psyq/music_stream.c - see music_stream.h. */

#include "music_stream.h"

#include "openpete_log.h"

#include <stdlib.h>
#include <string.h>

/** @brief A song. The path is a copy: the mod registry's rows move. The start LBA is not part of the id. */
typedef struct {
    uint64_t id;
    int   file, chan, track, track_lba;
    char* path;            /* NULL for none */
} song_t;

/* Every song this process has met. A row is never removed: a snapshot may
 * name it. */
static song_t* s_songs OP_GUARDED_BY(sim);
static int     s_song_n OP_GUARDED_BY(sim);
static music_guest_t s_host OP_GUARDED_BY(sim);   /* the stream the host plays */

/** @brief Fold a word into an FNV-1a hash. */
static uint64_t fnv(uint64_t h, uint32_t v) { return (h ^ v) * 0x100000001B3ull; }

/** @brief Hash a song: the XA filter, the track and the path's bytes; never 0. */
static uint64_t song_id(const music_guest_t* at, const psyq_music_route_t* r) {
    uint64_t h = fnv(fnv(fnv(0xCBF29CE484222325ull, (uint32_t)at->file), (uint32_t)at->chan), (uint32_t)r->track);
    for (const char* p = r->custom_path; p && *p; p++) h = fnv(h, (uint8_t)*p);
    if (r->custom_path) h = fnv(h, 0x100u);
    return h ? h : 1u;
}

/** @brief Return the row of a song id, or NULL. */
static song_t* song_of(uint64_t id) OP_REQUIRES(sim) {
    for (int i = 0; i < s_song_n; i++)
        if (s_songs[i].id == id) return &s_songs[i];
    return NULL;
}

/** @brief Return the id of a song, adding its row when it is new.
 *
 * The id is a hash of the song itself, so it is the same on every branch of
 * the timeline and in every process.
 * @return The id, never 0; without memory the song has no row and plays as plain XA. */
static uint64_t song_put(const music_guest_t* at, const psyq_music_route_t* r) OP_REQUIRES(sim) {
    const uint64_t id = song_id(at, r);
    song_t* known = song_of(id);
    if (known) {
        known->track_lba = r->track_lba;
        return id;
    }
    song_t* grown = (song_t*)realloc(s_songs, (size_t)(s_song_n + 1) * sizeof *s_songs);
    if (!grown) return id;
    s_songs = grown;
    char* path = NULL;
    if (r->custom_path) {
        const size_t n = strlen(r->custom_path) + 1u;
        path = (char*)malloc(n);
        if (!path) return id;
        memcpy(path, r->custom_path, n);
    }
    s_songs[s_song_n++] = (song_t){ id, at->file, at->chan, r->track, r->track_lba, path };
    return id;
}

/** @brief Report whether two streams are one: begun at one place and time, with one song. */
static int same_stream(const music_guest_t* a, const music_guest_t* b) {
    return a->on && b->on && a->lba == b->lba && a->vbl == b->vbl && a->song == b->song;
}

/** @brief Stop the host's music. */
static void host_stop(const music_host_t* host) OP_REQUIRES(sim) {
    host->stop();
    s_host.on = 0;
}

/** @brief Play a stream on the host, on the XA channel it began with: the filter may have been set for the next one since. */
static void host_start(const music_host_t* host, const music_guest_t* at) OP_REQUIRES(sim) {
    const song_t* s = song_of(at->song);
    const psyq_music_route_t route = { s ? s->track : -1, s ? s->path : NULL, s ? s->track_lba : 0 };
    s_host = *at;
    if (s) {
        s_host.file = s->file;
        s_host.chan = s->chan;
    }
    host->start(&s_host, &route);
}

uint64_t music_stream_begin(const music_host_t* host, const music_guest_t* at, const psyq_music_route_t* song, int committed) OP_REQUIRES(sim) {
    music_guest_t g = *at;
    g.song = song_put(at, song);
    if (committed) host_start(host, &g);
    return g.song;
}

void music_stream_follow(const music_host_t* host, const music_guest_t* at, int committed) OP_REQUIRES(sim) {
    if (!committed || same_stream(&s_host, at)) return;
    if (s_host.on || at->on) host_stop(host);
    if (at->on) host_start(host, at);
}

void music_stream_stop(const music_host_t* host, int committed) OP_REQUIRES(sim) {
    if (committed) host_stop(host);
}

int music_stream_playing(const music_guest_t* at) OP_REQUIRES(sim) {
    return same_stream(&s_host, at);
}

uint64_t music_stream_loaded(const music_host_t* host, const music_guest_t* at) OP_REQUIRES(sim) {
    music_guest_t g = *at;
    if (g.on && !song_of(g.song)) {
        psyq_music_route_t route = { -1, NULL, 0 };
        host->find(&g, &route);
        OPL_INFO_F("music", "stream at LBA %d (vbl %d) was not started by this run; found track %d",
                   g.lba, g.vbl, route.track);
        g.song = song_put(&g, &route);
    }
    if (!same_stream(&s_host, &g)) host_stop(host);
    return g.song;
}

double music_stream_seconds_in(int head_lba, int track_lba) {
    if (track_lba <= 0 || head_lba <= track_lba) return 0.0;
    return (double)(head_lba - track_lba) / 150.0;
}
