/* tests/unit/input_stage_test.c - input_stage_verdict (openpete_input_log.h).
 *
 * The game's rest pad over the delivered bytes is no mismatch; a readback, a
 * stage or a delivery one unit off is. */
#include "openpete_input_log.h"

#include <stdio.h>

static int s_fail;

/** @brief Count and print a verdict that differs from the expected one.
 * @param what The case.
 * @param got The verdict.
 * @param want The expected verdict. */
static void expect(const char* what, input_stage_verdict_t got, input_stage_verdict_t want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s: got %d want %d\n", what, (int)got, (int)want);
}

/** @brief Run the cases.
 * @return 0 when every verdict is the expected one, else 1. */
int main(void) {
    const openpete_input_port_t centre = { 0xFFFFu, { 128, 128, 128, 128 }, 1 };
    const openpete_input_port_t press = { 0xBFFFu, { 128, 128, 128, 128 }, 1 };
    const openpete_input_port_t rest = { 0xFFFFu, { 127, 127, 127, 127 }, 1 };

    expect("equal", input_stage_verdict(&centre, &centre, &centre), INPUT_STAGE_MATCH);
    expect("equal without a write", input_stage_verdict(&centre, NULL, &centre), INPUT_STAGE_MATCH);
    expect("rest delivered", input_stage_verdict(&rest, &rest, &rest), INPUT_STAGE_MATCH);
    expect("game rest", input_stage_verdict(&centre, &centre, &rest), INPUT_STAGE_GAME_REST);
    expect("game rest over a press", input_stage_verdict(&press, &press, &rest), INPUT_STAGE_GAME_REST);

    expect("rest without a write", input_stage_verdict(&centre, NULL, &rest), INPUT_STAGE_MISMATCH);
    expect("rest, delivery not staged", input_stage_verdict(&centre, &press, &rest), INPUT_STAGE_MISMATCH);
    expect("rest, host delivered it", input_stage_verdict(&centre, &rest, &rest), INPUT_STAGE_MISMATCH);
    expect("lost press", input_stage_verdict(&press, &press, &centre), INPUT_STAGE_MISMATCH);
    for (int k = 0; k < 4; k++) {
        openpete_input_port_t rb = rest, st = centre;
        rb.axes[k]--;
        expect("readback one unit off rest", input_stage_verdict(&centre, &centre, &rb), INPUT_STAGE_MISMATCH);
        st.axes[k]--;
        expect("stage one unit off", input_stage_verdict(&st, &centre, &rest), INPUT_STAGE_MISMATCH);
    }
    openpete_input_port_t rb = rest;
    rb.bits = 0xFFFEu;
    expect("rest with a button", input_stage_verdict(&centre, &centre, &rb), INPUT_STAGE_MISMATCH);

    if (!s_fail) printf("input_stage_test: PASS\n");
    return s_fail != 0;
}
