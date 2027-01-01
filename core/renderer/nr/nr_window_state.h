/* core/renderer/nr/nr_window_state.h - the game window's fullscreen,
 * maximized and windowed state: what was asked of it, what a minimized
 * window still owes, and what it was when it ended.
 *
 * On Windows a size or fullscreen switch of a minimized window is lost: the
 * window returns with the rectangle it had before it was minimized. A
 * maximize there is not lost, but it restores the window. So a state asked
 * of a minimized window is kept here and applied after the window's owner
 * restored it; nothing here restores a minimized window.
 *
 * Minimized is openpete_window_minimized, not SDL's flag: a restore by
 * another process clears the flag first and sets the old rectangle later,
 * over whatever was set between the two.
 *
 * One window serves a process, and its record stands in nr_window.c, whose
 * calls the renderer and the launcher use. All of it runs on the thread that
 * owns the window. */
#ifndef OPENPETE_NR_WINDOW_STATE_H
#define OPENPETE_NR_WINDOW_STATE_H

#include <SDL3/SDL.h>
#include <stdbool.h>

/** What is known of the window beyond what SDL reports. */
typedef struct {
    /* The window's state when the teardown destroyed it, for the relaunched
     * launcher to open in (openpete_native_window_final_state). */
    int recorded, fullscreen, maximized, x, y, w, h;
    /* The geometry, neither fullscreen nor maximized, the window had when it
     * last entered fullscreen, or the one a fullscreen launcher window was
     * created to return to; known = 0 when it has had none. */
    struct { int known, x, y, w, h; } windowed;
    /* What a minimized window is owed once it is restored; win is NULL while
     * nothing is kept. */
    struct {
        SDL_Window *win;
        enum { KEPT_FS_NONE, KEPT_FS_LEAVE, KEPT_FS_ENTER } fs;
        enum { KEPT_SIZE_NONE, KEPT_SIZE, KEPT_MAXIMIZED } size;
        int w, h;   /* KEPT_SIZE */
    } kept;
} nr_window_state;

/** @brief Switch a window into or out of borderless-desktop fullscreen, or keep the switch while the window is minimized.
 *
 * Entering from a window that is neither fullscreen nor maximized first
 * records its windowed geometry. SDL keeps the geometry a fullscreen window
 * returns to but does not report it; the record is what the window's teardown
 * hands to the relaunched launcher, which leaves fullscreen to that
 * geometry. A later call replaces a kept switch, so asking for the state the
 * window is in ends it.
 * @param st The window's record.
 * @param win The window.
 * @param on true to enter fullscreen, false to leave it.
 * @return true when SDL was asked or nothing was owed, false when the switch is kept. */
bool nr_winstate_fullscreen(nr_window_state *st, SDL_Window *win, bool on);

/** @brief Return the fullscreen state last asked of a window: the kept switch's, else the window's own.
 *
 * @param st The window's record.
 * @param win The window.
 * @return true for fullscreen. */
bool nr_winstate_fullscreen_asked(nr_window_state *st, SDL_Window *win);

/** @brief Maximize a window, or keep that while it is minimized.
 *
 * @param st The window's record.
 * @param win The window. */
void nr_winstate_maximize(nr_window_state *st, SDL_Window *win);

/** @brief Give a window a windowed size, or keep the size while it is minimized.
 *
 * A kept size also ends the maximized state a minimized window returns in.
 * @param st The window's record.
 * @param win The window.
 * @param w The width, window coordinates.
 * @param h The height. */
void nr_winstate_resize(nr_window_state *st, SDL_Window *win, int w, int h);

/** @brief Return whether a state is kept for a window that is no longer minimized and has its rectangle back.
 *
 * @param st The window's record.
 * @return true when nr_winstate_apply has something to do. */
bool nr_winstate_due(nr_window_state *st);

/** @brief Apply the kept state to its restored window: out of fullscreen, then the size or maximized, then into fullscreen.
 *
 * Does nothing unless nr_winstate_due.
 * @param st The window's record. */
void nr_winstate_apply(nr_window_state *st);

/** @brief Drop the kept state; called before its window is destroyed.
 *
 * @param st The window's record. */
void nr_winstate_drop(nr_window_state *st);

/** @brief Record the windowed geometry a window created fullscreen returns to.
 *
 * @param st The window's record.
 * @param known false for a window that has none.
 * @param x The window's x coordinate.
 * @param y The window's y coordinate.
 * @param w The width, window coordinates.
 * @param h The height. */
void nr_winstate_set_windowed(nr_window_state *st, bool known, int x, int y, int w, int h);

/** @brief Record a window's fullscreen and maximized state, position and size before it is destroyed.
 *
 * A kept state counts as the window's, with the geometry the minimized
 * window returns in. A fullscreen window records the
 * windowed geometry it returns to in place of the display's, or, when it has
 * none, size 0x0 at its display's origin: a window created at a fullscreen
 * window's position, leaving fullscreen, would put its frame above the
 * display.
 * @param st The window's record.
 * @param win The window; NULL records nothing. */
void nr_winstate_record_final(nr_window_state *st, SDL_Window *win);

#endif /* OPENPETE_NR_WINDOW_STATE_H */
