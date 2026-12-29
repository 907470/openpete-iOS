/* mod_filter_mark.c - the mark against a texture filter that stops the
 * graphics card (mod_filter_mark.h).
 *
 * The file holds one line a filter: "held", for one that stopped an earlier
 * run, or "new", for one that this run makes something of for the first time,
 * and the hash.
 *
 * Two locks. That of the lists is held for moments, so whoever asks whether a
 * filter is held never waits for the disk. That of the file is taken first by
 * whoever may write it and held until it is written, so that the file is
 * always the last state of the lists.
 *
 * Two tables count at once: the one in the picture, and the one that the
 * renderer makes its pipelines for, which takes the picture over with its
 * first present. The presents of a new filter are its own and add up over
 * every table that has it, so a mod that changes its table all the time does
 * not keep its filters new. */

#include "mod_filter_mark.h"

#include "openpete_atomic_file.h"
#include "openpete_log.h"
#include "openpete_paths.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* Entries of a list; past it the oldest that no table has go. */
#define KEYS_MAX 64
/* Games running at once that have a file each; one more sets no mark. */
#define GAMES_MAX 4
/* A filter that is put into the file for the last of these times and then left
 * stays there until the table in the picture has had its presents: a mod that
 * goes to and fro between two filters does not write the file at each turn. */
#define TIMES_MAX 3
#define PATH_CAP 1100

/* The tables that count: the one in the picture, and the one asked for. */
enum { SHOWN, ASKED, TABLES };

/* A filter's hash, or a mod's id. */
typedef struct {
    char     key[65];
    unsigned in;         /* s_new: which of the tables have it, a bit each */
    int      written;    /* s_new, s_held: it has a line in the file        */
    int      times;      /* s_new: that it got one                         */
    unsigned presents;   /* s_new: that came through with it               */
} entry_t;
typedef struct { entry_t v[KEYS_MAX]; int n; } keys_t;

static const op_lock_cap_t s_mark_lock;
static const op_lock_cap_t s_file_lock;
static SDL_Mutex* s_mark_mx;   /* both made by the boot call, ahead of every other */
static SDL_Mutex* s_file_mx;
static char     s_path[PATH_CAP] OP_GUARDED_BY_CAP(s_file_lock);   /* "" for a run that sets no mark */
static char     s_text[2 * KEYS_MAX * 72] OP_GUARDED_BY_CAP(s_file_lock);   /* the file's */
static intptr_t s_game OP_GUARDED_BY_CAP(s_file_lock);             /* says to other games that this one lives */
static int      s_game_locked OP_GUARDED_BY_CAP(s_file_lock);
static keys_t   s_held OP_GUARDED_BY_CAP(s_mark_lock);    /* filters that stopped an earlier run, until this one has drawn them */
static keys_t   s_tried OP_GUARDED_BY_CAP(s_mark_lock);   /* mods whose held filters the player lets draw */
static keys_t   s_new OP_GUARDED_BY_CAP(s_mark_lock);     /* filters that this run has made something of and not shown to be harmless yet */
static keys_t   s_drawn OP_GUARDED_BY_CAP(s_mark_lock);   /* filters that it has             */
static unsigned s_shown OP_GUARDED_BY_CAP(s_mark_lock);   /* presents of the table in the picture */
static _Atomic uint64_t s_table[TABLES];     /* a table's serial, and in the lower half its presents not yet given to its filters, no more than count; 0 for none */
static atomic_uint s_wanted = UINT32_MAX;    /* those of the table in the picture after which something changes */
static atomic_int  s_lost;                   /* the graphics device was lost */

/** @brief Take the lock of the lists; the file's is not taken after it. */
static void mark_lock(void) OP_ACQUIRE_CAP(s_mark_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_LockMutex(s_mark_mx); }

/** @brief Let the lock of the lists go. */
static void mark_unlock(void) OP_RELEASE_CAP(s_mark_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_UnlockMutex(s_mark_mx); }

/** @brief Take the lock of the file, waiting for the disk when another thread writes it. */
static void file_lock(void) OP_ACQUIRE_CAP(s_file_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_LockMutex(s_file_mx); }

/** @brief Let the lock of the file go. */
static void file_unlock(void) OP_RELEASE_CAP(s_file_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_UnlockMutex(s_file_mx); }

/** @brief Find a hash or id in a list.
 *
 * @return Its entry, or NULL. */
static entry_t* find(keys_t* l, const char* key) {
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->v[i].key, key) == 0) return &l->v[i];
    return NULL;
}

/** @brief Take an entry out of a list, if it is there. */
static void drop(keys_t* l, const entry_t* e) {
    if (!e) return;
    const size_t at = (size_t)(e - l->v);
    memmove(&l->v[at], &l->v[at + 1], ((size_t)--l->n - at) * sizeof l->v[0]);
}

/** @brief Find a hash or id in a list, or add it.
 *
 * @return Its entry. */
static entry_t* put(keys_t* l, const char* key) {
    entry_t* e = find(l, key);
    int old = 0;
    if (e) return e;
    while (old < KEYS_MAX - 1 && l->v[old].in) old++;
    if (l->n == KEYS_MAX) drop(l, &l->v[old]);
    e = &l->v[l->n++];
    memset(e, 0, sizeof *e);
    snprintf(e->key, sizeof e->key, "%.64s", key);
    return e;
}

/* ------------------------------------------------------------------ */
/* the file                                                            */

/** @brief Write into s_text what the file has to hold: the held filters, and the new ones that belong in it.
 *
 * @return Its bytes. */
static size_t text_make(void) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    size_t n = 0;
    s_text[0] = '\0';
    for (int i = 0; i < s_held.n; i++)
        if (s_held.v[i].written) n += (size_t)snprintf(s_text + n, sizeof s_text - n, "held %s\n", s_held.v[i].key);
    for (int i = 0; i < s_new.n; i++)
        if (s_new.v[i].written) n += (size_t)snprintf(s_text + n, sizeof s_text - n, "new %s\n", s_new.v[i].key);
    return n;
}

/** @brief Write s_text as the file, or remove the file when there is no line.
 *
 * It is on the disk before this returns: a card that stops can take the whole
 * computer with it. One failure is logged, and the run sets no mark any more. */
static void file_write(size_t bytes) OP_REQUIRES_CAP(s_file_lock) {
    if (!s_path[0]) return;
    if (!bytes) {
        remove(s_path);
        return;
    }
    if (op_atomic_write_file(s_path, s_text, bytes) == 0) return;
    OPL_WARN_F("mods", "%s cannot be written: a texture filter that stops the graphics card would do so at every start", s_path);
    s_path[0] = '\0';
}

/** @brief Take a file's filters for held.
 *
 * @param ended Whether its game has ended. The new filters of a game that runs
 *              have stopped nothing, and the lines of those it holds are its own to remove.
 * @return Whether there is such a file. */
static int file_read(const char* path, int ended) OP_REQUIRES_CAP(s_mark_lock) {
    char line[128], word[8], key[65];
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%7s %64[0-9a-f]", word, key) == 2 && strlen(key) == 64 && (ended || strcmp(word, "held") == 0)) put(&s_held, key)->written |= ended;
    fclose(f);
    return 1;
}

/** @brief Name the file of the i-th game that runs at once, and the lock that such a game holds as long as it lives. */
static void game_paths(const char* path, int i, char file[PATH_CAP], char lock[PATH_CAP]) {
    char more[16] = "";
    if (i) snprintf(more, sizeof more, ".%d", i + 1);
    snprintf(file, PATH_CAP, "%s%s", path, more);
    snprintf(lock, PATH_CAP, "%s%s.lock", path, more);
}

/** @brief Read the marks of all games, and take the first place whose game has ended, or that never had one, as this game's.
 *
 * What other games that have ended left behind moves into its file. The system
 * lets a game's lock go however the game ends, so none is ever stale; where a
 * lock cannot be had at all the game counts as the only one. */
static void games_read(const char* path) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    char file[PATH_CAP], lock[PATH_CAP];
    intptr_t game[GAMES_MAX];
    int rc[GAMES_MAX], moves = 0;   /* rc: of taking the lock; -1 also for a place with nothing to move */
    for (int i = 0; i < GAMES_MAX; i++) {
        rc[i] = -1;
        game_paths(path, i, file, lock);
        if (s_path[0] && !file_read(file, 0)) continue;
        rc[i] = openpete_paths_lock(lock, &game[i]);
        (void)file_read(file, rc[i] != -1);
        if (rc[i] == -1) continue;
        if (s_path[0]) {
            moves = 1;
            continue;
        }
        snprintf(s_path, sizeof s_path, "%s", file);
        s_game = game[i];
        s_game_locked = rc[i] == 0;
        rc[i] = -1;
    }
    if (moves) file_write(text_make());
    for (int i = 0; i < GAMES_MAX; i++) {
        game_paths(path, i, file, lock);
        if (rc[i] != -1 && s_path[0]) remove(file);
        if (rc[i] == 0) openpete_paths_unlock(game[i]);
    }
}

/** @brief Have no file any more. */
static void game_leave(void) OP_REQUIRES_CAP(s_file_lock) {
    s_path[0] = '\0';
    if (s_game_locked) openpete_paths_unlock(s_game);
    s_game_locked = 0;
}

/** @brief Have no table. */
static void tables_clear(void) {
    for (int k = 0; k < TABLES; k++) atomic_store(&s_table[k], 0u);
    atomic_store(&s_wanted, UINT32_MAX);
}

void openpete_mod_filter_mark_boot(const char* path) {
    if (!s_mark_mx) s_mark_mx = SDL_CreateMutex();
    if (!s_file_mx) s_file_mx = SDL_CreateMutex();
    file_lock();
    mark_lock();
    tables_clear();
    atomic_store(&s_lost, 0);
    s_held.n = s_tried.n = s_new.n = s_drawn.n = 0;
    game_leave();
    if (path) games_read(path);
    mark_unlock();
    file_unlock();
}

/* ------------------------------------------------------------------ */
/* the player                                                          */

int openpete_mod_filter_mark_holds(const openpete_texture_filter_table_t* t) {
    int held = 0;
    mark_lock();
    for (int i = 0; i < t->filters; i++) held |= find(&s_held, t->filter[i]->key) != NULL;
    held &= find(&s_tried, t->id) == NULL;
    mark_unlock();
    return held;
}

int openpete_texture_filter_try(int go) {
    char choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    if (!openpete_texture_filter_held()) return 0;
    openpete_texture_filter_chosen(choice, sizeof choice);
    const char* id = go ? openpete_texture_filter_mod_of(choice) : NULL;
    if (!id) return 1;
    mark_lock();
    (void)put(&s_tried, id);
    mark_unlock();
    openpete_texture_filter_touch();
    return 1;
}

/* ------------------------------------------------------------------ */
/* the renderer                                                        */

/** @brief Return the presents of a table that its filters do not have yet. */
static unsigned waiting(int k) { return (uint32_t)atomic_load(&s_table[k]); }

/** @brief Give the presents of the table in the picture to its filters. */
static void credit(void) OP_REQUIRES_CAP(s_mark_lock) {
    const unsigned n = (uint32_t)atomic_fetch_and(&s_table[SHOWN], ~(uint64_t)UINT32_MAX);
    s_shown += n;
    for (int i = 0; i < s_new.n; i++)
        if (s_new.v[i].in & 1u << SHOWN) s_new.v[i].presents += n;
}

/** @brief Take in what was presented: the table asked for is in the picture from its first present on, and a filter with enough presents is no longer new.
 *
 * @return Whether there is such a filter, whose line goes. */
static int take_presents(void) OP_REQUIRES_CAP(s_mark_lock) {
    int done = 0;
    credit();
    if (waiting(ASKED)) {
        for (int i = 0; i < s_new.n; i++) s_new.v[i].in >>= ASKED;
        s_shown = 0;
        /* A present between the two is lost to both, and none counts twice. */
        atomic_store(&s_table[SHOWN], atomic_exchange(&s_table[ASKED], 0u));
        credit();
    }
    for (int i = s_new.n - 1; i >= 0; i--) {
        if (s_new.v[i].presents < OPENPETE_MOD_FILTER_MARK_PRESENTS) continue;
        (void)put(&s_drawn, s_new.v[i].key);
        drop(&s_held, find(&s_held, s_new.v[i].key));
        drop(&s_new, &s_new.v[i]);
        done = 1;
    }
    return done;
}

/** @brief Take a table as the one asked for, in place of the one asked for before it. */
static void take_table(const openpete_texture_filter_table_t* t) OP_REQUIRES_CAP(s_mark_lock) {
    for (int i = 0; i < s_new.n; i++) s_new.v[i].in &= 1u << SHOWN;
    for (int i = 0; i < t->filters; i++)
        if (!find(&s_drawn, t->filter[i]->key)) put(&s_new, t->filter[i]->key)->in |= 1u << ASKED;
    atomic_store(&s_table[ASKED], (uint64_t)t->serial << 32);
}

/** @brief Settle which new filters belong in the file, those of the two tables and one that was left for the TIMES_MAXth time a while longer, and when to look again.
 *
 * @return Whether a line comes or goes. */
static int sort_lines(void) OP_REQUIRES_CAP(s_mark_lock) {
    const unsigned all = OPENPETE_MOD_FILTER_MARK_PRESENTS;
    unsigned wanted = UINT32_MAX;
    int change = 0;
    for (int i = 0; i < s_new.n; i++) {
        entry_t* e = &s_new.v[i];
        const int stays = !e->in && e->written && e->times >= TIMES_MAX && s_shown < all, belongs = e->in || stays;
        const unsigned left = e->in & 1u << SHOWN ? all - e->presents : stays ? all - s_shown : UINT32_MAX;
        if (left < wanted) wanted = left;
        e->times += belongs && !e->written;
        change |= belongs != e->written;
        e->written = belongs;
    }
    atomic_store(&s_wanted, wanted);
    return change;
}

/** @brief Bring the lists and the file up to date.
 *
 * @param asked A table that is asked for now, or NULL. */
static void update(const openpete_texture_filter_table_t* asked) OP_REQUIRES_CAP(s_file_lock) {
    mark_lock();
    int change = take_presents();
    if (asked) take_table(asked);
    change |= sort_lines();
    const size_t bytes = text_make();
    mark_unlock();
    if (change) file_write(bytes);
}

void openpete_texture_filter_drawing(const openpete_texture_filter_table_t* t) {
    if (atomic_load(&s_lost)) return;   /* the file says what was drawn then */
    file_lock();
    int known = 0;
    for (int k = 0; k < TABLES; k++) known |= atomic_load(&s_table[k]) >> 32 == t->serial;
    if (!known) update(t);
    file_unlock();
}

void openpete_texture_filter_presented(uint32_t serial) {
    for (int k = 0; serial && k < TABLES; k++) {
        uint64_t v = atomic_load_explicit(&s_table[k], memory_order_relaxed);
        while (v >> 32 == serial && (uint32_t)v < OPENPETE_MOD_FILTER_MARK_PRESENTS && !atomic_compare_exchange_weak(&s_table[k], &v, v + 1u)) { }
    }
}

void openpete_texture_filter_device_lost(void) { atomic_store(&s_lost, 1); }

void openpete_mod_filter_mark_tick(void) OP_NO_THREAD_SAFETY_ANALYSIS {
    if (atomic_load(&s_lost) || (!waiting(ASKED) && waiting(SHOWN) < atomic_load(&s_wanted))) return;
    if (!SDL_TryLockMutex(s_file_mx)) return;   /* it is being written: the next boundary sees to it */
    update(NULL);
    SDL_UnlockMutex(s_file_mx);
}

void openpete_mod_filter_mark_close(void) {
    int left = 0;
    file_lock();
    mark_lock();
    for (int i = 0; i < s_new.n; i++) left |= s_new.v[i].written;
    const int lost = atomic_load(&s_lost);
    if (!lost) s_new.n = 0;
    const size_t bytes = text_make();
    tables_clear();
    mark_unlock();
    if (left && lost) OPL_WARN_F("mods", "%s", "the graphics device was lost while a texture filter was new: the next start draws without it");
    else if (left) file_write(bytes);
    game_leave();
    file_unlock();
}
