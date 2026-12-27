/* games/common/psyq/music_stream.h - which song the host plays for the
 * music stream the guest reads.
 *
 * The guest's stream is where its last CdlReadS under an XA mode began: a
 * start LBA, the VBL of the command and the song the game chose for it. The
 * song is the XA filter, a track and perhaps a mod's file; its id travels with
 * every snapshot beside the start (psyq_thunk_state.h), so a restored moment
 * names its own song whatever an abandoned branch chose for the same LBA and
 * VBL. The host follows the guest on committed ticks only: a runahead
 * speculation and a rewind's replay leave the host's music alone. */

#ifndef MUSIC_STREAM_H
#define MUSIC_STREAM_H

#include <stdint.h>
#include "psyq_game_hooks.h"
#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The guest's music stream. */
typedef struct {
    int on;           /* the guest reads one; the rest counts only then */
    int lba, vbl;     /* its CdlReadS */
    int file, chan;   /* the XA filter as it stands; the song keeps the one the stream began with */
    uint64_t song;    /* the id music_stream_begin or music_stream_loaded gave */
} music_guest_t;

/** @brief The host's side: the audio sources and the game's lookup. */
typedef struct {
    void (*start)(const music_guest_t* at, const psyq_music_route_t* song);
    void (*stop)(void);
    /* The song of a stream this process has not seen begin, from guest RAM. */
    void (*find)(const music_guest_t* at, psyq_music_route_t* song);
} music_host_t;

/** @brief Note the song of a stream the guest begins and, on a committed tick, play it.
 *
 * @param host The host's side.
 * @param at The stream; its song is not read.
 * @param song The game's choice for it.
 * @param committed The tick is neither speculative nor replayed.
 * @return The song's id, for the guest's stream to carry. */
uint64_t music_stream_begin(const music_host_t* host, const music_guest_t* at, const psyq_music_route_t* song, int committed) OP_REQUIRES(sim);

/** @brief Make the host's music the guest's stream's on a committed tick; do nothing on another.
 *
 * It stops when the guest reads no stream, and starts the stream's song when
 * the host plays another stream or another song.
 * @param host The host's side.
 * @param at The guest's stream now.
 * @param committed The tick is neither speculative nor replayed. */
void music_stream_follow(const music_host_t* host, const music_guest_t* at, int committed) OP_REQUIRES(sim);

/** @brief Stop the host's music on a committed tick.
 *
 * @param host The host's side.
 * @param committed The tick is neither speculative nor replayed. */
void music_stream_stop(const music_host_t* host, int committed) OP_REQUIRES(sim);

/** @brief Report whether the host plays the guest's stream, whose drive head may then drive the decoder.
 *
 * @param at The guest's stream now.
 * @return 1 when it does, else 0. */
int music_stream_playing(const music_guest_t* at) OP_REQUIRES(sim);

/** @brief Decide the song of the stream a state file brought, and stop the host's music unless it is that stream.
 *
 * A song this process knows is taken by the id in the file. For any other,
 * and for a file without an id, the game looks it up in the restored RAM.
 * @param host The host's side.
 * @param at The restored stream.
 * @return The song's id, for the guest's stream to carry. */
uint64_t music_stream_loaded(const music_host_t* host, const music_guest_t* at) OP_REQUIRES(sim);

/** @brief Return how many seconds into its track a double-speed stream's drive head is: 150 LBA are one second.
 *
 * @param head_lba The head's position.
 * @param track_lba The LBA the track begins at, 0 or less when unknown.
 * @return The seconds; 0 for an unknown start or a head before it. */
double music_stream_seconds_in(int head_lba, int track_lba);

#ifdef __cplusplus
}
#endif

#endif /* MUSIC_STREAM_H */
