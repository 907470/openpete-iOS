/* core/renderer/nr/nr_window.h - the game window: its creation, icon,
 * fullscreen toggle, size and end. What a minimized window is owed
 * is kept by nr_window_state.h.
 *
 * The calls outside the renderer make stand in openpete_native_render.h.
 * Window operations belong to the thread that created the window;
 * nr_window_follow_size and nr_record_extent_pin run on the one that
 * presents, which may be another. */
#ifndef OPENPETE_NR_WINDOW_H
#define OPENPETE_NR_WINDOW_H

#include "openpete_native_render.h"
#include <SDL3/SDL.h>
#include <stdbool.h>

/** @brief Resolve the size of the game window.
 *
 * Shared by bring-up and by openpete_native_precreate_window so the two
 * create the window at the same size. A nonpositive dimension falls back to
 * NR_DEFAULT_W or NR_DEFAULT_H.
 * @param opts Session options; unused.
 * @param win_w Requested width in pixels.
 * @param win_h Requested height in pixels.
 * @param out_w Receives the width.
 * @param out_h Receives the height. */
void nr_resolve_window_size(const openpete_options_t *opts,
                            int win_w, int win_h,
                            int *out_w, int *out_h);

/** @brief Latch whether the window was asked for with --background, for nr_log_window_state.
 *
 * @param on true for --background. */
void nr_window_set_background(bool on);

/** @brief Return the creation flags of the game window and set the --background activation hints.
 *
 * The flags are SDL_WINDOW_VULKAN, SDL_WINDOW_RESIZABLE and
 * SDL_WINDOW_HIGH_PIXEL_DENSITY, plus SDL_WINDOW_MAXIMIZED and
 * SDL_WINDOW_FULLSCREEN (borderless desktop, no mode set) as @p open asks.
 * The density flag makes the window's pixel size the display's full
 * resolution on a scaled Wayland or macOS display, where the size the
 * window is created and resized at counts window coordinates (2560x1600
 * pixels for 1280x800 at scale 2); on Windows and X11 the two are equal
 * with or without it. The swapchain, the game's layout and imgui's
 * framebuffer scale all read the pixel size (SDL_GetWindowSizeInPixels); --background drops the fullscreen, which it
 * wins over. --background
 * turns off activate-on-show and activate-on-raise, so the window maps at
 * its normal size without taking focus. It stays focusable: a not-focusable
 * window is WS_EX_NOACTIVATE on Win32, which also removes its taskbar
 * button, and below every other window it could then be neither found nor
 * closed. The hints are read by SDL_CreateWindow, so they are set here
 * rather than at option-parse time.
 * @param opts Session options; background above 0 sets the hints.
 * @param open OPENPETE_WINDOW_OPEN_* bits.
 * @return The window flags. */
SDL_WindowFlags nr_window_flags(const openpete_options_t *opts, int open);

/** @brief Create a window at a position, or where the system places it when has_pos is 0.
 *
 * @param title The window title.
 * @param w The width, window coordinates.
 * @param h The height.
 * @param flags The window flags.
 * @param has_pos 1 to create at x, y.
 * @param x The x coordinate, or an SDL_WINDOWPOS_* value.
 * @param y The y coordinate, or an SDL_WINDOWPOS_* value.
 * @return The window, or NULL. */
SDL_Window *nr_create_window_at(const char *title, int w, int h, SDL_WindowFlags flags,
                                int has_pos, int x, int y);

/** @brief Create a game or launcher window on the display --monitor names: centred there when windowed, covering it when fullscreen.
 *
 * @param opts Session options.
 * @param title The window title.
 * @param w The width, window coordinates.
 * @param h The height.
 * @param flags The window flags.
 * @return The window, or NULL. */
SDL_Window *nr_create_window_on_monitor(const openpete_options_t *opts, const char *title,
                                        int w, int h, SDL_WindowFlags flags);

/** @brief Log the window state the window manager reports, for a harness to assert on.
 *
 * Called at bring-up and again at exit, since a window manager may focus or
 * restack a window on its own after it maps. The line carries the
 * --background request, input focus, focusability, hidden, minimized,
 * maximized and fullscreen flags, the size in pixels, the size in window
 * coordinates and the video driver. It is printed only for a
 * --background window or when OPENPETE_WINDOW_STATE is set to a value other
 * than 0.
 * @param win Window to report; NULL prints nothing.
 * @param when Label naming the call point, printed in the line. */
void nr_log_window_state(SDL_Window *win, const char *when);

/** @brief Set a window's icon: the one handed over by openpete_native_set_icon when a game takes the window, else the OpenPete mark.
 *
 * The icon is set on the native window rather than PsyCross's: in the
 * default (null-GPU) path PsyCross never creates one.
 * @param win The window.
 * @param game true for the game's window, false for the launcher's before a game is picked. */
void nr_window_icon(SDL_Window *win, bool game);

/** @brief Switch the window into or out of borderless-desktop fullscreen, or keep the switch while it is minimized (nr_winstate_fullscreen).
 *
 * @param win The window.
 * @param on true to enter fullscreen, false to leave it.
 * @return false when the switch is kept until the window is restored. */
bool nr_set_fullscreen(SDL_Window *win, bool on);

/** @brief Return the fullscreen state last asked of the window: a kept switch's, else the window's own.
 *
 * @param win The window.
 * @return true for fullscreen. */
bool nr_window_fullscreen_asked(SDL_Window *win);

/** @brief Maximize the window, or keep that while it is minimized.
 *
 * @param win The window. */
void nr_window_maximize(SDL_Window *win);

/** @brief Give the window a windowed size, or keep the size while it is minimized.
 *
 * @param win The window.
 * @param w The width, window coordinates.
 * @param h The height. */
void nr_window_resize(SDL_Window *win, int w, int h);

/** @brief Drop what is kept for the window; called before it is destroyed. */
void nr_window_drop_kept(void);

/** @brief Record the windowed geometry a window created fullscreen returns to.
 *
 * @param known false for a window that has none.
 * @param x The window's x coordinate.
 * @param y The window's y coordinate.
 * @param w The width, window coordinates.
 * @param h The height. */
void nr_window_set_windowed(bool known, int x, int y, int w, int h);

/** @brief Take a pixel size as the composed size at once, with no settle window.
 *
 * @param pw The width in pixels.
 * @param ph The height in pixels. */
void nr_window_adopt_size(int pw, int ph);

/** @brief Hold the composed extent at win_w x win_h while a --record capture runs, and release it when the capture ends.
 *
 * The encoder takes the extent of its first image for the whole stream. A
 * pinned extent keeps win_w and win_h (nr_window_follow_size adopts no
 * window size while pinned) and the RHI offscreen target at the size the
 * capture started at; a window resize, minimize or restore then rebuilds
 * only the swapchain, and the present blit fits the image into the window.
 * After the capture ends the window's size is adopted through the usual
 * settle. Headless devices have a fixed extent and are not pinned. */
void nr_record_extent_pin(void);

/** @brief Adopt the window's pixel size as the composed size once it has held still, or at once while a fullscreen toggle's change lands, and have the RHI rebuild its swapchain.
 *
 * Runs at each compose and before each acquire of a staged present, on the
 * display's owner. The owner alone writes the composed size and the settle
 * state. The window's thread, which may be in the middle of a toggle, writes
 * only the toggle's time (nr_resize.immediate_at_ns), ahead of the change; a
 * size read in between is adopted, and the next call adopts the one after it.
 * The size is read from the window, never from SDL events: the host loop owns
 * the event queue, and stealing events would starve PsyCross input. Nothing is
 * adopted while a --record capture holds the extent (nr_record_extent_pin). */
void nr_window_follow_size(void);

/** @brief End the game window at shutdown: record its state for the relaunched launcher, destroy it and clear the size take-over's state.
 *
 * Runs on the window's thread, after the device that presented to it is gone.
 * @param win The window, or NULL for a headless run. */
void nr_window_end(SDL_Window *win);

#endif /* OPENPETE_NR_WINDOW_H */
