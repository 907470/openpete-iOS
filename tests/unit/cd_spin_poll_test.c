/* tests/unit/cd_spin_poll_test.c - which spin on a deferred read got its time
 * from a recorded poll (cd_spin_poll.h). */
#include "cd_spin_poll.h"

#include <stdio.h>

static int s_fail;

/** @brief Take the note and count a wrong answer.
 * @param p The note.
 * @param read The deferred read at the tick.
 * @param vbl The VBL count at the tick.
 * @param want The expected answer.
 * @param what What was checked. */
static void tick(cd_spin_poll_t* p, uint32_t read, uint32_t vbl, int want, const char* what) {
    if (cd_spin_poll_take(p, read, vbl) == want) return;
    s_fail++;
    printf("FAIL: %s\n", what);
}

/** @brief Run the cases.
 * @return 0 when every answer is the expected one, else 1. */
int main(void) {
    cd_spin_poll_t p = {0};
    tick(&p, 1, 100, 0, "a spin that asked nothing is charged");
    cd_spin_poll_note(&p, 1, 100);
    tick(&p, 1, 100, 1, "a spin that asked is not");
    tick(&p, 1, 100, 0, "a poll stands for one tick");
    cd_spin_poll_note(&p, 1, 100);
    tick(&p, 1, 101, 0, "a poll before the last VBLANK is another interval's");
    cd_spin_poll_note(&p, 1, 100);
    tick(&p, 2, 100, 0, "a poll of the read before is not this read's");
    cd_spin_poll_note(&p, 0, 100);
    tick(&p, 0, 100, 0, "a poll that saw the read complete stands for none");
    cd_spin_poll_note(&p, 1, 100);
    tick(&p, 0, 100, 0, "a tick with no read deferred charges nothing by this rule");
    tick(&p, 1, 100, 0, "and takes the note with it");
    if (!s_fail) printf("cd_spin_poll_test: PASS\n");
    return s_fail != 0;
}
