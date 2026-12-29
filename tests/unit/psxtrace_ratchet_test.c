/* tests/unit/psxtrace_ratchet_test.c - the oracle's list of tolerated rows
 * on synthetic inputs.
 *
 * A difference passes only when its whole row equals a listed one. This test
 * writes a list, feeds rows, and checks that a listed row passes once, that a
 * row differing from it in any one value does not, that a listed row never
 * fed is stale, that an unarmed list fails nothing and a `strict` one
 * everything, and that the load-span rule classifies a synthetic record
 * sequence as the verifier does. */
#include "openpete_log.h"
#include "openpete_psxtrace.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

/** @brief Print a failed check and mark the run failed.
 *
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail = 1;
    }
}

#define GTE_ROW "10 7419/6554b55dfbd6335b/ffff7fffff7fff77 7417/fdedf66b41db3af9/ffff7fffff7fff77"
#define BURST_ROW "g_Spu 100 101 0123456789abcdef"

/** @brief Write a list file.
 *
 * @param path Its path.
 * @param text Its text. */
static void put(const char* path, const char* text) {
    FILE* fp = fopen(path, "w");
    if (!fp) { check(0, "write the list"); return; }
    fputs(text, fp);
    fclose(fp);
}

/** @brief Check that a listed row passes once and that any other value at its record does not.
 *
 * @param path Scratch file the list is written to. */
static void test_exact(const char* path) {
    put(path, "[gte]\nvoice = [\"" GTE_ROW "\"]\nother = [\"11 5/1/2 5/3/2\"]\n"
              "[vbl]\nstart = [\"7 3 1\"]\n[bursts]\nvoice = [\"" BURST_ROW "\"]\n");
    check(openpete_ratchet_load(path) == 0 && openpete_ratchet_armed(), "load arms the list");
    check(openpete_ratchet_note(OPENPETE_RATCHET_GTE, GTE_ROW) == 1, "the listed row passes");
    check(openpete_ratchet_note(OPENPETE_RATCHET_GTE, GTE_ROW) == 0, "an entry admits one row");
    /* The same record with another hash, count or mask, on either side. */
    static const char* const wrong[] = {
        "11 5/1/2 5/4/2", "11 5/9/2 5/3/2", "11 6/1/2 5/3/2", "11 5/1/2 4/3/2", "11 5/1/2 5/3/3", "12 5/1/2 5/3/2", "11", ""};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
        check(openpete_ratchet_note(OPENPETE_RATCHET_GTE, wrong[i]) == 0, wrong[i]);
    check(openpete_ratchet_note(OPENPETE_RATCHET_VBL, "7 3 2") == 0, "another VBL delta is new");
    check(openpete_ratchet_note(OPENPETE_RATCHET_VBL, "7 3 1") == 1, "the listed VBL delta passes");
    check(openpete_ratchet_note(OPENPETE_RATCHET_GTE, "7 3 1") == 0, "a class does not admit another's row");
    check(openpete_ratchet_burst_opens("g_Spu", 100) == 1, "a listed burst opens");
    check(openpete_ratchet_burst_opens("g_Spu", 10) == 0, "a burst at another record does not");
    check(openpete_ratchet_burst_opens("g_Sp", 100) == 0, "a burst in another region does not");
    check(openpete_ratchet_note(OPENPETE_RATCHET_BURST, "g_Spu 100 102 0123456789abcdef") == 0, "a longer burst is new");
    check(openpete_ratchet_note(OPENPETE_RATCHET_BURST, "g_Spu 100 101 0123456789abcdee") == 0, "a burst with other bytes is new");
    /* "11 5/1/2 5/3/2" and the burst were never matched. */
    check(openpete_ratchet_report(1) == 2, "two stale rows on a complete run");
    check(openpete_ratchet_report(0) == 0, "no stale row on a run cut short");
}

/** @brief Check the lists that are empty, absent or malformed.
 *
 * @param path Scratch file the list is written to. */
static void test_files(const char* path) {
    check(openpete_ratchet_load("strict") == 0 && openpete_ratchet_armed(), "strict loads");
    check(openpete_ratchet_note(OPENPETE_RATCHET_VBL, "7 3 1") == 0, "strict lists nothing");
    check(openpete_ratchet_burst_opens("g_Spu", 100) == 0, "strict lists no burst");
    check(openpete_ratchet_load(NULL) == 0 && !openpete_ratchet_armed(), "no file leaves it unarmed");
    check(openpete_ratchet_note(OPENPETE_RATCHET_GTE, GTE_ROW) == 1, "unarmed fails nothing");
    static const char* const bad[] = {"[gte]\nvoice = [10]\n", "[gte]\nvoice = \"10\"\n", "[gte\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        put(path, bad[i]);
        check(openpete_ratchet_load(path) == -1, bad[i]);
    }
    put(path, "[gte]\nvoice = [\"0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
              "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789\"]\n");
    check(openpete_ratchet_load(path) == -1, "a row too long to compare whole is refused");
    check(openpete_ratchet_load("/nonexistent/list.toml") == -1, "an unreadable file is refused");
    openpete_ratchet_reset();
}

/** @brief Check that a list is named by its file alone, however long its folder and with either separator. */
static void test_name(void) {
    /* A file of the current folder whose name reads as a Windows path longer than the name kept. */
    static const char list[] = "\\\\wsl.localhost\\Ubuntu\\home\\somebody\\code\\openpete\\worktrees\\a-worktree-with-a-long-name\\games\\spyro-1"
                               "\\manifest\\tolerated\\psxtrace-demo-20k.toml";
    put(list, "[gte]\n");
    check(openpete_ratchet_load(list) == 0, "a list named by a Windows path loads");
    openpete_log_capture_begin();
    openpete_ratchet_report(0);
    size_t len = 0;
    char* said = openpete_log_capture_end(&len);
    check(said && strstr(said, "ratchet: key=psxtrace-demo-20k armed=1"), "it is named by its file alone");
    free(said);
    remove(list);
    openpete_ratchet_reset();
}

/** @brief Check the load-span rule over a synthetic record sequence with bursts. */
static void test_span(void) {
    /* Records 0..9: the reference issues a read at 2; a load burst opens at
     * 3 and heals at 6; another region opens at 5 (inside: the load burst
     * is open) and at 8 (outside: no read, no load burst open). */
    uint32_t open_load = 0;
    int inside_at_5 = 0, inside_at_8 = 1, inside_at_3 = 0;
    for (uint32_t rec = 0; rec < 10; rec++) {
        const int span = openpete_ratchet_span_open(rec == 2, open_load);
        if (rec == 2 && span) open_load++;      /* a burst opening with the read */
        if (rec == 3) { inside_at_3 = span; if (span) open_load++; }
        if (rec == 5) { inside_at_5 = span; if (span) open_load++; }
        if (rec == 6 && open_load) open_load -= 2u;  /* the read's and record 3's bursts heal */
        if (rec == 7 && open_load) open_load--;      /* record 5's heals */
        if (rec == 8) inside_at_8 = span;
    }
    check(inside_at_3 && inside_at_5, "bursts while a load burst is open lie inside the span");
    check(!inside_at_8, "a burst after every load burst healed lies outside");
    check(openpete_ratchet_span_open(0, 0) == 0, "no read, no open burst: outside");
}

/** @brief Run every case; exit 0 when all pass.
 *
 * @param argc Unused.
 * @param argv argv[1], when given, is the scratch file for the list.
 * @return 0 on success, 1 on any failed check. */
int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "psxtrace_ratchet_test.toml";
    test_exact(path);
    test_files(path);
    test_name();
    test_span();
    remove(path);
    printf("%s\n", g_fail ? "psxtrace_ratchet_test: FAIL" : "psxtrace_ratchet_test: PASS");
    return g_fail;
}
