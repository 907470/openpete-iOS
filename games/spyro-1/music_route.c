/* games/spyro-1/music_route.c - which song a Spyro 1 music stream plays.
 *
 * g_CdMusic (music.h) holds m_CurrentTrack at +0 and, at +8, 64 pairs of
 * start and end LBA, of which 48 are used. The tracks lie in six XA files
 * of eight interleaved channels, so eight consecutive tracks share a start
 * LBA and a track's channel is its index modulo 8 (SetMusicState). A stream
 * begins at its track's start, or inside it when the game resumes the music
 * after a pause (SetMusicState 8). */

#include "music_route.h"

#include "openpete_fiber.h"
#include "openpete_log.h"
#include "openpete_mods.h"
#include "openpete_psx.h"

#include <math.h>
#include <string.h>

#define MUSIC_TRACKS       48
#define MUSIC_CHANNELS     8
#define RAM_CDMUSIC        0x774B0u   /* g_CdMusic, m_CurrentTrack first */
#define RAM_MUSIC_TABLE    (RAM_CDMUSIC + 8u)
#define RAM_EASTER_TICKS   (RAM_CDMUSIC + 540u)
#define RAM_TRACK_LENGTHS  0x6EEDCu   /* D_8006EEDC: each track's length in sectors */
#define RAM_NEXT_LEVEL_ID  0x758B4u
#define RAM_LEVEL_ID       0x7596Cu

/** @brief Read a signed word of guest RAM at a RAM offset. */
static int32_t ram_s32(uint32_t off) {
    int32_t v = 0;
    memcpy(&v, openpete_psx_get_ram() + off, sizeof v);
    return v;
}

/** @brief Store a signed word of guest RAM at a RAM offset, unless it holds the value. */
static void ram_put_s32(uint32_t off, int32_t v) {
    if (ram_s32(off) != v) memcpy(openpete_psx_get_ram() + off, &v, sizeof v);
}

/** @brief Return the LBA a track begins at from m_MusicTable, 0 for no track. */
static int track_start(int track) {
    return track >= 0 ? (int)ram_s32(RAM_MUSIC_TABLE + 8u * (uint32_t)track) : 0;
}

/** @brief Return the level whose song a stream plays: g_NextLevelId, or g_LevelId when that names no level.
 *
 * The level's first start runs inside LoadLevelScene, where a custom
 * level's slot has g_LevelId swapped to its donor and g_NextLevelId still
 * names the slot; a loop restart runs outside the swap, where both agree. */
static int music_level_id(void) {
    const int32_t next = ram_s32(RAM_NEXT_LEVEL_ID);
    return next >= 10 && next <= 65 ? (int)next : (int)ram_s32(RAM_LEVEL_ID);
}

/** @brief Return the track of a stream from its start LBA and XA channel, -1 when it lies before every track.
 *
 * It is m_CurrentTrack when the stream is on that track's channel and inside
 * its range, which a custom song can stretch over the files behind it.
 * Else, since a mod can move m_CurrentTrack while a stream runs, the file
 * decides: the XA files lie in ascending order on the disc, so it is the last
 * one that begins at or before the LBA.
 * @param sector The stream's start LBA.
 * @param chan The XA channel the filter selects. */
static int stream_track(int sector, int chan) {
    if (chan < 0 || chan >= MUSIC_CHANNELS) return -1;
    const int32_t cur = ram_s32(RAM_CDMUSIC);
    if (cur >= 0 && cur < MUSIC_TRACKS && cur % MUSIC_CHANNELS == chan) {
        const uint32_t row = RAM_MUSIC_TABLE + 8u * (uint32_t)cur;
        if (ram_s32(row) > 0 && sector >= ram_s32(row) && sector < ram_s32(row + 4u)) return (int)cur;
    }
    for (int t = MUSIC_TRACKS - MUSIC_CHANNELS; t >= 0; t -= MUSIC_CHANNELS) {
        const int32_t start = ram_s32(RAM_MUSIC_TABLE + 8u * (uint32_t)t);
        if (start > 0 && sector >= start) return t + chan;
    }
    return -1;
}

void spyro1_music_route_find(int sector, int chan, psyq_music_route_t* out) {
    out->track = stream_track(sector, chan);
    out->custom_path = openpete_mods_custom_music_for(music_level_id(), NULL);
    out->track_lba = track_start(out->track);
}

/** @brief Give a track the end LBA its song needs: a custom song's length, else the retail one.
 *
 * The game restarts a track when its position passes m_MusicTable's end. A
 * custom level's track keeps its donor's number, so the end is moved to the
 * song's length, 150 sectors per second (37.8 kHz stereo XA takes 18.75
 * sectors a second, one in eight of the interleave). The retail end is the
 * one MusicInitialize computes from D_8006EEDC, not the one found in the
 * table, which a savestate can bring in already moved. Without a registered
 * custom level nothing is stored.
 * @param track The track, 0 to 47.
 * @param song_sec The custom song's length in seconds, 0 for none. */
static void track_end_set(int track, double song_sec) {
    if (openpete_mods_custom_count() == 0) return;
    const uint32_t row = RAM_MUSIC_TABLE + 8u * (uint32_t)track;
    const int32_t start = ram_s32(row);
    ram_put_s32(row + 4u, start + (song_sec > 0.0 ? (int32_t)lround(song_sec * 150.0)
                                                  : ram_s32(RAM_TRACK_LENGTHS + 4u * (uint32_t)track)));
}

void spyro1_music_route(int sector, psyq_music_route_t* out) {
    (void)sector;
    const int32_t cur = ram_s32(RAM_CDMUSIC);
    const int level = music_level_id();
    double song_sec = 0.0;
    out->track = cur >= 0 && cur < MUSIC_TRACKS ? (int)cur : -1;
    out->custom_path = openpete_mods_custom_music_for(level, &song_sec);
    out->track_lba = track_start(out->track);
    if (out->track >= 0) {
        track_end_set(out->track, out->custom_path ? song_sec : 0.0);
        /* The game's easter-egg tables have no row for the free slot's index
         * 35, and a custom level does not change to a retail song in play. */
        if (out->custom_path) ram_put_s32(RAM_EASTER_TICKS, 0x7FFFFFFF);
    }
    if (out->custom_path && !openpete_speculative && !openpete_replaying)
        OPL_INFO_F("music", "custom-level song for level %d: %s (%.1fs loop)", level,
                   out->custom_path, song_sec);
}
