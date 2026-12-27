/* core/include/openpete_input_log.h - per-VBL input log, the single source
 * of truth for "what pad state was latched at VBL index i of this session".
 *
 * Producer: the host loop (run.c) appends once per VBL the game fiber
 * consumed on a ticked iteration (the same `ticks`-copies expansion the
 * bk2 recorder used before the lift-out - both VBLs of a gameplay tick
 * carry the tick-latched bits, preserving the tick-quantized semantics the
 * bk2 corpus was validated under). Always on; one record per VBL carries
 * every pad slot, sizeof(openpete_input_rec_t) = 32 bytes (4 ports of 8 bytes,
 * padded) per VBL ≈ 6.9 MB/hour at 59.826 VBL/s.
 *
 * Consumers:
 *   - bk2_record: serializes entries [begin_idx, count) into the movie.
 *   - rewind driver: replays entries forward from a
 *     keyframe, and truncates the log after a restore (it KNOWS its
 *     restores rewind this session's own timeline - that's why truncation
 *     is an explicit API and NOT an openpete_discontinuity subscriber: an
 *     arbitrary savestate load is a foreign timeline, where truncating
 *     would fabricate a bogus input history; bk2_record's finalize-on-load
 *     guard handles that case instead).
 *   - api->pad_read: the staged record, inside the tick (see Staging below).
 *
 * Entries use bk2 axis order (LX, LY, RX, RY) - the recorder's storage
 * order, converted from the PSX pad buffer's order by the producer.
 *
 * Indices are absolute append counts for the process lifetime (no sliding
 * window yet). If a window is ever needed, add a base offset then - the
 * rewind keyframe ring will define the retention policy.
 */

#ifndef OPENPETE_INPUT_LOG_H
#define OPENPETE_INPUT_LOG_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pad slots the log carries. Slot 0 is player 1, the only slot the retail
 * game reads; slots 1-3 are host-only and reach the guest solely through a
 * mod that decodes them into its own pad buffer. */
#define OPENPETE_PAD_SLOTS 4

typedef struct {
    uint16_t bits;      /* PSX pad bitfield: 1 = released, 0 = pressed */
    uint8_t  axes[4];   /* LX, LY, RX, RY; 128 = centre */
    uint8_t  present;   /* 1 = a device drove this slot at this VBL */
} openpete_input_port_t;

typedef struct {
    openpete_input_port_t port[OPENPETE_PAD_SLOTS];
} openpete_input_rec_t;

/** @brief Reset a port to the canonical empty slot.
 *
 * Every button released (bits 0xFFFF), all four axes centred (128), and
 * present 0.
 * @param p the port to clear; must not be NULL. */
void input_port_clear(openpete_input_port_t* p);

/* --- Staging -------------------------------------------------------------
 *
 * The record for the tick that is ABOUT to run. Producers fill it before the
 * yield; `input_log_append_staged` commits it after. It exists because the
 * log entry for tick T is appended once T has already executed, so a
 * consumer running INSIDE T cannot read T's entry - it reads the staged
 * record instead, and gets the same bytes the log will carry. They are the
 * bytes the game sees too, except on a VBLANK whose controller exchange
 * brought no pad data: the game then sees them one VBLANK later. The identity
 * is what makes a slot read reproduce under record, replay, rewind and
 * runahead alike.
 *
 * Slot 0 is staged from the pad override channel, which every producer
 * (live host decode, bk2 replay, the rewind burst, the settings menu) has
 * already stamped by then. The log stores for slot 0 the pad the host wrote
 * into the guest's buffer, the stamped channel, and not the buffer after the
 * tick: a replay goes through the same write, and the game or libpad can
 * have put other bytes in the buffer by then. */

/** @brief Reset the staged record to empty ports and stamp the VBL of the tick about to run.
 *
 * Called once per host iteration before any port is staged; the rewind
 * burst calls it again per replayed tick with that tick's VBL before
 * re-staging the logged record.
 * @param vbl the VBL counter value the tick about to run carries. */
void input_log_stage_reset(unsigned vbl);

/** @brief Fill one staged port and mark it present.
 *
 * Does nothing for a slot outside 0 .. OPENPETE_PAD_SLOTS - 1.
 * @param slot pad slot.
 * @param bits PSX pad bitfield, 1 = released.
 * @param axes LX, LY, RX, RY in bk2 order, or NULL for centred sticks. */
void input_log_stage_port(int slot, uint16_t bits, const uint8_t axes[4]);

/* How the pad buffer read back after a tick relates to the staged record. */
typedef enum {
    INPUT_STAGE_MATCH = 0,   /* the buffer holds the staged bytes */
    INPUT_STAGE_GAME_REST,   /* the game stored its rest pad over them */
    INPUT_STAGE_HELD,        /* the VBLANK brought no pad data: the game was shown the last pad */
    INPUT_STAGE_MISMATCH     /* neither: the tick can have read bytes no one staged */
} input_stage_verdict_t;

/** @brief Compare the buttons and axes of two ports.
 *
 * @param a the first port.
 * @param b the second port.
 * @return 1 when they are equal, else 0. */
static inline int input_port_same(const openpete_input_port_t* a, const openpete_input_port_t* b) {
    return a->bits == b->bits && memcmp(a->axes, b->axes, sizeof a->axes) == 0;
}

/** @brief Classify slot 0's pad buffer after a tick against the record staged before it.
 *
 * A demo-playback step of Spyro 2 (func_80012488) and Spyro 3
 * (func_8003A2B0) lends the game's pad buffer to the recorded input and
 * ends by storing a rest pad into it: every button released, all four axes
 * 0x7F, where the host's centred stick is 128. The bytes the host delivered
 * were in the buffer until then, so the stage is right when the delivered
 * pad is the staged one. Spyro 3's pad read stores the same centre over the
 * sticks alone, before it reads them, on the VBL it first finds an analog
 * pad (func_8003A010 calls func_80039E34), which happens after each demo;
 * with no button held the buffer is then the rest pad too. On a VBLANK
 * whose controller exchange brought no pad data libpad shows the game the
 * pad of the last one that did, and the staged pad reaches it a VBLANK
 * later: held, when the buffer is the pad shown. Any other difference is a
 * mismatch, a buffer one unit off the rest pad included.
 * @param staged the staged port.
 * @param delivered the pad the host's last write of the tick put into the
 *        buffer, or NULL when the tick took none.
 * @param shown the pad the game was shown instead of the delivered one, or
 *        NULL when it was shown that one.
 * @param readback the buffer after the tick.
 * @return the verdict. */
static inline input_stage_verdict_t input_stage_verdict(const openpete_input_port_t* staged,
                                                        const openpete_input_port_t* delivered,
                                                        const openpete_input_port_t* shown,
                                                        const openpete_input_port_t* readback) {
    static const openpete_input_port_t rest = { 0xFFFFu, { 0x7F, 0x7F, 0x7F, 0x7F }, 1 };
    if (input_port_same(staged, readback)) return INPUT_STAGE_MATCH;
    if (!delivered || !input_port_same(staged, delivered)) return INPUT_STAGE_MISMATCH;
    if (input_port_same(readback, &rest)) return INPUT_STAGE_GAME_REST;
    if (shown && input_port_same(readback, shown)) return INPUT_STAGE_HELD;
    return INPUT_STAGE_MISMATCH;
}

/** @brief Return the staged record.
 *
 * @return the staged record; never NULL. */
const openpete_input_rec_t* input_log_staged(void);

/** @brief Return the VBL the staged record was stamped with by input_log_stage_reset.
 *
 * A tick re-executed under runahead speculation reads the record staged for
 * the last committed tick, so this is that tick's VBL, not the speculative
 * one.
 * @return the stamped VBL. */
unsigned input_log_staged_vbl(void);

/** @brief Append the staged record as one VBL entry.
 *
 * Capacity starts at 16384 entries and doubles. A failed reallocation is
 * logged and freezes the log: this and every later append return -1 until
 * input_log_reset.
 * @return the entry's index, or -1 when the log is frozen. */
int input_log_append_staged(void);

/** @brief Read one slot of the staged record, the pad bytes of the tick currently executing.
 *
 * @param slot pad slot.
 * @param out receives the port; cleared with input_port_clear when the slot
 *        is out of range.
 * @return 1 when the slot is in range and out is filled, 0 for an
 *         out-of-range slot or a NULL out. */
int input_log_read_slot(int slot, openpete_input_port_t* out);

/** @brief Return the number of entries in the log.
 *
 * @return the entry count, lowered by input_log_truncate. */
int input_log_count(void);

/** @brief Return a log entry by index.
 *
 * @param idx 0 .. input_log_count() - 1.
 * @return the entry, or NULL when idx is out of range. The pointer is valid
 *         until the next append, which may reallocate, or reset. */
const openpete_input_rec_t* input_log_get(int idx);

/** @brief Keep the first count entries and drop the rest.
 *
 * Called after a rewind restore, whose later entries belong to a timeline
 * that no longer runs. A negative count is treated as 0; a count at or
 * above the current count changes nothing.
 * @param count the number of entries to keep. */
void input_log_truncate(int count);

/** @brief Free the log, clear the frozen state, and reset the staged record with VBL 0. */
void input_log_reset(void);

/** @brief Take the log's writer lock, a recursive mutex created on first use.
 *
 * The host loop holds it around each append and the recorder note that
 * follows it, and around a truncate; bk2_record_finalize holds it while it
 * reads the log. A fatal-exit flush on another thread (the stall monitor)
 * takes it and never releases it, so it waits out an append in flight and
 * no append follows the finalize. The host loop never switches fibers while
 * holding it, so a flush on the game fiber finds it free. */
void input_log_lock(void);

/** @brief Release the log's writer lock taken by input_log_lock. */
void input_log_unlock(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_INPUT_LOG_H */
