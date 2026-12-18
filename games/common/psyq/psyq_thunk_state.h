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
 * Not packed: the CD and SPU main volumes (host gain only; a rewind past a
 * fade holds the post-fade gain until the guest's next fader write). The
 * virtual music head is in the core CD section already.
 *
 * Layout, little-endian words, PSYQ_THUNK_STATE_BYTES total:
 *   [0]      pack_ver (PSYQ_THUNK_STATE_PACK_VER)
 *   [1]      cd_cb      guest CdReadCallback handler vaddr
 *   [2]      vs_cb      guest VSyncCallback handler vaddr
 *   [3]      cd_mode    the drive's mode byte (CdlSetmode)
 *   [4]      cd_filter_file, [5] cd_filter_chan (CdlSetfilter)
 *   [6..16]  intr_cb[11]  interrupt-callback table
 *   [17..23] dma_cb[7]    DMA-callback table
 *   [24]     setloc_sector  last CdlSetloc
 *   [25]     cd_reading     bit 0 while a CdlReadS stream runs, cleared by
 *                           CdlPause, CdlStop or a data read; bit 1 while
 *                           it streams music
 *   [26]     defer_owed     VBLs until the deferred data read completes
 *   [27]     defer_pending  1 while a data read's completion is deferred
 *   [28]     load_budget    VBLs the current level load has left to spend
 *   [29]     load_prev      in-load bit of the previous read
 *   [30]     pad_busy       vsyncs left in libpad's controller command sequence
 *   [31..37] reserved, written 0
 *   [38]     pad_seq        length of that sequence
 *   [39..40] defer_rec/vbl  the reference's completion record and VBLANK
 *                           of the deferred read under the schedule
 *   [41..42] defer_clock    that completion's clock value on the reference,
 *                           low word first
 *   [43]     defer_stream   1 while the deferred read is a drive-timed
 *                           stream read
 *   [44]     pause_owed     VBLs until that read's closing CdlPause
 *                           completes
 *   [45]     spu_clk_frac   remainder of the SPU's samples per VBL, in
 *                           1/715909 samples
 *   [46]     head_lba       the drive head's rest LBA, or the LBA a moving
 *                           head reaches at head_t
 *   [47..48] head_t         when a moving head reaches head_lba, in
 *                           1/30000 VBL, low word first
 *   [49]     head_rate      0 idle, 1 single speed, 2 double speed
 *   [50]     head_speed     speed factor of the last read or play
 *   [51]     crit           the interrupted code's critical-section flag
 *                           (the delivery in progress holds it saved)
 *   [52]     latched        1 while a held VBLANK waits for the flag to clear
 *   [53]     latch_key      that VBLANK's reference index
 *   [54]     dropped        D: VBLANKs the schedule position counts that the
 *                           CPU has not taken, as int32
 *   [55]     pad_flags      bit 0: the controller took no command at the
 *                           previous VBLANK; bit 1: pad_last holds an
 *                           exchange; bit 2: the previous vsync's command
 *                           carried no pad data
 *   [56..57] pad_last       the first pad buffer as the last exchange with
 *                           pad data left it, which libpad rewrites at a
 *                           vsync whose exchange returned none
 *   [58]     pad_vs_flags   the verdicts of the VBLANK in progress, taken
 *                           before its yield and read after it: bit 0 card
 *                           free, 1 reference known, 2 reference command,
 *                           3 pad command, 4 pad data, 5 card held at the
 *                           previous VBLANK, 6 fresh
 *   [59]     pad_vs_key     that VBLANK's reference index
 *   [60..61] pad_vs_prev    the first pad buffer as the game left it before
 *                           that VBLANK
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
#define PSYQ_THUNK_STATE_RESERVED_FIRST 31u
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
 * Callback slots get distinct odd vaddrs, the XA filter fields values
 * outside 0..255, the mode byte its complement, the counters distinct
 * sentinels and each flag its negation, so a save after it differs from a
 * save of guest-produced state in every word but pack_ver and the reserved
 * words, and in every bit of words 55 and 58. */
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

#ifdef __cplusplus
}
#endif

#endif
