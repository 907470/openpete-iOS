/* mod_filter_numbers.c - the numbers in force of the mods' texture filters
 * (see mod_filter_numbers.h). */

#include "mod_filter_numbers.h"

#include "mod_filter_edit.h"
#include "mod_filter_mark.h"
#include "openpete_log.h"
#include "openpete_texture_filter.h"
#include "openpete_thread_roles.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert((int)OPENPETE_MOD_FILTER_PARAMS_MAX == (int)OPENPETE_TEXTURE_FILTER_NUMBERS, "every number of a filter has a word");

enum { SAVED, HELD, LET_GO };

/* One filter's. */
typedef struct {
    uint64_t own;
    char     key[65];
    int      loops;     /* it has a loop, which another number may make longer */
    int      waits;     /* asked is not in word until the mark is set */
    int      told;      /* the numbers read last are in the log */
    char     owner[64];
    int      current;   /* declared since its mod was loaded last */
    int      params;
    openpete_mod_filter_param_t param[OPENPETE_MOD_FILTER_PARAMS_MAX];
    double   asked[OPENPETE_MOD_FILTER_PARAMS_MAX];   /* what the settings have */
    uint32_t word[OPENPETE_MOD_FILTER_PARAMS_MAX];    /* what the filter draws with, as the shader reads it: a load that changes a range does not change it */
    uint8_t  held[OPENPETE_MOD_FILTER_PARAMS_MAX];    /* HELD while config.toml has another value, LET_GO when it is to get this one */
} numbers_t;

static const op_lock_cap_t s_numbers_lock;
static atomic_int          s_numbers_busy;
static numbers_t*          s_rows OP_GUARDED_BY_CAP(s_numbers_lock);
static int                 s_rows_n OP_GUARDED_BY_CAP(s_numbers_lock);
static atomic_int          s_waiting;       /* thread-roles: raised on any thread, taken by the sim thread */
static atomic_int          s_let_go;        /* thread-roles: raised on any thread, taken by the sim thread */
static _Atomic uint32_t    s_changes = 1;   /* thread-roles: raised on any thread, read on any */

/** @brief Lock the rows, spinning over the other side's copy of a few of them. */
static void numbers_lock(void) OP_ACQUIRE_CAP(s_numbers_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_numbers_busy, 1, memory_order_acquire)) { }
}

/** @brief Unlock the rows. */
static void numbers_unlock(void) OP_RELEASE_CAP(s_numbers_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_numbers_busy, 0, memory_order_release);
}

/** @brief Return a value as a filter can have it: inside the range, a whole number for an int, and the default for no number. */
static double value_kept(const openpete_mod_filter_param_t* p, double value) {
    double v = value != value ? p->def : value;
    if (p->type == 'b') return v != 0.0;
    v = v < p->min ? p->min : v > p->max ? p->max : v;
    return p->type == 'i' ? (double)(int64_t)v : (double)(float)v;
}

/** @brief Let a filter draw with one of the numbers that its settings have. */
static void word_give(numbers_t* r, int k) {
    const uint32_t word = openpete_mod_filter_param_word(&r->param[k], r->asked[k]);
    r->told &= word == r->word[k];
    r->word[k] = word;
}

/** @brief Put a row in place of the filter's, whose numbers stay until the mark is set where they have to wait for it, or behind the others.
 *
 * @return 0, or -1 without memory. */
static int row_put(numbers_t* fresh) OP_REQUIRES_CAP(s_numbers_lock) {
    int i = 0;
    while (i < s_rows_n && s_rows[i].own != fresh->own) i++;
    if (i == s_rows_n) {
        numbers_t* const more = (numbers_t*)realloc(s_rows, (size_t)(s_rows_n + 1) * sizeof *s_rows);
        if (!more) return -1;
        s_rows = more;
        s_rows_n++;
    }
    else if (fresh->loops && memcmp(s_rows[i].word, fresh->word, sizeof fresh->word) != 0) {
        memcpy(fresh->word, s_rows[i].word, sizeof fresh->word);
        fresh->waits = 1;
        atomic_store(&s_waiting, 1);
    }
    s_rows[i] = *fresh;
    return 0;
}

/** @brief Find the value of a setting that is not in config.toml yet, from a drag that the load falls into.
 *
 * The rows of the loads before give it up, so that none of them brings it back later.
 * @param owner The mod's id.
 * @param key The key of the [[config]] row.
 * @param value Receives the value.
 * @return HELD or LET_GO, or SAVED with @p value untouched. */
static uint8_t held_take(const char* owner, const char* key, double* value) OP_REQUIRES_CAP(s_numbers_lock) {
    uint8_t held = SAVED;
    for (int i = 0; i < s_rows_n; i++) {
        numbers_t* const r = &s_rows[i];
        for (int k = 0; strcmp(r->owner, owner) == 0 && k < r->params; k++) {
            if (!r->held[k] || strcmp(r->param[k].key, key) != 0) continue;
            held = r->held[k];
            *value = r->asked[k];
            if (!r->current) r->held[k] = SAVED;
        }
    }
    return held;
}

/** @brief Return whether a filter's text has a loop; one that cannot be read for want of memory counts as having one. */
static int has_loop(const openpete_filter_t* f) {
    int loops = 0;
    char* const marked = openpete_mod_filter_edit_marks(f->text, &loops);
    free(marked);
    return !marked || loops > 0;
}

void openpete_mod_filter_numbers_declare(const openpete_filter_t* f, const openpete_mod_filter_t* row, openpete_mod_filter_value_fn value, void* ud) {
    numbers_t fresh = { .own = openpete_filter_own(f), .current = 1, .params = row->params };
    if (!row->params) return;
    fresh.loops = has_loop(f);
    snprintf(fresh.key, sizeof fresh.key, "%s", f->key);
    snprintf(fresh.owner, sizeof fresh.owner, "%s", row->owner);
    memcpy(fresh.param, row->param, sizeof fresh.param);
    for (int k = 0; k < row->params; k++) {
        const double is = value ? value(ud, &row->param[k]) : row->param[k].def;
        fresh.asked[k] = value_kept(&row->param[k], is);
        if (is != fresh.asked[k] && (double)(float)is != fresh.asked[k])
            OPL_WARN_F("mods", "%s: the setting %s has no value that its texture filter can take: %g is taken for it", row->owner, row->param[k].key, fresh.asked[k]);
    }
    numbers_lock();
    for (int k = 0; k < row->params; k++) {
        double held = 0.0;
        fresh.held[k] = held_take(row->owner, row->param[k].key, &held);
        if (fresh.held[k]) fresh.asked[k] = value_kept(&row->param[k], held);
        word_give(&fresh, k);
    }
    const int rc = row_put(&fresh);
    numbers_unlock();
    if (rc != 0) OPL_ERROR_F("mods", "%s: no memory for the numbers of its texture filter, which draws with zeros", row->owner);
    atomic_fetch_add(&s_changes, 1u);
}

void openpete_mod_filter_numbers_retire(const char* mod_id) {
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++)
        if (strcmp(s_rows[i].owner, mod_id) == 0) s_rows[i].current = 0;
    numbers_unlock();
}

int openpete_mod_filter_numbers_set(const char* mod_id, const char* key, double value) {
    int found = 0, moved = 0, waits = 0;
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++) {
        numbers_t* const r = &s_rows[i];
        for (int k = 0; strcmp(r->owner, mod_id) == 0 && k < r->params; k++) {
            if (strcmp(r->param[k].key, key) != 0) continue;
            const double v = value_kept(&r->param[k], value);
            if (v != r->asked[k] && r->loops) r->waits = waits = 1;
            else moved |= v != r->asked[k];
            if (v != r->asked[k]) r->held[k] = HELD;
            r->asked[k] = v;
            if (!r->waits) word_give(r, k);
            found += r->current;
        }
    }
    numbers_unlock();
    if (waits) atomic_store(&s_waiting, 1);
    if (moved) atomic_fetch_add(&s_changes, 1u);
    return found;
}

void openpete_mod_filter_numbers_let_go(const char* mod_id, const char* key) {
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++)
        for (int k = 0; strcmp(s_rows[i].owner, mod_id) == 0 && k < s_rows[i].params; k++)
            if (s_rows[i].held[k] && strcmp(s_rows[i].param[k].key, key) == 0) s_rows[i].held[k] = LET_GO;
    numbers_unlock();
    atomic_store(&s_let_go, 1);
}

void openpete_mod_filter_numbers_let_go_all(void) {
    int any = 0;
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++)
        for (int k = 0; k < s_rows[i].params; k++) {
            if (s_rows[i].held[k] == SAVED) continue;
            s_rows[i].held[k] = LET_GO;
            any = 1;
        }
    numbers_unlock();
    if (any) atomic_store(&s_let_go, 1);
}

void openpete_mod_filter_numbers_unsaved(const char* mod_id, const char* key) {
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++)
        for (int k = 0; s_rows[i].current && strcmp(s_rows[i].owner, mod_id) == 0 && k < s_rows[i].params; k++)
            if (s_rows[i].held[k] == SAVED && strcmp(s_rows[i].param[k].key, key) == 0) s_rows[i].held[k] = HELD;
    numbers_unlock();
}

int openpete_mod_filter_numbers_any_let_go(void) { return atomic_exchange(&s_let_go, 0); }

int openpete_mod_filter_numbers_take(const char* mod_id, const char* key, int all, double* out) {
    int found = 0;
    numbers_lock();
    for (int i = 0; i < s_rows_n; i++) {
        numbers_t* const r = &s_rows[i];
        for (int k = 0; r->current && strcmp(r->owner, mod_id) == 0 && k < r->params; k++) {
            if (r->held[k] < (all ? HELD : LET_GO) || strcmp(r->param[k].key, key) != 0) continue;
            r->held[k] = SAVED;
            *out = r->asked[k];
            found = 1;
        }
    }
    /* A filter of a load before was set as well: it has nothing to save any more. */
    for (int i = 0; found && i < s_rows_n; i++)
        for (int k = 0; !s_rows[i].current && strcmp(s_rows[i].owner, mod_id) == 0 && k < s_rows[i].params; k++)
            if (strcmp(s_rows[i].param[k].key, key) == 0) s_rows[i].held[k] = SAVED;
    numbers_unlock();
    return found;
}

/** @brief Find a row whose numbers wait.
 *
 * @param from Where to begin.
 * @param key Receives its filter's key.
 * @return Its place, or -1. */
static int waiting_from(int from, char key[65]) {
    int i = from;
    numbers_lock();
    while (i < s_rows_n && !s_rows[i].waits) i++;
    if (i < s_rows_n) snprintf(key, 65, "%s", s_rows[i].key);
    else i = -1;
    numbers_unlock();
    return i;
}

void openpete_mod_filter_numbers_settle(void) {
    char key[65];
    if (!atomic_exchange(&s_waiting, 0)) return;
    for (int i = waiting_from(0, key); i >= 0; i = waiting_from(i + 1, key)) {
        if (!openpete_mod_filter_mark_again(key)) {   /* it has left the tables, or no memory: the next boundary asks again */
            atomic_store(&s_waiting, 1);
            continue;
        }
        numbers_lock();   /* a value set since then has its mark too */
        for (int k = 0; k < s_rows[i].params; k++) word_give(&s_rows[i], k);
        s_rows[i].waits = 0;
        numbers_unlock();
        atomic_fetch_add(&s_changes, 1u);
    }
}

int openpete_mod_filter_numbers_get(const char* mod_id, const char* key, double* out) {
    int found = 0;
    numbers_lock();
    for (int i = 0; i < s_rows_n && !found; i++)
        for (int k = 0; s_rows[i].current && strcmp(s_rows[i].owner, mod_id) == 0 && k < s_rows[i].params && !found; k++) {
            if (strcmp(s_rows[i].param[k].key, key) != 0) continue;
            *out = s_rows[i].asked[k];
            found = 1;
        }
    numbers_unlock();
    return found;
}

uint32_t openpete_texture_filter_numbers_changes(void) { return atomic_load(&s_changes); }

int openpete_texture_filter_numbers(uint64_t own, uint32_t word[OPENPETE_TEXTURE_FILTER_NUMBERS]) {
    int found = 0, tell = 0;
    memset(word, 0, OPENPETE_TEXTURE_FILTER_NUMBERS * sizeof *word);
    numbers_lock();
    for (int i = 0; i < s_rows_n && !found; i++) {
        if (s_rows[i].own != own) continue;
        memcpy(word, s_rows[i].word, sizeof s_rows[i].word);
        tell = !s_rows[i].told;
        s_rows[i].told = found = 1;
    }
    numbers_unlock();
    if (tell) OPL_DEBUG_F("mods", "texture filter %016llx draws with the numbers %08x %08x %08x %08x %08x %08x %08x %08x", (unsigned long long)own,
                          word[0], word[1], word[2], word[3], word[4], word[5], word[6], word[7]);
    return found;
}
