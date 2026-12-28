/* games/spyro-1/music_route.h - Spyro 1's music route hooks
 * (psyq_game_hooks_t music_route and music_route_find). */

#ifndef SPYRO1_MUSIC_ROUTE_H
#define SPYRO1_MUSIC_ROUTE_H

#include "psyq/psyq_game_hooks.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Route a streaming read the game issues to m_CurrentTrack and the level's custom song.
 *
 * Every play path writes m_CurrentTrack before its CdlReadS. With a custom
 * level registered, the track's end in m_MusicTable is set to the song's
 * length, or to the retail one when the level has no song. A custom song
 * also holds the easter-egg timer. These guest stores are part of the tick
 * and roll back with a speculation.
 * @param sector The read's start LBA.
 * @param out Receives the track (-1 when the word is out of range), the
 *        custom song's path or NULL, and the track's start LBA. */
void spyro1_music_route(int sector, psyq_music_route_t* out);

/** @brief Find the route of a stream that already runs in guest RAM, storing nothing.
 *
 * The track follows from the stream itself, its file by the start LBA and
 * its place in the file by the channel, since m_CurrentTrack may name the
 * next one by now. The custom song is the level's.
 * @param sector The stream's start LBA.
 * @param chan The XA channel the filter selects.
 * @param out Receives the track, -1 for none, the custom song's path or NULL, and the track's start LBA. */
void spyro1_music_route_find(int sector, int chan, psyq_music_route_t* out);

#ifdef __cplusplus
}
#endif

#endif /* SPYRO1_MUSIC_ROUTE_H */
