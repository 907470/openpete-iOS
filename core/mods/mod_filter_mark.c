/* mod_filter_mark.c - the mark against a texture filter that stops the
 * graphics card (mod_filter_mark.h).
 *
 * The file holds one line a filter: "held", for one that stopped an earlier
 * run, or "new", for one that this run makes something of for the first time,
 * and the hash. A pair of a filter and a material that draws with it has a
 * line of the same kind, by the hash of the module the two make: each may do
 * no harm alone. Its presents are its own once the driver has answered its pipelines,
 * and it is held by itself, while the filter goes on drawing all else.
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
#include "mod_filter_builtin.h"

#include "openpete_atomic_file.h"
#include "openpete_log.h"
#include "openpete_paths.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Entries of a list past which the oldest that can be made again goes; the
 * others, a line of the file each or a pair's, make the list longer. */
#define KEYS_MAX 192
/* Bytes of a line of the file, and more. */
#define LINE_CAP 72
/* Games running at once that have a file each; one more sets no mark. */
#define GAMES_MAX 4
/* A filter that is put into the file for the last of these times and then left
 * stays there until the table in the picture has had its presents: a mod that
 * goes to and fro between two filters does not write the file at each turn. */
#define TIMES_MAX 3
#define PATH_CAP 1100

/* The tables that count: the one in the picture, and the one asked for. */
enum { SHOWN, ASKED, TABLES };

/* What a table, a filter or a pair has been in the picture for. */
typedef struct { unsigned presents, ticks; } drawn_t;

/* A filter's hash, a pair's, or a mod's id. */
typedef struct {
    char     key[65];
    char     of[65];     /* s_new: a pair's filter, "" for a filter */
    int      up;         /* s_new: the driver has answered a pair's pipelines, so that presents are its own */
    unsigned in;         /* s_new: which of the tables have it, a bit each */
    int      written;    /* s_new, s_held: it has a line in the file        */
    int      times;      /* s_new: that it got one                         */
    drawn_t  had;        /* s_new: what came through with it               */
} entry_t;
typedef struct { entry_t* v; int n, cap; } keys_t;

static const op_lock_cap_t s_mark_lock;
static const op_lock_cap_t s_file_lock;
static SDL_Mutex* s_mark_mx;   /* both made by the boot call, ahead of every other */
static SDL_Mutex* s_file_mx;
static char     s_path[PATH_CAP] OP_GUARDED_BY_CAP(s_file_lock);   /* "" for a run that sets no mark */
static char*    s_text OP_GUARDED_BY_CAP(s_file_lock);             /* the file's, with room for a line of each entry of s_held and s_new; thread-roles: the file's lock guards the pointer and what it points to */
static size_t   s_text_cap OP_GUARDED_BY_CAP(s_file_lock);
static intptr_t s_game OP_GUARDED_BY_CAP(s_file_lock);             /* says to other games that this one lives */
static int      s_game_locked OP_GUARDED_BY_CAP(s_file_lock);
static keys_t   s_held OP_GUARDED_BY_CAP(s_mark_lock);    /* filters that stopped an earlier run, until this one has drawn them */
static keys_t   s_tried OP_GUARDED_BY_CAP(s_mark_lock);   /* mods whose held filters the player lets draw */
static keys_t   s_new OP_GUARDED_BY_CAP(s_mark_lock);     /* filters that this run has made something of and not shown to be harmless yet */
static keys_t   s_drawn OP_GUARDED_BY_CAP(s_mark_lock);   /* filters that it has             */
static struct { char key[OPENPETE_TEXTURE_FILTERS_MAX][65]; int n; } s_has[TABLES] OP_GUARDED_BY_CAP(s_mark_lock);   /* a table's filters */
static drawn_t  s_shown OP_GUARDED_BY_CAP(s_mark_lock);   /* what the table in the picture has had; thread-roles: the lists' lock guards both counts */
static _Atomic uint64_t s_table[TABLES];     /* a table's serial, and in the lower half its presents not yet given to its filters, no more than count; 0 for none */
static atomic_uint s_ticks;                  /* ticks of the game not yet given to the filters of the table in the picture */
static atomic_uint s_wanted = UINT32_MAX;    /* those of the table in the picture after which something changes */
static atomic_uint s_wanted_ticks = UINT32_MAX;   /* and the ticks, which must have passed as well */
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

/** @brief Return the oldest entry of a full list that is made again when it is needed, or NULL: a filter of no table.
 *
 * A held one is not made again, and neither is a pair, which is marked only
 * when its modules are built.
 * @param l The list. */
static entry_t* oldest_spare(keys_t* l) {
    for (int i = 0; l != &s_held && l->n >= KEYS_MAX && i < l->n; i++)
        if (!l->v[i].in && !l->v[i].of[0]) return &l->v[i];
    return NULL;
}

/** @brief Make room for more entries in a list.
 *
 * @return 1, or 0 without memory: the list is then as it was. */
static int keys_room(keys_t* l, int more) {
    int cap = l->cap ? l->cap : 16;
    while (cap < l->n + more) cap *= 2;
    if (cap == l->cap) return 1;
    entry_t* const v = (entry_t*)realloc(l->v, (size_t)cap * sizeof *v);
    if (!v) return 0;
    l->v = v;
    l->cap = cap;
    return 1;
}

/** @brief Find a hash or id in a list, or add it.
 *
 * @return Its entry, or NULL without memory. */
static entry_t* put(keys_t* l, const char* key) {
    entry_t* e = find(l, key);
    if (e) return e;
    drop(l, oldest_spare(l));
    if (!keys_room(l, 1)) return NULL;
    e = &l->v[l->n++];
    memset(e, 0, sizeof *e);
    snprintf(e->key, sizeof e->key, "%.64s", key);
    return e;
}

/* ------------------------------------------------------------------ */
/* the file                                                            */

/** @brief Make room for more entries in one of the two lists that the file is made of, and for their lines, ahead of any change: a line that belongs in the file never wants for memory.
 *
 * @return 1, or 0 without memory. */
static int lines_room(keys_t* l, int more) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    const size_t cap = (size_t)(s_held.n + s_new.n + more) * LINE_CAP + 1u;
    if (!keys_room(l, more)) return 0;
    if (cap <= s_text_cap) return 1;
    char* const text = (char*)realloc(s_text, 2u * cap);
    if (!text) return 0;
    s_text = text;
    s_text_cap = 2u * cap;
    return 1;
}

/** @brief Write into s_text what the file has to hold: the held filters, and the new ones that belong in it.
 *
 * @return Its bytes. */
static size_t text_make(void) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    size_t n = 0;
    for (int i = 0; i < s_held.n; i++)
        if (s_held.v[i].written) n += (size_t)snprintf(s_text + n, s_text_cap - n, "held %s\n", s_held.v[i].key);
    for (int i = 0; i < s_new.n; i++)
        if (s_new.v[i].written) n += (size_t)snprintf(s_text + n, s_text_cap - n, "new %s\n", s_new.v[i].key);
    return n;
}

/** @brief Write s_text as the file, or remove the file when there is no line.
 *
 * It is on the disk before this returns: a card that stops can take the whole
 * computer with it. One failure is logged, and the run sets no mark any more. */
static void file_write(size_t bytes) OP_REQUIRES_CAP(s_file_lock) {
    int lines = 0;
    if (!s_path[0]) return;
    if (!bytes) remove(s_path);
    if (!bytes || op_atomic_write_file(s_path, s_text, bytes) == 0) {
        for (size_t i = 0; i < bytes; i++) lines += s_text[i] == '\n';
        OPL_DEBUG_F("mods", "texture filter mark: %d line(s)", lines);
        return;
    }
    OPL_WARN_F("mods", "%s cannot be written: a texture filter that stops the graphics card would do so at every start", s_path);
    s_path[0] = '\0';
}

/** @brief Take a file's filters for held, all of them or, without memory, none.
 *
 * @param ended Whether its game has ended. The new filters of a game that runs
 *              have stopped nothing, and the lines of those it holds are its own to remove.
 * @return Whether there is such a file, -1 for one that found no memory. */
static int file_read(const char* path, int ended) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    char line[128], word[8], key[65];
    int lines = 0;
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) lines++;
    if (!lines_room(&s_held, lines)) {
        fclose(f);
        return -1;
    }
    rewind(f);
    while (lines-- > 0 && fgets(line, sizeof line, f))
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

/** @brief Have no file any more. */
static void game_leave(void) OP_REQUIRES_CAP(s_file_lock) {
    s_path[0] = '\0';
    if (s_game_locked) openpete_paths_unlock(s_game);
    s_game_locked = 0;
}

/** @brief Read the marks of all games, and take the first place whose game has ended, or that never had one, as this game's.
 *
 * What other games that have ended left behind moves into its file. The system
 * lets a game's lock go however the game ends, so none is ever stale; where a
 * lock cannot be had at all the game counts as the only one. A file that finds
 * no memory stays as it is, and the run then sets no mark. */
static void games_read(const char* path) OP_REQUIRES_CAP(s_file_lock) OP_REQUIRES_CAP(s_mark_lock) {
    char file[PATH_CAP], lock[PATH_CAP];
    intptr_t game[GAMES_MAX];
    int rc[GAMES_MAX], moves = 0, whole = 1;   /* rc: of taking the lock; -1 also for a place with nothing to move */
    for (int i = 0; i < GAMES_MAX; i++) {
        rc[i] = -1;
        game_paths(path, i, file, lock);
        if (s_path[0] && !file_read(file, 0)) continue;
        rc[i] = openpete_paths_lock(lock, &game[i]);
        whole &= file_read(file, rc[i] != -1) >= 0;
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
    if (!whole) game_leave();
    else if (moves) file_write(text_make());
    for (int i = 0; i < GAMES_MAX; i++) {
        game_paths(path, i, file, lock);
        if (rc[i] != -1 && s_path[0]) remove(file);
        if (rc[i] == 0) openpete_paths_unlock(game[i]);
    }
}

/** @brief Have no table. */
static void tables_clear(void) {
    for (int k = 0; k < TABLES; k++) atomic_store(&s_table[k], 0u);
    atomic_store(&s_wanted, UINT32_MAX);
    atomic_store(&s_wanted_ticks, UINT32_MAX);
}

void openpete_mod_filter_mark_boot(const char* path) {
    if (!s_mark_mx) s_mark_mx = SDL_CreateMutex();
    if (!s_file_mx) s_file_mx = SDL_CreateMutex();
    file_lock();
    mark_lock();
    tables_clear();
    atomic_store(&s_lost, 0);
    s_held.n = s_tried.n = s_new.n = s_drawn.n = 0;
    s_has[SHOWN].n = s_has[ASKED].n = 0;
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

int openpete_mod_filter_mark_tried(const char* id) {
    mark_lock();
    const int tried = find(&s_tried, id) != NULL;
    mark_unlock();
    return tried;
}

int openpete_mod_filter_mark_pair_holds(const char* pair, const char* id) {
    mark_lock();
    const int held = find(&s_held, pair) != NULL && find(&s_tried, id) == NULL;
    mark_unlock();
    return held;
}

int openpete_texture_filter_try(int go) {
    char choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    if (!openpete_texture_filter_held()) return 0;
    openpete_texture_filter_chosen(choice, sizeof choice);
    const char* id = go ? openpete_mod_filter_choice_id(choice) : NULL;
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

/** @brief Add presents and ticks to what something has had. */
static void add(drawn_t* had, drawn_t more) {
    had->presents += more.presents;
    had->ticks += more.ticks;
}

/** @brief Return the presents and the ticks that are still wanting until something counts as drawn, none of either when it does. */
static drawn_t left_of(drawn_t had) {
    return (drawn_t){ had.presents < OPENPETE_MOD_FILTER_MARK_PRESENTS ? OPENPETE_MOD_FILTER_MARK_PRESENTS - had.presents : 0u,
                      had.ticks < OPENPETE_MOD_FILTER_MARK_TICKS ? OPENPETE_MOD_FILTER_MARK_TICKS - had.ticks : 0u };
}

/** @brief Return whether something has had both the presents and the ticks after which it counts as drawn. */
static int enough(drawn_t had) {
    const drawn_t left = left_of(had);
    return !left.presents && !left.ticks;
}

/** @brief Give the presents of the table in the picture, and the ticks since the last call, to its filters and to the pairs that are in it. */
static void credit(void) OP_REQUIRES_CAP(s_mark_lock) {
    const drawn_t more = { (uint32_t)atomic_fetch_and(&s_table[SHOWN], ~(uint64_t)UINT32_MAX), atomic_exchange(&s_ticks, 0u) };
    add(&s_shown, more);
    for (int i = 0; i < s_new.n; i++) {
        entry_t* const e = &s_new.v[i];
        if ((e->in & 1u << SHOWN) && (!e->of[0] || e->up)) add(&e->had, more);
    }
}

/** @brief Take in what was presented: the table asked for is in the picture from its first present on. */
static void take_picture(void) OP_REQUIRES_CAP(s_mark_lock) {
    credit();
    if (!waiting(ASKED)) return;
    for (int i = 0; i < s_new.n; i++) {
        s_new.v[i].in >>= ASKED;
        s_new.v[i].up &= s_new.v[i].in != 0;
    }
    s_has[SHOWN] = s_has[ASKED];
    s_shown = (drawn_t){ 0 };
    /* A present between the two is lost to both, and none counts twice. */
    atomic_store(&s_table[SHOWN], atomic_exchange(&s_table[ASKED], 0u));
    credit();
}

/** @brief Return the tables that have a filter, a bit each. */
static unsigned tables_with(const char* filter) OP_REQUIRES_CAP(s_mark_lock) {
    unsigned in = 0;
    for (int k = 0; k < TABLES; k++)
        for (int i = 0; i < s_has[k].n; i++)
            if (strcmp(s_has[k].key[i], filter) == 0) in |= 1u << k;
    return in;
}

/** @brief Take in what was presented, and take out what is new no longer: a filter or pair with enough presents and ticks.
 *
 * @return Whether there is such a one, whose line goes. */
static int take_presents(void) OP_REQUIRES_CAP(s_mark_lock) {
    int done = 0;
    take_picture();
    for (int i = s_new.n - 1; i >= 0; i--) {
        entry_t* const e = &s_new.v[i];
        if (!enough(e->had)) continue;
        (void)put(&s_drawn, e->key);   /* without memory for it, it is new again when it is asked for again */
        drop(&s_held, find(&s_held, e->key));
        drop(&s_new, e);
        done = 1;
    }
    return done;
}

/** @brief Take a table as the one asked for, in place of the one asked for before it; there is room for its filters. */
static void take_table(const openpete_texture_filter_table_t* t) OP_REQUIRES_CAP(s_mark_lock) {
    for (int i = 0; i < s_new.n; i++) s_new.v[i].in &= 1u << SHOWN;
    s_has[ASKED].n = t->filters;
    for (int i = 0; i < t->filters; i++) snprintf(s_has[ASKED].key[i], sizeof s_has[ASKED].key[i], "%s", t->filter[i]->key);
    for (int i = 0; i < s_new.n; i++)
        if (s_new.v[i].of[0]) s_new.v[i].in |= tables_with(s_new.v[i].of) & 1u << ASKED;
    for (int i = 0; i < t->filters; i++) {
        entry_t* const e = find(&s_drawn, t->filter[i]->key) ? NULL : put(&s_new, t->filter[i]->key);
        if (e) e->in |= 1u << ASKED;
    }
    atomic_store(&s_table[ASKED], (uint64_t)t->serial << 32);
}

/** @brief Return whether a new filter or pair belongs in the file: those of the two tables, and one that was left for the TIMES_MAXth time a while longer. */
static int belongs(const entry_t* e) OP_REQUIRES_CAP(s_mark_lock) {
    return e->in || (e->written && e->times >= TIMES_MAX && !enough(s_shown));
}

/** @brief Settle after how many presents and ticks to look again: the fewest of each that something new still wants, none when a line comes or goes already. */
static void look_again(void) OP_REQUIRES_CAP(s_mark_lock) {
    drawn_t wanted = { UINT32_MAX, UINT32_MAX };
    for (int i = 0; i < s_new.n; i++) {
        const entry_t* const e = &s_new.v[i];
        const int waits = e->in ? !(e->in & 1u << SHOWN) || (e->of[0] && !e->up) : !e->written;
        const int moves = belongs(e) != e->written;
        const drawn_t left = moves ? (drawn_t){ 0 } : left_of(e->in ? e->had : s_shown);
        if (waits && !moves) continue;
        if (left.presents < wanted.presents) wanted.presents = left.presents;
        if (left.ticks < wanted.ticks) wanted.ticks = left.ticks;
    }
    atomic_store(&s_wanted, wanted.presents);
    atomic_store(&s_wanted_ticks, wanted.ticks);
}

/** @brief Settle which new filters and pairs belong in the file, and when to look again.
 *
 * @return Whether a line comes or goes. */
static int sort_lines(void) OP_REQUIRES_CAP(s_mark_lock) {
    int change = 0;
    for (int i = 0; i < s_new.n; i++) {
        entry_t* const e = &s_new.v[i];
        const int in = belongs(e);
        e->times += in && !e->written;
        change |= in != e->written;
        e->written = in;
    }
    look_again();
    return change;
}

/** @brief Bring the lists and the file up to date.
 *
 * @param asked A table that is asked for now, or NULL.
 * @return 1, or 0 when there is no memory for the lines of that table, which is then not taken. */
static int update(const openpete_texture_filter_table_t* asked) OP_REQUIRES_CAP(s_file_lock) {
    mark_lock();
    int change = take_presents();
    const int room = !asked || lines_room(&s_new, asked->filters);
    if (asked && room) take_table(asked);
    change |= sort_lines();
    const size_t bytes = change ? text_make() : 0;
    mark_unlock();
    if (change) file_write(bytes);
    return room;
}

int openpete_texture_filter_drawing(const openpete_texture_filter_table_t* t) {
    if (atomic_load(&s_lost)) return 1;   /* the file says what was drawn then */
    file_lock();
    int known = 0;
    for (int k = 0; k < TABLES; k++) known |= atomic_load(&s_table[k]) >> 32 == t->serial;
    const int marked = known || update(t);
    file_unlock();
    return marked;
}

int openpete_mod_filter_mark_pair(const char* filter, const char* pair) {
    if (atomic_load(&s_lost)) return 1;
    file_lock();
    mark_lock();
    const int harmless = find(&s_drawn, pair) != NULL;
    entry_t* const e = !harmless && lines_room(&s_new, 1) ? put(&s_new, pair) : NULL;
    if (e) {
        snprintf(e->of, sizeof e->of, "%s", filter);
        e->in = tables_with(filter);
    }
    const int change = e && sort_lines();
    const size_t bytes = change ? text_make() : 0;
    mark_unlock();
    if (change) file_write(bytes);
    file_unlock();
    return harmless || e;
}

int openpete_mod_filter_mark_again(const char* filter) {
    if (atomic_load(&s_lost)) return 1;
    file_lock();
    mark_lock();
    int change = take_presents();
    const unsigned in = tables_with(filter);
    const int never = !in && !find(&s_new, filter) && !find(&s_drawn, filter);
    entry_t* const e = in && lines_room(&s_new, 1) ? put(&s_new, filter) : NULL;
    if (e) {
        e->in = in;
        e->had = (drawn_t){ 0 };
        drop(&s_drawn, find(&s_drawn, filter));
    }
    change |= sort_lines();
    const size_t bytes = change ? text_make() : 0;
    mark_unlock();
    if (change) file_write(bytes);
    file_unlock();
    return e || never;
}

void openpete_mod_filter_mark_pair_shown(const char* pair) {
    mark_lock();
    entry_t* const e = find(&s_new, pair);
    if (e && !e->up) {
        take_picture();
        e->up = e->in != 0;
        look_again();
    }
    mark_unlock();
}

void openpete_texture_filter_presented(uint32_t serial) {
    for (int k = 0; serial && k < TABLES; k++) {
        uint64_t v = atomic_load_explicit(&s_table[k], memory_order_relaxed);
        while (v >> 32 == serial && (uint32_t)v < 2 * OPENPETE_MOD_FILTER_MARK_PRESENTS && !atomic_compare_exchange_weak(&s_table[k], &v, v + 1u)) { }
    }
}

void openpete_texture_filter_device_lost(void) { atomic_store(&s_lost, 1); }

void openpete_mod_filter_mark_ticked(void) { atomic_fetch_add(&s_ticks, 1u); }

void openpete_mod_filter_mark_tick(void) OP_NO_THREAD_SAFETY_ANALYSIS {
    if (atomic_load(&s_lost)) return;
    if (!waiting(ASKED) && (waiting(SHOWN) < atomic_load(&s_wanted) || atomic_load(&s_ticks) < atomic_load(&s_wanted_ticks))) return;
    if (!SDL_TryLockMutex(s_file_mx)) return;   /* it is being written: the next boundary sees to it */
    (void)update(NULL);
    SDL_UnlockMutex(s_file_mx);
}

void openpete_texture_filter_end(void) {
    int left = 0;
    if (!s_file_mx) return;   /* the loader never came to its files */
    file_lock();
    mark_lock();
    const int lost = atomic_load(&s_lost);
    for (int i = 0; i < s_new.n; i++) left |= s_new.v[i].written;
    const int change = left && !lost;
    if (!lost) s_new.n = 0;
    const size_t bytes = text_make();
    tables_clear();
    mark_unlock();
    if (left && lost) OPL_WARN_F("mods", "%s", "the graphics device was lost while a texture filter was new: the next start draws without it");
    if (change) file_write(bytes);
    game_leave();
    file_unlock();
}
