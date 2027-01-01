/* loss_test.c - the GPU loss report through the real rhi_vulkan.c and
 * rhi_loss.c over the fake Vulkan device, on every call that can notice a
 * loss and for every set of extensions a driver can offer.
 *
 * The fake GPU executes a recording's timestamps and markers in order and
 * stops where a case says. A case runs in a process of its own, since a loss
 * is final, with its stderr in a pipe; the checks read the lines a player's
 * log would hold. No schedule runs: the scheduler's calls the fake device
 * makes are the ones of an unscheduled caller, and the clock is a counter
 * SDL_Delay advances. The one thread the RHI may start is the one that asks
 * the driver: it runs to its end inside SDL_CreateThread, or, for a driver
 * that never answers, not at all. */
#define _GNU_SOURCE
#include "fakevk.h"
#include "op_sched.h"
#include "pt_harness.h"
#include "rhi.h"
#include "rhi_loss.h"
#include "volk.h"

#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- the unscheduled scheduler ---- */
static int64_t s_now;
int sched_active(void) { return 0; }
int sched_self(void) { return -1; }
int64_t sched_now(void) { return s_now; }
int sched_choose(int n, const char *site) { (void)n; (void)site; return 0; }
void sched_name(const void *obj, const char *name) { (void)obj; (void)name; }
void sched_point_ra(sched_op_kind kind, const void *obj, const void *ra) { (void)kind; (void)obj; (void)ra; }
void sched_sleep_until(int64_t t, const void *ra) { (void)ra; if (t > s_now) s_now = t; }
void sched_at(int64_t t, void (*fn)(void *), void *arg) { (void)t; fn(arg); }
int sched_wait_pred(int (*pred)(void *), void *arg, int64_t deadline, const void *obj, const void *ra)
{
    (void)obj; (void)ra;
    sched_sleep_until(deadline, NULL);
    return pred(arg);
}
const void *sched_watch_probe(int on) { (void)on; return NULL; }
void sched_tsan_acquire(const void *obj) { (void)obj; }
void sched_tsan_release(const void *obj) { (void)obj; }
void sched_fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}
void pt_note_sleep(void) {}
void pt_site_hit(pt_site site) { (void)site; }

/* ---- SDL, on one thread ---- */
static int s_driver_hangs;          /* the thread that asks the driver never comes back */
static int s_no_thread;             /* SDL_CreateThread fails */
static int s_threads;
SDL_Thread *SDL_CreateThreadRuntime(SDL_ThreadFunction fn, const char *name, void *data, SDL_FunctionPointer b,
                                    SDL_FunctionPointer e)
{
    (void)name; (void)b; (void)e;
    if (s_no_thread) return NULL;
    s_threads++;
    if (!s_driver_hangs) fn(data);
    return (SDL_Thread *)(uintptr_t)1;
}
void SDL_WaitThread(SDL_Thread *t, int *st)
{
    (void)t; (void)st;
    if (s_driver_hangs) { fprintf(stderr, "loss_test: joined a thread that never ends\n"); abort(); }
}
void SDL_DetachThread(SDL_Thread *t) { (void)t; }
SDL_ThreadID SDL_GetCurrentThreadID(void) { return 1; }
SDL_Mutex *SDL_CreateMutex(void) { return (SDL_Mutex *)(uintptr_t)1; }
void SDL_DestroyMutex(SDL_Mutex *m) { (void)m; }
static int s_held;
void SDL_LockMutex(SDL_Mutex *m) { (void)m; s_held++; }
void SDL_UnlockMutex(SDL_Mutex *m) { (void)m; s_held--; }
SDL_Condition *SDL_CreateCondition(void) { return (SDL_Condition *)(uintptr_t)1; }
void SDL_DestroyCondition(SDL_Condition *c) { (void)c; }
void SDL_SignalCondition(SDL_Condition *c) { (void)c; }
void SDL_BroadcastCondition(SDL_Condition *c) { (void)c; }
void SDL_WaitCondition(SDL_Condition *c, SDL_Mutex *m) { (void)c; (void)m; abort(); }
bool SDL_WaitConditionTimeout(SDL_Condition *c, SDL_Mutex *m, Sint32 ms) { (void)c; (void)m; s_now += ms * 1000000ll; return false; }
Uint64 SDL_GetTicksNS(void) { return (Uint64)s_now; }
void SDL_DelayNS(Uint64 ns) { s_now += (int64_t)ns; }
void SDL_Delay(Uint32 ms) { s_now += ms * 1000000ll; }
int SDL_GetAtomicInt(SDL_AtomicInt *a) { return a->value; }
int SDL_SetAtomicInt(SDL_AtomicInt *a, int v) { const int o = a->value; a->value = v; return o; }
int SDL_AddAtomicInt(SDL_AtomicInt *a, int v) { const int o = a->value; a->value += v; return o; }

/* ---- the cases ---- */
static int s_calls;                 /* the lost handler's calls */
static void on_lost(void) { s_calls++; }

/** @brief Create a windowed device with the given offers.
 * @param offer FK_OFFER_*.
 * @return The device. */
static rhi_device *up(unsigned offer)
{
    fakevk_offer(offer);
    setenv("OPENPETE_COMPILE_POOL", "0", 1);
    rhi_device *dev = rhi_create((SDL_Window *)(uintptr_t)0x1234, "loss_test", 1, NULL);
    if (!dev) { fprintf(stderr, "loss_test: rhi_create failed\n"); abort(); }
    rhi_set_device_lost_handler(on_lost);
    return dev;
}

/** @brief Record one frame's zones: "outer" holding "inner", then "last".
 * @param dev Device inside a frame. */
static void zones(rhi_device *dev)
{
    rhi_gpu_zone_begin(dev, "outer");
    rhi_gpu_zone_begin(dev, "inner");
    rhi_draw(dev, 3, 0);
    rhi_gpu_zone_end(dev);
    rhi_gpu_zone_end(dev);
    rhi_gpu_zone_begin(dev, "last");
    rhi_gpu_zone_end(dev);
}

/** @brief Render and present one frame on the inline path.
 * @param dev Device.
 * @return Whether the frame began. */
static bool frame(rhi_device *dev)
{
    if (!rhi_begin_frame(dev)) return false;
    zones(dev);
    rhi_end_frame(dev);
    return true;
}

/** @brief Render one frame into a stage image.
 * @param dev Device.
 * @param stage The image.
 * @return Whether the frame began. */
static bool stage_frame(rhi_device *dev, int stage)
{
    if (!rhi_begin_frame_offline(dev)) return false;
    zones(dev);
    rhi_end_frame_to_stage(dev, stage);
    return true;
}

#define ALL (FK_OFFER_MARKER | FK_OFFER_FAULT | FK_OFFER_ADDRESS)

/* One case a call that notices a loss. */
static void at_poll(void) { rhi_device *d = up(ALL); frame(d); frame(d); fakevk_lose(); frame(d); }
static void at_wait(void)
{
    rhi_device *d = up(ALL);
    rhi_set_present_blocking(d, true);
    stage_frame(d, 0); stage_frame(d, 1);
    fakevk_lose();
    stage_frame(d, 2);
}
static void at_acquire(void) { rhi_device *d = up(ALL); fakevk_force(FK_CALL_ACQUIRE, 1, VK_ERROR_DEVICE_LOST); frame(d); frame(d); }
static void at_submit(void) { rhi_device *d = up(ALL); fakevk_force(FK_CALL_SUBMIT, 1, VK_ERROR_DEVICE_LOST); frame(d); frame(d); }
static void at_present(void) { rhi_device *d = up(ALL); fakevk_force(FK_CALL_PRESENT, 0, VK_ERROR_DEVICE_LOST); frame(d); }
static void at_stage_fence(void) { rhi_device *d = up(ALL); stage_frame(d, 0); fakevk_lose(); rhi_present_stage_acquire(d); }
static void at_stage_submit(void)
{
    rhi_device *d = up(ALL);
    stage_frame(d, 0);
    rhi_present_stage_acquire(d);
    fakevk_lose();
    rhi_present_stage_submit(d, 0);
}
static void at_stage_present(void) { rhi_device *d = up(ALL); stage_frame(d, 0); fakevk_force(FK_CALL_PRESENT, 0, VK_ERROR_DEVICE_LOST); rhi_present_stage(d, 0); }
static void at_release_submit(void)
{
    rhi_device *d = up(ALL);
    stage_frame(d, 0);
    rhi_present_stage_acquire(d);
    fakevk_lose();
    rhi_present_stage_release(d);
}
static void at_release_present(void)
{
    rhi_device *d = up(ALL);
    stage_frame(d, 0);
    rhi_present_stage_acquire(d);
    fakevk_force(FK_CALL_PRESENT, 0, VK_ERROR_DEVICE_LOST);
    rhi_present_stage_release(d);
}
static void at_rebuild(void) { rhi_device *d = up(ALL); frame(d); rhi_notify_resize_immediate(d); fakevk_lose(); frame(d); }
static void at_one_shot(void) { rhi_device *d = up(ALL); frame(d); fakevk_lose(); rhi_gpu_buffer_create(d, 256); }

/* How far the GPU came: 3 zones are 6 marks, each beside a timestamp. */
static void stopped(void)
{
    rhi_device *d = up(ALL);
    fakevk_gpu_stop(12 + 5, 0);      /* the first frame, then outer's and inner's begins of the second */
    frame(d); frame(d);
    fakevk_lose();
    frame(d);
}
static void stopped_unstarted(void) { rhi_device *d = up(ALL); fakevk_gpu_stop(12, 0); frame(d); frame(d); fakevk_lose(); frame(d); }
/* A driver that lost its device signals every fence, so the slot is recorded again before anything reports it. */
static void kept(void)
{
    rhi_device *d = up(ALL);
    fakevk_gpu_stop(4, 1);
    frame(d); frame(d); frame(d);
    fakevk_lose();
    frame(d);
}
/* A zone left open by its caller is no sign of a loss, and a kept recording the GPU ran past is dropped. */
static void open_zone(void)
{
    rhi_device *d = up(ALL);
    for (int i = 0; i < 3; i++) {
        rhi_begin_frame(d);
        rhi_gpu_zone_begin(d, "never-ended");
        rhi_end_frame(d);
    }
    fakevk_lose();
    frame(d);
}
static void ran_past(void)
{
    rhi_device *d = up(ALL);
    fakevk_gpu_stop(4, 1);
    frame(d); frame(d); frame(d);
    fakevk_gpu_stop(-1, 0);
    frame(d); frame(d); frame(d); frame(d);
    fakevk_lose();
    frame(d);
}

/* What a driver may lack. */
static void no_fault(void) { rhi_device *d = up(FK_OFFER_MARKER); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void no_feature(void) { rhi_device *d = up(ALL | FK_OFFER_FEATURELESS); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void no_marker(void) { rhi_device *d = up(FK_OFFER_FAULT | FK_OFFER_ADDRESS); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void neither(void) { rhi_device *d = up(0); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void neither_unstarted(void)
{
    rhi_device *d = up(0);
    fakevk_gpu_stop(12, 0);          /* two frames of 6 timestamps; the third is submitted to a GPU that has stopped */
    frame(d); frame(d); frame(d);
    fakevk_lose();
    frame(d);
}
static void neither_kept(void) { rhi_device *d = up(0); fakevk_gpu_stop(2, 1); frame(d); frame(d); frame(d); fakevk_lose(); frame(d); }
static void own_memory(void) { rhi_device *d = up(ALL | FK_OFFER_OWN); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void timers_off(void) { setenv("OPENPETE_BUGREPORT_GPU", "0", 1); rhi_device *d = up(ALL); fakevk_gpu_stop(2, 0); frame(d); fakevk_lose(); frame(d); }
static void all_off(void) { setenv("OPENPETE_GPU_MARKS", "0", 1); at_poll(); }
static void on_cpu(void) { rhi_device *d = up(ALL | FK_OFFER_CPU); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); frame(d); }
static void refused(void) { rhi_device *d = up(ALL | FK_OFFER_REFUSE); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); frame(d); fakevk_lose(); frame(d); }
/* The list could not be read for want of memory: its length is known and nothing else. */
static void no_list(void)
{
    up(ALL);
    rhi_loss l;
    const char *out[2];
    fprintf(stderr, "of a missing list: %u\n", rhi_loss_exts(&l, (VkPhysicalDevice)(uintptr_t)1, NULL, 5, "1", out));
}
static void asked_for(void) { up(ALL); fprintf(stderr, "enabled=%u\n", fakevk_enabled()); }

/* The report never holds the run's end. */
static void never_answers(void)
{
    rhi_device *d = up(ALL);
    s_driver_hangs = 1;
    frame(d);
    fakevk_lose();
    const int64_t t0 = s_now;
    frame(d);
    fprintf(stderr, "stuck=%d waited_ms=%lld\n", rhi_driver_stuck(d), (long long)((s_now - t0) / 1000000));
    rhi_destroy(d);
    fprintf(stderr, "destroyed=%lu\n", fakevk_devices_destroyed());
}
/* A screenshot's copy rides the frame before the loss; the teardown waits the device idle for it only while the
 * driver answers. */
static void shot_at_loss(int hangs)
{
    rhi_device *d = up(ALL);
    s_driver_hangs = hangs;
    rhi_begin_frame(d);
    zones(d);
    fprintf(stderr, "queued=%d\n", rhi_shot_queue(d, 1));
    rhi_end_frame(d);
    fakevk_lose();
    frame(d);
    if (hangs) fakevk_hang();
    rhi_shot_drain(d);
    fprintf(stderr, "stuck=%d ready=%d\n", rhi_driver_stuck(d), rhi_shot_ready(d, NULL, NULL, NULL, NULL));
}
static void shot_stuck(void) { shot_at_loss(1); }
static void shot_answered(void) { shot_at_loss(0); }
static void no_thread(void) { rhi_device *d = up(ALL); s_no_thread = 1; frame(d); fakevk_lose(); frame(d); fprintf(stderr, "stuck=%d\n", rhi_driver_stuck(d)); rhi_destroy(d); fprintf(stderr, "destroyed=%lu\n", fakevk_devices_destroyed()); }
static void again(void) { rhi_device *d = up(ALL); stage_frame(d, 0); rhi_present_stage_acquire(d); fakevk_lose(); stage_frame(d, 1); rhi_present_stage_submit(d, 0); rhi_present_stage_release(d); rhi_begin_frame(d); rhi_gpu_buffer_create(d, 256); }
static void at_exit_(void) { rhi_device *d = up(ALL); frame(d); fakevk_lose(); rhi_destroy(d); fprintf(stderr, "destroyed=%lu\n", fakevk_devices_destroyed()); }
static void not_lost(void) { rhi_device *d = up(ALL); fakevk_force(FK_CALL_SUBMIT, 0, VK_ERROR_OUT_OF_HOST_MEMORY); frame(d); }

/* What it had read. */
static void read_below(void)
{
    rhi_device *d = up(ALL);
    rhi_create_storage_buffer_device(d, 123456);
    for (int i = 0; i < 4; i++) rhi_create_storage_buffer_device(d, 7777);
    fakevk_set_fault(VK_SUCCESS, (fakevk_buffer_address(123456, 0) + (1ull << 32) - 24) & ~4095ull, 4096);
    frame(d);
    fakevk_lose();
    frame(d);
}
static void read_freed(void)
{
    rhi_device *d = up(ALL);
    rhi_destroy_buffer(d, rhi_create_storage_buffer_device(d, 123456));
    fakevk_set_fault(VK_SUCCESS, fakevk_buffer_address(123456, 1) + 100, 1);
    frame(d);
    fakevk_lose();
    frame(d);
}
static void read_image(void)
{
    rhi_device *d = up(ALL);
    rhi_create_rgba8(d, 321, 123);
    rhi_gpu_buffer_create(d, 4242);
    fakevk_set_fault(VK_SUCCESS, fakevk_buffer_address(4242, 0) + 8, 1);
    frame(d);
    fakevk_lose();
    frame(d);
}
static void no_records(void) { rhi_device *d = up(ALL); fakevk_set_fault(VK_ERROR_UNKNOWN, 0, 0); frame(d); fakevk_lose(); frame(d); }

#define FAULT "the driver's fault records: \"fakevk fault\""
/* A case and what its log must hold and must not; reports is how many. */
static const struct { const char *name; void (*run)(void); int reports; const char *has[4]; const char *hasnt[2]; } k_case[] = {
    { "at_poll", at_poll, 1, { "device lost on fence poll", FAULT, "zones recorded 3 begun 3 completed 3" }, { 0 } },
    { "at_wait", at_wait, 1, { "device lost on fence wait", FAULT }, { 0 } },
    { "at_acquire", at_acquire, 1, { "device lost on acquire", FAULT }, { 0 } },
    { "at_submit", at_submit, 1, { "device lost on frame", FAULT, "not submitted, zones recorded 3" }, { 0 } },
    { "at_present", at_present, 1, { "device lost on present", FAULT }, { 0 } },
    { "at_stage_fence", at_stage_fence, 1, { "device lost on stage fence wait", FAULT }, { 0 } },
    { "at_stage_submit", at_stage_submit, 1, { "device lost on present step", FAULT, "slot 2 (present step" }, { 0 } },
    { "at_stage_present", at_stage_present, 1, { "device lost on present", FAULT, "slot 2 (present step, serial 2): submitted, zones recorded 1 begun 1 completed 1" }, { 0 } },
    { "at_release_submit", at_release_submit, 1, { "device lost on stage release", FAULT }, { 0 } },
    { "at_release_present", at_release_present, 1, { "device lost on stage-release", FAULT, "slot 2 (present step, serial 2): submitted, zones recorded 1 begun 1 completed 1" }, { 0 } },
    { "at_rebuild", at_rebuild, 1, { "device lost on swapchain rebuild", FAULT, "completed 3" }, { 0 } },
    { "at_one_shot", at_one_shot, 1, { "device lost on one-shot", FAULT }, { 0 } },
    { "stopped", stopped, 1, { "from its marks", "completed 3; begun and not completed: none; next: none",
                               "zones recorded 3 begun 2 completed 0; begun and not completed: outer inner; next: last" }, { 0 } },
    { "stopped_unstarted", stopped_unstarted, 1, { "begun 0 completed 0; begun and not completed: none; next: outer" }, { 0 } },
    { "kept", kept, 1, { "its fence signalled with zones not complete): submitted, zones recorded 3 begun 2 completed 0; begun and not completed: outer inner" }, { 0 } },
    { "open_zone", open_zone, 1, { "begun and not completed: never-ended" }, { "its fence signalled with zones not complete" } },
    { "ran_past", ran_past, 1, { "completed 3" }, { "its fence signalled with zones not complete" } },
    { "no_fault", no_fault, 1, { "enabled=0", "buffer_marker=unused without device_fault device_fault=absent", "from its zone timestamps", "begun and not completed: outer inner; next: last" }, { "driver's fault" } },
    { "no_feature", no_feature, 1, { "enabled=0", "buffer_marker=unused without device_fault device_fault=absent", "from its zone timestamps", "begun and not completed: outer inner; next: last" }, { "driver's fault" } },
    { "no_marker", no_marker, 1, { "enabled=6", "buffer_marker=absent device_fault=enabled ranges=on\n", FAULT, "begun and not completed: outer inner; next: last" }, { 0 } },
    { "neither", neither, 1, { "enabled=0", "buffer_marker=absent device_fault=absent", "from its zone timestamps", "begun and not completed: outer inner; next: last" }, { "driver's fault" } },
    { "neither_unstarted", neither_unstarted, 1, { "serial 3): submitted, zones recorded 3 begun 0 completed 0", "serial 2): submitted, zones recorded 3 begun 3 completed 3" }, { 0 } },
    { "neither_kept", neither_kept, 1, { "its fence signalled with zones not complete): submitted, zones recorded 3 begun 2" }, { 0 } },
    { "own_memory", own_memory, 1, { "mark buffer creation failed; zone timestamps stand in", "from its zone timestamps", "begun and not completed: outer inner", FAULT }, { 0 } },
    { "timers_off", timers_off, 1, { "from its marks", "begun and not completed: outer inner" }, { "GPU pass timers on" } },
    { "all_off", all_off, 1, { "buffer_marker=declined device_fault=declined", "fault records: extension off" }, { "driver's fault" } },
    { "on_cpu", on_cpu, 0, { "enabled=0", "buffer_marker=declined" }, { 0 } },
    { "refused", refused, 1, { "trying without the loss-report extensions", "enabled=0", "fault records: extension off" }, { 0 } },
    { "asked_for", asked_for, 0, { "enabled=7", "buffer_marker=enabled device_fault=enabled ranges=on\n" }, { 0 } },
    { "no_list", no_list, 0, { "of a missing list: 0" }, { 0 } },
    { "never_answers", never_answers, 1, { "did not answer in 2000 ms", "stuck=1 waited_ms=2000", "destroyed=0", "completed 3" }, { "driver's fault" } },
    { "shot_stuck", shot_stuck, 1, { "queued=0", "did not answer in 2000 ms", "stuck=1 ready=-1" }, { 0 } },
    { "shot_answered", shot_answered, 1, { "queued=0", "stuck=0 ready=0" }, { 0 } },
    { "no_thread", no_thread, 1, { "the driver is not asked: no thread", "stuck=0", "destroyed=1" }, { "driver's fault" } },
    { "again", again, 1, { "device lost on fence wait" }, { 0 } },
    { "at_exit", at_exit_, 0, { "destroyed=1" }, { "loss: how far" } },
    { "not_lost", not_lost, 1, { "not asked for, the driver reported no lost device", "not submitted" }, { "driver's fault" } },
    { "read_below", read_below, 1, { "just below its start modulo 2^32 (an index that went below zero): device storage buffer, 123456 B",
                                     "offset -4096, made" }, { 0 } },
    { "read_freed", read_freed, 1, { "inside, but FREED: device storage buffer, 123456 B", "offset 100, made at serial 0, freed at serial 1" }, { 0 } },
    { "read_image", read_image, 1, { "inside: compute buffer, 4242 B", "offset 8,", "nearest below: texture 321x123" }, { 0 } },
    { "no_records", no_records, 1, { "the driver has no fault records" }, { 0 } },
};

/** @brief Count a text's occurrences in a log.
 * @param log The log.
 * @param t The text.
 * @return The count. */
static int count(const char *log, const char *t)
{
    int n = 0;
    for (const char *p = log; (p = strstr(p, t)) != NULL; p++) n++;
    return n;
}

/** @brief Run one case in a child and read its stderr.
 * @param i Its index.
 * @param log Receives the text.
 * @param cap Its room.
 * @return The child's wait status. */
static int run_case(size_t i, char *log, size_t cap)
{
    int fd[2], st = 0;
    if (pipe(fd) != 0) return -1;
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], 2);
        close(fd[0]); close(fd[1]);
        k_case[i].run();
        fprintf(stderr, "handler calls=%d locks held=%d\n", s_calls, s_held);
        _exit(0);
    }
    close(fd[1]);
    size_t n = 0;
    for (ssize_t r; n + 1 < cap && (r = read(fd[0], log + n, cap - 1 - n)) > 0; ) n += (size_t)r;
    log[n] = 0;
    close(fd[0]);
    waitpid(pid, &st, 0);
    return st;
}

/** @brief Check one case's log against its row.
 * @param i The case.
 * @param st Its wait status.
 * @param log Its stderr.
 * @return The number of checks that failed. */
static int check_case(size_t i, int st, const char *log)
{
    int bad = 0;
    char calls[40];
    snprintf(calls, sizeof calls, "handler calls=%d locks held=0\n", k_case[i].reports);
#define CK(c, ...) do { if (!(c)) { printf("FAIL %s: ", k_case[i].name); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)
    CK(st == 0, "wait status %#x", (unsigned)st);
    CK(count(log, "loss: how far the GPU came") == k_case[i].reports, "%d reports, %d expected",
       count(log, "loss: how far the GPU came"), k_case[i].reports);
    CK(strstr(log, calls), "no line %s", calls);
    for (int k = 0; k < 4 && k_case[i].has[k]; k++) CK(strstr(log, k_case[i].has[k]), "no line with \"%s\"", k_case[i].has[k]);
    for (int k = 0; k < 2 && k_case[i].hasnt[k]; k++) CK(!strstr(log, k_case[i].hasnt[k]), "a line with \"%s\"", k_case[i].hasnt[k]);
#undef CK
    return bad;
}

int main(int argc, char **argv)
{
    static char log[1u << 18];
    int bad = 0, ran = 0;
    for (size_t i = 0; i < sizeof k_case / sizeof *k_case; i++) {
        if (argc > 1 && strcmp(argv[1], k_case[i].name)) continue;
        const int st = run_case(i, log, sizeof log);
        const int b = check_case(i, st, log);
        if (b || argc > 1) printf("--- %s\n%s\n", k_case[i].name, log);
        bad += b;
        ran++;
    }
    printf("rhi_loss_test: %d case(s), %d failed check(s)\n", ran, bad);
    return bad || !ran;
}
