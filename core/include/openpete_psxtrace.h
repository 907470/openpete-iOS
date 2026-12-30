/* core/include/openpete_psxtrace.h - streaming .psxtrace v2 oracle verifier.
 *
 * Opens a trace produced by scripts/pcsx-redux-trace.lua and on each
 * advance() reads the next per-frame record's hash array, computes the
 * same hashes from openpete's live RAM via gameplay_hash_compute_ex(),
 * and value-equality-compares them. First divergence is latched: the
 * caller can read first_divergent_* + the oracle/op hash pair to fail.
 *
 * Format spec: tools/psxtrace_format.py.
 *
 * v2 always carries hashes; an optional RAM payload (header flag bit 1)
 * enables per-byte attribution when a hash mismatch fires. Header flag
 * bit 2 adds the FNV-1a-64 of the region table the capture hashed with,
 * bit 3 the git hash of the capturing reference build; open() refuses a
 * trace without bit 2, one whose table hash or region names differ from
 * the registered table, and one carrying a flag bit this reader does not
 * know (its header block would misalign the records).
 */

#ifndef OPENPETE_PSXTRACE_H
#define OPENPETE_PSXTRACE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "openpete_thread_roles.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OPENPETE_PSXTRACE_REGION_NAME_MAX  64
#define OPENPETE_PSXTRACE_MAX_REGIONS      128

/* VBLANKs a region may keep differing after the last read's data is in: the
 * game's own work on it, and the CD commands it sends next. The goldens in use
 * need up to 27, in Spyro 1's level loads; the rest is margin. Every run
 * prints the most it used. */
#define OPENPETE_LOAD_SLACK_VBL 32u

/* One CdRead of a golden: the record it was issued in, and the VBLANK its data
 * was in memory by. */
typedef struct {
    uint32_t rec, end_vbl;
} openpete_load_read_t;

/* A golden's reads in issue order, and how far the run has come through them. */
typedef struct {
    openpete_load_read_t* reads;
    uint32_t n, cap;
    uint32_t next;     /* the first read not yet issued at the last record asked about */
    uint32_t end_vbl;  /* the latest end of the reads issued by then */
} openpete_load_windows_t;

/* One byte written into guest RAM at a record, and guest RAM written to a file
 * at one: the verifier's knobs OPENPETE_PSXTRACE_POKE and _RAM_DUMP. */
typedef struct {
    int      on, addr, value;
    uint32_t record;
} openpete_record_poke_t;
typedef struct {
    int      on;
    uint32_t record;
    char     path[512];
} openpete_record_dump_t;

#define OPENPETE_MEMORY_SPANS 12u

/* The golden's `.mem` rows: one hash per record over pieces of main RAM that
 * lie in no region (core/diag/psxtrace_memory.c). */
typedef struct {
    uint32_t  low[OPENPETE_MEMORY_SPANS], high[OPENPETE_MEMORY_SPANS]; /* RAM offsets, high not in the piece */
    uint32_t  spans, records;
    uint64_t* hash;     /* NULL without the sidecar */
    uint32_t  compared, differed, first, last;
} openpete_memory_rows_t;

typedef struct {
    FILE*       fp;
    const char* path;
    uint32_t    version;
    uint32_t    frame_count;
    uint32_t    flags;
    uint32_t    region_count;
    uint32_t    records_consumed;

    /* PC of the first record - captured during open() by peeking +
     * rewinding. This is the PC the trace was anchored at; the verifier
     * uses it as the default for openpete_psxtrace_anchor_pc, so the
     * caller doesn't have to thread a per-game constant through core/. */
    uint32_t    inferred_anchor_pc;

    /* Region names from the trace header. Used for the divergence message. */
    char region_names[OPENPETE_PSXTRACE_MAX_REGIONS]
                     [OPENPETE_PSXTRACE_REGION_NAME_MAX];
    /* Header blocks: the table hash (flag bit 2) and the capturing build's
     * git hash (flag bit 3; empty string when absent). */
    uint64_t table_hash;
    char     scm_hash[64];

    /* Latched on first divergence of ANY kind (incl. tolerated CD-load
     * transients). Kept for diagnostics / the per-region count summary. */
    int      diverged;
    uint32_t first_divergent_frame;
    int32_t  first_divergent_region;     /* -1 = total-only mismatch */
    uint64_t first_divergent_oracle;
    uint64_t first_divergent_op;
    /* First divergence in a row that is not gameplay_neutral (a strict
     * or cd_load_transient row); the neutral rows diverge by
     * classification and would otherwise own the first-divergence report. */
    /* Under the schedule: the reference's VBLs minus openpete's, cumulative,
     * the records it has been non-zero for, and the long frames seen. */
    int64_t  vbl_deficit;
    uint32_t vbl_deficit_records;
    uint32_t vbl_long_frames;
    /* Every record's VBL stamp (pad2), read ahead at open for the schedule. */
    uint32_t* stamps;
    uint32_t  stamp_count;
    /* Every record's anchor tick (pad1, header flag bit 5: CPU ticks from
     * the stamped VBLANK to the hit), read ahead with the stamps; NULL
     * when the trace carries no anchor ticks. */
    uint32_t* anchor_ticks;
    uint32_t records_skipped;     /* reference records passed over at load-window ends */
    uint32_t records_uncompared;  /* records consumed inside a load window, not compared */
    int      strict_diverged;
    uint32_t first_strict_divergent_frame;
    int32_t  first_strict_divergent_region;

    /* The gate verdict. Set when a region that is NOT cd_load_transient
     * diverges, OR a cd_load_transient region diverges and fails to
     * re-converge within `heal_window` ticks (or is still diverging at
     * EOF). This - not `diverged` - drives the process exit code and the
     * non-keep-going early abort. A run whose only divergences are
     * healing CD-load transients leaves hard_failed == 0. */
    int      hard_failed;
    uint32_t hard_fail_frame;
    int32_t  hard_fail_region;           /* -1 = none latched */
    uint64_t hard_fail_oracle;
    uint64_t hard_fail_op;
    const char* hard_fail_reason;        /* "non-transient" | "unhealed" */

    /* Per-region CD-load-transient heal tracking. transient_open_frame[r]
     * is the tick at which the current unhealed transient burst in region
     * r began, or -1 if r is currently matching. Tolerance window in
     * ticks (default 600, env OPENPETE_PSXTRACE_HEAL_WINDOW). */
    int64_t  transient_open_frame[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint64_t transient_healed_bursts;    /* cd_load_transient bursts that healed */
    /* Load spans: a record is inside one when the reference issued a
     * CdRead at it (the `.loads` sidecar) or a burst that opened inside a
     * span is still open. A cd_load_transient burst that opens outside a
     * span is a gameplay burst: tolerated by the same heal window, counted
     * per region and held to the row's ratchet list. */
    uint8_t  transient_is_load[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint32_t load_bursts_open;
    uint64_t gameplay_bursts;
    uint32_t per_region_gameplay_bursts[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint64_t neutral_bursts;             /* gameplay_neutral / host_precision bursts */
    uint32_t heal_window;

    /* OPENPETE_PSXTRACE_LOAD_WINDOWS=1: a region may differ only inside the
     * windows the golden's reads give (openpete_load_window_contains); any
     * divergence outside them hard-fails (reason "outside-load-window"). Inside
     * them each region keeps its class's rule. */
    int      load_windows_on;
    openpete_load_windows_t load_windows;
    openpete_memory_rows_t  memory;
    openpete_record_poke_t  record_poke;
    openpete_record_dump_t  record_dump;
    int      load_window_open;
    uint32_t load_window_first;
    uint32_t load_window_diverged;
    uint32_t load_windows_closed;
    uint32_t load_slack_used;            /* largest use, and the record it was at */
    uint32_t load_slack_rec;

    /* Per-record VBL stamps (header flag bit 4: the trace's pad2 is the
     * reference's VBLANK count at the hit; openpete stamps its own
     * `openpete_vbl` at the same hit). Absolutes differ by the boot offset,
     * so the per-record deltas are compared. OPENPETE_PSXTRACE_VBL_POLICY:
     * `exact` hard-fails the first differing delta (reason "vbl-delta"),
     * `log` (default) counts them. Both sides' delta histograms are kept
     * for the summary; bin 16 collects every delta >= 16. */
    int      has_vbl_stamps;
    int      vbl_policy_exact;
    uint32_t prev_trace_vbl;
    int32_t  prev_op_vbl;
    uint64_t vbl_delta_mismatches;
    uint32_t first_vbl_mismatch_frame;
    int32_t  first_vbl_mismatch_trace, first_vbl_mismatch_op;
    uint64_t vbl_hist_trace[17];
    uint64_t vbl_hist_op[17];

    /* Engagement: records on which each region's oracle hash differed from
     * the previous record's. A region at zero over the run is named in the
     * summary; without `constant_ok` on its manifest row the summary line
     * reads `zero-change regions unjustified:` and the gate script fails. */
    uint64_t per_region_change_count[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint64_t prev_oracle_per[OPENPETE_PSXTRACE_MAX_REGIONS];

    /* Counts since open. */
    uint64_t frames_compared;
    uint64_t hashes_diverged;            /* per-region mismatches across run */
    uint64_t per_region_diverge_count[OPENPETE_PSXTRACE_MAX_REGIONS];
    /* The first and last record each region differed at, and a digest over
     * those records and openpete's hash at each: the run's `region row:`. */
    uint32_t per_region_diverge_first[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint32_t per_region_diverge_last[OPENPETE_PSXTRACE_MAX_REGIONS];
    uint64_t per_region_digest[OPENPETE_PSXTRACE_MAX_REGIONS];
    /* The same digest over the region's open burst alone. */
    uint64_t transient_digest[OPENPETE_PSXTRACE_MAX_REGIONS];

    /* If header has RAM payload, last record's RAM is staged here and the
     * caller can byte-diff against live g_ram for attribution. NULL when
     * the trace is hash-only (typical). */
    uint8_t* ram_buf;                    /* malloc'd once, reused */

    /* Coarse terminal verdict written from the dispatch hook so the host
     * loop can observe it without sharing the file pointer:
     *   0 = still running, 1 = EOF reached, 2 = divergence latched
     *   (caller decides whether to honour --psxtrace-keep-going), 3 =
     *   I/O / parse error. */
    int terminal_status;
} openpete_psxtrace_t;

/** @brief Open a reference trace, validate its header against the registered region table, and prime the verifier.
 *
 * Zeroes t, then reads OPENPETE_PSXTRACE_HEAL_WINDOW (ticks, default 600)
 * and OPENPETE_PSXTRACE_VBL_POLICY (`exact` or `log`; any other value
 * fails). The header must carry the PSXTRACE magic, version 2, the PSX RAM
 * size, no unknown flag bits, and a region count that is nonzero, within
 * OPENPETE_PSXTRACE_MAX_REGIONS and equal to the registered table's. The
 * region names must equal the table's row for row, and the header must
 * carry a table hash equal to the registered one. The flagged header
 * blocks (table hash, build id) are read after the names. Opens the
 * CD-ROM MMIO sidecar and the schedule sidecars beside the trace; when a
 * schedule loads and the trace carries VBL stamps, the delta compare is
 * exact unless the policy is `log`. The first record's pc becomes
 * inferred_anchor_pc, and in a hash-only trace with stamps every record's
 * stamp is read ahead and handed to the schedule. The file position is left
 * at the first record. A failure logs its reason, closes the file and frees
 * the RAM buffer; the schedule and CD-ROM MMIO sidecars stay loaded.
 * @param t Verifier state to fill; path is borrowed, not copied.
 * @param path Path of the golden trace.
 * @return 0 on success; -1 on any open, header or table mismatch. */
int openpete_psxtrace_open(openpete_psxtrace_t* t, const char* path);

/** @brief Read the next reference record and compare openpete's region hashes against it.
 *
 * Called at each hash anchor. Checks the record's VBL delta against
 * openpete's when the trace carries stamps, applies the
 * OPENPETE_PSXTRACE_POKE negative control, then hashes every manifest
 * region and compares per region. A mismatch sets @c diverged; a mismatch
 * in a region that is neither transient nor neutral, a CD-load transient
 * that outlives @c heal_window, a VBL-delta mismatch under the exact
 * policy, or a failed schedule sets @c hard_failed, which decides the exit
 * code. A cd_load_transient burst opening outside a load span (no CdRead
 * the reference issued at the record, no load burst open) is a gameplay
 * burst; it, a differing VBL delta and a differing GTE interval set
 * @c hard_failed when the golden's list (openpete_ratchet_load) does not
 * hold their row. Inside a
 * scheduler load window the record is consumed without a compare.
 * @param t Trace opened by openpete_psxtrace_open().
 * @return 1 when a record was consumed, 0 at EOF, -1 on a parse or I/O
 *         error. */
int openpete_psxtrace_advance(openpete_psxtrace_t* t);

/** @brief Settle the trace compare after the last openpete_psxtrace_advance() and log the verifier's end line.
 *
 * When every record was consumed, a CD-load transient still open sets
 * @c hard_failed (reason "unhealed-eof"). When the run ended before the trace did, an open
 * transient is logged as unverified and not promoted. An open burst in a
 * gameplay_neutral or host_precision region is logged and never promoted.
 * Under OPENPETE_PSXTRACE_LOAD_WINDOWS=1 the windows the run closed are
 * logged.
 * Then logs the scheduler, CD-ROM MMIO and GTE summaries and the list's (a
 * listed row a complete run did not produce fails it, reason
 * "ratchet-stale"), the first hard failure, and the `verifier end:` line with the absorbed-transient,
 * gameplay-burst (per region) and neutral-burst counts.
 * @param t Trace opened by openpete_psxtrace_open(). */
void openpete_psxtrace_finalize(openpete_psxtrace_t* t) OP_REQUIRES(sim);

/** @brief Log the run's comparison summary, then settle the trace compare.
 *
 * Logs the summary line (records consumed, records compared, hash
 * mismatches, the first divergent and first non-neutral divergent record),
 * the per-region divergence counts, the regions whose reference hash never
 * changed split by the manifest's constant_ok, and the VBL-delta
 * histograms with the schedule's charges; then runs
 * openpete_psxtrace_finalize, which logs the `verifier end:` line.
 * @param t Trace opened by openpete_psxtrace_open(). */
void openpete_psxtrace_exit_report(openpete_psxtrace_t* t) OP_REQUIRES(sim);

/** @brief Close the trace file and free the RAM payload buffer and the VBL stamp array.
 *
 * The pointers are cleared, so a second call is harmless. The schedule
 * holds the stamp array by pointer and is not told; it stays active with
 * a dangling array until the process ends.
 * @param t Trace opened by openpete_psxtrace_open(). */
void openpete_psxtrace_close(openpete_psxtrace_t* t);

/** @brief Load the reference's schedule from the sidecars beside a golden and activate it.
 *
 * The schedule is the `<trace>.vsync`, `<trace>.loads` and `<trace>.srand`
 * sidecars, consumed in order by the thunk layer while the trace is
 * verified; `.watch`, `.padcmd`, `.sio0` and `.cdsync` are loaded when
 * present. The position starts at the first waited VSync's entry or the
 * first read's issue, whichever is earlier. OPENPETE_SCHED_LOG=path logs
 * every consumed row to path.
 * @param trace_path Path of the golden trace; sidecar paths append their
 *        suffix to it.
 * @return 1 when a .vsync, .loads or .srand sidecar loaded and the schedule
 *         is active, else 0. */
int  openpete_sched_open(const char* trace_path);   /* 1 when any sidecar loaded */
/** @brief Report whether a reference schedule is loaded.
 *
 * Set by openpete_sched_open() and never cleared; a schedule that later
 * failed (openpete_sched_failed) stays active.
 * @return 1 when openpete_sched_open() loaded a schedule, else 0. */
int  openpete_sched_active(void);
/** @brief Report which sidecars of the schedule proper openpete_sched_open() read.
 *
 * Bit 0 is `<trace>.vsync`, bit 1 `<trace>.loads`, bit 2 `<trace>.srand`;
 * a sidecar that is absent, unreadable or carries the wrong magic leaves
 * its bit clear. 0 before openpete_sched_open().
 * @return The bit mask of the sidecars read. */
unsigned openpete_sched_core_loaded(void);
/* The schedule tracks the reference VBLANK count openpete has reached
 * (`pos`). Each consumer returns a target; the thunk layer charges
 * `target - pos` VBLs (one psyq_vbl_body each) and advances pos. */
/** @brief Give the schedule the reference's VBLANK stamp of every trace record.
 *
 * The stamps are the trace's pad2 column, read ahead by the verifier. The
 * array is borrowed, not copied.
 * @param stamps Stamp per record index.
 * @param count Records in stamps. */
void     openpete_sched_set_stamps(const uint32_t* stamps, uint32_t count); /* the trace's pad2 column */
/** @brief Give the schedule the reference's anchor tick of every trace record.
 *
 * The ticks are the trace's pad1 column under header flag bit 5: the CPU
 * ticks from the VBLANK the record's stamp counts to the anchor hit. The
 * array is borrowed, not copied, and indexed like the stamps.
 * @param ticks Anchor tick per record index.
 * @param count Records in ticks. */
void     openpete_sched_set_anchor_ticks(const uint32_t* ticks, uint32_t count);
/** @brief Return the reference VBLANK and anchor tick of a record.
 * @param rec Record index.
 * @param vbl_out Receives the record's VBLANK stamp.
 * @param tick_out Receives the CPU ticks from that VBLANK to the anchor hit.
 * @return 1 when the trace carries both for rec, else 0. */
int      openpete_sched_anchor(uint32_t rec, uint32_t* vbl_out, uint32_t* tick_out);
/** @brief Return the reference's start of the card transfer the driver began on a VBLANK.
 *
 * The `.card` sidecar holds one row per transfer start: the CPU ticks from
 * the VBLANK to the store that marked the transfer active, which the
 * read, write and info handlers' first state makes as the select byte goes
 * out.
 * @param vbl Reference VBLANK the card step ran on.
 * @param off_out Receives the start's tick offset from that VBLANK.
 * @return 1 when the sidecar has a start on vbl, else 0. */
int      openpete_sched_card_start(uint32_t vbl, uint32_t* off_out);
/** @brief Return the reference's step ticks of the card transfer started on a VBLANK.
 *
 * A step is one SIO0 interrupt the card driver serviced after the select
 * byte: a handler state (the store of its byte counter) or a fast-track
 * byte (the store of the fast-track count), as ticks from the store that
 * marked the transfer active, in order.
 * @param vbl Reference VBLANK the card step ran on.
 * @param n_out Receives the number of steps.
 * @return The step ticks, or NULL when the sidecar row carries none. */
const uint32_t* openpete_sched_card_steps(uint32_t vbl, uint32_t* n_out);
/** @brief Return the reference VBLANK count openpete has reached.
 *
 * The position is set when the schedule opens or a consumer first meets it
 * (openpete_sched_pos_known) and advances by openpete_sched_advance_pos.
 * @return The position; 0 until it is known. */
uint32_t openpete_sched_pos(void);

/** @brief Advance the position by vbls reference VBLANKs.
 *
 * Called by the thunk layer after it runs the VBLs a consumer charged. The
 * position moves whether or not it was known.
 * @param vbls VBLANKs to add. */
void     openpete_sched_advance_pos(uint32_t vbls);

/** @brief Count one VBLANK the position advanced over that the CPU did not take (D).
 *
 * Called for a VBLANK a critical section holds. The libetc counter the
 * schedule answers with is position - K - D at every conversion. */
void     openpete_sched_drop_vbl(void);

/** @brief Uncount one dropped VBLANK: the latched VBLANK was taken when the critical section ended. */
void     openpete_sched_take_dropped(void);

/** @brief Return D, the VBLANKs the position counts that the CPU has not taken.
 * @return D; 0 from anchor 0's rebase until a hold. */
int32_t  openpete_sched_dropped(void);

/** @brief Decide what a polling-loop quantum delivers under the schedule: the next VBLANK the reference's rows show taken before its next row point, or nothing.
 *
 * Nothing is due before the first anchor hit, inside a load window, after
 * a schedule failure or past the trace. On the clock row the record's next
 * pending `.vblpos` row is consumed and its VBLANK is the target; on the
 * default row the target is the position plus one when that is at or below
 * the bound the record's next `.vsync` row puts on in-work VBLANKs. Every
 * call is counted (delivered or no row due) for the loop summary line.
 * @param op_insns openpete's classified-loop instructions since the
 *        record's anchor, paired with the clock row's `insns` column.
 * @param target_out Receives the VBLANK to charge to.
 * @return 1 when a VBLANK is due, else 0. */
int      openpete_sched_loop_due(uint64_t op_insns, uint32_t* target_out);

/** @brief Restore D from a savestate.
 * @param d The dropped count the state carried. */
void     openpete_sched_set_dropped(int32_t d);

/** @brief Read the conversions made while D was nonzero, per site, and those that broke counter = position - K - D.
 * @param hits Receives the counts: [0] wait return, [1] VSync(-1) answer, [2] replay row skip, [3] charge target.
 * @param bad Receives the mismatches per site. */
void     openpete_sched_conv_report(uint32_t hits[4], uint32_t bad[4]);

/** @brief Report whether the position has been set.
 *
 * The position is set at openpete_sched_open() to the earlier of the first
 * waited VSync's entry and the first read's issue, or by the first consumer
 * that supplies a VBLANK when neither existed.
 * @return 1 once the position is set, else 0. */
int      openpete_sched_pos_known(void);

/** @brief Answer a VSync(-1) query with the reference's counter for the same read of the record.
 *
 * The answer is the next query row of the current record from call site ra
 * (any site when the sidecar has none); rows before it, whether of an
 * earlier record, behind the position, from another site or from a
 * registration, count as reads openpete did not make, and a waited row
 * ends the search. A row covers a run of equal queries. When the row's
 * VBLANK, its counter plus the capture's constant offset, lies ahead of
 * the position, target_out is that VBLANK and the caller charges up to
 * it. Otherwise, and before the first anchor hit under
 * OPENPETE_SCHED_BOOT_OWN, inside a load window, after a failure, or when
 * no row answers, the answer is the position's counter and target_out is
 * the position.
 * @param ra Call site of the query.
 * @param target_out Receives the reference VBLANK to charge the position
 *        to.
 * @return The counter, or -1 when the schedule is inactive, the position
 *         is unknown, or the sidecar carries no counter. */
int32_t  openpete_sched_query(uint32_t ra, uint32_t* target_out);

/** @brief Answer a VSync(-1) query (openpete_sched_query) and count the comparison its answer is owed from record 1 on.
 * @param ra Call site of the query.
 * @param target_out Receives the reference VBLANK to charge the position to.
 * @return The counter, or -1. */
int32_t  openpete_sched_query_answer(uint32_t ra, uint32_t* target_out) OP_REQUIRES(sim);

/** @brief Return the game-visible counter at the position.
 *
 * The counter is the reference VBLANK count minus the capture's constant
 * offset, the value a waited VSync returns.
 * @return The counter, or -1 when the schedule is inactive, the position is
 *         unknown, or the sidecar carries no counter. */
int32_t  openpete_sched_counter(void);

/** @brief Charge the VBLs before a callback registration to the reference's VBLANK for it.
 *
 * Matches the next registration row of the current record or an earlier
 * one, from call site ra when the sidecar records sites, and marks it
 * consumed. Rows before it stay for their own consumers.
 * @param ra Call site of the registration.
 * @param target_out Receives the registration's VBLANK.
 * @return 1 with target_out set when the row's VBLANK lies ahead of the
 *         position; 0 when the schedule is inactive, failed or without a
 *         position, inside a load window, past the trace's last record,
 *         when no row of the record matches, or when the position is not
 *         behind the row. */
int      openpete_sched_registration(uint32_t ra, uint32_t* target_out);

/** @brief Return the reference record index the next anchor hit produces.
 *
 * Anchor hits from the target hit on count from record 0; the load-window
 * re-alignment offset is added and the result is floored at 0.
 * @return The record index. */
uint32_t openpete_sched_current_record(void);
/** @brief Answer a game read of root counter 2's count register from the reference's `.rcnt2` rows.
 *
 * Takes the next unread row of the current record; rows of records
 * openpete has passed are skipped. Without the sidecar, or with no row
 * left in the record, the caller keeps its own value.
 * @param value_out Receives the count the reference read.
 * @return 1 when a row answered, else 0. */
int openpete_sched_rcnt2_read(uint16_t* value_out);
/** @brief Answer a waited VSync call with the reference VBLANK it returns at.
 *
 * The answer is the return VBLANK of the next waited row of the current
 * record or an earlier one; the query rows skipped to reach it count as
 * reads openpete did not make, and a row whose mode differs records a
 * schedule failure. When the reference made no further waited call before
 * its next anchor hit, the target is that record's stamp and no row is
 * consumed; a stamp at or behind the position records a failure and
 * returns 0. Inside a load window, and before the first anchor hit under
 * OPENPETE_SCHED_BOOT_OWN (record 0's rows skipped), the target is the
 * position plus mode (plus 1 for mode 0). The clock of the answering row
 * is kept for openpete_sched_last_tick. After a schedule failure every
 * consumer answers as it would past the trace, so the waits run under
 * openpete's own count and a run kept going ends instead of spinning.
 * @param mode The VSync mode openpete called with.
 * @param target_out Receives the reference VBLANK to charge the position
 *        to.
 * @return 1 with target_out set; 0 when the schedule is inactive or
 *         failed, openpete is past the trace's last record (counted as
 *         past the trace end), no row or stamp answers, or the position
 *         is unknown inside a window or the boot. */
int  openpete_sched_next_vsync(int mode, uint32_t* target_out);

/** @brief Answer a waited VSync call (openpete_sched_next_vsync) and count the comparison the counter at its return is owed from record 1 on.
 * @param mode The VSync mode openpete called with.
 * @param target_out Receives the reference VBLANK to charge the position to.
 * @return 1 with target_out set, else 0. */
int  openpete_sched_wait_answer(int mode, uint32_t* target_out) OP_REQUIRES(sim);

/** @brief Compare the VBLANKs openpete's own wait would have lasted with the row openpete_sched_next_vsync just consumed.
 *
 * The recorded length is the row's return VBLANK minus its entry VBLANK. A
 * VSync(0) recorded over two, whose return lies less than one VBLANK and
 * 30,000 cycles after its entry, lasted one: it was entered just before a
 * VBLANK. Does nothing when no row answered the wait.
 * @param vbls openpete's own length. */
void openpete_sched_wait_own(int vbls) OP_REQUIRES(sim);

/** @brief Hold the SPU samples play hands over up to a wait's return to the recorded clock at that wait.
 *
 * Called at each return the recording answered, under the clock replay, which
 * runs the SPU on the recorded clock and so hides what play hands over. The
 * VBLANK a wait returned in was taken between the wait's entry and its return,
 * so the samples less that VBLANK's time lie between the samples less the one
 * and less the other. Every wait gives such a span, and as the distance is one
 * constant, all of them hold it.
 * @param samples The sum of what play hands over since the start. */
void openpete_sched_spu_own(uint64_t samples) OP_REQUIRES(sim);

/** @brief Compare openpete's own VBL counter with the recorded answer that replaces it.
 *
 * The recorded side is the schedule's position as the game's counter, for a
 * wait's return too: the value a `.vsync` row stores for a return is the
 * library's HBLANK count. The two count from other starts, so what is compared is their distance,
 * which stays that of the first answer from record 1 on. Before it openpete
 * can hold VBLANKs the reference did not, which the first stamp reconciles.
 * @param query 1 for a query, whose answer openpete_sched_query gave, 0 for
 *        a wait's return, openpete_sched_counter's.
 * @param recorded The answer the game gets, or a negative value for none.
 * @param own The counter openpete would have returned. */
void openpete_sched_counter_own(int query, int32_t recorded, int32_t own) OP_REQUIRES(sim);

/** @brief Write the line that says what of openpete's own VSync was owed a comparison, compared, and different.
 *
 * Owed is every wait, wait return and query the recording answered, the
 * counter's from record 1 on, counted with the answer and apart from what is
 * compared. In flight are the owed answers whose VBLANKs were still being
 * charged: charging yields to the host, which may end the run there, and the
 * game never gets that answer.
 * @param out Receives the line.
 * @param size Its size; 400 bytes hold every line. */
void openpete_sched_own_line(char* out, size_t size);
/** @brief Return the reference's VBLANK stamp at anchor hit record and check the position against it.
 *
 * At record 0 the boot, which ran under openpete's own count, ends: the
 * position is set to the stamp. At a later record a position ahead of the
 * stamp outside a load window records a schedule failure, and a position
 * behind it counts a long frame, charged by the next wait.
 * @param record 0-based reference record index.
 * @param target_out Receives the stamp.
 * @return 1 with target_out set; 0 when the schedule is inactive or failed,
 *         carries no stamps, record is past them, or the position is
 *         unknown. */
int  openpete_sched_anchor_target(uint32_t record, uint32_t* target_out);
/** @brief Answer a CdRead with the next read row's issue and completion VBLANKs.
 *
 * A row whose sector count or destination differs from the issued read,
 * or a read past the sidecar's rows inside the trace's records, records a
 * schedule failure and returns 0; a read past the sidecar's rows after the
 * trace's last record is counted as past the trace end and returns 0. The
 * read's next event bound is the earliest of the following read's
 * issue, the first waited VSync entered at or after this issue, and the
 * next anchor stamp. A read with a recorded completion is asynchronous when
 * a waited VSync entered or a CdSync poll was made between its issue and
 * completion: the completion is deferred to its VBLANK. Otherwise it is synchronous and completes at
 * the later of its completion and the earlier of the bound and the entry
 * of the reference's first VSync call of any mode after the completion
 * clock, when that call lies past record 0: the VBLs up to there are the
 * tick's own work after the read, and that call is the game's next counter
 * sample. A read with no completion
 * callback on the game completes synchronously at the bound, or at its
 * issue when there is none. A read with a recorded completion past record 0
 * that openpete issues off the reference's VBLANK fails the schedule, unless
 * each VBLANK it is behind by is one the `.vblpos` rows deliver after the issue.
 * @param sectors Sectors openpete issued.
 * @param dst Destination address openpete issued.
 * @param issue_vbl_out Receives the reference's issue VBLANK.
 * @param done_vbl_out Receives the completion VBLANK.
 * @param done_rec_out Receives the reference record of the completion, or
 *        of the issue when the read has no completion callback.
 * @param sync_out Receives 1 when the read is charged inside the call, 0
 *        when its completion is deferred.
 * @return 1 with every output set, else 0. */
int  openpete_sched_read(int sectors, uint32_t dst, uint32_t* issue_vbl_out, uint32_t* done_vbl_out, uint32_t* done_rec_out, int* sync_out);
/** @brief Report whether a guest spin may be charged one more VBL: the position is behind the reference's next event.
 *
 * The next event is the next unissued read's issue, the first waited
 * VSync entered at or after the position, or the current record's anchor
 * stamp.
 * A VBL the reference spent in a tick's work before its wait lies below
 * that wait's entry; the wait charges every VBL from its entry on.
 * Off the schedule, inside a load window, before the position is set and
 * after a failure nothing bounds the charge.
 * @return 0 when the position has reached the bound, else 1. */
int  openpete_sched_spin_due(void);
/** @brief Answer an srand call with the reference's next seed.
 *
 * Seeds are consumed in order from the `.srand` sidecar. A call past the
 * last seed records a schedule failure.
 * @param seed_out Receives the seed.
 * @return 1 with seed_out set; 0 when the schedule is inactive, no `.srand`
 *         sidecar loaded, or the seeds are exhausted. */
int  openpete_sched_next_srand(uint32_t* seed_out);
/** @brief Track the load window at an anchor hit and report a record re-alignment when openpete leaves one.
 *
 * The windows come from the golden's `.watch` sidecar under the game's
 * psyq_game_load_window_active predicate; value decides whether openpete is
 * inside one. On leaving a window that the reference left at a later
 * record, the record offset grows by the difference, the VSync rows inside
 * the reference's window are dropped, and skip_to_rec is set; the caller
 * charges the position to that record's stamp and has the verifier skip to
 * it. Leaving a window the reference left earlier, or more windows than the
 * reference saw, records a schedule failure.
 * @param record openpete's current reference record index.
 * @param value The watched word's value at the hit.
 * @param skip_to_rec Receives the reference record where its window ended.
 * @return 1 when a re-alignment is due, else 0. */
int  openpete_sched_anchor_window(uint32_t record, uint32_t value, uint32_t* skip_to_rec) OP_REQUIRES(sim);
/** @brief Report whether openpete is inside a reference load window.
 *
 * The value is the one openpete_sched_anchor_window() last computed from
 * the watched word; 0 before its first call that has load windows.
 * @return 1 while inside a load window, else 0. */
int  openpete_sched_in_load(void);
/** @brief Report whether the reference issued a CdRead at a record, by the `.loads` sidecar's issue column.
 *
 * A linear scan of the sidecar's rows; 0 when no `.loads` sidecar loaded.
 * @param rec Reference record index.
 * @return 1 when at least one `.loads` row has issue record rec, else 0. */
int  openpete_sched_read_issued_at(uint32_t rec);
/** @brief Return the VBLANK the reference issued the next `.loads` read at, without consuming the read.
 * @param vbl_out Receives the VBLANK.
 * @return 1 with it set, 0 when the schedule is inactive or failed or no read is left. */
int  openpete_sched_next_read_issue(uint32_t* vbl_out);
/** @brief Return whether the kernel's controller and card vblank handler ran on reference VBLANK vbl.
 *
 * Read from the `.sio0` sidecar. The BIOS card model holds a pending card
 * timeout back while the reference's handler did not run.
 * @param vbl Reference VBLANK count.
 * @param known Receives 0 when no sidecar covers vbl (none loaded, the
 *        schedule inactive, or outside the recorded range), else 1; may be
 *        NULL.
 * @return 1 when the handler ran or vbl is not covered, else 0. */
int  openpete_sched_sio0_served(uint32_t vbl, int* known);
/** @brief Return whether the kernel's card driver gave a transfer up on reference VBLANK vbl.
 *
 * Read from a `.watch` sidecar of the driver's status word. The abort returns
 * before the pad poll the `.sio0` sidecar tells a run of the handler by, so
 * that one shows the same for an abort and for a vblank the driver never saw.
 * @param vbl Reference VBLANK count.
 * @param known Receives 1 when such a sidecar covers vbl, else 0.
 * @return 1 when the driver gave up on it, else 0. */
int  openpete_sched_card_abort(uint32_t vbl, int* known) OP_REQUIRES(sim);
/** @brief Return whether the controller accepted a command on reference VBLANK vbl.
 *
 * Read from the `.padcmd` sidecar, the vsyncs libpad's command sequence
 * advanced on. Before the first recorded command the game had not started
 * polling, so those vblanks are not covered.
 * @param vbl Reference VBLANK count.
 * @param known Receives 0 when no sidecar covers vbl, else 1; may be NULL.
 * @return 1 when a command was accepted or vbl is not covered, else 0. */
int  openpete_sched_padcmd_at(uint32_t vbl, int* known);
/** @brief Answer a CdSync poll with the reference's value for the same poll of the record.
 *
 * The answer is the next `.cdsync` row of the current record with this mode
 * and call site. Rows of earlier records count as polls openpete did not
 * make; rows of this record with another mode or site ahead of the match
 * are passed over. A row covers a run of n equal polls. The row's clock is kept for openpete_sched_last_tick,
 * which reads 0 when no row answered.
 * @param mode CdSync mode.
 * @param ra Call site of the poll.
 * @param own What openpete answers without the row; one that differs is counted and digested for the summary.
 * @param ret_out Receives the reference's return value.
 * @param target_out Receives the VBLANK the reference's poll returned at.
 * @return 1 with both outputs set; 0 when the schedule is inactive or
 *         failed, no `.cdsync` sidecar loaded, or the record has no such
 *         row left. */
int  openpete_sched_cdsync(int mode, uint32_t ra, int32_t own, int32_t* ret_out, uint32_t* target_out);
/** @brief Answer a SpuIsTransferCompleted poll with the reference's value for the same poll of the record.
 *
 * As openpete_sched_cdsync, from the `.spuxfer` sidecar. The rows give a game
 * that waits in an empty loop as many "not done" answers as the reference
 * gave, so the wait ends where the reference's did. A poll past the record's
 * rows whose last answer at that call site was "not done" fails the schedule.
 * @param mode The call's argument (SPU_TRANSFER_PEEK or SPU_TRANSFER_WAIT).
 * @param ra Call site of the poll.
 * @param own What openpete answers without the row; one that differs is counted and digested for the summary.
 * @param ret_out Receives the reference's return value.
 * @param target_out Receives the VBLANK the reference's poll returned at.
 * @return 1 with both outputs set; 0 as openpete_sched_cdsync. */
int  openpete_sched_spu_transfer(int mode, uint32_t ra, int32_t own, int32_t* ret_out, uint32_t* target_out) OP_REQUIRES(sim);
/** @brief Return the reference's CPU clock at the row the last waited VSync, CdSync or SPU transfer poll was answered from.
 *
 * A reference event recorded with a lower clock value, such as a read's
 * completion callback, preceded that call.
 * @return The clock in CPU cycles, 0 when the last answer came from no
 *         row. */
uint64_t openpete_sched_last_tick(void);
/** @brief Return the reference's CPU clock at the completion callback of the read the last openpete_sched_read answered.
 *
 * @return The clock in CPU cycles, 0 when that read has no recorded
 *         completion. */
uint64_t openpete_sched_read_done_tick(void);
/** @brief Report the call site and clock of the next unanswered CdSync row of the current record without consuming it.
 *
 * The thunk layer delivers a deferred read completion when that row is the
 * game's completion-witness call site at or after the completion's clock.
 * @param ra_out Receives the row's call site.
 * @param tick_out Receives the row's clock in CPU cycles.
 * @return 1 with both outputs set; 0 when the schedule is inactive or
 *         failed, or the record has no row left. */
int  openpete_sched_cdsync_peek(uint32_t* ra_out, uint64_t* tick_out);
/** @brief Report whether the reference polled CdSync again on a VBLANK of the current record before a clock value.
 *
 * The thunk layer holds a deferred read's completion while such a poll is
 * to come: the reference made it before the completion callback ran.
 * @param rec The record; another than the current one has no poll to come.
 * @param vbl The reference's VBLANK.
 * @param before The clock value in CPU cycles.
 * @return 1 when an unanswered row, or calls left of one, qualifies, else 0. */
int  openpete_sched_cdsync_owed(uint32_t rec, uint32_t vbl, uint64_t before);
/** @brief Seek past reference records up to rec, exclusive, so the next advance compares record rec.
 *
 * Each skipped record counts as consumed and skipped. When the trace
 * carries stamps, the previous-VBL stamp follows the skipped records, so
 * the next record's VBL delta is taken against the last skipped one. Stops
 * at the trace's last record. The schedule calls it through
 * openpete_psxtrace_skip_current_to when a load window re-aligns the
 * record index.
 * @param t Trace opened by openpete_psxtrace_open().
 * @param rec Reference record index the next advance reads.
 * @return 0 on success; -1 when the trace is closed, carries RAM payloads
 *         (the seek stride excludes them), or a seek fails. */
int  openpete_psxtrace_skip_to(openpete_psxtrace_t* t, uint32_t rec);
/** @brief Return the record index the active trace's next advance consumes.
 *
 * Defined in run.c against the one trace open per run.
 * @return The number of records consumed, or 0 when no trace is active. */
uint32_t openpete_psxtrace_current_record(void);
/** @brief Skip the active trace forward so its next advance reads record rec.
 *
 * Defined in run.c against the one trace open per run; the thunk layer calls
 * it when a load window re-aligns the record index.
 * @param rec Reference record index the next advance reads.
 * @return The result of openpete_psxtrace_skip_to (0 on success, -1 on
 *         failure), or -1 when no trace is active. */
int      openpete_psxtrace_skip_current_to(uint32_t rec);
/** @brief Read `<trace>.mem`.
 * @param m Receives the rows; holds none when the return is not 1.
 * @param trace Path of the golden trace.
 * @param records The golden's record count.
 * @return 0 without the sidecar, 1 when it was read, -1 when it does not hold one hash for each record. */
int openpete_memory_rows_open(openpete_memory_rows_t* m, const char* trace, uint32_t records);

/** @brief Hash the sidecar's pieces of a RAM image as the reference did.
 * @param m The rows.
 * @param ram Guest RAM.
 * @return The hash. */
uint64_t openpete_memory_hash(const openpete_memory_rows_t* m, const uint8_t* ram);

/** @brief Compare a record's hash with RAM and count it.
 * @param m The rows.
 * @param record The record.
 * @param ram Guest RAM at its anchor.
 * @return 1 when equal or without the sidecar, 0 when not. */
int openpete_memory_rows_compare(openpete_memory_rows_t* m, uint32_t record, const uint8_t* ram);

/** @brief Release the rows.
 * @param m The rows. */
void openpete_memory_rows_close(openpete_memory_rows_t* m);

/** @brief Take from `<trace>.evcb` the words the reference's boot left in the free entries of the kernel's event table.
 *
 * Without the sidecar nothing is done. An entry is free when both tables hold
 * status 0 in it. A word that differs in any other entry, or a sidecar that
 * does not name each word of the table once, refuses the golden: the reason
 * is logged and RAM is left as it was. The words and entries taken are logged,
 * also when there are none.
 * @param trace Path of the golden trace.
 * @param ram Guest RAM, its kernel tables seeded and no game instruction run.
 * @return 0 without the sidecar, 1 when it was taken, -1 when it is refused. */
int openpete_psxtrace_take_events(const char* trace, uint8_t* ram);

/** @brief Record a schedule failure, keeping the first reason.
 *
 * Formats the reason into a 256-byte buffer, truncating, and logs it as an
 * error. Later calls are ignored. Once failed, the consumers answer as they
 * would past the trace.
 * @param fmt printf format of the reason, followed by its arguments. */
void openpete_sched_fail(const char* fmt, ...);

/** @brief Report whether a schedule failure was recorded.
 *
 * @param reason Receives a pointer to the first failure's text, valid for
 *        the process; may be NULL. It is set whether or not a failure was
 *        recorded, and holds an empty string when none was.
 * @return 1 when a failure was recorded, else 0. */
int  openpete_sched_failed(const char** reason);

/** @brief Log one line of the schedule's consumption counters, with the failure reason when one was recorded.
 *
 * Covers waited rows, reads, seeds, the VSync calls and reads past the
 * trace end, queries, registrations, long frames, boot waits, load
 * windows, controller handler vblanks and CdSync polls.
 * Does nothing when the schedule is inactive. */
void openpete_sched_summary(void) OP_REQUIRES(sim);

/* Clock replay. Under OPENPETE_PSXTRACE_CLOCK_REPLAY=1 with `<trace>.vblpos`
 * and `<trace>.spuq` beside the golden, the reference's in-work VBLANKs are
 * delivered at the function entry the reference recorded for them, and the
 * SPU envelope is charged to the reference's exact clock at every wait,
 * poll, query and libspu call instead of a fixed count per VBL. */

/** @brief Report whether the clock replay is on: the knob was set and both sidecars loaded at openpete_sched_open().
 *
 * Latched at openpete_sched_open(); 0 before it.
 * @return 1 when the replay is on, else 0. */
int  openpete_sched_clock_replay(void);
/** @brief Count one per-entry gate hit of addr and return the in-work VBLANK due at it.
 *
 * Counts the entries of every target the current record's `.vblpos` rows
 * name since the record's anchor. When the hit is the k-th entry of the
 * next row's target, every row sharing that point is consumed; a row whose
 * VBLANK the position has already reached is counted as covered.
 * @param addr Guest address of the function entered.
 * @param ra The guest's return address there, for the digest of the deliveries.
 * @param target_out The reference VBLANK to charge to.
 * @return 1 with target_out set when a VBLANK is due here, else 0. */
int  openpete_sched_vblpos_gate(uint32_t addr, uint32_t ra, uint32_t* target_out);
/** @brief Report whether the clock replay holds `.vblpos` rows that end at a game load, or a game store, of a RAM word.
 *
 * Latched at openpete_sched_open(); the word gate is installed over the
 * loads or the stores only then. A golden recorded before stores were named
 * has none of the second.
 * @param store 1 to ask for stores, 0 for loads.
 * @return 1 when the replay is on and has such rows, else 0. */
int  openpete_sched_vblpos_words(int store);
/** @brief Count one guest load or store at addr and return the in-work VBLANK due before it.
 *
 * An access to a RAM word no such row of the golden names returns 0 at
 * once. Otherwise the loads, or the stores, of the word since the record's
 * anchor are counted, and at the k-th the current record's next row for
 * that word and kind is due; rows sharing the point are consumed together.
 * @param store 1 for a store, 0 for a load.
 * @param addr Guest address of the access.
 * @param ra The guest's return address there, for the digest of the deliveries.
 * @param target_out The reference VBLANK to charge to.
 * @return 1 with target_out set when a VBLANK is due here, else 0. */
int  openpete_sched_vblpos_word_gate(int store, uint32_t addr, uint32_t ra, uint32_t* target_out);
/** @brief Consume the `.vblpos` rows whose entry openpete did not reach before an anchor or a wait.
 *
 * At an anchor (bound 0) the rows of every record before the current one
 * are consumed, and the current record's rows whose first entry is the
 * anchor itself (the interrupt landed before the anchor's hash); at a wait
 * charging to bound, the rows whose VBLANK is at or
 * below it. Each consumed row ahead of the position counts as late, each
 * at or behind it as covered. Inside a load window nothing is consumed.
 * @param bound The wait's target VBLANK, or 0 at an anchor.
 * @return The highest VBLANK of the late rows, 0 when none is ahead of the position. */
uint32_t openpete_sched_vblpos_late(uint32_t bound);
/** @brief Match a libspu call to the next unconsumed `.spuq` row of the current record with the same kind, call site and arguments.
 *
 * Rows of earlier records left unconsumed count as unmade; a call with no
 * row counts as unmatched. Inside a load window nothing matches.
 * @param kind 0 SpuSetKey, 1 SpuGetKeyStatus, 2 SpuGetAllKeysStatus, 3 SpuSetVoiceAttr.
 * @param ra The call's return address.
 * @param a0 First argument (on, voice mask, buffer, or voice mask of the attribute).
 * @param a1 Second argument (SpuSetKey voices, SpuSetVoiceAttr mask, else 0).
 * @param tick_out The reference's exact clock at the call.
 * @return 1 with tick_out set when a row matched, else 0. */
int  openpete_sched_spuq(int kind, uint32_t ra, uint32_t a0, uint32_t a1, uint64_t* tick_out);
/** @brief Return the reference's tick of an SPU register access inside the libspu call openpete_sched_spuq last matched.
 *
 * The access is the next unconsumed `.spureg` row of that call with the
 * given kind and unit. Returns 0 when the last openpete_sched_spuq call
 * matched no row or the call has no such access.
 * @param kind 0 KON store, 1 sample-rate (pitch) store, 2 envelope-level (ENVX) load.
 * @param unit The KON half (0 voices 0-15, 1 voices 16-23) for kind 0, else the voice.
 * @param tick_out The reference's exact clock at the access.
 * @return 1 with tick_out set when an access matched, else 0. */
int  openpete_sched_spureg(int kind, int unit, uint64_t* tick_out);
/** @brief Return the exact return clock of the waited `.vsync` row the last openpete_sched_next_vsync consumed.
 *
 * Asked once for every answer of openpete_sched_wait_answer, when the VBLANKs up to it have been charged.
 * @return The row's return tick, 0 when the last call consumed no row. */
uint64_t openpete_sched_wait_tick(void) OP_REQUIRES(sim);
/** @brief Return the exact clock of the query row the last openpete_sched_query answered from.
 *
 * Asked once for every call of openpete_sched_query_answer, when the VBLANKs up to its answer have been charged.
 * @return The row's tick, 0 when the last call answered from no row. */
uint64_t openpete_sched_query_tick(void) OP_REQUIRES(sim);
/** @brief Report and clear the request to re-seed the SPU clock that the schedule raises at open and at every load-window skip.
 * @return 1 when a re-seed was pending, else 0. */
int  openpete_sched_clock_reseed_take(void);
/** @brief Record the exact clock the SPU clock was seeded from, for the summary's count of key-on rows before it.
 * @param tick The seeding row's clock. */
void openpete_sched_clock_seeded(uint64_t tick);

/** @brief Enter a host-initiated guest call: per-entry gate hits inside it are not counted for the clock replay.
 *
 * Bracket every call into guest code that the guest did not make at that
 * point (an interrupt handler, a BIOS service, a host feature calling a
 * guest body), paired with openpete_psxtrace_gate_host_leave(). */
void openpete_psxtrace_gate_host_enter(void);
/** @brief Leave a host-initiated guest call entered with openpete_psxtrace_gate_host_enter(). */
void openpete_psxtrace_gate_host_leave(void);
/** @brief Whether a host-initiated guest call (openpete_psxtrace_gate_host_enter) is running.
 * @return 1 inside one, else 0. */
int openpete_psxtrace_gate_host_active(void);

/* The recompiled module as the runtime is handed it (openpete_recomp_module_get):
 * the process entry attaches it before openpete_run, which seals it. */
OP_SEAL_DECLARE(recomp);

/* GTE hash row. Under OPENPETE_GTE_HASH=1 with a `<trace>.gte` sidecar
 * beside the golden, every gte_execute call is folded into one hash per
 * record interval by the rule the capture's recorder uses (the read view of
 * the 64 registers after each op plus the instruction word, FNV-1a-64 over
 * 32-bit words; a register enters as 0 until the game has changed it), and
 * the verifier compares row k when record k+1 is consumed. Nonzero only
 * while the fold is armed; gte_execute tests it before calling in. */
extern int openpete_gte_hash_on;

/** @brief Fold one executed GTE instruction into the open record interval.
 *
 * Takes the read view of the registers before and after the op, marks a
 * register written when its view changed across the op or since the
 * previous op (a store in between), and folds the instruction word and the
 * 64 post-op values (0 for an unwritten register) into the interval's
 * hash. Writes a dump row when the interval's record lies in the
 * OPENPETE_GTE_HASH_DUMP window.
 * @param cmd The cop2 instruction word.
 * @param pc Guest PC of the instruction.
 * @param pre_data Data registers as stored before the op.
 * @param pre_ctrl Control registers as stored before the op.
 * @param post_data Data registers as stored after the op.
 * @param post_ctrl Control registers as stored after the op. */
void openpete_gte_hash_op(uint32_t cmd, uint32_t pc,
                          const uint32_t pre_data[32], const uint32_t pre_ctrl[32],
                          const uint32_t post_data[32], const uint32_t post_ctrl[32]);

/* Called with the dispatched address on each hit of
 * openpete_psxtrace_anchor_pc (core/psx/dispatch.c); NULL when no verifier
 * is attached. */
extern void (*openpete_psxtrace_dispatch_hook)(uint32_t addr);

/* ---- Tolerated rows (core/diag/psxtrace_ratchet.c) ------------------------
 * The golden's committed list of known differences,
 * games/<game>/manifest/tolerated/<row>.toml, each a row of text that states
 * both sides. */
enum {
    OPENPETE_RATCHET_GTE   = 0,   /* a GTE interval: "REC ops/hash/written ops/hash/written" */
    OPENPETE_RATCHET_VBL   = 1,   /* a VBL delta: "REC reference openpete" */
    OPENPETE_RATCHET_BURST = 2,   /* a gameplay burst: "REGION FIRST LAST digest" */
    OPENPETE_RATCHET_CLASSES = 3
};
/* Bytes of the longest row, its terminator included. */
#define OPENPETE_RATCHET_ROW_MAX 192
/** @brief Read a list of tolerated rows and arm it.
 *
 * file NULL or empty leaves the list unarmed: rows are counted and none
 * fails. file `strict` arms an empty list. Otherwise the TOML file's tables
 * `gte`, `vbl` and `bursts` hold arrays of rows, one per cause. Replaces any
 * list loaded before.
 * @param file Path of the list, `strict`, or NULL.
 * @return 0 on success, -1 when the file is unreadable or malformed. */
int      openpete_ratchet_load(const char* file);
/** @brief Drop the loaded list and the counts, leaving the list unarmed.
 *
 * Frees the list; a later openpete_ratchet_load starts from zero counts. */
void     openpete_ratchet_reset(void);
/** @brief Report whether a list is armed.
 *
 * @return 1 when openpete_ratchet_load armed one, else 0. */
int      openpete_ratchet_armed(void);
/** @brief Count one differing row and look its text up in the list, using up the entry it equals.
 *
 * @param cls OPENPETE_RATCHET_GTE, _VBL or _BURST.
 * @param row The row's text.
 * @return 1 when an unused entry equals the row or no list is armed, 0 when
 *         the row is new and fails the run. */
int      openpete_ratchet_note(int cls, const char* row);
/** @brief Report whether a listed gameplay burst opens at a record.
 *
 * The burst's whole row is known when it heals; this decides at its first
 * record, so that a run stops where an unlisted one opens.
 * @param region The region's name.
 * @param rec The opening record.
 * @return 1 when a listed row begins with both or no list is armed, else 0. */
int      openpete_ratchet_burst_opens(const char* region, uint32_t rec);
/** @brief Log the list's `ratchet:` summary line and, for a complete run, each listed row the run did not produce.
 *
 * @param complete Nonzero when every record was consumed; a run cut short
 *        reports no stale row, since its missing rows may lie past the cut.
 * @return The number of stale rows (0 when complete is 0). */
uint32_t openpete_ratchet_report(int complete);
/** @brief Decide whether a record lies inside a load span.
 *
 * @param read_issued Nonzero when the reference issued a CdRead at the record.
 * @param load_bursts_open cd_load_transient bursts opened inside a span and not yet healed.
 * @return 1 inside a span, else 0. */
int      openpete_ratchet_span_open(int read_issued, uint32_t load_bursts_open);

/** @brief Return the time a read's sectors take at the drive's data rate, rounded up.
 *
 * @param sectors The read's sector count.
 * @param mode The read's CdlMode byte; bit 7 is double speed.
 * @return The time in VBLANKs. */
uint32_t openpete_load_read_vbls(uint32_t sectors, uint32_t mode);
/** @brief Read a golden's load windows from its `.loads` sidecar.
 *
 * @param lw Receives the windows; what it held is not freed.
 * @param trace_path Path of the golden trace.
 * @return The number of reads, or -1 when the sidecar is missing, holds none, or holds them out of issue order. */
int      openpete_load_windows_open(openpete_load_windows_t* lw, const char* trace_path);
/** @brief Decide whether a record lies in the window of a read issued at or before it.
 *
 * Records must be asked about in increasing order.
 * @param lw The windows.
 * @param rec Record index.
 * @param vbl The record's VBLANK stamp in the golden.
 * @return 1 inside a window, else 0. */
int      openpete_load_window_contains(openpete_load_windows_t* lw, uint32_t rec, uint32_t vbl);
/** @brief Return how far a record inside a window lies past the end of the reads that opened it.
 *
 * @param lw The windows, last asked about this record.
 * @param vbl The record's VBLANK stamp in the golden.
 * @return VBLANKs past the end, 0 before it. */
uint32_t openpete_load_window_slack_used(const openpete_load_windows_t* lw, uint32_t vbl);
/** @brief Free the load windows.
 * @param lw The windows. */
void     openpete_load_windows_close(openpete_load_windows_t* lw);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_PSXTRACE_H */
