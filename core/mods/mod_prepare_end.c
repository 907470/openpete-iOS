/* core/mods/mod_prepare_end.c - requests to end the process during a prepare step (mod_prepare_end.h). */
#include "mod_prepare_end.h"
#include "openpete_crash.h"
#include "openpete_log.h"

#include <stdatomic.h>
#include <stdio.h>

/* The request that was taken: a signal's number, or the console event's plus one; 0 for none. */
static atomic_int s_asked;

int openpete_prep_end_take(void) { return openpete_prep_end_asked() && atomic_exchange(&s_asked, 0) != 0; }

#ifdef _WIN32
#include <windows.h>

#define END_CLASS L"openpete-prepare-end"

/* The window that takes the end of the Windows session while the watch is on. Only the thread that made a window can
 * take its messages and destroy it. */
static _Thread_local HWND s_window;

/** @brief The window's procedure: take the question whether the Windows session may end as the request to end the game. */
static LRESULT CALLBACK on_window(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_QUERYENDSESSION) return DefWindowProcW(w, msg, wp, lp);
    atomic_store(&s_asked, CTRL_SHUTDOWN_EVENT + 1);
    return TRUE;
}

/** @brief Create the window on the calling thread.
 *
 * It is never shown. It is a top-level window, since a message-only one gets
 * neither message. */
static void window_open(void) {
    const WNDCLASSW cls = { .lpfnWndProc = on_window, .hInstance = GetModuleHandleW(NULL), .lpszClassName = END_CLASS };
    (void)RegisterClassW(&cls);   /* a second watch finds it registered */
    s_window = CreateWindowExW(0, END_CLASS, L"openpete", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, cls.hInstance, NULL);
}

/** @brief Take the messages that wait for the window. */
static void window_pump(void) {
    MSG m;
    while (s_window && PeekMessageW(&m, s_window, 0, 0, PM_REMOVE)) (void)DispatchMessageW(&m);
}

/** @brief Answer what waits for the window and destroy it. */
static void window_close(void) {
    window_pump();
    if (s_window) (void)DestroyWindow(s_window);
    s_window = NULL;
}

/* How long a closing console waits for the step: longer than a step that was asked to stop gets, shorter than the 5 s
 * after which Windows ends the process. */
#define CLOSE_WAIT_MS 4000

static atomic_int s_watching;

/** @brief Take a console event (a PHANDLER_ROUTINE, on a thread of the system).
 *
 * Windows ends the process when the handler of a closing console, a logoff or
 * a shutdown returns, so those wait until the step's mark is gone.
 * @return TRUE, or FALSE to have the process ended. */
static BOOL WINAPI on_console(DWORD event) {
    atomic_store(&s_asked, (int)event + 1);
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) return TRUE;
    for (int ms = 0; atomic_load(&s_watching) && ms < CLOSE_WAIT_MS; ms += 10) Sleep(10);
    return FALSE;
}

/* Once the end of the session was asked for, Windows sends WM_ENDSESSION, and it ends the process when every window has
 * answered. That message is left waiting until the watch ends, after the step's mark is gone. */
int openpete_prep_end_asked(void) {
    if (!atomic_load(&s_asked)) window_pump();
    return atomic_load(&s_asked) != 0;
}

void openpete_prep_end_watch(int on) {
    if (on) window_open();
    else window_close();
    atomic_store(&s_watching, on);   /* before the removal, which waits for a handler that runs */
    (void)SetConsoleCtrlHandler(on_console, on ? TRUE : FALSE);
}

void openpete_prep_end_now(void) {
    if (!openpete_prep_end_asked()) return;
    OPL_INFO_F("mods", "%s", "the game was asked to end during a prepare step: it ends");
    fflush(stdout);
    (void)openpete_log_file_barrier(1000);   /* the pump's thread ends with the process */
    openpete_crash_terminate_now((int)STATUS_CONTROL_C_EXIT);
}

#else
#include <signal.h>

int openpete_prep_end_asked(void) { return atomic_load(&s_asked) != 0; }

static const int k_signals[] = { SIGINT, SIGTERM, SIGHUP };

/** @brief Take a signal. */
static void on_signal(int sig) { atomic_store(&s_asked, sig); }

void openpete_prep_end_watch(int on) {
    struct sigaction ours = { .sa_handler = on_signal, .sa_flags = SA_RESTART }, plain = { .sa_handler = SIG_DFL };
    sigemptyset(&ours.sa_mask);
    sigemptyset(&plain.sa_mask);
    for (size_t i = 0; i < sizeof k_signals / sizeof k_signals[0]; i++) {
        struct sigaction now;
        if (sigaction(k_signals[i], NULL, &now) != 0) continue;
        if (now.sa_handler == (on ? SIG_DFL : on_signal)) (void)sigaction(k_signals[i], on ? &ours : &plain, NULL);
    }
}

void openpete_prep_end_now(void) {
    const int sig = atomic_load(&s_asked);
    if (!sig) return;
    OPL_INFO_F("mods", "the game was asked to end during a prepare step: it ends by signal %d", sig);
    fflush(stdout);
    (void)openpete_log_file_barrier(1000);   /* the pump's thread ends with the process */
    (void)raise(sig);
}
#endif
