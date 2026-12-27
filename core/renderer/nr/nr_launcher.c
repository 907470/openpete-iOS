/* core/renderer/nr/nr_launcher.c - the launcher's window and device: their
 * creation, the launcher's present, their end, and the hand-over of both to
 * the game (nr_launcher.h).
 *
 * seam-guard: display-owner. It presents on the thread that brings the
 * renderer up, before the host loop starts and any present thread runs. */

#include "nr_launcher.h"
#include "nr_device_create.h"
#include "nr_window.h"
#include "../launcher_shape_pass.h"
#include "../launcher_title_pass.h"
#include "openpete_config.h"
#include "openpete_devui.h"
#include "openpete_launcher_sky.h"
#include "openpete_log.h"
#include "openpete_native_render.h"
#include "openpete_time.h"
#include "openpete_window_restack.h"
#include "rhi.h"
#include "screenshot.h"

#include <SDL3/SDL.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A window created by the host before bring-up, which the device creation
 * (openpete_native_launcher_open) takes instead of creating its own. See
 * openpete_native_precreate_window. */
static SDL_Window* s_precreated_win;

/* The launcher's window and device (openpete_native_launcher_open), held
 * until bring-up adopts them (nr_adopt_launcher) or
 * openpete_native_launcher_close destroys them. */
static struct {
    SDL_Window *win;
    rhi_device *dev;
    int         created_vsync;   /* the vsync preference the device was created with */
} s_launch;
/* Why the last openpete_native_launcher_open failed, for the player. */
static char s_launch_error[192];
/* The last frame openpete_native_launcher_present presented, on any device:
 * whether one was presented, and whether it was the black clear with nothing
 * drawn. Read by the hand-off (nr_present_black_last). */
static struct {
    bool presented;
    bool black;
} s_launch_last;

void openpete_native_precreate_window(const openpete_options_t *opts,
                                      int win_w, int win_h)
{
    if (s_precreated_win || s_launch.win || opts->native_unavailable) return;
    /* Every windowed mode now brings the native window up and displays through
     * it, so every windowed mode wants the single-window handover. Headless has
     * no window at all. */
    if (opts->headless) return;

    int w, h;
    nr_resolve_window_size(opts, win_w, win_h, &w, &h);

    const char *title = (opts->display_name && opts->display_name[0])
                        ? opts->display_name : "openpete";
    s_precreated_win = nr_create_window_on_monitor(
        opts, title, w, h,
        nr_window_flags(opts, opts->window_maximized > 0 ? OPENPETE_WINDOW_OPEN_MAXIMIZED : 0));
    if (!s_precreated_win) {
        /* Not fatal: bring-up falls back to creating its own window. */
        OPL_WARN_F("native", "precreate SDL_CreateWindow failed: %s", SDL_GetError());
        return;
    }
    OPL_INFO_F("native", "window precreated on the host thread (%dx%d)", w, h);
}

/** @brief Apply a game or disc scope's present mode to the created device through the live path.
 *
 * The present mode is the device-creation knob a game or disc scope still
 * applies to: when the full resolution (opts->vsync, OPENPETE_PRESENT_MODE)
 * differs from the game-neutral one the device was created with, the
 * swapchain is flagged for recreation with it (rhi_set_present_mode_name,
 * rhi_set_vsync) and the change is logged.
 * @param dev The created device.
 * @param opts The session options, from the full resolution.
 * @param created_vsync The vsync preference the device was created with. */
static void nr_apply_scoped_present(rhi_device *dev, const openpete_options_t *opts,
                                    int created_vsync)
{
    const char *created_mode = openpete_config_device_value("OPENPETE_PRESENT_MODE");
    const char *mode = openpete_config_env("OPENPETE_PRESENT_MODE");
    const int mode_differs = strcmp(created_mode ? created_mode : "", mode ? mode : "") != 0;
    if (opts->vsync == created_vsync && !mode_differs) return;
    rhi_set_present_mode_name(dev, mode);
    rhi_set_vsync(dev, opts->vsync);
    OPL_INFO_F("native", "present mode: scoped value applied after device creation "
               "(vsync %d -> %d, mode %s -> %s)", created_vsync, opts->vsync,
               created_mode ? created_mode : "-", mode ? mode : "-");
}

/* The position the next launcher window is created at
 * (openpete_native_launcher_set_position); set = 0 for the system's choice,
 * centre = 1 to centre on the display holding x,y. */
static struct { int set, centre, x, y; } s_launch_pos;

void openpete_native_launcher_set_position(int x, int y, int centre)
{
    s_launch_pos.set = 1;
    s_launch_pos.centre = centre != 0;
    s_launch_pos.x = x;
    s_launch_pos.y = y;
}

/** @brief Resolve the stored launcher position to SDL window coordinates: the stored point, or SDL_WINDOWPOS_CENTERED_DISPLAY of the display holding it.
 *
 * @param x Receives the x coordinate.
 * @param y Receives the y coordinate. */
static void nr_launch_pos_resolve(int *x, int *y)
{
    *x = s_launch_pos.x;
    *y = s_launch_pos.y;
    if (!s_launch_pos.centre) return;
    const SDL_Point pt = {s_launch_pos.x, s_launch_pos.y};
    const SDL_DisplayID d = SDL_GetDisplayForPoint(&pt);   /* 0: SDL centres on the primary */
    *x = *y = (int)SDL_WINDOWPOS_CENTERED_DISPLAY(d);
}

/** @brief Create the launcher's window, at the position openpete_native_launcher_set_position stored when one is set, else on the display --monitor names.
 *
 * A fullscreen window created at a position takes the display that
 * position lies on.
 * @param opts Session options.
 * @param title The window title.
 * @param w The width, window coordinates.
 * @param h The height.
 * @param flags The window flags.
 * @return The window, or NULL. */
static SDL_Window *nr_create_launcher_window(const openpete_options_t *opts, const char *title,
                                             int w, int h, SDL_WindowFlags flags)
{
    if (!s_launch_pos.set) return nr_create_window_on_monitor(opts, title, w, h, flags);
    int x, y;
    nr_launch_pos_resolve(&x, &y);
    SDL_Window *win = nr_create_window_at(title, w, h, flags, 1, x, y);
    OPL_INFO_F("native", "launcher window created %s %d,%d", s_launch_pos.centre ? "centred on the display at" : "at",
               s_launch_pos.x, s_launch_pos.y);
    return win;
}

int openpete_native_launcher_open(const openpete_options_t *opts, int win_w, int win_h,
                                  int open, const char *title)
{
    if (s_launch.dev) return 0;
    int w, h;
    nr_resolve_window_size(opts, win_w, win_h, &w, &h);
    /* The window belongs to the calling thread, the one that pumps its
     * events: Win32 delivers a window's messages only to its creator. */
    SDL_Window *win = s_precreated_win;
    s_precreated_win = NULL;
    if (win && s_launch_pos.set) {
        int x, y;
        nr_launch_pos_resolve(&x, &y);
        SDL_SetWindowPosition(win, x, y);
    }
    const SDL_WindowFlags flags = nr_window_flags(opts, open);
    /* A fullscreen window created at a stored position returns to it at the
     * created size; a centred or system-chosen one has no geometry recorded. */
    nr_window_set_windowed(!win && s_launch_pos.set && !s_launch_pos.centre &&
                               (flags & SDL_WINDOW_FULLSCREEN) && !(flags & SDL_WINDOW_MAXIMIZED),
                           s_launch_pos.x, s_launch_pos.y, w, h);
    if (!win) win = nr_create_launcher_window(opts, title ? title : "openpete", w, h, flags);
    s_launch_pos.set = 0;
    if (!win) {
        snprintf(s_launch_error, sizeof s_launch_error,
                 "The window could not be created (%s).", SDL_GetError());
        OPL_ERROR_F("native", "%s", s_launch_error);
        return -1;
    }
    /* Before a game is picked the window carries the OpenPete mark; bring-up
     * replaces it with the picked game's icon (nr_window_icon). */
    nr_window_icon(win, false);
    /* Window, instance and device come from the game-neutral tiers, so a
     * device created before the game is known is the one created after it. */
    const int created_vsync = nr_device_prepare();
    rhi_set_pipeline_cache_sync_class(nr_run_is_synchronous(false, opts));
    rhi_set_clock(op_now);   /* boot facts on the pace log's clock */
    rhi_device *dev = rhi_create(win, "openpete-native", created_vsync, nr_device_gpu_choice());
    if (!dev) {
        const char *why = rhi_create_error();
        snprintf(s_launch_error, sizeof s_launch_error, "%s",
                 (why && *why) ? why : "The Vulkan device could not be created.");
        SDL_DestroyWindow(win);
        return -1;
    }
    if (!openpete_devui_create(dev, win))
        OPL_WARN_F("native", "%s", "imgui could not start on the launcher device");
    s_launch.win = win;
    s_launch.dev = dev;
    s_launch.created_vsync = created_vsync;
    OPL_INFO_F("native", "launcher device %p created on window %p (%dx%d%s%s)",
               (void *)dev, (void *)win, w, h,
               (open & OPENPETE_WINDOW_OPEN_MAXIMIZED) ? ", maximized" : "",
               (open & OPENPETE_WINDOW_OPEN_FULLSCREEN) && opts->background <= 0 ? ", fullscreen" : "");
    return 0;
}

const char *openpete_native_launcher_error(void) { return s_launch_error; }

rhi_device *nr_launcher_device(void) { return s_launch.dev; }

int openpete_native_launcher_active(void) { return s_launch.dev != NULL; }

struct SDL_Window *openpete_native_launcher_window(void) { return s_launch.win; }

int openpete_native_launcher_window_op(openpete_launcher_window_op_t op, int w, int h)
{
    SDL_Window *win = s_launch.win;
    if (!win) return -1;
    switch (op) {
    case OPENPETE_LAUNCHER_WINDOW_FULLSCREEN_TOGGLE: {
        const bool fs = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
        nr_set_fullscreen(win, !fs);
        return fs ? 0 : 1;
    }
    case OPENPETE_LAUNCHER_WINDOW_MAXIMIZE: SDL_MaximizeWindow(win); break;
    case OPENPETE_LAUNCHER_WINDOW_RESTORE:  SDL_RestoreWindow(win); break;
    case OPENPETE_LAUNCHER_WINDOW_RESIZE:   if (w > 0 && h > 0) SDL_SetWindowSize(win, w, h); break;
    case OPENPETE_LAUNCHER_WINDOW_MINIMIZE: SDL_MinimizeWindow(win); break;
    case OPENPETE_LAUNCHER_WINDOW_HIDE:     SDL_HideWindow(win); break;
    case OPENPETE_LAUNCHER_WINDOW_SHOW:     SDL_ShowWindow(win); break;
    case OPENPETE_LAUNCHER_WINDOW_DISPLAY_STUB: {
        rhi_set_refresh_stub(s_launch.dev, (float)w);
        SDL_Event e = {0};
        e.type = SDL_EVENT_WINDOW_DISPLAY_CHANGED;
        e.window.windowID = SDL_GetWindowID(win);
        e.window.data1 = (Sint32)SDL_GetDisplayForWindow(win);
        (void)SDL_PushEvent(&e);
        break;
    }
    }
    return 0;
}

float openpete_native_launcher_refresh_hz(void) { return s_launch.dev ? rhi_refresh_hz(s_launch.dev) : 0.0f; }

int openpete_native_launcher_software(void) { return s_launch.dev && rhi_device_is_software(s_launch.dev) ? 1 : 0; }

/** @brief Record the launcher present's passes under imgui's output, once its imgui frame is built: the sky pass, the shape pass, then the 3D title's composite.
 *
 * The frame's imgui callback adds the shapes, so the pass records after it
 * and before imgui's draw data (openpete_devui_render_frame_under). The sky
 * (on the launcher's own device) draws over the clear, the shapes over the
 * sky, the title composites over the shapes, and imgui's output over all.
 * @param ud The presenting rhi_device. */
static void nr_launcher_under_ui(void *ud)
{
    rhi_device *dev = ud;
    if (dev == s_launch.dev) (void)launcher_sky_draw(dev);
    nr_launcher_shapes_draw(dev);
    nr_launcher_title_composite(dev);
}

int openpete_native_launcher_present(struct rhi_device *on, float r, float g, float b,
                                     void (*draw)(void *ud), void *ud)
{
    rhi_device *dev = on ? on : s_launch.dev;
    if (!dev) return 0;
    int drawn = 0;
    const int own = dev == s_launch.dev;   /* the launcher's device takes preview requests */
    if (own) openpete_native_launcher_preview_before_frame(dev);
    if (own) launcher_sky_before_frame(dev);
    rhi_boot_launcher_frames(true);
    rhi_set_present_blocking(dev, true);
    int ran = 0;
    if (rhi_begin_frame(dev)) {
        ran = 1;
        if (own) openpete_native_launcher_preview_in_frame();
        if (draw) nr_launcher_title_prepass(dev);
        if (own) launcher_sky_prepass(dev, r, g, b);
        rhi_begin_offscreen(dev, r, g, b, 1.0f);
        drawn = openpete_devui_render_frame_under(dev, draw, ud, nr_launcher_under_ui, dev);
        rhi_end_offscreen(dev);
        rhi_blit_to_swapchain(dev);
        rhi_end_frame(dev);
        s_launch_last.presented = true;
        s_launch_last.black = !draw && r == 0.0f && g == 0.0f && b == 0.0f;
    }
    rhi_set_present_blocking(dev, false);
    rhi_boot_launcher_frames(false);
    nr_launcher_shapes_end();
    openpete_native_launcher_sky_next(NULL);
    if (own) openpete_native_launcher_preview_after_frame(ran);
    return drawn;
}

int openpete_native_launcher_shot(struct rhi_device *on, const char *path, const uint8_t bg[3],
                                  unsigned *differ, unsigned *total)
{
    *differ = *total = 0;
    rhi_device *dev = on ? on : s_launch.dev;
    int w = 0, h = 0;
    if (!dev) return -1;
    (void)rhi_read_offscreen(dev, NULL, 0, &w, &h);
    if (w <= 0 || h <= 0) return -1;
    const size_t n = (size_t)w * (size_t)h * 4u;
    uint8_t *px = malloc(n);
    if (!px) return -1;
    if (!rhi_read_offscreen(dev, px, n, &w, &h)) { free(px); return -1; }
    /* A pixel differs when any channel is more than 8 levels from the clear
     * colour: the blend edges of drawn text count, the clear does not. */
    for (size_t i = 0; i < n; i += 4) {
        const int d0 = abs((int)px[i] - bg[0]), d1 = abs((int)px[i + 1] - bg[1]),
                  d2 = abs((int)px[i + 2] - bg[2]);
        *differ += (d0 > 8 || d1 > 8 || d2 > 8) ? 1u : 0u;
    }
    *total = (unsigned)(w * h);
    const int rc = (path && *path) ? openpete_write_png_rgba(path, px, w, h) : 0;
    free(px);
    return rc;
}

int openpete_native_launcher_set_title(const openpete_hud_vert *v, int n, int win_w, int win_h)
{
    return nr_launcher_title_set(s_launch.dev, v, n, win_w, win_h);
}

void nr_launcher_host_destroy(rhi_device *dev, SDL_Window *win)
{
    openpete_devui_shutdown();   /* imgui backend objects die before the device */
    rhi_destroy(dev);
    SDL_DestroyWindow(win);
}

void openpete_native_launcher_close(void)
{
    if (!s_launch.dev) return;
    openpete_native_launcher_preview_release();
    launcher_sky_release(s_launch.dev);
    nr_launcher_shapes_release(s_launch.dev);
    nr_launcher_title_release(s_launch.dev);
    nr_launcher_host_destroy(s_launch.dev, s_launch.win);
    memset(&s_launch, 0, sizeof s_launch);
}

/** @brief Present a black frame at the window's current size and wait until the display shows it, ahead of a bring-up window operation.
 *
 * A size change makes the compositor pin the last presented image, at its
 * old size, into the corner of the resized window until a present at the new
 * size arrives, which follows a swapchain rebuild (tens of ms on some
 * drivers). Presenting black first makes that pinned image black, the same
 * as the fill around it. The wait is the present's displayed confirmation
 * where the device has present timing; otherwise the device is waited idle
 * and one refresh period passes, the latest point at which the compositor
 * latches a finished image. Runs on the bring-up thread, which owns the
 * window and the display.
 * @param dev The device presenting to the window. */
static void nr_present_black_shown(rhi_device *dev)
{
    if (!dev) return;
    const Uint64 t0 = SDL_GetTicksNS();  /* clock-guard: wall: wait duration for the log */
    (void)openpete_native_launcher_present(dev, 0.0f, 0.0f, 0.0f, NULL, NULL);
    const int shown = rhi_present_wait(dev, 100ull * 1000ull * 1000ull, NULL, NULL);
    if (shown != 1) {
        rhi_wait_idle(dev);
        const float hz = rhi_refresh_hz(dev);
        SDL_DelayNS((Uint64)(1e9 / (hz > 1.0f ? hz : 60.0f)));
    }
    OPL_INFO_F("native", "black frame shown before the window operation in %.1f ms (%s)",
               (double)(SDL_GetTicksNS() - t0) / 1e6,  /* clock-guard: wall: wait duration for the log */
               shown == 1 ? "present wait" : "idle + one refresh");
}

/** @brief Rebuild the swapchain at the window's pixel size after a bring-up window operation and present a black frame at that size.
 *
 * A window operation (the --fullscreen switch, the resize to the game's
 * window size) changes the window in one step while the swapchain keeps its
 * old extent, and until the next present the compositor shows the last image
 * at its old size in the corner of the resized window. This waits for the
 * window system to apply the operation (SDL_SyncWindow), rebuilds the
 * swapchain without the settle window a drag gets, and presents the black
 * clear through the launcher's present path; the black holds until the
 * game's first present. Runs on the bring-up thread, which
 * owns the window and the display until the host loop starts. Does nothing
 * when the window already has the swapchain's extent.
 * @param win The window.
 * @param dev The device presenting to it. */
static void nr_present_at_window_size(SDL_Window *win, rhi_device *dev)
{
    if (!win || !dev) return;
    (void)SDL_SyncWindow(win);
    int pw = 0, ph = 0, sw = 0, sh = 0;
    if (!SDL_GetWindowSizeInPixels(win, &pw, &ph) || pw <= 0 || ph <= 0) return;
    rhi_swapchain_extent(dev, &sw, &sh);
    if (pw == sw && ph == sh) return;
    rhi_notify_resize_immediate(dev);
    (void)openpete_native_launcher_present(dev, 0.0f, 0.0f, 0.0f, NULL, NULL);
    rhi_swapchain_extent(dev, &sw, &sh);
    OPL_INFO_F("native", "window %dx%d: swapchain rebuilt to %dx%d and a black frame presented",
               pw, ph, sw, sh);
}

/** @brief Make the last launcher present before the game's first present a black clear: present one when the last launcher present drew anything.
 *
 * The launcher's screens (the selector, the mod compile's and the shader
 * compile's progress) and the window operations' black frames all present
 * through openpete_native_launcher_present; bring-up's last display step
 * calls this, so the image the window holds when the game's first present
 * replaces it is black on every path into the game. A run that presented no
 * launcher frame presents nothing here.
 * @param dev The device presenting to the window. */
static void nr_present_black_last(rhi_device *dev)
{
    if (!dev || !s_launch_last.presented || s_launch_last.black) return;
    (void)openpete_native_launcher_present(dev, 0.0f, 0.0f, 0.0f, NULL, NULL);
    OPL_INFO_F("native", "%s", "black frame presented after the last launcher screen");
}

void nr_apply_game_window_placement(SDL_Window *win, rhi_device *dev,
                                    const openpete_options_t *opts)
{
    if (!win) return;
    rhi_present_trace_arm(dev, "placement");
    const bool background = opts->background > 0;
    nr_window_set_background(background);
    if (opts->fullscreen && background) {
        /* A fullscreen window covers the screen, which is the one thing
         * the background window must not do, so the background wins. */
        OPL_WARN_F("native", "%s", "--background with --fullscreen 1: "
                   "--background wins, staying windowed");
    } else if (opts->fullscreen && (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) {
        OPL_INFO_F("native", "%s", "--fullscreen: the window is already fullscreen");
    } else if (opts->fullscreen) {
        nr_present_black_shown(dev);
        nr_set_fullscreen(win, true);
        OPL_INFO_F("native", "%s", "--fullscreen: borderless desktop at launch");
    }
    if (background)
        openpete_window_send_to_back(win);
    nr_present_at_window_size(win, dev);
    /* The first scene's layout takes the window's pixel size as already
     * adopted, so it neither waits out the resize debounce nor lays out at
     * the requested (logical) size. */
    int pw = 0, ph = 0;
    if (SDL_GetWindowSizeInPixels(win, &pw, &ph) && pw > 0 && ph > 0)
        nr_window_adopt_size(pw, ph);
    openpete_native_publish_fullscreen();
    nr_present_black_last(dev);
    nr_log_window_state(win, "bring-up");
}

/** @brief Bring the adopted window to the game's size and state: --window's size or maximized, out of a fullscreen the game does not open in.
 *
 * A window already fullscreen that the game opens fullscreen stays so, and
 * takes the game's size as the size it returns to (a maximized request
 * then applies only from the windowed state the launcher left). Any other
 * change shows black at the old size first and presents at the new size
 * after it (nr_present_black_shown, nr_present_at_window_size), so the
 * compositor never holds the launcher image at a mismatched size; a windowed
 * window the game opens fullscreen switches to fullscreen right after that
 * black frame, with the game's size (or maximized) set as the state
 * fullscreen returns to, so no frame presents at the game's windowed size. A
 * window already in the requested state is left alone, and the
 * --fullscreen switch is then nr_apply_game_window_placement's.
 * @param win The window.
 * @param dev Its device.
 * @param opts The session options: fullscreen, background, window_maximized.
 * @param w The game window's width.
 * @param h The game window's height. */
static void nr_adopt_window_state(SDL_Window *win, rhi_device *dev,
                                  const openpete_options_t *opts, int w, int h)
{
    const SDL_WindowFlags f = SDL_GetWindowFlags(win);
    const bool fs = (f & SDL_WINDOW_FULLSCREEN) != 0;
    const bool max = (f & SDL_WINDOW_MAXIMIZED) != 0;
    const bool want_max = opts->window_maximized > 0;
    if (fs && opts->fullscreen && opts->background <= 0) {
        if (!want_max) SDL_SetWindowSize(win, w, h);
        return;
    }
    int cur_w = 0, cur_h = 0;
    SDL_GetWindowSize(win, &cur_w, &cur_h);
    if (!fs && max == want_max && (want_max || (cur_w == w && cur_h == h))) return;
    rhi_present_trace_arm(dev, "adopt resize");
    nr_present_black_shown(dev);
    if (!fs && opts->fullscreen && opts->background <= 0) {
        /* A game opening fullscreen goes from the launcher's size straight to
         * fullscreen: the windowed state fullscreen returns to (the game's
         * size, or maximized) is set first, with no present at it (the black
         * frame above holds), then the switch. A size set while fullscreen
         * is dropped on X11, so the order is the windowed state first. */
        if (want_max) SDL_MaximizeWindow(win);
        else SDL_SetWindowSize(win, w, h);
        (void)SDL_SyncWindow(win);
        nr_set_fullscreen(win, true);
        nr_present_at_window_size(win, dev);
        OPL_INFO_F("native", "adopted window: fullscreen at once, %s set as its windowed state",
                   want_max ? "maximized" : "the game's size");
        return;
    }
    if (fs) {
        /* Leaving fullscreen returns to the state before it, which may be
         * maximized: the state below is read after the window settles. */
        SDL_SetWindowFullscreen(win, false);
        SDL_SyncWindow(win);
    }
    const bool max_now = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;
    if (want_max) {
        if (!max_now) SDL_MaximizeWindow(win);
    } else {
        if (max_now) SDL_RestoreWindow(win);
        SDL_SetWindowSize(win, w, h);
    }
    nr_present_at_window_size(win, dev);
    OPL_INFO_F("native", "adopted window: %s%s", fs ? "left fullscreen, " : "",
               want_max ? "maximized" : "resized to the game's size");
}

int nr_adopt_launcher(const openpete_options_t *opts, int w, int h,
                      SDL_Window **out_win, rhi_device **out_dev)
{
    if (opts->native_unavailable) {
        OPL_WARN_F("native", "%s", "no Vulkan device (the launcher's creation failed); "
                   "the native renderer stays off");
        return 1;
    }
    const char *title = (opts->display_name && opts->display_name[0])
                        ? opts->display_name : "openpete";
    if (!s_launch.dev &&
        openpete_native_launcher_open(
            opts, w, h, opts->window_maximized > 0 ? OPENPETE_WINDOW_OPEN_MAXIMIZED : 0, title) != 0) {
        OPL_ERROR_F("native", "rhi_create failed (%s); continuing without native A/B",
                    s_launch_error);
        return 1;
    }
    SDL_Window *win = s_launch.win;
    rhi_device *dev = s_launch.dev;
    const int created_vsync = s_launch.created_vsync;
    openpete_native_launcher_preview_release();
    launcher_sky_release(dev);
    nr_launcher_title_release(dev);
    memset(&s_launch, 0, sizeof s_launch);   /* the renderer owns them from here */
    OPL_INFO_F("native", "renderer device %p is the launcher device (window %p)",
               (void *)dev, (void *)win);
    SDL_SetWindowTitle(win, title);
    SDL_SetWindowResizable(win, true);
    nr_adopt_window_state(win, dev, opts, w, h);
    nr_window_icon(win, true);
    nr_apply_scoped_present(dev, opts, created_vsync);
    /* M-key dev config overlay: attaches to the imgui context the launcher
     * created on this window and device. Failure leaves the overlay
     * unavailable (logged inside); never fatal to the renderer. */
    openpete_devui_init(dev, win, opts);
    *out_win = win;
    *out_dev = dev;
    return 0;
}
