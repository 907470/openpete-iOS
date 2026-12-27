/* openpete_cdrom_mmio.h - the CD-ROM controller's registers for a game that
 * drives the controller itself (core/psx/cdrom_mmio.c). */
#ifndef OPENPETE_CDROM_MMIO_H
#define OPENPETE_CDROM_MMIO_H

#include <stdint.h>

#include "openpete_thread_roles.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Read one CD-ROM controller register.
 *
 * Under an active replay, the reference's next read of that register in
 * the current record answers first. Otherwise the model answers: 0x1F801800
 * the index and the FIFO status bits, 0x1F801801 the next response byte,
 * 0x1F801802 0 (sector data reaches the game through libcd's thunks), and
 * 0x1F801803 the interrupt flag or enable register, by index, with the top
 * three bits set.
 * @param phys Physical address.
 * @param out Receives the byte.
 * @return 1 when @p phys is one of 0x1F801800 to 0x1F801803, else 0. */
int  openpete_cdrom_mmio_read8(uint32_t phys, uint8_t* out);
/** @brief Write one CD-ROM controller register: index, command, parameter, interrupt enable, or acknowledge.
 *
 * @param phys Physical address.
 * @param value Byte written.
 * @return 1 when @p phys is one of 0x1F801800 to 0x1F801803, else 0. */
int  openpete_cdrom_mmio_write8(uint32_t phys, uint8_t value);

/** @brief Advance the model's VBL count and raise the queued interrupt now due.
 *
 * At most one interrupt is raised per call: the queue's head, when it is
 * due and no interrupt is unacknowledged.
 * @param vbls VBLs elapsed since the previous call. */
void openpete_cdrom_mmio_vbl(uint32_t vbls);

/** @brief Load a golden's `.cdirq` sibling and switch the controller to replay.
 *
 * Reads `<trace_path>.cdirq`, which starts with a `psxtrace-cdirq` line,
 * into its command (C), interrupt (I) and register-read (R) rows;
 * malformed rows are skipped. A file whose first line reads releases
 * the rows of an earlier load and rewinds every cursor into them before
 * its own rows load. An allocation failure releases the rows read so far
 * and leaves the controller out of replay.
 * @param trace_path The golden's path.
 * @return 1 when the file was found and loaded, else 0. */
int  openpete_cdrom_mmio_open(const char* trace_path);
/** @brief Set the lowest instruction address of the game's own controller code.
 *
 * Replay rows whose issuing address is below it, or in the BIOS ROM, are
 * the library's or the BIOS's traffic: libcd's calls are thunked on the
 * host, so the game-command replay skips them.
 * @param pc Instruction address. */
void openpete_cdrom_mmio_set_raw_pc_min(uint32_t pc);

/** @brief A command as libcd sends it to the drive: its byte and the parameter bytes before it. */
typedef struct {
    uint8_t cmd, nparam, param[4];
} openpete_libcd_command_t;

/** @brief Pass over the library's commands of the current record that the reference sent before a VBLANK.
 *
 * Called at a CdRead with the VBLANK the reference issued that read at. A
 * CdlPause sent while the drive still seeks to a read's first sector is refused
 * (INT5, 0x80); libcd's read callback takes the refusal for the read's own and
 * sends CdlPause, CdlSetloc, CdlSetmode and CdlReadN again. openpete's drive
 * refuses nothing, so those rows answer no command of its own, and none of them
 * may answer the next read.
 * @param vbl The VBLANK; a command sent at it or later stays. */
void openpete_cdrom_mmio_libcd_pass_before(uint32_t vbl);

/** @brief Copy the reference's response to libcd's next equal command in the current record.
 *
 * For a thunk that answers a query the drive answered on the reference. A row
 * answers a command of the same byte and the same parameters only.
 * Library rows (issued below the raw-site minimum) of earlier records are
 * commands openpete never issued and are skipped. The first interrupt's
 * response is copied; the row's last interrupt sets what the
 * libcd_last_done and libcd_last_irq queries return; the row is then
 * consumed. A row the drive never answered, since the next command came first,
 * is passed over and gives no response, so that the next equal command meets its
 * own row.
 * @param c The command.
 * @param out Receives the response, up to 16 bytes.
 * @param n_out Receives the response length.
 * @return 1 when a row with at least one interrupt was consumed; 0 when
 *         none matches or replay is not active. */
int  openpete_cdrom_mmio_libcd_response(const openpete_libcd_command_t* c, uint8_t* out, uint32_t* n_out);
/** @brief Compare the sector a CdlReadS starts at with the reference's last CdlSetloc before the same command; another one fails the schedule.
 *
 * On the reference libcd sends the CdlSetloc of a CdlReadS that carries a
 * position itself; openpete's sends none, so that row answers no command and
 * nothing else compares where a music track starts. A CdlReadS the reference
 * did not send fails the schedule too, save one: a recording whose last two
 * commands are a CdlSetloc and a CdlSetfilter ends before the CdlReadS they
 * prepare, and the first one with that sector and that filter after them is it.
 * @param answered Whether the last openpete_cdrom_mmio_libcd_response() was this command's and hit.
 * @param sector The first sector read, an LBA.
 * @param file The drive's filter: the file.
 * @param chan The drive's filter: the channel. */
void openpete_cdrom_mmio_libcd_stream(int answered, int32_t sector, int file, int chan) OP_REQUIRES(sim);
/** @brief Return the VBL of the last interrupt of the command the last openpete_cdrom_mmio_libcd_response() hit consumed, its completion on the reference.
 *
 * @return The VBL, 0 before any hit. */
uint32_t openpete_cdrom_mmio_libcd_last_done_vbl(void);
/** @brief Return the record that last interrupt was recorded in, between the anchor hits of that index and the next.
 *
 * @return The record index, 0 before any hit. */
uint32_t openpete_cdrom_mmio_libcd_last_done_rec(void);
/** @brief Return the status byte of that last interrupt's response, or of the first response when the last is empty.
 *
 * @return The status byte, 0 before any hit. */
uint8_t  openpete_cdrom_mmio_libcd_last_done_status(void);
/** @brief Report one interrupt of the command the last openpete_cdrom_mmio_libcd_response() hit consumed.
 *
 * @param idx 0-based interrupt index.
 * @param rec Receives the record it was recorded in.
 * @param vbl Receives its VBL.
 * @param irq Receives its cause (INT number).
 * @param status Receives its response's first byte, 0 for an empty one.
 * @return 1, or 0 past the command's interrupts or before any hit. */
int      openpete_cdrom_mmio_libcd_last_irq(uint32_t idx, uint32_t* rec, uint32_t* vbl, uint8_t* irq, uint8_t* status);

/** @brief Return the loaded disc image's sector count, 0 when none is loaded.
 *
 * The table answer to GetTD 0 is this count + 150 as the lead-out.
 * @return PsyCross's g_cdNumFrames, floored at 0. */
uint32_t openpete_cdrom_mmio_disc_sectors(void);

/* The controller's register state and interrupt queue, fixed layout, as a
 * savestate carries it: a game that drives the controller itself polls the
 * flag register across VBLs, so an interrupt queued before a save is raised
 * after the load at the VBL count it was due. The replay cursors are not
 * carried: a load is refused while the reference's schedule runs. */
#define OPENPETE_CDROM_MMIO_FIFO  16
#define OPENPETE_CDROM_MMIO_QUEUE 8
typedef struct {
    uint32_t due;                               /* VBL count it may be raised from */
    uint8_t  irq, n;                            /* INT number, response length */
    uint8_t  resp[OPENPETE_CDROM_MMIO_FIFO];
    uint8_t  pad[2];
} openpete_cdrom_mmio_pending_t;
typedef struct {
    uint32_t vbl;                               /* the model's VBL count */
    uint32_t param_n, resp_n, resp_head, queue_n;
    uint8_t  index, irq_enable, irq_flag, last_cmd;
    uint8_t  param[OPENPETE_CDROM_MMIO_FIFO];
    uint8_t  resp[OPENPETE_CDROM_MMIO_FIFO];
    openpete_cdrom_mmio_pending_t queue[OPENPETE_CDROM_MMIO_QUEUE];
} openpete_cdrom_mmio_state_t;

/** @brief Copy the controller's register state, response FIFO and interrupt queue into @p out.
 *
 * @param out Receives the state; every byte is written, padding zeroed. */
void openpete_cdrom_mmio_state_save(openpete_cdrom_mmio_state_t* out);
/** @brief Replace the controller's register state, response FIFO and interrupt queue with @p in.
 *
 * Counts beyond the FIFO or queue capacity are clamped to it.
 * @param in The state a save wrote. */
void openpete_cdrom_mmio_state_load(const openpete_cdrom_mmio_state_t* in);

/** @brief Log the controller's exit counters.
 *
 * Prints nothing when the game issued no command and no library query was
 * answered. Otherwise reports commands (replayed from the reference, answered
 * from the table), register reads (replayed, answered by the model, the
 * reference's unmade) and library queries (answered, unmade). */
void openpete_cdrom_mmio_summary(void);

#ifdef __cplusplus
}
#endif
#endif
