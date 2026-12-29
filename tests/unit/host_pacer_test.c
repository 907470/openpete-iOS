/* host_pacer_test - the host pacer's rules on a clock the test advances: which
 * present rates capture for sub-tick presents, and what a held rewind leaves
 * of the deadlines.
 *
 * op_now and op_sleep_until are the test's own, so every instant is exact. */

#include "host_pacer.h"
#include "host_loop_internal.h"
#include "openpete_interp.h"
#include "openpete_native_render.h"
#include "openpete_pace_log.h"

#include <stdio.h>
#include <string.h>

static op_time_t s_now;     /* the clock */
static int s_interp;        /* the interpolation enable last stored */
static int s_fail;

op_time_t g_openpete_tick_period_ns;

op_time_t op_now(void) { return s_now; }
void op_sleep_until(op_time_t deadline_ns) { if (deadline_ns > s_now) s_now = deadline_ns; }
op_time_t op_pacer_slack_ns(void) { return 0; }
void op_virtual_clock_enable(op_time_t start_ns) { (void)start_ns; }
int op_virtual_clock_active(void) { return 0; }

void PsyX_SPUFeed_SetNominalRate(double rate) { (void)rate; }
void PsyX_SPUFeed_NoteSimSlips(unsigned long long periods) { (void)periods; }
void PsyX_SPUFeed_NoteSimLag(double periods) { (void)periods; }

int openpete_interp_init(void) { return 0; }
void openpete_interp_set_enabled(int on) { s_interp = on; }
void openpete_interp_set_deterministic(int on, op_time_t period_ns) { (void)on; (void)period_ns; }
bool host_headless_reextract_on(void) { return false; }
const char* openpete_config_env(const char* name) { (void)name; return NULL; }
int openpete_native_render_present_wait(uint64_t timeout_ns, uint64_t* id, uint64_t* waited) {
    (void)timeout_ns; (void)id; (void)waited;
    return 0;
}
void openpete_pace_set_slot_ns(int64_t ns) { (void)ns; }
void openpete_pace_flip(uint64_t id, int64_t at, int64_t waited) { (void)id; (void)at; (void)waited; }
void openpete_pace_wake(int64_t req, int64_t deadline, int64_t woke) { (void)req; (void)deadline; (void)woke; }
void openpete_pace_slip(uint8_t kind, int64_t periods, int64_t behind) { (void)kind; (void)periods; (void)behind; }
void openpete_pace_window(uint16_t id, int on) { (void)id; (void)on; }

static void check(const char* what, int arg, long long got, long long want) {
    if (got == want) return;
    s_fail++;
    printf("FAIL %s (%d): got %lld, want %lld\n", what, arg, got, want);
}

static void start(host_pacer_t* P, int fps, double scale) {
    openpete_options_t opts;
    memset(&opts, 0, sizeof opts);
    opts.render_fps = fps;
    opts.tick_scale = scale;
    s_now = OP_NS_PER_SEC;
    s_interp = 0;
    host_pacer_init(P, &opts, 60);
    host_pacer_start(P, &opts);
}

/* A present rate above the tick rate (29.913 Hz) has presents between ticks;
 * 30, a third of a percent above it, has one every ten seconds and stays at
 * one present per tick. */
static void test_interp_rates(void) {
    static const struct { int fps, on; } rows[] = {
        { 0, 0 }, { 24, 0 }, { 29, 0 }, { 30, 0 }, { 31, 1 }, { 40, 1 }, { 48, 1 },
        { 50, 1 }, { 59, 1 }, { 60, 1 }, { 120, 1 }, { 1000, 1 }, { 1000000, 1 },
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        host_pacer_t P;
        start(&P, rows[i].fps, 1.0);
        check("interpolation at launch, rate", rows[i].fps, s_interp, rows[i].on);
        start(&P, rows[i].fps, 0.25);
        check("interpolation at a quarter of the speed, rate", rows[i].fps, s_interp, rows[i].on);
        start(&P, 60, 1.0);
        host_pacer_request_fps(&P, 0);
        host_pacer_apply_live(&P);
        check("interpolation after a change to rate", 0, s_interp, 0);
        host_pacer_request_fps(&P, rows[i].fps);
        host_pacer_apply_live(&P);
        check("interpolation after a change to rate", rows[i].fps, s_interp, rows[i].on);
    }
}

/* A rewind held for 240 iterations of 16 ms: no iteration sleeps, and the
 * ticks after it start on a grid anchored at its end, with no stall booked. A
 * stall of the same length without a rewind is still booked. */
static void test_rewind_hold(void) {
    static const int rates[] = { 0, 60, 120 };
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++)
        for (int rewound = 1; rewound >= 0; rewound--) {
            host_pacer_t P;
            uint8_t flags;
            start(&P, rates[i], 1.0);
            for (int k = 0; k < 30; k++)
                host_pacer_advance(&P, false, host_pacer_sim_due(&P, false), host_pacer_sim_due(&P, false),
                                   false, false, false);
            op_time_t slept = 0;
            for (int k = 0; k < 240; k++) {
                s_now += 16000000;
                const op_time_t at = s_now;
                if (rewound) host_pacer_advance(&P, false, true, false, true, false, false);
                slept += s_now - at;
            }
            check("the hold slept, rate", rates[i], slept, 0);
            const op_time_t deadline = host_pacer_vbl_deadline(&P, &flags);
            if (rewound) check("a deadline for the first tick after the hold, rate", rates[i], deadline, 0);
            host_pacer_advance(&P, false, true, true, false, false, false);
            check(rewound ? "stalls booked after a rewind, rate" : "stalls booked after a stall, rate",
                  rates[i], (long long)P.sim_slip_events, rewound ? 0 : 1);
        }
}

int main(void) {
    test_interp_rates();
    test_rewind_hold();
    if (s_fail) { printf("host_pacer_test: %d failure(s)\n", s_fail); return 1; }
    printf("host_pacer_test: PASS\n");
    return 0;
}
