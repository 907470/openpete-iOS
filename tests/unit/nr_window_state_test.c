/* nr_window_state_test - nr_window_state.c over a stand-in for SDL's window
 * that loses what SDL's Windows driver loses on a minimized one: a fullscreen
 * switch sets the flag and leaves the rectangle, a size is dropped, a
 * maximize restores the window; and that takes back what was set in the
 * middle of a restore, after the minimized flag went and before the
 * rectangle came. */
#include "nr_window_state.h"
#include "openpete_log.h"
#include "openpete_window_restack.h"

#include <stdio.h>

enum { DESK_W = 2560, DESK_H = 1440, OPEN_W = 640, OPEN_H = 432 };

struct SDL_Window {
    SDL_WindowFlags f;
    int w, h;                /* the size on screen, or the one it is restored to */
    int win_w, win_h;        /* the windowed size fullscreen and maximized return to */
    bool max_under;          /* the state under minimized or fullscreen is maximized */
    int unasked;             /* times a call restored the minimized window */
    bool halfway;            /* restored, its rectangle not set yet */
};
static struct SDL_Window s_w;
static nr_window_state s_st;
static int s_bad;

/** @brief Give the stand-in its size for its flags, as Windows does when it is not minimized. */
static void fit(SDL_Window *w)
{
    const bool big = (w->f & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) != 0;
    w->w = big ? DESK_W : w->win_w;
    w->h = big ? DESK_H : w->win_h;
}

SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *w) { return w->f; }
bool openpete_window_minimized(SDL_Window *w) { return (w->f & SDL_WINDOW_MINIMIZED) || w->halfway; }
bool SDL_GetWindowPosition(SDL_Window *w, int *x, int *y) { (void)w; *x = 960; *y = 480; return true; }
bool SDL_GetWindowSize(SDL_Window *w, int *pw, int *ph) { *pw = w->w; *ph = w->h; return true; }
bool SDL_SetWindowFullscreenMode(SDL_Window *w, const SDL_DisplayMode *m) { (void)w; (void)m; return true; }
bool SDL_SyncWindow(SDL_Window *w) { (void)w; return true; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *w) { (void)w; return 1; }
bool SDL_GetDisplayBounds(SDL_DisplayID d, SDL_Rect *r)
{
    (void)d;
    *r = (SDL_Rect){0, 0, DESK_W, DESK_H};
    return true;
}
bool SDL_SetWindowFullscreen(SDL_Window *w, bool on)
{
    if (on) {
        if (w->f & SDL_WINDOW_MAXIMIZED) w->max_under = true;
        w->f = (w->f | SDL_WINDOW_FULLSCREEN) & ~SDL_WINDOW_MAXIMIZED;
    } else {
        w->f &= ~SDL_WINDOW_FULLSCREEN;
        if (w->max_under && !(w->f & SDL_WINDOW_MINIMIZED)) w->f |= SDL_WINDOW_MAXIMIZED;
    }
    if (!(w->f & SDL_WINDOW_MINIMIZED)) fit(w);
    return true;
}
bool SDL_SetWindowSize(SDL_Window *w, int nw, int nh)
{
    if (w->f & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)) return true;
    w->win_w = nw;
    w->win_h = nh;
    fit(w);
    return true;
}
bool SDL_MaximizeWindow(SDL_Window *w)
{
    if (w->f & SDL_WINDOW_FULLSCREEN) { w->max_under = true; return true; }
    if (w->f & SDL_WINDOW_MINIMIZED) w->unasked++;
    w->f = (w->f | SDL_WINDOW_MAXIMIZED) & ~SDL_WINDOW_MINIMIZED;
    fit(w);
    return true;
}
bool SDL_RestoreWindow(SDL_Window *w)
{
    if (w->f & SDL_WINDOW_MINIMIZED) w->unasked++;
    w->f &= ~(SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED);
    fit(w);
    return true;
}
void openpete_logf(openpete_log_level_t level, const char *subsystem, const char *fmt, ...)
{
    (void)level; (void)subsystem; (void)fmt;
}

/** @brief Start a case: a new windowed window, maximized or not, with nothing kept. */
static SDL_Window *open_window(bool maximized)
{
    nr_winstate_drop(&s_st);
    nr_winstate_set_windowed(&s_st, false, 0, 0, 0, 0);
    s_w = (struct SDL_Window){.win_w = OPEN_W, .win_h = OPEN_H};
    if (maximized) s_w.f = SDL_WINDOW_MAXIMIZED;
    fit(&s_w);
    return &s_w;
}

/** @brief The user minimizes the window. */
static void user_minimizes(void)
{
    if (s_w.f & SDL_WINDOW_MAXIMIZED) s_w.max_under = true;
    s_w.f = (s_w.f | SDL_WINDOW_MINIMIZED) & ~SDL_WINDOW_MAXIMIZED;
}

/** @brief The first part of a restore: the minimized flag goes, the rectangle is still owed. */
static void restore_begins(void)
{
    s_w.f &= ~SDL_WINDOW_MINIMIZED;
    if (s_w.max_under && !(s_w.f & SDL_WINDOW_FULLSCREEN)) s_w.f |= SDL_WINDOW_MAXIMIZED;
    s_w.halfway = true;
}

/** @brief The second part: the window gets the rectangle it had, whatever was set since the first. */
static void restore_ends(int w, int h)
{
    s_w.halfway = false;
    s_w.w = w;
    s_w.h = h;
}

/** @brief The user restores the window, whose owner looks for something to apply after each part. */
static void user_restores(void)
{
    const int w = s_w.w, h = s_w.h;
    restore_begins();
    nr_winstate_apply(&s_st);
    restore_ends(w, h);
    nr_winstate_apply(&s_st);
}

/** @brief Hold the window to a state and a size, and to never having been restored by a call. */
static void hold(const char *what, SDL_WindowFlags f, int w, int h)
{
    if (s_w.f == f && s_w.w == w && s_w.h == h && !s_w.unasked) return;
    printf("FAIL %s: flags %llx size %dx%d, restored unasked %d; wanted flags %llx size %dx%d\n", what,
           (unsigned long long)s_w.f, s_w.w, s_w.h, s_w.unasked, (unsigned long long)f, w, h);
    s_bad++;
}

/** @brief Hold a yes or no. */
static void hold_that(const char *what, bool ok)
{
    if (ok) return;
    printf("FAIL %s\n", what);
    s_bad++;
}

/** @brief Hold the state the teardown records. */
static void hold_final(const char *what, int fs, int max, int w, int h)
{
    nr_winstate_record_final(&s_st, &s_w);
    if (s_st.recorded && s_st.fullscreen == fs && s_st.maximized == max && s_st.w == w && s_st.h == h) return;
    printf("FAIL %s: final fullscreen %d maximized %d size %dx%d\n", what, s_st.fullscreen,
           s_st.maximized, s_st.w, s_st.h);
    s_bad++;
}

/** @brief A fullscreen switch in either direction, at once and while minimized. */
static void test_fullscreen(void)
{
    SDL_Window *w = open_window(false);
    hold_that("visible: asked of SDL", nr_winstate_fullscreen(&s_st, w, true));
    hold("visible: fullscreen", SDL_WINDOW_FULLSCREEN, DESK_W, DESK_H);
    hold_final("visible: end", 1, 0, OPEN_W, OPEN_H);

    w = open_window(false);
    user_minimizes();
    hold_that("minimized: kept", !nr_winstate_fullscreen(&s_st, w, true));
    hold_that("minimized: counts as fullscreen", nr_winstate_fullscreen_asked(&s_st, w));
    nr_winstate_apply(&s_st);
    hold("minimized: left alone", SDL_WINDOW_MINIMIZED, OPEN_W, OPEN_H);
    hold_final("minimized: end before the restore", 1, 0, OPEN_W, OPEN_H);
    user_restores();
    hold("minimized: fullscreen after the restore", SDL_WINDOW_FULLSCREEN, DESK_W, DESK_H);
    hold_final("minimized: end after the restore", 1, 0, OPEN_W, OPEN_H);
    hold_that("applied once", !nr_winstate_due(&s_st));

    w = open_window(false);
    user_minimizes();
    nr_winstate_fullscreen(&s_st, w, true);
    nr_winstate_fullscreen(&s_st, w, false);
    hold_that("switched off again: windowed", !nr_winstate_fullscreen_asked(&s_st, w));
    user_restores();
    hold("switched off again: windowed after the restore", 0, OPEN_W, OPEN_H);

    w = open_window(false);
    nr_winstate_fullscreen(&s_st, w, true);
    user_minimizes();
    nr_winstate_fullscreen(&s_st, w, false);
    hold_final("leaving: end before the restore", 0, 0, OPEN_W, OPEN_H);
    user_restores();
    hold("leaving: windowed after the restore", 0, OPEN_W, OPEN_H);
}

/** @brief A size and a maximize while minimized, alone and under a fullscreen switch. */
static void test_size(void)
{
    SDL_Window *w = open_window(false);
    user_minimizes();
    nr_winstate_maximize(&s_st, w);
    hold("maximize: left alone", SDL_WINDOW_MINIMIZED, OPEN_W, OPEN_H);
    hold_final("maximize: end before the restore", 0, 1, OPEN_W, OPEN_H);
    user_restores();
    hold("maximize: after the restore", SDL_WINDOW_MAXIMIZED, DESK_W, DESK_H);

    w = open_window(false);
    user_minimizes();
    nr_winstate_resize(&s_st, w, 1280, 896);
    hold_final("size: end before the restore", 0, 0, 1280, 896);
    user_restores();
    hold("size: after the restore", 0, 1280, 896);

    w = open_window(true);
    user_minimizes();
    nr_winstate_resize(&s_st, w, 1280, 896);
    user_restores();
    hold("size over maximized: after the restore", 0, 1280, 896);

    w = open_window(false);
    user_minimizes();
    nr_winstate_resize(&s_st, w, 1280, 896);
    nr_winstate_fullscreen(&s_st, w, true);
    user_restores();
    hold("size and fullscreen: after the restore", SDL_WINDOW_FULLSCREEN, DESK_W, DESK_H);
    nr_winstate_fullscreen(&s_st, w, false);
    hold("size and fullscreen: left", 0, 1280, 896);

    w = open_window(false);
    user_minimizes();
    nr_winstate_maximize(&s_st, w);
    nr_winstate_fullscreen(&s_st, w, true);
    user_restores();
    hold("maximized and fullscreen: after the restore", SDL_WINDOW_FULLSCREEN, DESK_W, DESK_H);
    nr_winstate_fullscreen(&s_st, w, false);
    hold("maximized and fullscreen: left", SDL_WINDOW_MAXIMIZED, DESK_W, DESK_H);
}

/** @brief What is asked in the middle of a restore is kept to its end as well. */
static void test_halfway(void)
{
    SDL_Window *w = open_window(false);
    user_minimizes();
    restore_begins();
    hold_that("halfway: kept", !nr_winstate_fullscreen(&s_st, w, true));
    nr_winstate_apply(&s_st);
    hold("halfway: left alone", 0, OPEN_W, OPEN_H);
    restore_ends(OPEN_W, OPEN_H);
    hold_that("halfway: due at the end", nr_winstate_due(&s_st));
    nr_winstate_apply(&s_st);
    hold("halfway: fullscreen at the end", SDL_WINDOW_FULLSCREEN, DESK_W, DESK_H);
    nr_winstate_fullscreen(&s_st, w, false);
    nr_winstate_apply(&s_st);
    hold("halfway: stays windowed once the user left", 0, OPEN_W, OPEN_H);
}

int main(void)
{
    test_fullscreen();
    test_size();
    test_halfway();
    printf("nr_window_state_test: %s\n", s_bad ? "FAIL" : "PASS");
    return s_bad != 0;
}
