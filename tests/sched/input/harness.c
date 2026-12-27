/* harness.c - the host-input interleaving harness: the real host_input.c,
 * included whole, with its pump thread and its consumer run under the
 * deterministic scheduler over the numbered devices of stubs.c.
 *
 * The scheduled thread 0 is the consumer (the sim thread): it makes the
 * first publish, as the engine does before the split, starts the pump and
 * reads while the pump publishes samples 2 .. HI_LAST. Every read must be
 * one publish whole, never older than the read before it, and the read
 * after the pump has finished must return the last publish.
 *
 * The scheduler executes atomics sequentially consistent, so the harness
 * covers every order of the steps up to the bound and not the reordering a
 * weaker memory order would allow. In the race-detector build the same
 * scenarios run over libtsan, which reports shared bytes no atomic covers.
 *
 * Usage: host_input_sched [--control] [--p P] [--jobs N] [--only SCENARIO]
 * --control stops at the first property that fails and passes only then (the
 * mutants' runs); --p sets the preemption bound (2).
 * Exit 0 pass, 1 a property failed or a control went undetected, 2 the run
 * was vacuous (no schedule made a reader refuse a copy), 3 it did not
 * complete its bound. */
#define _GNU_SOURCE
#include HI_SOURCE

#include "input_pattern.h"
#include "op_sched.h"

#include <stdio.h>
#include <sys/mman.h>

#define RA __builtin_return_address(0)

enum { HI_LAST = 4, HI_READS = 2 };

/** What the schedules did, shared by every forked child. */
typedef struct hi_counts {
    _Atomic long reads;    /**< consumer reads checked while the pump ran */
    _Atomic long loads;    /**< consumer loads of a seqlock count, two per copy tried */
    _Atomic long mid;      /**< reads that returned a publish between the first and the last */
} hi_counts;
static hi_counts *s_n;

/** @brief Count the consumer's loads of the seqlock counts (the scheduler's step hook).
 * @param arg Unused.
 * @param thread The yielding thread.
 * @param kind Its pending operation.
 * @param obj The object of the operation.
 * @param ra Unused. */
static void count_loads(void *arg, int thread, sched_op_kind kind, const void *obj, const void *ra)
{
    (void)arg; (void)ra;
    if (thread != 0 || kind != SCHED_OP_ATOMIC) return;
    if (obj == &s_snap_seq || obj == &s_sdl_seq[0] || obj == &s_sdl_seq[1])
        atomic_fetch_add_explicit(&s_n->loads, 1, memory_order_relaxed);
}

/** @brief Watch bytes [off, off + bytes) of both SDL snapshot buffers and their counts.
 * @param off Offset into host_sdl_state_t.
 * @param bytes Byte count. */
static void watch_sdl(size_t off, size_t bytes)
{
    const size_t w0 = off / 8u, nw = SEQ_WORDS(off % 8u + bytes);
    sched_watch(&s_sdl_words[0][w0], nw * 8u, "sdl words 0");
    sched_watch(&s_sdl_words[1][w0], nw * 8u, "sdl words 1");
    sched_watch(s_sdl_seq, sizeof s_sdl_seq, "sdl counts");
}

/** @brief Pump body: publish the SDL snapshots of samples 2 .. HI_LAST.
 * @param arg Unused.
 * @return 0. */
static int pump_sdl(void *arg)
{
    (void)arg;
    for (hi_sample = 2; hi_sample <= HI_LAST; hi_sample++) openpete_host_input_publish_sdl();
    return 0;
}

/** @brief Pump body: publish the pad samples 2 .. HI_LAST.
 * @param arg Unused.
 * @return 0. */
static int pump_pad(void *arg)
{
    (void)arg;
    for (hi_sample = 2; hi_sample <= HI_LAST; hi_sample++) openpete_host_input_sample(false);
    return 0;
}

/** @brief Read the mouse snapshot and check it is one publish whole.
 * @return Its sample number. */
static unsigned read_mouse(void)
{
    openpete_mouse_state_t m;
    openpete_host_input_mouse(&m);
    const float f = (float)m.buttons;
    if (m.px != f || m.py != f || m.win_w != f || m.win_h != f || m.in_window != m.buttons)
        sched_fail("torn mouse: px %g py %g w %g h %g buttons %u in %u", m.px, m.py, m.win_w, m.win_h, m.buttons,
                   m.in_window);
    return m.buttons;
}

/** @brief Read the last pad slot's SDL state and check it is one publish whole.
 * @return Its sample number. */
static unsigned read_pad_state(void)
{
    host_pad_state_t ps;
    host_sdl_pad(OPENPETE_PAD_SLOTS - 1, &ps);
    const unsigned n = (unsigned)ps.type;
    if (!ps.have_pad) sched_fail("pad state: absent in sample %u", n);
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++)
        if (ps.buttons[b] != (n & 1u)) sched_fail("torn pad state: button %d is not of sample %u", b, n);
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++)
        if (ps.axes[a] != hi_raw_axis(n, a)) sched_fail("torn pad state: axis %d is %d in sample %u", a, ps.axes[a], n);
    return n;
}

/** @brief Latch the pad sample as a tick does and check that every slot, the instant, the sequence and the bytes stamped for the game are of one publish.
 * @return Its sample number. */
static unsigned read_latch(void)
{
    openpete_host_input_latch(false);
    const unsigned n = (0xFFFFu ^ openpete_host_input_latched_bits()) & 0xFFu;
    for (int sl = 0; sl < OPENPETE_PAD_SLOTS; sl++) {
        openpete_pad_snapshot_t s;
        if (!openpete_host_input_latched_slot(sl, &s)) sched_fail("latch: slot %d absent in sample %u", sl, n);
        if (s.bits != hi_bits(n, sl)) sched_fail("torn latch: slot %d bits %04x in sample %u", sl, s.bits, n);
        for (int i = 0; i < 4; i++)
            if (s.axes[i] != hi_axis(n, i)) sched_fail("torn latch: slot %d axis %d in sample %u", sl, i, n);
    }
    if (openpete_host_input_latched_sample_ns() != (int64_t)n * 1000) sched_fail("torn latch: instant of sample %u", n);
    if (openpete_host_input_latched_seq() != 2u * n) sched_fail("torn latch: sequence of sample %u", n);
    if (g_PsyX_Pad_InputOverride != hi_bits(n, 0) || g_PsyX_Pad_AnalogOverride[3] != hi_axis(n, 3))
        sched_fail("latch: the bytes stamped for the game are not sample %u", n);
    return n;
}

/** @brief Run one read function against a pump: every read whole and in order, the last publish read once the pump is done.
 *
 * The consumer advances openpete_frame between reads, as the sim thread
 * does while the pump samples.
 * @param pump The pump body.
 * @param read The read; it returns the sample number.
 * @param what The read's name in a failure. */
static void run_against(int (*pump)(void *), unsigned (*read)(void), const char *what)
{
    sched_set_step_hook(count_loads, NULL);
    const int t = sched_thread_create(pump, NULL, "pump", RA);
    unsigned last = 1;
    for (int i = 0; i < HI_READS; i++) {
        openpete_frame_set((unsigned)i + 1u);
        const unsigned n = read();
        atomic_fetch_add_explicit(&s_n->reads, 1, memory_order_relaxed);
        if (n > 1 && n < HI_LAST) atomic_fetch_add_explicit(&s_n->mid, 1, memory_order_relaxed);
        if (n < last) sched_fail("%s: sample %u read after sample %u", what, n, last);
        last = n;
    }
    sched_set_step_hook(NULL, NULL);
    sched_thread_join(t, RA);
    const unsigned n = read();
    if (n != HI_LAST) sched_fail("%s: sample %u read after the pump published %d", what, n, HI_LAST);
}

/** @brief Scenario: the mouse half of the SDL snapshot.
 * @param arg Unused. */
static void scen_mouse(void *arg)
{
    (void)arg;
    hi_sample = 1;
    openpete_host_input_publish_sdl();
    watch_sdl(offsetof(host_sdl_state_t, mouse), sizeof(openpete_mouse_state_t));
    run_against(pump_sdl, read_mouse, "mouse");
}

/** @brief Scenario: one pad slot of the SDL snapshot.
 * @param arg Unused. */
static void scen_pad_state(void *arg)
{
    (void)arg;
    hi_sample = 1;
    openpete_host_input_publish_sdl();
    watch_sdl(offsetof(host_sdl_state_t, pads) + (OPENPETE_PAD_SLOTS - 1) * sizeof(host_pad_state_t),
              sizeof(host_pad_state_t));
    run_against(pump_sdl, read_pad_state, "pad state");
}

/** @brief Scenario: the pad sample a tick latches.
 * @param arg Unused. */
static void scen_latch(void *arg)
{
    (void)arg;
    hi_sample = 1;
    openpete_host_input_sample(false);
    sched_watch(s_snap_words, sizeof s_snap_words, "pad words");
    sched_watch(&s_snap_seq, sizeof s_snap_seq, "pad count");
    run_against(pump_pad, read_latch, "latch");
}

/** @brief Scenario: a pump that stopped inside a pad publish; the latch keeps the previous sample whole and counts the failure.
 * @param arg Unused. */
static void scen_stopped(void *arg)
{
    (void)arg;
    hi_sample = 1;
    openpete_host_input_sample(false);
    if (read_latch() != 1) sched_fail("stopped pump: the first latch");
    atomic_store(&s_snap_seq, 3u);
    atomic_store(&s_snap_words[0], 0u);
    if (read_latch() != 1) sched_fail("stopped pump: the latch took part of a publish");
    if (openpete_host_input_seqlock_failures() != 1) sched_fail("stopped pump: the failure was not counted");
}

/** @brief Scenario: the synthetic pad, which the pump computes from the VBL counter the consumer advances; the latched bits are those of a count the counter held.
 * @param arg Unused. */
static void scen_synth(void *arg)
{
    (void)arg;
    hi_synth = 1;
    hi_sample = 1;
    openpete_frame_set(0);
    openpete_host_input_sample(false);
    const int t = sched_thread_create(pump_pad, NULL, "pump", RA);
    openpete_frame_set(8);
    openpete_host_input_latch(false);
    sched_thread_join(t, RA);
    openpete_host_input_latch(false);
    const unsigned bits = openpete_host_input_latched_bits();
    if (bits != (0xFFFFu ^ 0x4000u) && bits != (0xFFFFu ^ 0x2000u)) sched_fail("synthetic pad: bits %04x", bits);
}

/** One scenario; concurrent is 0 for one that counts no reads. */
static const struct { const char *name; void (*fn)(void *); int concurrent; } SCENARIOS[] = {
    { "mouse", scen_mouse, 1 }, { "pad_state", scen_pad_state, 1 }, { "latch", scen_latch, 1 },
    { "stopped", scen_stopped, 0 }, { "synth", scen_synth, 0 },
};

/** Command-line options. */
typedef struct hi_opts { int control, p, jobs; const char *only; } hi_opts;

/** @brief Explore one scenario and report it.
 * @param k Index into SCENARIOS.
 * @param o Options.
 * @return 0 pass, 1 a property failed, 2 vacuous, 3 the explorer failed or stopped short of its bound. */
static int run_scenario(int k, const hi_opts *o)
{
    memset(s_n, 0, sizeof *s_n);
    sched_config c = { .scenario = SCENARIOS[k].fn, .jobs = o->jobs, .stop_on_fail = 1, .quiet = 1,
                       .horizon_ns = 10000000000ll };
    c.mode = sched_noise() ? SCHED_MODE_PCT : SCHED_MODE_DFS;
    c.max_preemptions = o->p;
    c.seed = 1;
    c.pct_runs = 200;
    sched_result r;
    if (sched_explore(&c, &r) == 2) return 3;
    sched_print_result(SCENARIOS[k].name, &r);
    if (r.found) return 1;
    if (sched_noise() || !SCENARIOS[k].concurrent) return 0;
    const long refused = s_n->loads / 2 - s_n->reads;
    printf("host_input_sched: %s: %ld reads, %ld copies refused, %ld reads of a middle publish\n", SCENARIOS[k].name,
           (long)s_n->reads, refused, (long)s_n->mid);
    if (!r.complete) return 3;
    return refused > 0 && s_n->mid > 0 ? 0 : 2;
}

/** @brief Read the options.
 * @param argc Argument count.
 * @param argv Arguments.
 * @param o Receives them over its defaults.
 * @return 0, or -1 on an argument the usage does not have. */
static int parse_args(int argc, char **argv, hi_opts *o)
{
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--control")) { o->control = 1; continue; }
        if (!strcmp(argv[i], "--p") && v) o->p = atoi(v);
        else if (!strcmp(argv[i], "--jobs") && v) o->jobs = atoi(v);
        else if (!strcmp(argv[i], "--only") && v) o->only = v;
        else { fprintf(stderr, "host_input_sched: unknown argument %s\n", argv[i]); return -1; }
        i++;
    }
    return 0;
}

/** @brief Run every scenario the options select; a control stops at the first that fails a property.
 * @param o Options.
 * @return The worst status of run_scenario, a failed property above all; 3 when --only names none. */
static int run_all(const hi_opts *o)
{
    int rc = 0, ran = 0;
    for (int k = 0; k < (int)(sizeof SCENARIOS / sizeof SCENARIOS[0]); k++) {
        if (o->only && strcmp(o->only, SCENARIOS[k].name)) continue;
        const int one = run_scenario(k, o);
        ran++;
        if (one == 1 || (rc != 1 && one > rc)) rc = one;
        if (o->control && rc == 1) break;
    }
    if (!ran) fprintf(stderr, "host_input_sched: --only %s names no scenario\n", o->only);
    return ran ? rc : 3;
}

/** @brief Entry: explore every scenario, or the one --only names.
 * @param argc Argument count.
 * @param argv Arguments.
 * @return The exit status of the usage above. */
int main(int argc, char **argv)
{
    static const char *const VERDICT[] = { "PASS", "FAIL", "VACUOUS", "INCOMPLETE" };
    hi_opts o = { .p = 2, .jobs = 4 };
    if (parse_args(argc, argv, &o) != 0) return 3;
    if (sched_noise()) {
        const void *const code[] = { (const void *)openpete_host_input_latch };
        const char *const maps[] = { "openpete-build=" HI_BINARY_DIR, "openpete=" HI_SOURCE_DIR, "=" HI_BINARY_DIR };
        if (sched_tsan_markers(code, 1, maps, 3) < 0) return 3;
    }
    s_n = mmap(NULL, sizeof *s_n, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (s_n == MAP_FAILED) { perror("mmap"); return 3; }
    const int rc = run_all(&o);
    if (o.control) {
        printf("host_input_sched: control %s\n", rc == 1 ? "detected" : "UNDETECTED");
        return rc == 1 ? 0 : 1;
    }
    printf("host_input_sched: %s\n", VERDICT[rc]);
    return rc;
}
