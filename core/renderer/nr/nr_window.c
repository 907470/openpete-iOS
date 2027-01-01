/* core/renderer/nr/nr_window.c - the game window (nr_window.h).
 *
 * One window serves a process: the launcher's, which the game adopts. */

#include "nr_window.h"
#include "nr_device.h"
#include "nr_window_state.h"
#include "openpete_config.h"
#include "openpete_log.h"
#include "openpete_native_render.h"
#include "openpete_osd.h"
#include "openpete_record.h"
#include "openpete_save_icon.h"
#include "openpete_thread_roles.h"   /* OP_ROLE_ATOMIC */
#include "rhi.h"

#include <SDL3/SDL.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Default window size when the caller passes none. */
#define NR_DEFAULT_W 1280
#define NR_DEFAULT_H 720

void nr_resolve_window_size(const openpete_options_t *opts,
                            int win_w, int win_h,
                            int *out_w, int *out_h)
{
    (void)opts;
    *out_w = (win_w > 0) ? win_w : NR_DEFAULT_W;
    *out_h = (win_h > 0) ? win_h : NR_DEFAULT_H;
}

/* --background: whether the window was created for an unattended run that
 * must not take focus. Latched at window creation and read afterwards only to
 * decide whether the state lines below are printed. */
static int s_background_requested;

void nr_window_set_background(bool on) { s_background_requested = on; }

SDL_WindowFlags nr_window_flags(const openpete_options_t *opts, int open)
{
    SDL_WindowFlags f = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (open & OPENPETE_WINDOW_OPEN_MAXIMIZED) f |= SDL_WINDOW_MAXIMIZED;
    if ((open & OPENPETE_WINDOW_OPEN_FULLSCREEN) && opts->background <= 0) f |= SDL_WINDOW_FULLSCREEN;
    if (opts->background > 0) {
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, "0");
    }
    return f;
}


uint32_t openpete_native_monitor_display(const openpete_options_t *opts, int log)
{
    if (opts->monitor <= 0) return 0;
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    const SDL_DisplayID d = (ids && opts->monitor < n) ? ids[opts->monitor] : 0;
    SDL_free(ids);
    if (!log) return d;
    if (!d) {
        OPL_WARN_F("native", "--monitor %d: %d display(s) found; the window opens on the primary",
                   opts->monitor, n);
        return 0;
    }
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(d);
    OPL_INFO_F("native", "--monitor %d: display %u \"%s\" %dx%d at %.3f Hz", opts->monitor, (unsigned)d,
               SDL_GetDisplayName(d) ? SDL_GetDisplayName(d) : "?", m ? m->w : 0, m ? m->h : 0,
               m ? (double)m->refresh_rate : 0.0);
    return d;
}

SDL_Window *nr_create_window_at(const char *title, int w, int h, SDL_WindowFlags flags,
                                int has_pos, int x, int y)
{
    if (!has_pos) return SDL_CreateWindow(title, w, h, flags);
    const SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetStringProperty(p, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, w);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, h);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_X_NUMBER, x);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_Y_NUMBER, y);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)flags);
    SDL_Window *win = SDL_CreateWindowWithProperties(p);
    SDL_DestroyProperties(p);
    return win;
}

SDL_Window *nr_create_window_on_monitor(const openpete_options_t *opts, const char *title,
                                        int w, int h, SDL_WindowFlags flags)
{
    const SDL_DisplayID d = openpete_native_monitor_display(opts, 1);
    const int c = (int)SDL_WINDOWPOS_CENTERED_DISPLAY(d);
    return nr_create_window_at(title, w, h, flags, d != 0, c, c);
}

void nr_log_window_state(SDL_Window *win, const char *when)
{
    if (!win) return;
    if (!s_background_requested) {
        /* OPENPETE_WINDOW_STATE=1 prints the same lines for a window created
         * without --background, which is what a comparison of the two needs. */
        const char *v = openpete_config_device_value("OPENPETE_WINDOW_STATE");
        if (!v || !*v || *v == '0') return;
    }
    const SDL_WindowFlags f = SDL_GetWindowFlags(win);
    int pw = 0, ph = 0, ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &pw, &ph);
    SDL_GetWindowSize(win, &ww, &wh);
    OPL_INFO_F("native", "window state (%s): background=%d input_focus=%d "
               "focusable=%d hidden=%d minimized=%d maximized=%d fullscreen=%d "
               "pixels=%dx%d window=%dx%d driver=%s",
               when, s_background_requested,
               (f & SDL_WINDOW_INPUT_FOCUS) ? 1 : 0,
               (f & SDL_WINDOW_NOT_FOCUSABLE) ? 0 : 1,
               (f & SDL_WINDOW_HIDDEN) ? 1 : 0,
               (f & SDL_WINDOW_MINIMIZED) ? 1 : 0,
               (f & SDL_WINDOW_MAXIMIZED) ? 1 : 0,
               (f & SDL_WINDOW_FULLSCREEN) ? 1 : 0, pw, ph, ww, wh,
               SDL_GetCurrentVideoDriver());
}

/* Window icon pixels, handed over before bring-up (the save-header icon the
 * runtime decoded from the disc, or the OpenPete mark). Stored rather than
 * applied immediately because the window does not exist yet at the point the
 * caller has them. */
static const unsigned char* s_icon_rgba;
static int s_icon_w, s_icon_h;

void openpete_native_set_icon(const void* rgba32, int w, int h)
{
    s_icon_rgba = (const unsigned char*)rgba32;
    s_icon_w = w;
    s_icon_h = h;
}

/** @brief Set a window's icon from RGBA8 pixels and log the image's size and FNV-1a 32 digest.
 *
 * The digest is over the w * h * 4 bytes as given, so a readback of the
 * window's icon property can be matched against the line.
 * @param win The window.
 * @param rgba RGBA8 pixels, stride w * 4.
 * @param w Width in pixels.
 * @param h Height in pixels.
 * @param what The icon's name for the log line. */
static void nr_set_window_icon(SDL_Window *win, const unsigned char *rgba, int w, int h,
                               const char *what)
{
    SDL_Surface *ico = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, (void *)rgba, w * 4);
    if (!ico) {
        OPL_WARN_F("native", "window icon (%s) not set: %s", what, SDL_GetError());
        return;
    }
    const bool ok = SDL_SetWindowIcon(win, ico);
    SDL_DestroySurface(ico);
    uint32_t fnv = 2166136261u;
    for (size_t i = 0; i < (size_t)w * (size_t)h * 4u; i++) fnv = (fnv ^ rgba[i]) * 16777619u;
    OPL_INFO_F("native", "window icon %s: %s %dx%d fnv1a32 %08x", ok ? "applied" : "refused", what,
               w, h, fnv);
}

void nr_window_icon(SDL_Window *win, bool game)
{
    if (game && s_icon_rgba && s_icon_w > 0 && s_icon_h > 0)
        nr_set_window_icon(win, s_icon_rgba, s_icon_w, s_icon_h,
                           s_icon_rgba == openpete_mark_icon.rgba ? "OpenPete mark" : "game save icon");
    else
        nr_set_window_icon(win, openpete_mark_icon.rgba, openpete_mark_icon.w, openpete_mark_icon.h,
                           "OpenPete mark");
}

/* How long after an app-driven size change (a fullscreen toggle) a new size may
 * still be taken as discrete. Long enough for the window system to deliver the
 * new size, short enough that a toggle that changes no size does not reach
 * the next drag. */
#define NR_RESIZE_IMMEDIATE_GRACE_NS (1000ull * 1000ull * 1000ull)

/* What decides when the present adopts a new window size. */
typedef struct {
    /* A size seen but not yet adopted, and when it was first seen - a resize
     * is only taken once it has held still (see NR_RESIZE_SETTLE_NS). */
    int           pending_w, pending_h;
    Uint64        pending_since_ns;
    /* When the app itself last caused a size change (a fullscreen toggle).
     * Such a change has nothing to settle; waiting out the drag window there
     * costs a third of a second of frozen display for no benefit. It may still
     * arrive in steps: Windows reports the window's size with its frame off
     * before the display's, and a present can read either. So every size read
     * after the toggle is adopted at once, until one has held still for
     * NR_RESIZE_SETTLE_NS or NR_RESIZE_IMMEDIATE_GRACE_NS has passed. The
     * window's thread writes the time ahead of the change and nothing clears
     * it; the presenting thread reads it after the size. */
    OP_ROLE_ATOMIC(Uint64) immediate_at_ns;
    Uint64        adopted_at_ns;   /* when a size was last adopted after a toggle */
    /* A --record capture holds the composed extent (win_w x win_h) and the
     * RHI offscreen extent fixed while it runs (nr_record_extent_pin). */
    bool          rec_pinned;
} nr_resize;
static nr_resize s_resize;

/* The one window's record, the launcher's and then the adopted game
 * window's (nr_window_state.h). */
static nr_window_state s_final_window;

bool nr_set_fullscreen(SDL_Window *win, bool on) { return nr_winstate_fullscreen(&s_final_window, win, on); }

bool nr_window_fullscreen_asked(SDL_Window *win) { return nr_winstate_fullscreen_asked(&s_final_window, win); }

void nr_window_maximize(SDL_Window *win) { nr_winstate_maximize(&s_final_window, win); }

void nr_window_resize(SDL_Window *win, int w, int h) { nr_winstate_resize(&s_final_window, win, w, h); }

void nr_window_drop_kept(void) { nr_winstate_drop(&s_final_window); }

void nr_window_set_windowed(bool known, int x, int y, int w, int h)
{
    nr_winstate_set_windowed(&s_final_window, known, x, y, w, h);
}

void nr_window_adopt_size(int pw, int ph)
{
    s_nr.win_w = s_resize.pending_w = pw;
    s_nr.win_h = s_resize.pending_h = ph;
}

/* The native window's fullscreen state as the window-owning thread last saw
 * it: set by the toggle to the state it requested and by the owner on every
 * SDL enter/leave-fullscreen event. A switch kept for a minimized window
 * counts as made (nr_window_fullscreen_asked). Other threads read this instead of the SDL
 * window flags, which the owner's event pump writes. */
static SDL_AtomicInt s_nr_fullscreen;

void openpete_native_publish_fullscreen(void)
{
    if (!s_nr.window) return;
    SDL_SetAtomicInt(&s_nr_fullscreen, nr_window_fullscreen_asked(s_nr.window));
}

/* Fullscreen toggle; documented at the declaration. */
void openpete_native_toggle_fullscreen(void)
{
    if (!s_nr.enabled || !s_nr.window) return;
    bool fs = nr_window_fullscreen_asked(s_nr.window);
    /* Neither settle window applies to the size change this causes: adopt it as
     * soon as it is seen. */
    atomic_store(&s_resize.immediate_at_ns, SDL_GetTicksNS()); /* clock-guard: wall */ /* resize debounce */
    rhi_present_trace_arm(s_nr.dev, fs ? "toggle to windowed" : "toggle to fullscreen");
    nr_set_fullscreen(s_nr.window, !fs);
    SDL_SetAtomicInt(&s_nr_fullscreen, !fs);
    OPL_INFO_F("native", "fullscreen %s", !fs ? "on (borderless desktop)" : "off");
    /* Announced HERE rather than at the call sites: Alt+Enter, the fullscreen
     * binding, a window double-click, the O-menu DISPLAY row and the M-overlay
     * row all funnel through this one function, and the toast should read the
     * same whichever of them the player used. */
    openpete_osd_notify("host", "menu.display", 0,
                        "DISPLAY: %s", !fs ? "FULLSCREEN" : "WINDOWED");
}

void openpete_native_window_apply_kept(void)
{
    if (!nr_winstate_due(&s_final_window)) return;
    /* An app-caused size change, adopted as the toggle's is. */
    atomic_store(&s_resize.immediate_at_ns, SDL_GetTicksNS()); /* clock-guard: wall */ /* resize debounce */
    nr_winstate_apply(&s_final_window);
}

SDL_Window* openpete_native_render_window(void)
{
    return s_nr.enabled ? s_nr.window : NULL;
}

/* Reads the state the window-owning thread published. */
int openpete_native_fullscreen_active(void)
{
    if (!s_nr.enabled || !s_nr.window) return 0;
    return SDL_GetAtomicInt(&s_nr_fullscreen);
}

/* How long the window size must hold still before a resize is adopted. Long
 * enough to span a drag's per-pixel steps, short enough to feel immediate. */
#define NR_RESIZE_SETTLE_NS (150ull * 1000ull * 1000ull)

void nr_record_extent_pin(void)
{
    const bool want = !s_nr.headless && openpete_record_active() &&
                      s_nr.win_w > 0 && s_nr.win_h > 0;
    if (want == s_resize.rec_pinned) return;
    s_resize.rec_pinned = want;
    rhi_pin_offscreen_extent(s_nr.dev, want ? s_nr.win_w : 0, want ? s_nr.win_h : 0);
    OPL_INFO_F("record", "composed extent %s at %dx%d", want ? "pinned" : "released",
               s_nr.win_w, s_nr.win_h);
}

/** @brief Return whether a size the window has now is a fullscreen toggle's, to be adopted at once.
 *
 * It is within NR_RESIZE_IMMEDIATE_GRACE_NS of the last toggle, unless a size
 * adopted since that toggle has held still for NR_RESIZE_SETTLE_NS: the
 * toggle's change is over then, and the new size is a drag's.
 * @param at_ns When the last toggle was, 0 for never.
 * @param now_ns The time now, read after @p at_ns.
 * @return true to adopt it at once. */
static bool nr_size_is_toggles(Uint64 at_ns, Uint64 now_ns)
{
    if (!at_ns || now_ns - at_ns >= NR_RESIZE_IMMEDIATE_GRACE_NS) return false;
    return s_resize.adopted_at_ns < at_ns || now_ns - s_resize.adopted_at_ns < NR_RESIZE_SETTLE_NS;
}

void nr_window_follow_size(void)
{
    int pw = 0, ph = 0;
    if (s_resize.rec_pinned ||
        !SDL_GetWindowSizeInPixels(s_nr.window, &pw, &ph) || pw <= 0 || ph <= 0 ||
        (pw == s_nr.win_w && ph == s_nr.win_h)) return;
    /* Wait for the size to SETTLE before adopting it. A live resize walks
     * the width one pixel at a time, and adopting each step rebuilds the
     * SSAA scene target and the depth pre-pass every frame - dozens of
     * full teardowns per drag. Each is expensive enough to cost the sim a
     * tick, and the presenting thread may be the sim thread. Render at the old
     * size until the user pauses, then rebuild once. */
    const Uint64 toggled_ns = atomic_load(&s_resize.immediate_at_ns);
    const Uint64 now_ns = SDL_GetTicksNS(); /* clock-guard: wall */ /* resize debounce */
    if (nr_size_is_toggles(toggled_ns, now_ns)) {
        /* How long the display was frozen for, in one number: both settle
         * windows used to run in series here, at 150 ms each. */
        OPL_INFO_F("native", "fullscreen: %dx%d adopted %.1f ms after the "
                   "toggle", pw, ph,
                   (double)(now_ns - toggled_ns) / 1e6);
        s_resize.adopted_at_ns = now_ns;
        nr_window_adopt_size(pw, ph);
        /* Tell the RHI it is discrete too, or its own settle window runs
         * in series with this one and the two sum. */
        rhi_notify_resize_immediate(s_nr.dev);
    } else if (pw != s_resize.pending_w || ph != s_resize.pending_h) {
        s_resize.pending_w = pw;
        s_resize.pending_h = ph;
        s_resize.pending_since_ns = now_ns;
    } else if (now_ns - s_resize.pending_since_ns >= NR_RESIZE_SETTLE_NS) {
        s_nr.win_w = pw;
        s_nr.win_h = ph;
        rhi_notify_resize(s_nr.dev);
    }
}


void nr_window_end(SDL_Window *win)
{
    nr_winstate_record_final(&s_final_window, win);
    nr_window_drop_kept();
    SDL_DestroyWindow(win);
    memset(&s_resize, 0, sizeof(s_resize));
}

int openpete_native_window_final_state(int *fullscreen, int *maximized, int *x, int *y, int *w, int *h)
{
    if (!s_final_window.recorded) return 0;
    *fullscreen = s_final_window.fullscreen;
    *maximized = s_final_window.maximized;
    *x = s_final_window.x;
    *y = s_final_window.y;
    *w = s_final_window.w;
    *h = s_final_window.h;
    return 1;
}
