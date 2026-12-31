/* core/renderer/nr/nr_window_state.c - the window's asked, kept and final
 * state (nr_window_state.h). */

#include "nr_window_state.h"
#include "openpete_log.h"
#include "openpete_window_restack.h"

#include <string.h>

/** @brief Return whether a window is minimized, and make the record its own when it is. */
static bool keep_for(nr_window_state *st, SDL_Window *win)
{
    if (!openpete_window_minimized(win)) return false;
    st->kept.win = win;
    return true;
}

bool nr_winstate_fullscreen(nr_window_state *st, SDL_Window *win, bool on)
{
    const SDL_WindowFlags f = SDL_GetWindowFlags(win);
    st->kept.fs = KEPT_FS_NONE;
    if (keep_for(st, win)) {
        if (on == ((f & SDL_WINDOW_FULLSCREEN) != 0)) return true;
        st->kept.fs = on ? KEPT_FS_ENTER : KEPT_FS_LEAVE;
        OPL_INFO_F("native", "fullscreen %s: the window is minimized, kept until it is restored",
                   on ? "on" : "off");
        return false;
    }
    if (on && !(f & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
        SDL_GetWindowPosition(win, &st->windowed.x, &st->windowed.y);
        SDL_GetWindowSize(win, &st->windowed.w, &st->windowed.h);
        st->windowed.known = st->windowed.w > 0 && st->windowed.h > 0;
    }
    if (on) SDL_SetWindowFullscreenMode(win, NULL);  /* borderless desktop */
    SDL_SetWindowFullscreen(win, on);
    return true;
}

bool nr_winstate_fullscreen_asked(nr_window_state *st, SDL_Window *win)
{
    if (st->kept.win == win && st->kept.fs != KEPT_FS_NONE) return st->kept.fs == KEPT_FS_ENTER;
    return (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
}

void nr_winstate_maximize(nr_window_state *st, SDL_Window *win)
{
    st->kept.size = KEPT_SIZE_NONE;
    if (keep_for(st, win)) st->kept.size = KEPT_MAXIMIZED;
    else SDL_MaximizeWindow(win);
}

void nr_winstate_resize(nr_window_state *st, SDL_Window *win, int w, int h)
{
    st->kept.size = KEPT_SIZE_NONE;
    if (keep_for(st, win)) {
        st->kept.size = KEPT_SIZE;
        st->kept.w = w;
        st->kept.h = h;
    } else {
        SDL_SetWindowSize(win, w, h);
    }
}

bool nr_winstate_due(nr_window_state *st)
{
    return st->kept.win && !openpete_window_minimized(st->kept.win);
}

void nr_winstate_apply(nr_window_state *st)
{
    if (!nr_winstate_due(st)) return;
    const nr_window_state was = *st;
    nr_winstate_drop(st);
    if (was.kept.fs == KEPT_FS_LEAVE) nr_winstate_fullscreen(st, was.kept.win, false);
    if (was.kept.size == KEPT_MAXIMIZED) {
        SDL_MaximizeWindow(was.kept.win);
    } else if (was.kept.size == KEPT_SIZE) {
        if (SDL_GetWindowFlags(was.kept.win) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(was.kept.win);
        SDL_SetWindowSize(was.kept.win, was.kept.w, was.kept.h);
    }
    if (was.kept.fs == KEPT_FS_ENTER) {
        /* The size fullscreen returns to is in place before the switch: X11
         * drops one that is set while fullscreen. */
        if (was.kept.size != KEPT_SIZE_NONE) (void)SDL_SyncWindow(was.kept.win);
        nr_winstate_fullscreen(st, was.kept.win, true);
    }
    if (was.kept.fs != KEPT_FS_NONE || was.kept.size != KEPT_SIZE_NONE)
        OPL_INFO_F("native", "window restored: kept state applied (fullscreen %s, size %s)",
                   was.kept.fs == KEPT_FS_NONE ? "as it was" : was.kept.fs == KEPT_FS_ENTER ? "on" : "off",
                   was.kept.size == KEPT_SIZE_NONE ? "as it was" : was.kept.size == KEPT_SIZE ? "set" : "maximized");
}

void nr_winstate_drop(nr_window_state *st)
{
    memset(&st->kept, 0, sizeof st->kept);
}

void nr_winstate_set_windowed(nr_window_state *st, bool known, int x, int y, int w, int h)
{
    st->windowed.known = known;
    st->windowed.x = x;
    st->windowed.y = y;
    st->windowed.w = w;
    st->windowed.h = h;
}

void nr_winstate_record_final(nr_window_state *st, SDL_Window *win)
{
    if (!win) return;
    const bool sized = st->kept.win == win && st->kept.size == KEPT_SIZE;
    st->fullscreen = nr_winstate_fullscreen_asked(st, win) ? 1 : 0;
    const SDL_WindowFlags f = SDL_GetWindowFlags(win);
    st->maximized = (f & SDL_WINDOW_MAXIMIZED) ||
                               (st->kept.win == win && st->kept.size == KEPT_MAXIMIZED);
    SDL_GetWindowPosition(win, &st->x, &st->y);
    SDL_GetWindowSize(win, &st->w, &st->h);
    if ((f & SDL_WINDOW_FULLSCREEN) && st->windowed.known) {
        st->x = st->windowed.x;
        st->y = st->windowed.y;
        st->w = st->windowed.w;
        st->h = st->windowed.h;
    } else if (f & SDL_WINDOW_FULLSCREEN) {
        SDL_Rect b;
        if (SDL_GetDisplayBounds(SDL_GetDisplayForWindow(win), &b)) {
            st->x = b.x;
            st->y = b.y;
        }
        st->w = st->h = 0;
    }
    if (sized) {
        st->w = st->kept.w;
        st->h = st->kept.h;
    }
    st->recorded = 1;
    OPL_INFO_F("native", "game window at teardown: fullscreen=%d maximized=%d at %d,%d size %dx%d",
               st->fullscreen, st->maximized, st->x,
               st->y, st->w, st->h);
}
