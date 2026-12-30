/* tests/unit/psxtrace_schedule_test.c - the schedule's account of a CdRead
 * or waited VSync that its sidecars have no row left for.
 *
 * The schedule replays the reference capture's sidecars (`.loads`,
 * `.vsync`) against the trace's per-record stamps. A call past the
 * sidecar's rows after the trace's last record is one the capture stopped
 * before: it is counted as past the trace end and the schedule stays
 * live. The same read inside the records is a call the reference never
 * made, a schedule failure. The bounds cases load the bitmap and card
 * sidecars: a row naming a VBLANK past the bitmap bound, or a card row
 * whose step count would wrap the step table's size, fails that sidecar's
 * load (bounds), and the same sidecars with rows inside the bounds load
 * (bounds-ok). A synchronous read's charge ends at the reference's first
 * VSync call after its completion clock (sync-sample), except in record 0
 * (sync-sample-boot). Under the clock replay an in-work VBLANK whose
 * first game entry is the anchor is due at the anchor hit (vblpos-anchor).
 * A synchronous read's charge stops before the first in-work VBLANK after
 * its completion that the reference took outside the read's spin
 * (sync-spin), and a `.vblpos` row the position already covers does not
 * hold back a later row's gate (vblpos-covered); a row due at a store waits
 * for that store, and one of a recording that names loads alone for the load
 * (vblpos-store, vblpos-store-old); a `.vblpos` file whose rows are not of
 * its version is not loaded (vblpos-columns-1 to -8). Of the rows delivered late,
 * those whose target the reference entered before its next wait, or in an
 * earlier record than the anchor's, are counted (vblpos-missed).
 * A read the game polled CdSync beside is not charged inside the call
 * (read-polled). A read issued off the reference's VBLANK fails the schedule
 * (read-slip-behind, read-slip-ahead), but not where the recording explains it
 * (read-slip-explained) or at the boot (read-slip-boot).
 * A game that waits for an SPU transfer in an empty loop gets as many "not
 * done" answers as the reference gave (spu-transfer); a wait that outlasts the
 * rows (spu-transfer-outlasts) and a row of more polls than a VBLANK has time
 * for (spu-transfer-run) fail the schedule instead of holding the loop.
 * The schedule keeps its state in file statics, so each case runs in its
 * own process (argv[1]: past-end, inside, bounds, bounds-ok, sync-sample,
 * sync-sample-boot, vblpos-anchor, sync-spin, vblpos-covered,
 * vblpos-columns-0 to -8, vblpos-missed, cdsync-owed, cdsync-own, cdsync-own-other, read-polled,
 * read-slip-explained, read-slip-behind, read-slip-ahead, read-slip-boot,
 * spu-transfer,
 * spu-transfer-outlasts or spu-transfer-run).
 */
#include "openpete_psxtrace.h"
#include "openpete_thread_roles.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The trace verifier's anchor counters, which the schedule reads for the
 * current record (record = hits - target + 1), and the anchor address. */
uint32_t openpete_psxtrace_anchor_hits = 0;
uint32_t openpete_psxtrace_anchor_hit_target = 1;
uint32_t openpete_psxtrace_anchor_pc = 0;

/** @brief Accept the root counter 2 reader the schedule installs for an `.rcnt2` sidecar; the cases carry none.
 *
 * @param reader The reader, ignored. */
void openpete_psx_set_root_counter2_reader(int (*reader)(uint16_t*)) { (void)reader; }

static int g_fail = 0;

/** @brief Print a failed check and mark the case failed.
 *
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail = 1;
    }
}

/** @brief Write text to the file path + ext.
 *
 * @param path Trace path the sidecar sits beside.
 * @param ext Sidecar suffix.
 * @param text File contents.
 * @return 1 when written, else 0. */
static int write_file(const char* path, const char* ext, const char* text) {
    char p[512];
    snprintf(p, sizeof(p), "%s%s", path, ext);
    FILE* fp = fopen(p, "wb");
    if (!fp) return 0;
    fputs(text, fp);
    fclose(fp);
    return 1;
}

/** @brief Remove the sidecars and the captured log of a case. */
static void cleanup(const char* path) {
    const char* exts[] = { ".loads", ".vsync", ".cdsync", ".spuxfer", ".padcmd", ".sio0", ".watch", ".card", ".vblpos", ".spuq", ".log" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        char p[512];
        snprintf(p, sizeof(p), "%s%s", path, exts[i]);
        remove(p);
    }
}

/** @brief Run one case and return its exit status.
 *
 * Two records stamped at VBLANK 10 and 20; `.loads` holds one read issued
 * in record 1, `.vsync` one waited row of record 1. The first read and wait
 * consume those rows. The second read is made in record 2 (past-end) or
 * again in record 1 (inside).
 * @param past_end 1 for the past-end case, 0 for the inside case.
 * @return 0 when every check passed, else 1. */
static int run_case(int past_end) {
    OP_ROLE_BIND(sim);
    const char* trace = past_end ? "psxtrace_schedule_test.past-end" : "psxtrace_schedule_test.inside";
    cleanup(trace);
    static const uint32_t stamps[2] = { 10, 20 };
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", "psxtrace-vsync v1\n0 1 0 15 16 1500 1600 0\n"), "write .vsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);

    uint32_t issue = 0, done = 0, done_rec = 0, target = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && issue == 12,
          "the first read takes the sidecar's row");
    check(openpete_sched_next_vsync(0, &target) == 1 && target == 16, "the first wait takes the sidecar's row");

    if (past_end) openpete_psxtrace_anchor_hits = 2;   /* record 2: past the last stamp */
    check(openpete_sched_read(4, 0x80020000u, &issue, &done, &done_rec, &sync) == 0, "the second read finds no row");
    const char* reason = NULL;
    const int failed = openpete_sched_failed(&reason);
    if (past_end) {
        check(!failed, "a read past the trace end is no failure");
        check(openpete_sched_next_vsync(0, &target) == 0, "a wait past the trace end finds no row");
        check(!openpete_sched_failed(NULL), "a wait past the trace end is no failure");
    } else {
        check(failed && reason && strstr(reason, "CdRead 1 beyond the sidecar's 1 reads") != NULL,
              "a read beyond the sidecar inside the records fails the schedule");
    }

    /* The summary line names the counts; capture stderr to read it. */
    char logp[512];
    snprintf(logp, sizeof(logp), "%s.log", trace);
    fflush(stderr);
    check(freopen(logp, "w", stderr) != NULL, "redirect stderr");
    openpete_sched_summary();
    fflush(stderr);
    FILE* fp = fopen(logp, "rb");
    char buf[8192] = { 0 };
    size_t got = 0;
    if (fp) { got = fread(buf, 1, sizeof(buf) - 1, fp); fclose(fp); }
    check(got > 0, "the summary line was written");
    if (past_end) {
        check(strstr(buf, "1 VSync call(s) and 1 read(s) past the trace end") != NULL,
              "the summary counts one wait and one read past the trace end");
        check(strstr(buf, "FAILED") == NULL, "the summary names no failure");
    } else {
        check(strstr(buf, "0 VSync call(s) and 0 read(s) past the trace end") != NULL,
              "the summary counts nothing past the trace end");
        check(strstr(buf, "FAILED: CdRead 1 beyond") != NULL, "the summary names the failure");
    }
    cleanup(trace);
    printf("%s: %s\n", past_end ? "past-end" : "inside", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run a bounds case and return its exit status.
 *
 * `.sio0` holds runs inside the bound in both cases, the engaged control.
 * In the refused case `.padcmd` names VBLANK 2^31, whose bitmap growth
 * overflowed a 32-bit size, and the second `.card` row carries 2^32 - 2
 * steps, which wrapped the step table's size past its first row's two;
 * each load fails and its sidecar reads as not loaded. In the accepted
 * case both carry rows inside the bounds and load.
 * @param refused 1 for the out-of-bound rows, 0 for the in-bound rows.
 * @return 0 when every check passed, else 1. */
static int run_bounds(int refused) {
    const char* trace = refused ? "psxtrace_schedule_test.bounds" : "psxtrace_schedule_test.bounds-ok";
    cleanup(trace);
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", "psxtrace-vsync v1\n0 1 0 15 16 1500 1600 0\n"), "write .vsync");
    check(write_file(trace, ".sio0", "psxtrace-sio0 v1\n0 1 100 3\n1 1 200 2\n"), "write .sio0");
    check(write_file(trace, ".padcmd", refused ? "psxtrace-padcmd v1\n0 1 300 0 42\n1 1 2147483648 0 42\n"
                                               : "psxtrace-padcmd v1\n0 1 300 0 42\n1 1 301 0 42\n"), "write .padcmd");
    check(write_file(trace, ".card", refused ? "psxtrace-card v2\n0 1 400 7 2 10 20\n1 1 500 9 4294967294 30 40 50\n"
                                             : "psxtrace-card v2\n0 1 400 7 2 10 20\n1 1 500 9 3 30 40 50\n"), "write .card");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");

    int known = 0;
    (void)openpete_sched_sio0_served(101, &known);
    check(known == 1, "the in-bound .sio0 loads");
    known = 0;
    (void)openpete_sched_padcmd_at(300, &known);
    check(known == !refused, refused ? "a .padcmd row past the VBLANK bound fails the load"
                                     : "an in-bound .padcmd loads");
    uint32_t off = 0, n = 0;
    const int started = openpete_sched_card_start(400, &off);
    const uint32_t* steps = openpete_sched_card_steps(500, &n);
    if (refused) {
        check(!started && !steps, "a .card step count that wraps the table fails the load");
    } else {
        check(started && off == 7, "the in-bound .card start loads");
        check(steps && n == 3 && steps[0] == 30 && steps[2] == 50, "the in-bound .card steps load");
    }
    cleanup(trace);
    printf("%s: %s\n", refused ? "bounds" : "bounds-ok", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the sync-sample case and return its exit status.
 *
 * One record stamped at VBLANK 20 (record 1). `.loads` holds a read issued
 * at VBLANK 12 that completes at VBLANK 14, clock 1400. `.vsync` holds no
 * waited row in the record, only queries: a library poll at VBLANK 14 whose
 * entry clock 1390 precedes the completion, and the game's first counter
 * sample after the completion at VBLANK 16. The read is synchronous and
 * its charge ends at that sample (16), not at the record's stamp (20); the
 * poll before the completion clock does not end it at 14. The boot variant
 * puts the read and the rows in record 0 (stamps 20 and 30): the first
 * anchor assigns the position without a charge, so the read charges
 * through to the stamp (20).
 * @param boot 1 for the record-0 variant, 0 for record 1.
 * @return 0 when every check passed, else 1. */
static int run_sync_sample(int boot) {
    const char* trace = boot ? "psxtrace_schedule_test.sync-sample-boot" : "psxtrace_schedule_test.sync-sample";
    cleanup(trace);
    static const uint32_t stamps[2] = { 10, 20 };
    static const uint32_t boot_stamps[2] = { 20, 30 };
    const char* loads = boot ? "psxtrace-loads v1\n0 0 12 1200 0 4 80010000 80 0 14 1400\n"
                             : "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n";
    const char* vsync = boot ? "psxtrace-vsync v3\n"
                               "0 0 -1 14 14 1390 1395 4 1 8005D5B0\n"
                               "1 0 -1 16 16 1600 1605 6 1 800755C8\n"
                             : "psxtrace-vsync v3\n"
                               "0 1 -1 14 14 1390 1395 4 1 8005D5B0\n"
                               "1 1 -1 16 16 1600 1605 6 1 8001E89C\n";
    check(write_file(trace, ".loads", loads), "write .loads");
    check(write_file(trace, ".vsync", vsync), "write .vsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(boot ? boot_stamps : stamps, 2);

    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = boot ? 0 : 1;   /* record 0 (before the first anchor) or record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1, "the read takes the sidecar's row");
    check(sync == 1, "a read with no waited row inside it is synchronous");
    const uint32_t want = boot ? 20u : 16u;
    if (done != want) printf("done VBLANK %u, expected %u\n", done, want);
    check(done == want, boot ? "a record-0 read charges through to the first stamp"
                             : "the charge ends at the first query after the completion clock");
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    cleanup(trace);
    printf("%s: %s\n", boot ? "sync-sample-boot" : "sync-sample", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the vblpos-anchor case and return its exit status.
 *
 * The clock replay is on (`.vblpos` and `.spuq`); the read issued at
 * VBLANK 12 in record 1 sets the position. Record 2's `.vblpos` rows: an
 * interrupt at VBLANK 14 whose first game entry is the anchor itself (k 1)
 * and one at VBLANK 15 whose first entry is another function. At the
 * anchor hit that opens record 2 the first is due (it landed before the
 * hash); the second waits for its function's entry gate.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_anchor(void) {
    const char* trace = "psxtrace_schedule_test.vblpos-anchor";
    cleanup(trace);
    static const uint32_t stamps[3] = { 10, 20, 30 };
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 13 1300\n"), "write .loads");
    check(write_file(trace, ".vblpos", "psxtrace-vblpos 2\n"
                                       "0 1 14 irq 0x80000000 0x80000000 1 0x80055400 2 1 1400 - -\n"
                                       "1 2 15 irq 0x80000000 0x80000000 1 0x80001000 2 1 1500 - -\n"), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);   /* putenv: declared by both glibc and the MinGW CRT, unlike setenv */
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 3);
    openpete_psxtrace_anchor_pc = 0x80055400u;

    uint32_t issue = 0, done = 0, done_rec = 0, target = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && openpete_sched_pos() == 12,
          "the read sets the position");
    openpete_psxtrace_anchor_hits = 2;   /* the anchor hit that opens record 2 */
    const uint32_t late = openpete_sched_vblpos_late(0u);
    if (late != 14) printf("late VBLANK %u at the anchor, expected 14\n", late);
    check(late == 14, "the row whose first entry is the anchor is due at the anchor");
    check(openpete_sched_vblpos_gate(0x80055400u, 0x80001234u, &target) == 0, "the anchor's entry gate finds no row left");
    check(openpete_sched_vblpos_gate(0x80001000u, 0x80001234u, &target) == 1 && target == 15,
          "the other function's row stays for its entry gate");
    cleanup(trace);
    printf("vblpos-anchor: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Open a clock-replay case: one read issued at VBLANK 12 in record 1 completing at VBLANK 14 (clock 1400), the given `.vblpos` rows and one query row at VBLANK sample_vbl after the completion clock.
 *
 * Records are stamped at VBLANK 10 and 20. The read is synchronous; the
 * position is advanced to its charge, as the CdRead thunk's charge does.
 * @param trace Trace path the sidecars sit beside.
 * @param version The `.vblpos` file's version.
 * @param vblpos The `.vblpos` rows, after the header.
 * @param sample_vbl The query row's VBLANK.
 * @return The VBLANK the read is charged to. */
static uint32_t open_clock_read(const char* trace, int version, const char* vblpos, uint32_t sample_vbl) {
    static const uint32_t stamps[2] = { 10, 20 };
    char vp[1024], vs[256];
    snprintf(vp, sizeof(vp), "psxtrace-vblpos %d\n%s", version, vblpos);
    snprintf(vs, sizeof(vs), "psxtrace-vsync v3\n0 1 -1 %u %u 1600 1605 6 1 8001E89C\n", sample_vbl, sample_vbl);
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", vs), "write .vsync");
    check(write_file(trace, ".vblpos", vp), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);
    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && sync == 1,
          "the read takes the sidecar's row, synchronously");
    openpete_sched_advance_pos(done - openpete_sched_pos());   /* the CdRead thunk's charge */
    return done;
}

/** @brief Run the sync-spin case and return its exit status.
 *
 * Under the clock replay the read's in-work VBLANKs 13 and 14 have their
 * first game entry at the spin function 0x80001000; VBLANK 15, after the
 * completion, is still the spin's; VBLANK 16 is another function's (k 1);
 * the game's first counter sample after the completion is at VBLANK 17.
 * The charge ends at 15, the last VBLANK the reference took inside the
 * spin, not at the sample: 16 is due at its function's entry gate.
 * @return 0 when every check passed, else 1. */
static int run_sync_spin(void) {
    const char* trace = "psxtrace_schedule_test.sync-spin";
    cleanup(trace);
    const uint32_t done = open_clock_read(trace, 2,
        "0 1 13 irq 0x80000000 0x80000000 1 0x80001000 1 40 1300 - -\n"
        "1 1 14 irq 0x80000000 0x80000000 1 0x80001000 1 80 1390 - -\n"
        "2 1 15 irq 0x80000000 0x80000000 1 0x80001000 1 90 1500 - -\n"
        "3 1 16 irq 0x80000000 0x80000000 1 0x80002000 1 1 1550 - -\n", 17);
    if (done != 15) printf("done VBLANK %u, expected 15\n", done);
    check(done == 15, "the charge ends at the last VBLANK inside the spin");
    uint32_t target = 0;
    check(openpete_sched_vblpos_gate(0x80002000u, 0x80001234u, &target) == 1 && target == 16,
          "the VBLANK after the spin is due at its function's entry gate");
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    cleanup(trace);
    printf("sync-spin: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the cdsync-own case and return its exit status.
 *
 * Six polls take the reference's answers from three rows. openpete's own
 * answer differs at the second and third poll of the first row and at the
 * one of the last. The summary's count and digest are checked by the test's
 * PASS_REGULAR_EXPRESSION; the digest is FNV-1a's over the polls' places and
 * values, folded into one over the rows'.
 * @param other Nonzero to give one differing poll another own answer, which moves the digest and not the count.
 * @return 0 when every check passed, else 1. */
static int run_cdsync_own(int other) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.cdsync-own";
    static const uint32_t stamps[2] = { 10, 20 };
    cleanup(trace);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 17 17 1600 1605 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".loads", "psxtrace-loads v1\n"), "write .loads");
    check(write_file(trace, ".cdsync", "psxtrace-cdsync v2\n0 1 11 1 2 3 80001000 100\n1 1 11 1 0 2 80002000 200\n2 1 12 1 2 1 80001000 300\n"), "write .cdsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    const struct { uint32_t ra; int32_t own, ret; } polls[] = {
        {0x80001000u, 2, 2}, {0x80001000u, 5, 2}, {0x80001000u, other ? 4 : 0, 2}, {0x80002000u, 0, 0}, {0x80002000u, 0, 0}, {0x80001000u, 5, 2}};
    for (int i = 0; i < 6; i++) {
        int32_t ret = -1; uint32_t vbl = 0;
        check(openpete_sched_cdsync(1, polls[i].ra, polls[i].own, &ret, &vbl) == 1 && ret == polls[i].ret, "the poll takes the reference's answer");
    }
    openpete_sched_summary();
    cleanup(trace);
    printf("cdsync-own: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the cdsync-owed case and return its exit status.
 *
 * Record 1 holds runs of 3, 2 and 1 polls on VBLANK 12 and one of 4 on 13,
 * record 2 one of 5. A completion on VBLANK 12 at tick 250 has polls before
 * it until the second run is through; one on VBLANK 13 at its first poll's
 * tick, or of another record, has none. The polls not made, the runs passed
 * and those after the last answer among them, are counted by the test's
 * PASS_REGULAR_EXPRESSION.
 * @return 0 when every check passed, else 1. */
static int run_cdsync_owed(void) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.cdsync-owed";
    static const uint32_t stamps[3] = { 10, 20, 30 };
    int32_t ret = -1; uint32_t vbl = 0;
    cleanup(trace);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 17 17 1600 1605 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".loads", "psxtrace-loads v1\n"), "write .loads");
    check(write_file(trace, ".cdsync", "psxtrace-cdsync v2\n0 1 12 1 2 3 80001000 100\n3 1 12 1 2 2 80001000 200\n5 1 12 1 2 1 80002000 250\n"
                                       "6 1 13 1 0 4 80001000 300\n10 2 21 1 2 5 80001000 400\n"), "write .cdsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 3);
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    for (int i = 0; i < 5; i++) {
        check(openpete_sched_cdsync_owed(1, 12, 250) == 1, "a poll before the clock is to come, or left of its run");
        check(openpete_sched_cdsync(1, 0x80001000u, 2, &ret, &vbl) == 1 && ret == 2, "the poll takes the reference's answer");
    }
    check(openpete_sched_cdsync_owed(1, 12, 250) == 0, "none is left before the clock");
    check(openpete_sched_cdsync_owed(1, 12, 251) == 1, "one is, a cycle later");
    check(openpete_sched_cdsync_owed(1, 13, 300) == 0, "none on the next VBLANK before its first");
    check(openpete_sched_cdsync_owed(2, 21, 500) == 0, "none of a record that is not current");
    check(openpete_sched_cdsync(1, 0x80001000u, 0, &ret, &vbl) == 1 && ret == 0, "a poll passes the other site's run");
    check(openpete_sched_cdsync_owed(1, 13, 301) == 1, "calls left of the run count");
    openpete_sched_summary();
    cleanup(trace);
    printf("cdsync-owed: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the read-polled case and return its exit status.
 *
 * Four reads of record 1, each from tick N00 to N50 inside one VBLANK span
 * without a wait. The game polled during the first and the last; the polls
 * before the second and after the third do not count. A read the game polled
 * beside ends at its recorded completion, not inside the call.
 * @return 0 when every check passed, else 1. */
static int run_read_polled(void) {
    const char* trace = "psxtrace_schedule_test.read-polled";
    static const uint32_t stamps[2] = { 10, 30 };
    static const int deferred[4] = { 1, 0, 0, 1 };
    cleanup(trace);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 29 29 2900 2905 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1250\n1 1 14 1400 0 4 80010000 80 1 16 1450\n"
                                      "2 1 16 1600 0 4 80010000 80 1 18 1650\n3 1 18 1800 0 4 80010000 80 1 20 1850\n"), "write .loads");
    check(write_file(trace, ".cdsync", "psxtrace-cdsync v2\n0 1 13 1 0 9 80001000 1220\n9 1 14 1 0 9 80001000 1390\n"
                                       "18 1 18 1 0 9 80001000 1660\n27 1 19 1 0 9 80001000 1801\n"), "write .cdsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    for (int i = 0; i < 4; i++) {
        uint32_t issue = 0, done = 0, rec = 0;
        int sync = -1;
        openpete_sched_advance_pos(12u + 2u * (uint32_t)i - openpete_sched_pos());   /* to the read's issue */
        check(openpete_sched_read(4, 0x80010000u, &issue, &done, &rec, &sync) == 1, "the read takes its row");
        if (sync != !deferred[i]) printf("read %d: sync %d\n", i, sync);
        check(sync == !deferred[i], "a read is deferred when the game polled beside it");
        check(!deferred[i] || (done == 14u + 2u * (uint32_t)i && rec == 1), "a deferred read ends at its recorded completion");
    }
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    cleanup(trace);
    printf("read-polled: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run a read-slip case and return its exit status.
 *
 * The second of two reads is issued on VBLANK 13 at tick 1300. openpete is at
 * 12, and the reference entered VBLANK 13's target at 1350, after the issue
 * (explained), or at 1295, before it (behind); or openpete is at 17 (ahead); or
 * it is behind in record 0, where its own count runs (boot).
 * @param name read-slip-explained, read-slip-behind, read-slip-ahead or read-slip-boot.
 * @return 0 when every check passed, else 1. */
static int run_read_slip(const char* name) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.read-slip";
    static const uint32_t stamps[2] = { 10, 30 };
    const int explained = strcmp(name, "read-slip-explained") == 0, ahead = strcmp(name, "read-slip-ahead") == 0;
    const int rec = strcmp(name, "read-slip-boot") != 0, right = explained || !rec;
    char loads[256], vblpos[256];
    cleanup(trace);
    snprintf(loads, sizeof(loads), "psxtrace-loads v1\n0 %d 12 1200 0 4 80010000 80 %d 12 1210\n1 %d 13 1300 0 4 80010000 80 %d 13 1310\n", rec, rec, rec, rec);
    snprintf(vblpos, sizeof(vblpos), "psxtrace-vblpos 2\n0 %d 13 irq 0x80000000 - 0 0x80001000 %d 1 1290 - - %d\n", rec, rec, explained ? 1350 : 1295);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 29 29 2900 2905 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".loads", loads), "write .loads");
    check(write_file(trace, ".vblpos", vblpos), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);
    openpete_psxtrace_anchor_hits = (uint32_t)rec;
    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    const char* reason = "";
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1, "the first read is on its VBLANK");
    if (ahead) openpete_sched_advance_pos(5);
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == right, "the second read is taken only when its place is right");
    check(openpete_sched_failed(&reason) == !right, "a slip fails the schedule");
    if (right) openpete_sched_summary();
    check(right || (strstr(reason, "read 1 of record 1") && strstr(reason, "VBLANK 13")), "the failure names the read and its VBLANK");
    cleanup(trace);
    printf("%s: %s\n", name, g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Open a schedule whose only polls are the SPU transfer's, at record 1.
 * @param trace Path of the trace; its sidecars are written.
 * @param rows The `.spuxfer` rows.
 * @return What openpete_sched_open() returned. */
static int open_spu_transfer(const char* trace, const char* rows) {
    static const uint32_t stamps[2] = { 10, 20 };
    char text[512];
    cleanup(trace);
    snprintf(text, sizeof(text), "psxtrace-spuxfer 1\n%s", rows);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 17 17 1600 1605 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".loads", "psxtrace-loads v1\n"), "write .loads");
    check(write_file(trace, ".spuxfer", text), "write .spuxfer");
    const int opened = openpete_sched_open(trace);
    openpete_sched_set_stamps(stamps, 2);
    openpete_psxtrace_anchor_hits = 1;
    return opened;
}

/** @brief Poll as a game does in an empty loop until the answer is "done", or a bound is reached.
 *
 * openpete's own answer is given as "not done" throughout, so that only the
 * reference's rows can end the wait.
 * @param ra The loop's call site.
 * @param last_vbl Receives the VBLANK of the last answered poll.
 * @return The polls made, 100 when the loop did not end. */
static int spu_transfer_wait(uint32_t ra, uint32_t* last_vbl) OP_REQUIRES(sim) {
    int polls = 0;
    int32_t done = 0;
    while (!done && polls < 100) {
        polls++;
        if (!openpete_sched_spu_transfer(0, ra, 0, &done, last_vbl) && openpete_sched_failed(NULL)) break;
    }
    return polls;
}

/** @brief Run the spu-transfer case and return its exit status.
 *
 * An empty loop polls as often as the reference's and ends where that one
 * did, two VBLANKs on. A second wait at another site takes its own rows. The
 * poll the reference answered "done" is one openpete's own "not done"
 * differs at; the summary's count is checked by the test's caller.
 * @return 0 when every check passed, else 1. */
static int run_spu_transfer(void) OP_REQUIRES(sim) {
    const char* trace = "psxtrace_schedule_test.spu-transfer";
    check(open_spu_transfer(trace, "0 1 11 0 0 3 80001000 100\n3 1 12 0 0 5 80001000 200\n8 1 13 0 0 2 80001000 300\n10 1 13 0 1 1 80001000 320\n"
                                   "11 1 14 0 0 1 80002000 400\n12 1 14 0 1 1 80002000 410\n") == 1, "schedule opens the sidecars");
    uint32_t vbl = 0;
    int32_t ret = 0;
    check(spu_transfer_wait(0x80001000u, &vbl) == 11 && vbl == 13, "the wait takes the reference's polls and ends on its VBLANK");
    check(spu_transfer_wait(0x80002000u, &vbl) == 2 && vbl == 14, "a wait at another site takes its own rows");
    check(openpete_sched_spu_transfer(0, 0x80003000u, 1, &ret, &vbl) == 0, "a site without rows keeps openpete's answer");
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    openpete_sched_summary();
    cleanup(trace);
    printf("spu-transfer: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the spu-transfer-outlasts case and return its exit status.
 *
 * The rows end while the answer is still "not done": the loop's next poll
 * fails the schedule with the record and the site, and the loop ends.
 * @return 0 when every check passed, else 1. */
static int run_spu_transfer_outlasts(void) OP_REQUIRES(sim) {
    const char* trace = "psxtrace_schedule_test.spu-transfer-outlasts";
    check(open_spu_transfer(trace, "0 1 11 0 0 3 80001000 100\n") == 1, "schedule opens the sidecars");
    uint32_t vbl = 0;
    const char* reason = "";
    check(spu_transfer_wait(0x80001000u, &vbl) == 4, "the fourth poll ends the wait");
    check(openpete_sched_failed(&reason) && strstr(reason, "record 1") && strstr(reason, "0x80001000"), "the failure names the record and the site");
    cleanup(trace);
    printf("spu-transfer-outlasts: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run a spu-transfer-run case and return its exit status.
 *
 * A run of more polls than one VBLANK has time for, one of none and one that
 * 32 bits would cut to an ordinary length each fail the schedule at the load,
 * so that no loop is held for it.
 * @param run The run's length as the row says it.
 * @return 0 when every check passed, else 1. */
static int run_spu_transfer_run(const char* run) {
    char trace[80], row[80], said[40];
    snprintf(trace, sizeof trace, "psxtrace_schedule_test.spu-transfer-run-%s", run);   /* the cases run side by side */
    snprintf(row, sizeof row, "0 1 11 0 0 %s 80001000 100\n", run);
    snprintf(said, sizeof said, "a run of %s polls", run);
    (void)open_spu_transfer(trace, row);
    const char* reason = "";
    check(openpete_sched_failed(&reason) && strstr(reason, said), "the run is refused");
    cleanup(trace);
    printf("spu-transfer-run: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Make a query as psyq_VSync does and compare openpete's own counter beside the answer.
 * @param own openpete's own counter less the recorded one. */
static void own_query(int own) OP_REQUIRES(sim) {
    uint32_t target = 0;
    const int32_t recorded = openpete_sched_query_answer(0x8001E89Cu, &target);
    check(recorded >= 0, "the recording answers the query");
    (void)openpete_sched_query_tick();
    openpete_sched_counter_own(1, recorded, recorded + own);
}

/** @brief Compare the line of openpete's own VSync with what is counted.
 * @param want The line. */
static void own_line(const char* want) OP_REQUIRES(sim) {
    char line[400];
    openpete_sched_own_line(line, sizeof(line));
    check(strcmp(line, want) == 0, line);
}

/** @brief Run the own-vsync case and return its exit status.
 *
 * Six recorded waits, five of them compared with what openpete's own would
 * have been: one VBLANK, two asked for, a VSync(0) entered 100 cycles before a
 * VBLANK, a real two for one, a wait of three where one is recorded. A wait no
 * row answers compares nothing, and record 0 owes no counter. Of the six
 * returns four are compared: one is never compared though the run goes on, and
 * the last is still being charged when the line is written, a query made
 * during that charge being compared as any other. Two queries are compared, of
 * which one leaves the distance.
 * @return 0 when every check passed, else 1. */
static int run_own_vsync(void) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.own-vsync";
    cleanup(trace);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n"
        "0 1 0 10 11 1000000 1500000 1 1 8001E89C\n"
        "1 1 2 11 13 1600000 2700000 3 1 8001E89C\n"
        "2 1 0 13 15 3000000 3594000 5 1 8001E89C\n"
        "3 1 0 15 17 4000000 5000000 7 1 8001E89C\n"
        "4 1 0 17 18 5100000 5600000 8 1 8001E89C\n"
        "5 1 0 18 19 5700000 6200000 9 1 8001E89C\n"
        "6 1 -1 19 19 6300000 6300100 9 4 8001E89C\n"), "write .vsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecar");
    own_query(5);
    openpete_psxtrace_anchor_hits = 1;
    static const struct { int mode, own; } wait[] = { {0, 1}, {2, 2}, {0, 1}, {0, 1}, {0, 3}, {0, 0} };
    for (size_t i = 0; i < sizeof wait / sizeof wait[0]; i++) {
        uint32_t target = 0;
        check(openpete_sched_wait_answer(wait[i].mode, &target) == 1, "a row answers the wait");
        if (wait[i].own) openpete_sched_wait_own(wait[i].own);
        if (i == 0) openpete_sched_wait_own(9);
        if (i == 5) break;
        (void)openpete_sched_wait_tick();
        const int32_t recorded = openpete_sched_counter();
        if (i != 2) openpete_sched_counter_own(0, recorded, recorded - 60);
    }
    openpete_sched_counter_own(0, -1, 3);
    own_query(-60);
    own_query(-59);
    own_line("schedule: own VSync: 5 of 6 waits compared, 2 of another length (first in record 1), 1 entered just before a VBLANK, "
             "4 of 6 returns and 2 of 2 queries compared, 1 off the first one's distance (first in record 1), 1 in flight at the end");
    (void)openpete_sched_wait_tick();
    own_line("schedule: own VSync: 5 of 6 waits compared, 2 of another length (first in record 1), 1 entered just before a VBLANK, "
             "4 of 6 returns and 2 of 2 queries compared, 1 off the first one's distance (first in record 1), 0 in flight at the end");
    cleanup(trace);
    printf("own-vsync: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run one of the card-abort cases and return its exit status.
 *
 * The driver gives up on the middle one of three vblanks without a poll, on
 * either slot, and says nothing past its last store. A sidecar of another word
 * holds no abort, and one that is refused in its last row leaves none behind.
 * @param name card-abort, card-abort-other or card-abort-refused.
 * @return 0 when every check passed, else 1. */
static int run_card_abort(const char* name) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.card-abort";
    const int read = strcmp(name, "card-abort") == 0;
    cleanup(trace);
    char rows[400];
    snprintf(rows, sizeof(rows), "psxtrace-watch 1 build=x addr=%s\n# idx rec vbl pc addr value tick\n"
             "0 0 766 0x0000604C 0x80007569 0x00000008 1\n1 0 770 0x000050C8 0x80007569 0x00000011 2\n"
             "2 0 776 0x000050C8 0x80007568 0x00000011 3\n3 0 777 0x0000604C 0x80007569 0x00000008 4\n%s# writes=4 records=3\n",
             strcmp(name, "card-abort-other") == 0 ? "0x80007264" : "0x80007568",
             strcmp(name, "card-abort-refused") == 0 ? "4 0 67108864 0x000050C8 0x80007568 0x00000011 5\n" : "");
    check(write_file(trace, ".watch", rows) && write_file(trace, ".vsync", "psxtrace-vsync v1\n0 1 0 15 16 1500 1600 0\n"), "write the sidecars");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecar");
    static const struct { uint32_t vbl; int known, gave_up; } at[] = { {5, 1, 0}, {769, 1, 0}, {770, 1, 1}, {771, 1, 0}, {776, 1, 1}, {777, 1, 0}, {778, 0, 0} };
    for (size_t i = 0; i < sizeof at / sizeof at[0]; i++) {
        int known = 9;
        const int gave_up = openpete_sched_card_abort(at[i].vbl, &known);
        check(known == (at[i].known && read) && gave_up == (at[i].gave_up && read), "the abort's vblank");
    }
    cleanup(trace);
    printf("%s: %s\n", name, g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run one of the SPU transfer cases as the sim thread, whose polls they make.
 * @param name spu-transfer, spu-transfer-outlasts or spu-transfer-run, the last also with -none or -wide.
 * @return The case's exit status, 64 for another name. */
static int run_spu_transfer_case(const char* name) {
    OP_ROLE_BIND(sim);
    if (strcmp(name, "spu-transfer") == 0) return run_spu_transfer();
    if (strcmp(name, "spu-transfer-outlasts") == 0) return run_spu_transfer_outlasts();
    if (strcmp(name, "spu-transfer-run") == 0) return run_spu_transfer_run("65537");
    if (strcmp(name, "spu-transfer-run-none") == 0) return run_spu_transfer_run("0");
    if (strcmp(name, "spu-transfer-run-wide") == 0) return run_spu_transfer_run("4294968149");
    return 64;
}

/** @brief Run the vblpos-store case and return its exit status.
 *
 * One row due at the second store of a word, or at its call target. With the
 * column that says so, the first store and any load pass it by and the second
 * store delivers it. A recording without that column means a load: no gate
 * over the stores is asked for, a store passes, the second load delivers.
 * @param old 1 for the recording without the column.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_store(int old) {
    OP_ROLE_BIND(sim);
    const char* trace = old ? "psxtrace_schedule_test.vblpos-store-old" : "psxtrace_schedule_test.vblpos-store";
    cleanup(trace);
    open_clock_read(trace, old ? 2 : 3, old ? "0 1 15 irq 0x80000000 - 0 0x80002000 1 1 1500 0x8006E484 2 1600\n"
                               : "0 1 15 irq 0x80000000 - 0 0x80002000 1 1 1500 0x8006E484 2 1600 store\n", 14);
    check(openpete_sched_vblpos_words(1) == !old && openpete_sched_vblpos_words(0) == old, "the gate is asked for over the row's kind of access alone");
    uint32_t target = 0;
    check(openpete_sched_vblpos_word_gate(!old, 0x8006E484u, 0x80001234u, &target) == 0, "the first access finds no row due");
    check(openpete_sched_vblpos_word_gate(old, 0x8006E484u, 0x80001234u, &target) == 0 && openpete_sched_vblpos_word_gate(old, 0x8006E484u, 0x80001234u, &target) == 0,
          "the other kind of access is not counted");
    check(openpete_sched_vblpos_word_gate(!old, 0x8006E488u, 0x80001234u, &target) == 0, "another word is not counted");
    check(openpete_sched_vblpos_word_gate(!old, 0x0006E486u, 0x80001234u, &target) == 1 && target == 15, "the second access, of a byte of the word, delivers the row");
    check(openpete_sched_vblpos_gate(0x80002000u, 0x80001234u, &target) == 0, "its call target finds it delivered");
    openpete_sched_summary();   /* the digest of the one delivery, which the test's expression holds */
    cleanup(trace);
    printf("vblpos-store%s: %s\n", old ? "-old" : "", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run one of the vblpos-columns cases and return its exit status.
 *
 * The first `.vblpos` file is sound and turns the replay on. Each of the
 * others holds a row that is none of its version, or is of a version openpete
 * does not know: the replay stays off, as it does without the file.
 * @param i The case's number.
 * @return 0 when the file was taken or refused as it should be, else 1. */
static int run_vblpos_columns(size_t i) {
    static const struct { const char* what; const char* text; } files[] = {
        { "a sound row of each kind", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 2 1600 store\n"
                                      "1 1 16 irq 0x1 - 0 0x2 1 1 1510 0x8006E484 2 1600 load\n2 1 17 irq 0x1 - 0 0x2 1 1 1520 - - 1600 -\n" },
        { "a store without its version", "psxtrace-vblpos 2\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 2 1600 store\n" },
        { "no access column", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 2 1600\n" },
        { "a column more", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 2 1600 store 1\n" },
        { "another access", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 2 1600 swap\n" },
        { "an access without a word", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 - - 1600 store\n" },
        { "a word without its ordinal", "psxtrace-vblpos 3\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 0x8006E484 - 1600 load\n" },
        { "a cut row", "psxtrace-vblpos 2\n0 1 15 irq 0x1 - 0 0x2 1\n" },
        { "a version to come", "psxtrace-vblpos 4\n0 1 15 irq 0x1 - 0 0x2 1 1 1500 - - 1600 -\n" },
    };
    char trace[64];
    static const uint32_t stamps[2] = { 10, 20 };
    check(i < sizeof(files) / sizeof(files[0]), "the case is there");
    if (g_fail) return 1;
    snprintf(trace, sizeof(trace), "psxtrace_schedule_test.vblpos-columns-%zu", i);
    cleanup(trace);
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 -1 14 14 1600 1605 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".vblpos", files[i].text), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);
    openpete_sched_set_stamps(stamps, 2);
    openpete_sched_open(trace);
    const int sound = i == 0;
    check(openpete_sched_clock_replay() == sound && openpete_sched_vblpos_words(0) == sound && openpete_sched_vblpos_words(1) == sound, files[i].what);
    cleanup(trace);
    printf("vblpos-columns-%zu: %s\n", i, g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the vblpos-covered case and return its exit status.
 *
 * Under the clock replay the read's in-work VBLANK 13 is due at the 40th
 * entry of the spin function, which openpete, whose read completes at
 * once, never reaches; the charge (to the sample at 14) covers it. VBLANK
 * 15 is due at another function's first entry. The covered row does not
 * hold the cursor: the second row is delivered at its gate.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_covered(void) {
    const char* trace = "psxtrace_schedule_test.vblpos-covered";
    cleanup(trace);
    const uint32_t done = open_clock_read(trace, 2,
        "0 1 13 irq 0x80000000 0x80000000 1 0x80001000 1 40 1300 - -\n"
        "1 1 15 irq 0x80000000 0x80000000 1 0x80002000 1 1 1500 - -\n", 14);
    check(done == 14, "the charge ends at the sample");
    uint32_t target = 0;
    check(openpete_sched_vblpos_gate(0x80001000u, 0x80001234u, &target) == 0, "the spin's first entry finds no row due");
    const int hit = openpete_sched_vblpos_gate(0x80002000u, 0x80001234u, &target);
    if (!hit || target != 15) printf("gate hit=%d target %u, expected 1 and 15\n", hit, target);
    check(hit == 1 && target == 15, "a row behind a covered row is delivered at its gate");
    cleanup(trace);
    printf("vblpos-covered: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the vblpos-missed case and return its exit status.
 *
 * The reference waits at tick 1700. It took VBLANK 14 at 1400 and entered the
 * row's target at 1500, before that wait, and 16 at 1620 with its target at
 * 1650; it took 15 at 1600 and entered the target at 1800. All three are
 * delivered at the wait, and 15 alone does not count. An earlier wait at 1100
 * and a query at 1450 are not the wait meant.
 * VBLANK 19's target lies in record 1 and it is delivered at record 2's
 * anchor, which counts; VBLANK 20's target is that anchor, which does not.
 * The summary's line is checked by the test's caller.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_missed(void) {
    OP_ROLE_BIND(sim);
    const char* trace = "psxtrace_schedule_test.vblpos-missed";
    cleanup(trace);
    static const uint32_t stamps[3] = { 10, 21, 30 };
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 13 1300\n"), "write .loads");
    check(write_file(trace, ".vsync", "psxtrace-vsync v3\n0 1 0 11 12 1100 1150 6 1 8001E89C\n"
                                     "1 1 -1 13 13 1450 1460 6 1 8001E89C\n2 1 0 16 17 1700 1750 6 1 8001E89C\n"), "write .vsync");
    check(write_file(trace, ".vblpos", "psxtrace-vblpos 2\n"
                                       "0 1 14 irq 0x80000000 - 0 0x80001000 1 1 1400 - - 1500\n"
                                       "1 1 15 irq 0x80000000 - 0 0x80001000 1 2 1600 - - 1800\n"
                                       "2 1 16 irq 0x80000000 - 0 0x80003000 1 1 1620 - - 1650\n"
                                       "3 1 19 irq 0x80000000 - 0 0x80002000 1 1 1900 - - 1950\n"
                                       "4 1 20 irq 0x80000000 - 0 0x80055400 2 1 2000 - - 2050\n"), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 3);
    openpete_psxtrace_anchor_pc = 0x80055400u;
    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;
    openpete_sched_advance_pos(1);   /* the wait at tick 1100, from VBLANK 11 to 12 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1, "the read is issued on its VBLANK");
    check(openpete_sched_vblpos_late(16u) == 16, "the VBLANKs before the wait's return are delivered at it");
    openpete_psxtrace_anchor_hits = 2;
    check(openpete_sched_vblpos_late(0u) == 20, "the other two are delivered at the anchor");
    openpete_sched_summary();
    cleanup(trace);
    printf("vblpos-missed: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
/** @brief Run the case argv[1] names (past-end, inside, bounds, bounds-ok, sync-sample, sync-sample-boot, vblpos-anchor, sync-spin, vblpos-covered, vblpos-missed, cdsync-owed, cdsync-own, cdsync-own-other, read-polled, spu-transfer, spu-transfer-outlasts or spu-transfer-run).
 *
 * @param argc Argument count.
 * @param argv Arguments.
 * @return 0 on PASS, 1 on a failed check, 64 on a usage error. */
int main(int argc, char** argv) {
    if (argc != 2) { fprintf(stderr, "usage: psxtrace_schedule_test past-end|inside|bounds|bounds-ok|sync-sample|sync-sample-boot|vblpos-anchor|sync-spin|vblpos-covered|vblpos-missed\n"); return 64; }
    if (strcmp(argv[1], "past-end") == 0) return run_case(1);
    if (strcmp(argv[1], "inside") == 0) return run_case(0);
    if (strcmp(argv[1], "bounds") == 0) return run_bounds(1);
    if (strcmp(argv[1], "bounds-ok") == 0) return run_bounds(0);
    if (strcmp(argv[1], "sync-sample") == 0) return run_sync_sample(0);
    if (strcmp(argv[1], "sync-sample-boot") == 0) return run_sync_sample(1);
    if (strcmp(argv[1], "vblpos-anchor") == 0) return run_vblpos_anchor();
    if (strcmp(argv[1], "sync-spin") == 0) return run_sync_spin();
    if (strcmp(argv[1], "cdsync-owed") == 0) return run_cdsync_owed();
    if (strcmp(argv[1], "cdsync-own") == 0) return run_cdsync_own(0);
    if (strcmp(argv[1], "cdsync-own-other") == 0) return run_cdsync_own(1);
    if (strcmp(argv[1], "read-polled") == 0) return run_read_polled();
    if (strcmp(argv[1], "own-vsync") == 0) return run_own_vsync();
    if (strncmp(argv[1], "card-abort", 10) == 0) return run_card_abort(argv[1]);
    if (strncmp(argv[1], "read-slip-", 10) == 0) return run_read_slip(argv[1]);
    if (strncmp(argv[1], "spu-transfer", 12) == 0) return run_spu_transfer_case(argv[1]);
    if (strcmp(argv[1], "vblpos-covered") == 0) return run_vblpos_covered();
    if (strncmp(argv[1], "vblpos-columns-", 15) == 0) return run_vblpos_columns((size_t)strtoul(argv[1] + 15, NULL, 10));
    if (strncmp(argv[1], "vblpos-store", 12) == 0) return run_vblpos_store(argv[1][12] != 0);
    if (strcmp(argv[1], "vblpos-missed") == 0) return run_vblpos_missed();
    fprintf(stderr, "psxtrace_schedule_test: unknown case %s\n", argv[1]);
    return 64;
}
