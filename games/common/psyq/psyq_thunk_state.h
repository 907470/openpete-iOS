/* games/common/psyq/psyq_thunk_state.h - the guest-mutated latches of the shared
 * PSYQ thunk layer, packed for the savestate's game-extra payload.
 *
 * A thunk latch is host state a guest call set and a later guest call or the
 * music route depends on: the CD-ready and VSync callback vaddrs, the drive
 * mode and XA filter, the interrupt-callback table and the DMA-callback table.
 * A rolled-back speculative tick that ran transition code leaves them on the
 * abandoned branch unless they travel with the snapshot, and the committed
 * timeline's next read then routes down the wrong path.
 *
 * Not packed: the CD and SPU main volumes (host gain only: a load from a
 * file takes them from the restored SPU, psyq_music_state_loaded; a rewind
 * past a fade holds the post-fade gain until the guest's next fader write). The
 * virtual music head is in the core CD section already.
 *
 * Layout, little-endian words, PSYQ_THUNK_STATE_BYTES total. The raw
 * latches (callback vaddrs and tables, drive mode, filter, head and deferred
 * read, pad countdowns and buffers) are the row table k_pack_rows in
 * psyq_thunks.cpp, one row per latch at its word; the other words:
 *   [0]      pack_ver (PSYQ_THUNK_STATE_PACK_VER)
 *   [31..32] song           the music stream's song (music_stream.h); 0 in a
 *                           file of a build without it: the load looks it up
 *   [33..37] reserved, written 0
 *   [51]     crit           the interrupted code's critical-section flag
 *                           (the delivery in progress holds it saved)
 *   [54]     dropped        D: VBLANKs the schedule position counts that the
 *                           CPU has not taken, as int32
 *   [55]     pad_flags      bit 0: the controller took no command at the
 *                           previous VBLANK; bit 1: pad_last holds an
 *                           exchange; bit 2: the previous vsync's command
 *                           carried no pad data
 *   [58]     pad_vs_flags   the verdicts of the VBLANK in progress, taken
 *                           before its yield and read after it: bit 0 card
 *                           free, 1 reference known, 2 reference command,
 *                           3 pad command, 4 pad data, 5 card held at the
 *                           previous VBLANK, 6 fresh
 */
#ifndef OPENPETE_PSYQ_THUNK_STATE_H
#define OPENPETE_PSYQ_THUNK_STATE_H

#include <stdint.h>
#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#ifdef __cplusplus
extern "C" {
#endif

#define PSYQ_THUNK_STATE_PACK_VER 12u
#define PSYQ_THUNK_STATE_WORDS    62u
#define PSYQ_THUNK_STATE_BYTES    (PSYQ_THUNK_STATE_WORDS * 4u)
#define PSYQ_THUNK_STATE_RESERVED_FIRST 33u
#define PSYQ_THUNK_STATE_RESERVED_LAST  37u

/** @brief Return the byte length of a pack whose first word is `ver`.
 *
 * @param ver A pack_ver.
 * @return The pack's length in bytes, or 0 for a version this layer does
 *         not know. */
uint32_t psyq_thunk_state_bytes_for(uint32_t ver);

/** @brief Return the byte length of a pack this layer writes.
 *
 * @return PSYQ_THUNK_STATE_BYTES. */
uint32_t psyq_thunk_state_size(void);
/** @brief Write the latches to `dst` as a pack of the current pack_ver.
 *
 * The layout is the one in this file's header comment; the reserved words
 * are written 0.
 * @param dst Buffer of at least PSYQ_THUNK_STATE_BYTES bytes. */
void     psyq_thunk_state_save(void* dst);   /* dst has PSYQ_THUNK_STATE_BYTES */
/** @brief Restore the latches from a pack of the current pack_ver.
 *
 * @param src The pack.
 * @param size Bytes available at `src`.
 * @return 0 when applied; -1 when the latches were left alone (`size`
 *         shorter than the pack, or a pack_ver
 *         psyq_thunk_state_bytes_for does not know). */
int      psyq_thunk_state_load(const void* src, uint32_t size);

/** @brief Restore the latches from a savestate's game-extra payload, the descriptor's state_extra_load of a game whose payload is the pack alone.
 *
 * A payload psyq_thunk_state_load does not apply leaves the latches alone.
 * @param src The payload.
 * @param size The payload's length in bytes. */
void     psyq_thunk_state_extra_load(const void* src, uint32_t size);

/** @brief Overwrite every latch the pack covers with a value no guest registration produces.
 *
 * Every byte of each raw latch is XORed with 0xA5, the critical-section
 * flag and each bit-field flag negated and the dropped count offset, so a
 * save after it differs from the save before it in every word but pack_ver
 * and the reserved words, and in every bit of words 55 and 58. */
void     psyq_thunk_state_scramble(void) OP_REQUIRES(sim);
/** @brief Run the latch pack's round-trip check.
 *
 * Saves, scrambles, saves, loads the first image, and saves again. The
 * check passes when the first and last images match and the scrambled image
 * differs from the first in every word but pack_ver and the reserved words,
 * and in every bit of words 55 and 58; the verdict is logged.
 * psyq_ResetGraph runs it once when OPENPETE_THUNK_STATE_SELFTEST is set and
 * not "0", then exits the process.
 * @return 0 on pass, -1 on failure. */
int      psyq_thunk_state_selftest(void) OP_REQUIRES(sim);

/** @brief Advance the XA decoder to the drive head over the `wait` VBLs the SPU is about to render, after reconciling the host's music with the guest's stream on a committed tick.
 *
 * The decoder is pumped only while the guest streams music and the host
 * plays that same stream: a CdlReadS a speculation issued has not started
 * host audio, and its head must not drive the decoder of the stream before
 * it. The head's position at the render's current sample is the position
 * `wait` VBLs ago; a matching sector plays from when the head has read it.
 * @param wait VBLs the VBL body is about to render. */
void     psyq_cd_stream_pump(int wait) OP_REQUIRES(sim);

/** @brief Make the host's music follow a loaded state file: the restored stream's song is found (music_stream_loaded), and a WAV override plays at the restored volume.
 *
 * @param id The state's id, not read: the song's own id is in the pack. */
void     psyq_music_state_loaded(uint64_t id) OP_REQUIRES(sim);

/** @brief Set the SPU's left and right CD volume registers, and the WAV override's gain with them, as a guest SpuSetCommonAttr with the two CD volume bits does.
 *
 * Reads and writes no guest RAM.
 * @param volume The register value of both sides, 0 to 0x7FFF. */
void     psyq_spu_cd_volume_set(int16_t volume);

/* The thunk layer's row of the game's state stores (openpete_state_stores.h). */
#define PSYQ_MUSIC_STATE_STORE { "music", OPENPETE_STORE_REBUILD, psyq_music_state_loaded, NULL }

#ifdef __cplusplus
}
#endif

#endif
