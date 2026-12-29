/* state_op_queue_test - the order queued savestate requests run in.
 *
 * The run callback stands for the host: a load succeeds only while the
 * fiber is "parked at its site" (s_site), a save writes the moment the run is
 * at (s_now), and a load moves the run to the moment its slot holds. */

#include "state_op_queue.h"
#include "openpete_paths.h"

#include <stdio.h>
#include <string.h>

static int s_site;          /* loads can apply at this yield */
static int s_now;           /* the moment the run is at */
static int s_slot[4];       /* the moment each slot holds */
static int s_save_fails;    /* saves cannot be written */
static int s_reports;       /* the moment the last bug report took */
static char s_log[128];     /* one letter per request that left the queue */

static int run(state_op_t* op) {
    switch (op->kind) {
    case STATE_OP_SAVE_SLOT:
        if (s_save_fails) return STATE_OP_FAILED;
        s_slot[op->slot] = s_now;
        return STATE_OP_DONE;
    case STATE_OP_SAVE_FILE: s_slot[3] = s_now; return STATE_OP_DONE;   /* every file of this test is slot 3's */
    case STATE_OP_BUG_REPORT: s_reports = s_now; return STATE_OP_DONE;
    case STATE_OP_LOAD_FILE:
    case STATE_OP_LOAD_SLOT:
        if (!s_site) { op->site_waits++; return STATE_OP_SITE; }
        s_now = s_slot[op->kind == STATE_OP_LOAD_FILE ? 3 : op->slot];
        return STATE_OP_DONE;
    default: return STATE_OP_FAILED;
    }
}
static void finish(const state_op_t* op, int rc) {
    const char c = rc == STATE_OP_SUPERSEDED ? 'x' : state_op_is_load(op) ? 'L'
                       : op->kind != STATE_OP_BUG_REPORT ? 'S' : 'B';
    const size_t n_log = strlen(s_log);
    if (n_log + 1u < sizeof s_log) { s_log[n_log] = c; s_log[n_log + 1u] = '\0'; }
}

static int s_fail;
static void check(const char* what, int got, int want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %d, want %d\n", what, got, want);
}
static void check_log(const char* what, const char* want) {
    if (strcmp(s_log, want) == 0) return;
    s_fail++;
    printf("FAIL %s: ran %s, want %s\n", what, s_log, want);
}

static state_op_t q[8];
static int n;
static void reset(void) {
    n = 0; s_site = 0; s_save_fails = 0; s_now = 100; s_reports = 0; s_log[0] = '\0';
    for (int i = 0; i < 4; i++) s_slot[i] = 10 + i;
}
static void push(state_op_kind k, unsigned slot) { q[n++] = (state_op_t){.kind = k, .slot = slot, .path = slot == 3 ? "./state3" : NULL}; }
static void push_file(state_op_kind k, const char* path) { q[n++] = (state_op_t){.kind = k, .path = path}; }
static void yield(void) { n = state_op_queue_run(q, n, run, finish); }

/** @brief A load that only stood behind another has waited as well, and a wait ends with the load that had it. */
static void test_second_load(void) {
    /* The save over slot 0 ends the first load; the second was never tried. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    push(STATE_OP_LOAD_SLOT, 1);
    push(STATE_OP_SAVE_SLOT, 0);
    yield();
    check("the second load waits alone", n, 1);
    s_site = 1;
    push(STATE_OP_SAVE_SLOT, 2);
    yield();
    check("a save behind it takes the player's moment", s_slot[2], 100);
    check("and it comes", s_now, 11);

    /* With the waiting load superseded, the new requests run as they came. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    yield();
    push(STATE_OP_SAVE_SLOT, 0);
    push(STATE_OP_LOAD_SLOT, 1);
    push(STATE_OP_SAVE_SLOT, 2);
    s_site = 1;
    yield();
    check("the save over the slot took the player's moment", s_slot[0], 100);
    check("load, then save: the save holds the loaded state", s_slot[2], 11);
    check_log("order after a superseded load", "xSLS");
}

/** @brief A waiting load never reads what a later save wrote, by whatever name the save has the file; a failed save ends no load. */
static void test_same_file(void) {
    static const struct { state_op_kind load, save; const char *lp, *sp; int ends; } k[] = {
        {STATE_OP_LOAD_SLOT, STATE_OP_SAVE_FILE, NULL, "state3", 1},
        {STATE_OP_LOAD_FILE, STATE_OP_SAVE_SLOT, "x/../state3", NULL, 1},
        {STATE_OP_LOAD_FILE, STATE_OP_SAVE_FILE, "state3", ".//state3", 1},
        {STATE_OP_LOAD_FILE, STATE_OP_SAVE_FILE, "other3", "state3", 0},
    };
    for (int i = 0; i < 4; i++) {
        reset();
        if (k[i].lp) push_file(k[i].load, k[i].lp); else push(k[i].load, 3);
        yield();
        if (k[i].sp) push_file(k[i].save, k[i].sp); else push(k[i].save, 3);
        yield();
        check("loads left after a save of that file", n, !k[i].ends);
    }
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    yield();
    push(STATE_OP_SAVE_SLOT, 0);
    s_save_fails = 1;
    yield();
    check("a failed save leaves the load waiting", n, 1);
    s_site = 1;
    yield();
    check("and it reads its own state", s_now, 10);
}

/** @brief A save over the awaited file ends the load at every length a path can have, spelled alike or not. */
static void test_long_paths(void) {
    static const int k_len[] = {1023, 1024, 1279, 1280, OPENPETE_PATH_MAX - 1};
    for (size_t i = 0; i < sizeof k_len / sizeof k_len[0]; i++) {
        for (int dots = 0; dots < 2; dots++) {
            /* "/nowhere/aaa.../s", components of at most 200 bytes. */
            char want[OPENPETE_PATH_MAX], other[OPENPETE_PATH_MAX + 2];
            const int len = k_len[i] - 2 * dots;   /* "/." makes up the rest */
            for (int c = 0; c < len; c++) want[c] = c % 200 == 0 ? '/' : 'a';
            want[len] = '\0';
            if (want[len - 1] == '/') want[len - 1] = 'a';
            snprintf(other, sizeof other, "%s%s", dots ? "/." : "", want);
            reset();
            push_file(STATE_OP_LOAD_FILE, want);
            yield();
            push_file(STATE_OP_SAVE_FILE, other);
            yield();
            char what[64];
            snprintf(what, sizeof what, "loads left, path of %d bytes%s", k_len[i], dots ? ", other spelling" : "");
            check(what, n, 0);
        }
    }
}

/** @brief A save and a load of one slot found by one collection: neither runs, so the slot and the run stay, whether or not the load's park site is met. */
static void test_at_once(void) {
    static const struct { const char* what; int req, n, slot, now; } k[] = {
        /* The slot holds 10, the run is at 100. */
        {"save and load", STATE_REQ_SAVE | STATE_REQ_LOAD, -1, 10, 100},
        {"load alone", STATE_REQ_LOAD, 1, 10, 10},
        {"save alone", STATE_REQ_SAVE, 1, 100, 100},
        {"nothing", 0, 0, 10, 100},
    };
    for (size_t i = 0; i < 2 * sizeof k / sizeof k[0]; i++) {
        const size_t c = i / 2;
        state_op_kind op = STATE_OP_BUG_REPORT;
        reset();
        s_site = (int)(i % 2);
        const int got = state_req_op(k[c].req, &op);
        if (got > 0) push(op, 0);
        yield();
        s_site = 1;
        yield();
        check(k[c].what, got, k[c].n);
        check(k[c].what, s_slot[0], k[c].slot);
        check(k[c].what, s_now, k[c].now);
    }
}

/** @brief Report whether a load's notification holds a word. */
static int load_notice_has(int rc, int present, const char* word) {
    const char* fmt = state_op_notice(STATE_OP_LOAD_SLOT, rc, present);
    return fmt && strstr(fmt, word) != NULL;
}

/** @brief Every end of a player's save or load has a notification, a load whose state was saved over among them; a scheduled request has none. */
static void test_notices(void) {
    static const int k_rc[] = {STATE_OP_DONE, STATE_OP_FAILED, STATE_OP_SITE, STATE_OP_SITE_REFUSED, STATE_OP_SUPERSEDED};
    for (size_t i = 0; i < sizeof k_rc / sizeof k_rc[0]; i++) {
        check("a load's end is told", state_op_notice(STATE_OP_LOAD_SLOT, k_rc[i], 1) != NULL, 1);
        check("a scheduled load's is not", state_op_notice(STATE_OP_LOAD_FILE, k_rc[i], 1) != NULL, 0);
    }
    check("a dropped load is not told as a loaded one",
          load_notice_has(STATE_OP_SUPERSEDED, 1, "DROPPED"), 1);
    check("a missing file is told as an empty slot",
          load_notice_has(STATE_OP_FAILED, 0, "EMPTY"), 1);
}

int main(void) {
    test_at_once();
    test_notices();
    test_second_load();
    test_same_file();
    test_long_paths();

    /* Load pressed in the pause menu waits; the save pressed after it takes
     * the moment on screen, and the load still comes. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    yield();
    push(STATE_OP_SAVE_SLOT, 1);
    push(STATE_OP_BUG_REPORT, 0);
    yield();
    check("the save took the player's moment", s_slot[1], 100);
    check("the report took the player's moment", s_reports, 100);
    check("the load goes on waiting", n, 1);
    s_site = 1;
    yield();
    check("the load comes", s_now, 10);
    check("the queue is empty", n, 0);
    check_log("order", "SBL");

    /* The save is raised at the very yield the load was waiting for. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    yield();
    push(STATE_OP_SAVE_SLOT, 1);
    s_site = 1;
    yield();
    check("the save precedes a load that waited", s_slot[1], 100);
    check("and the load comes with it", s_now, 10);

    /* A save over the slot the load waits for ends the load. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    yield();
    push(STATE_OP_SAVE_SLOT, 0);
    s_site = 1;
    yield();
    check("the slot holds the player's moment", s_slot[0], 100);
    check("the run stays where it is", s_now, 100);
    check("nothing waits", n, 0);
    check_log("superseded", "xS");

    /* Without a wait the order of arrival stands, both ways. */
    reset();
    s_site = 1;
    push(STATE_OP_LOAD_SLOT, 0);
    push(STATE_OP_SAVE_SLOT, 1);
    yield();
    check("load, then save: the save holds the loaded state", s_slot[1], 10);
    reset();
    s_site = 1;
    push(STATE_OP_SAVE_SLOT, 1);
    push(STATE_OP_LOAD_SLOT, 1);
    yield();
    check("save, then load: the run returns to its own state", s_now, 100);
    check_log("arrival order", "SL");

    /* Loads keep their order. */
    reset();
    push(STATE_OP_LOAD_SLOT, 0);
    push(STATE_OP_LOAD_SLOT, 1);
    yield();
    check("both loads wait", n, 2);
    s_site = 1;
    yield();
    check("the later load is the last", s_now, 11);

    printf("state_op_queue_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail != 0;
}
