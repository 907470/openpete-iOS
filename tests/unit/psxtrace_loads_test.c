/* tests/unit/psxtrace_loads_test.c - the load windows of a golden's reads
 * (core/diag/psxtrace_loads.c).
 *
 * Usage: psxtrace_loads_test SCRATCH, where SCRATCH.loads is written. */
#include "openpete_psxtrace.h"

#include <stdint.h>
#include <stdio.h>

#define HEADER "psxtrace-loads 1 build=x cd_read_pc=0x8006606C cd_read_cb_slot=0x00000000\n# idx issue_rec\n"

static int g_fail = 0;
static openpete_load_windows_t g_lw;

/** @brief Print a failed check and mark the test failed.
 *
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    g_fail = 1;
}

/** @brief Write the scratch golden's `.loads` and read its windows.
 *
 * @param golden The scratch golden's path.
 * @param rows The sidecar's text.
 * @return openpete_load_windows_open()'s result. */
static int open_rows(const char* golden, const char* rows) {
    char path[1024];
    snprintf(path, sizeof(path), "%s.loads", golden);
    FILE* fp = fopen(path, "w");
    if (!fp) return -2;
    fputs(rows, fp);
    fclose(fp);
    openpete_load_windows_close(&g_lw);
    return openpete_load_windows_open(&g_lw, golden);
}

/** @brief Run the checks.
 *
 * @param argc Argument count.
 * @param argv argv[1] is the scratch golden's path.
 * @return 0 when every check passed. */
int main(int argc, char** argv) {
    if (argc != 2) return 64;
    /* 150 sectors at double speed take a second: 59.83 VBLANKs, rounded up. */
    check(openpete_load_read_vbls(150, 0x80) == 60, "a second of double-speed sectors");
    check(openpete_load_read_vbls(150, 0x00) == 120, "the same sectors at single speed");
    check(openpete_load_read_vbls(0, 0x80) == 0, "no sectors take no time");

    const uint32_t slack = OPENPETE_LOAD_SLACK_VBL;
    check(open_rows(argv[1], HEADER
                    "0 10 100 5000 1 150 0x80100000 0x80 - - - - reissued\n"
                    "1 60 300 9000 1 300 0x80100000 0x80 - - - - reissued\n"
                    "2 61 302 9100 1 15 0x80100000 0x80 - - - - pending\n# reads issued=3\n") == 3, "three reads load");
    check(!openpete_load_window_contains(&g_lw, 9, 98), "the record before the first read is outside");
    check(openpete_load_window_contains(&g_lw, 10, 100), "the read's own record is inside");
    check(openpete_load_window_slack_used(&g_lw, 160) == 0, "no slack is used while the data comes in");
    check(openpete_load_window_contains(&g_lw, 55, 160 + slack), "the slack's last VBLANK is inside");
    check(openpete_load_window_slack_used(&g_lw, 160 + slack) == slack, "and uses all of it");
    check(!openpete_load_window_contains(&g_lw, 56, 161 + slack), "the VBLANK after it is outside");
    check(openpete_load_window_contains(&g_lw, 61, 302), "a later read opens a window again");
    /* Read 1's data is in at 300 + 120; read 2, issued after it, at 302 + 6. */
    check(openpete_load_window_contains(&g_lw, 130, 420 + slack), "a long read outlasts a short one issued after it");
    check(!openpete_load_window_contains(&g_lw, 131, 421 + slack), "and ends at its own length");

    check(open_rows(argv[1], HEADER "0 10 100 5000 1 150 0x80100000 0x80 30 142 7000 2 2\n") == 1, "a read with its completion loads");
    check(openpete_load_window_contains(&g_lw, 40, 142 + slack), "a recorded completion ends the read");
    check(!openpete_load_window_contains(&g_lw, 41, 143 + slack), "in place of the sectors' time");

    check(open_rows(argv[1], HEADER "# reads issued=0\n") == -1, "a sidecar without reads is refused");
    check(!openpete_load_window_contains(&g_lw, 0, 0), "and leaves no window");
    check(open_rows(argv[1], HEADER "0 60 200 9000 1 300 0x80100000 0x80 - - - - x\n1 10 100 5000 1 150 0x80100000 0x80 - - - - x\n") == -1,
          "reads out of issue order are refused");
    check(openpete_load_windows_open(&g_lw, "/nonexistent/golden") == -1, "a missing sidecar is refused");
    if (!g_fail) printf("psxtrace_loads_test: PASS\n");
    return g_fail;
}
