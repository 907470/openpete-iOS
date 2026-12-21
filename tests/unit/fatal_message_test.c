/* fatal_message_test.c - the fatal-message box decision against
 * OPENPETE_MSGBOX_SKIP, and the stderr line and suppression log line an
 * interactive run with the variable set still writes. */
#include "openpete_env_rows.h"
#include "openpete_fatal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/** @brief Stand in for the log file sink, inactive in this test.
 *
 * @return "", the inactive sink's path. */
const char* openpete_log_file_path(void) { return ""; }

static int s_fail = 0;

/** @brief Record a failed check with its line. */
static void check(int ok, const char* what, int line) {
    if (!ok) {
        fprintf(stdout, "FAIL line %d: %s\n", line, what);
        s_fail = 1;
    }
}
#define CHECK(c) check((c), #c, __LINE__)

/** @brief Set OPENPETE_MSGBOX_SKIP to a value, or unset it for NULL. */
static void set_skip(const char* v) {
    if (v) setenv("OPENPETE_MSGBOX_SKIP", v, 1);
    else unsetenv("OPENPETE_MSGBOX_SKIP");
}

/** @brief Run openpete_fatal_message with stderr sent to a file and return what it wrote.
 *
 * @param path The capture file.
 * @param buf Receives the captured text.
 * @param cap Size of buf. */
static void capture_fatal(const char* path, char* buf, size_t cap) {
    fflush(stderr);
    int saved = dup(2);
    FILE* f = fopen(path, "w+");
    if (!f || saved < 0) { CHECK(!"capture file"); buf[0] = 0; return; }
    dup2(fileno(f), 2);
    openpete_fatal_message(OP_E_DISC_READ, "Test title", "Test message.");
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    size_t n = fseek(f, 0, SEEK_SET) == 0 ? fread(buf, 1, cap - 1, f) : 0;
    buf[n] = 0;
    fclose(f);
    remove(path);
}

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    snprintf(path, sizeof path, "%s/fatal_message_test.stderr", dir);
    remove(path);

    set_skip(NULL);
    CHECK(!openpete_msgbox_skip());
    CHECK(!openpete_fatal_box_wanted()); /* off until set */
    openpete_fatal_set_interactive(1);
    CHECK(openpete_fatal_box_wanted());
    set_skip("1");
    CHECK(openpete_msgbox_skip());
    CHECK(!openpete_fatal_box_wanted());
    set_skip("yes");
    CHECK(!openpete_fatal_box_wanted());
    set_skip("0");
    CHECK(openpete_fatal_box_wanted());
    set_skip("");
    CHECK(openpete_fatal_box_wanted());
    openpete_fatal_set_interactive(0);
    set_skip("1");
    CHECK(!openpete_fatal_box_wanted());

    /* An interactive run with the box suppressed still writes the
     * message line and says it skipped the box. */
    char out[4096];
    openpete_fatal_set_interactive(1);
    capture_fatal(path, out, sizeof out);
    CHECK(strstr(out, "openpete: Test title: Test message.") != NULL);
    CHECK(strstr(out, "message box suppressed (OPENPETE_MSGBOX_SKIP)") != NULL);

    /* A non-interactive run writes the line and no suppression note. */
    openpete_fatal_set_interactive(0);
    capture_fatal(path, out, sizeof out);
    CHECK(strstr(out, "openpete: Test title: Test message.") != NULL);
    CHECK(strstr(out, "message box suppressed") == NULL);

    if (!s_fail) printf("fatal_message_test: PASS (12 decisions, 2 captures)\n");
    return s_fail;
}
