/* mod_filter_state.c - the texture filters of the loaded mods and the table
 * in force (mod_filter_state.h).
 *
 * One lock guards the table and every mod's part: the loader writes the
 * parts on the sim thread, a mod's C code may write its values from any
 * thread, and the renderer copies the table from its own. The touch count
 * (openpete_texture_filter_touch) is raised by whatever can change a table;
 * a sync that finds it unmoved does nothing. */

#include "mod_filter_state.h"

#include "mod_filter_builtin.h"
#include "mod_filter_mark.h"
#include "mod_filter_numbers.h"
#include "mod_filter_result.h"
#include "mod_filter_store.h"
#include "mod_glsl.h"
#include "mod_shader_stamp.h"
#include "openpete_log.h"
#include "openpete_mods.h"
#include "openpete_native_render.h"
#include "openpete_thread_roles.h"
#include "../../third_party/tomlc99/toml.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct openpete_mod_filter_set {
    openpete_mod_filters_t manifest;
    const openpete_filter_t** filter;           /* one for each of the manifest's, once armed */
    int refused;                                /* a file of theirs was refused               */
};

static const op_lock_cap_t s_lock;
static atomic_int          s_busy;
static openpete_texture_filter_table_t s_table OP_GUARDED_BY_CAP(s_lock);
static openpete_mod_filter_state_t     s_state OP_GUARDED_BY_CAP(s_lock);   /* how the choice stands, by the last sync */
static uint32_t            s_loads OP_GUARDED_BY_CAP(s_lock);
static uint32_t            s_swept OP_GUARDED_BY_CAP(s_lock);   /* s_loads at the last sweep_due */

/* Filters that the graphics driver refused in this run, by key, and the choice
 * that ran out of memory: its text and the count of choices made then. */
typedef struct { char key[65]; } refused_t;
static refused_t*          s_refused OP_GUARDED_BY_CAP(s_lock);
static int                 s_refusals OP_GUARDED_BY_CAP(s_lock);
static unsigned            s_starved OP_GUARDED_BY_CAP(s_lock);   /* s_chosen then, 0 for never */
static unsigned            s_chosen OP_GUARDED_BY_CAP(s_lock);    /* openpete_texture_filter_choices() ahead of making the table in force */

/* Materials that a filter is held from (openpete_texture_filter_pair_held). */
typedef struct { char filter[65], owner[64]; } pair_t;
static pair_t*             s_pairs OP_GUARDED_BY_CAP(s_lock);
static int                 s_pairs_n OP_GUARDED_BY_CAP(s_lock);

/* A mod in the mods folder. */
typedef struct { char id[64]; openpete_mod_filter_found_t what; } scanned_t;
static scanned_t*          s_scanned OP_GUARDED_BY_CAP(s_lock);
static int                 s_scans OP_GUARDED_BY_CAP(s_lock);

/** @brief Lock the state, spinning over the other side's copy of a table. */
static void lock(void) OP_ACQUIRE_CAP(s_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_busy, 1, memory_order_acquire)) { }
}

/** @brief Unlock the state. */
static void unlock(void) OP_RELEASE_CAP(s_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_busy, 0, memory_order_release);
}

/* ------------------------------------------------------------------ */
/* the loader's steps                                                  */

/** @brief Free a set; its filters stay with the store. */
static void set_free(openpete_mod_filter_set_t* s) {
    if (!s) return;
    openpete_mod_filters_free(&s->manifest);
    free(s->filter);
    free(s);
}

/** @brief Put a set in place of a mod's, which is freed, and leave the mod unarmed. */
static void set_put(openpete_mod_filter_own_t* own, openpete_mod_filter_set_t* s) {
    lock();
    openpete_mod_filter_set_t* old = own->set;
    own->set = s;
    own->armed = 0;
    unlock();
    set_free(old);
    openpete_texture_filter_touch();
}

void openpete_mods_filters_free(openpete_mod_filter_own_t* own) {
    if (own->set) set_put(own, NULL);
}

/** @brief Warn when a manifest with filters asks for an engine that may not know them: that one would load the mod and leave them out without a word. */
static void warn_api(const struct toml_table_t* root, const char* path) {
    const toml_table_t* mod = toml_table_in(root, "mod");
    const toml_datum_t api = mod ? toml_int_in(mod, "api") : (toml_datum_t){ 0 };
    if (!api.ok || api.u.i < OPENPETE_MOD_FILTER_API)
        OPL_WARN_F("mods", "%s: texture filters came with api %d: write api = %d, or an older engine loads the mod without them and does not say so", path, OPENPETE_MOD_FILTER_API, OPENPETE_MOD_FILTER_API);
}

void openpete_mods_filters_read(openpete_mod_filter_own_t* own, const struct toml_table_t* root, const char* name,
                                const char* id, const char* path) {
    openpete_mod_filter_set_t* s = (openpete_mod_filter_set_t*)calloc(1, sizeof *s);
    const int rc = s ? openpete_mod_filters_read(root, name, id, &s->manifest) : 0;
    own->refused = rc < 0;
    if (rc && path) warn_api(root, path);
    if (rc < 0 && path) OPL_ERROR_F("mods", "%s: %s - %s is no choice of the TEX FILTER row", path, s->manifest.why, id);
    if (rc > 0) s->filter = (const openpete_filter_t**)calloc((size_t)s->manifest.n + 1u, sizeof *s->filter);   // NOLINT(bugprone-sizeof-expression): an array of pointers
    if (rc <= 0 || !s->filter) {
        set_free(s);
        s = NULL;
    }
    if (s || own->set) set_put(own, s);
}

int openpete_mods_filters_count(const openpete_mod_filter_own_t* own) { return own->set ? own->set->manifest.n : 0; }

openpete_mod_filter_t openpete_mods_filters_row(const openpete_mod_filter_own_t* own, int i) { return own->set->manifest.filter[i]; }

/** @brief Add the refusal of a filter's file to the mod's shader log, or remove the log of an earlier load.
 *
 * Several blocks may name one file, so the logs of all go before the first
 * file is checked.
 * @param line The refusal's line of the file, 0 for the file as a whole.
 * @param why The refusal, NULL to remove the log. */
static void shader_log(const char* dir, const char* shader, int line, const char* why) {
    char path[2048];
    openpete_mods_shader_cache_path(dir, shader, ".log", path, sizeof path);
    if (!why) {
        remove(path);
        return;
    }
    FILE* f = fopen(path, "ab");
    if (!f) return;
    if (line) fprintf(f, "%s:%d: %s\n", shader, line, why);
    else fprintf(f, "%s: %s\n", shader, why);
    fclose(f);
}

/** @brief Log what an accepted file says that its author may not have meant.
 *
 * @param path The file.
 * @param row The filter's block. */
static void log_notes(const char* path, const openpete_mod_filter_t* row, const openpete_mod_filter_notes_t* n) {
    if (n->counted)
        OPL_INFO_F("mods", "%s:%d: nothing in the file shows that this loop ends, so the engine cuts it after %d turns at most and draws the pixel as nearest%s",
                   path, n->counted_line, n->counted_turns, n->counted > 1 ? "; its other loops of that kind get as many or more" : "");
    if (n->past_line)
        OPL_INFO_F("mods", "%s:%d: place %d of an array that has %d: when no condition keeps this line from it, the engine takes place %d instead",
                   path, n->past_line, n->past_index, n->past_size, n->past_size - 1);
    if (n->bare_line)
        OPL_INFO_F("mods", "%s:%d: this function can end without a return: its value is then any, and another one on another graphics card", path, n->bare_line);
    if (n->idle && n->idle <= row->params)
        OPL_WARN_F("mods", "%s: nothing reads %s, which params of the filter \"%s\" gives it: its setting changes nothing", path, row->param[n->idle - 1].name, row->name);
}

/** @brief Check one filter's file and log a refusal, or what there is to say of an accepted one.
 *
 * @return The filter, or NULL when it is refused. */
static const openpete_filter_t* arm_one(const openpete_mod_filter_t* row, const char* id, const openpete_mod_files_t* files) {
    char at[16] = "", path[2048];
    openpete_mod_filter_report_t r;
    const unsigned before = openpete_mod_filter_checks();
    const openpete_filter_t* f = openpete_mod_filter_load(files, row, &r);
    openpete_mods_shader_count_runs(openpete_mod_filter_checks() - before, 0);
    (void)openpete_mod_files_find(files, row->shader, path, sizeof path);
    if (f) {
        log_notes(path, row, &r.notes);
        OPL_DEBUG_F("mods", "%s: texture filter \"%s\" has the key %s", id, row->name, f->key);
        return f;
    }
    shader_log(files->dir, row->shader, r.line, r.why);
    if (r.line) snprintf(at, sizeof at, ":%d", r.line);
    OPL_ERROR_F("mods", "%s%s: %s - %s draws hard squares and shows SHADER ERROR in the TEX FILTER row", path, at, r.why, id);
    return NULL;
}

void openpete_mods_filters_numbers(const openpete_mod_filter_own_t* own, openpete_mod_filter_value_fn value, void* ud) {
    const openpete_mod_filter_set_t* const s = own->set;
    for (int i = 0; s && i < s->manifest.n; i++)
        if (s->filter[i]) openpete_mod_filter_numbers_declare(s->filter[i], &s->manifest.filter[i], value, ud);
}

void openpete_mods_filters_arm(openpete_mod_filter_own_t* own, const char* id, const openpete_mod_files_t* at,
                               openpete_mod_filter_value_fn value, void* ud) {
    openpete_mod_filter_set_t* s = own->set;
    const char* const dir = at->dir;
    int refused = 0;
    for (int i = 0; s && i < s->manifest.n; i++) shader_log(dir, s->manifest.filter[i].shader, 0, NULL);
    for (int i = 0; s && i < s->manifest.n; i++) {
        const openpete_filter_t* f = arm_one(&s->manifest.filter[i], id, at);
        refused |= !f;
        lock();
        s->filter[i] = f;
        unlock();
    }
    openpete_mod_filter_numbers_retire(id);
    openpete_mods_filters_numbers(own, value, ud);
    if (s) {
        openpete_mod_filter_result_sweep(dir, &s->manifest);
        OPL_DEBUG_F("mods", "%s: texture filter files so far: %u checked, %u remembered; %u text(s) given to glslang", id,
                    openpete_mod_filter_checks(), openpete_mod_filter_remembered(), openpete_mod_glsl_texts());
    }
    lock();
    openpete_mod_filter_choice_clear(&own->code);
    if (s) s->refused = refused;
    memset(own->told, 0, sizeof own->told);
    own->load = ++s_loads;
    own->armed = 1;
    unlock();
    openpete_texture_filter_touch();
}

void openpete_mods_filters_strip(openpete_mod_filter_own_t* own) {
    lock();
    own->armed = 0;
    openpete_mod_filter_choice_clear(&own->code);
    unlock();
    openpete_texture_filter_touch();
}

/* ------------------------------------------------------------------ */
/* a mod's C code                                                      */

/** @brief Put a value of a mod's C code in place.
 *
 * @param why Receives the refusal.
 * @param cap Its size.
 * @return 1 when the value is another one than before, 0 when it is the same, -1 when it is refused. */
static int code_put(openpete_mod_filter_own_t* own, int channel, const char* name, char* why, size_t cap) OP_REQUIRES_CAP(s_lock) {
    const openpete_mod_filter_set_t* s = own->armed ? own->set : NULL;
    const int value = !name ? OPENPETE_MOD_FILTER_UNSET : s ? openpete_mod_filter_find(&s->manifest, name) : OPENPETE_MOD_FILTER_UNSET;
    if (!s) snprintf(why, cap, "the mod's manifest has no [texture_filter] that was taken");
    else if (!openpete_mod_filter_takes(channel)) snprintf(why, cap, "channel %d takes no filter", channel);
    else if (name && value == OPENPETE_MOD_FILTER_UNSET) snprintf(why, cap, "no [[filter]] has the name \"%.60s\"", name);
    if (why[0]) return -1;
    int* place = channel < 0 ? &own->code.any : &own->code.channel[channel];
    if (*place == value) return 0;
    *place = value;
    return 1;
}

/** @brief Note a refusal as logged.
 *
 * @return 1 when it is to be logged now: it was not before, and there is room to remember it. */
static int tell(openpete_mod_filter_own_t* own, const char* why) OP_REQUIRES_CAP(s_lock) {
    uint32_t hash = 2166136261u;
    for (const char* c = why; *c; c++) hash = (hash ^ (uint8_t)*c) * 16777619u;
    hash |= 1u;
    for (size_t i = 0; i < sizeof own->told / sizeof *own->told; i++) {
        if (own->told[i] == hash) return 0;
        if (own->told[i]) continue;
        own->told[i] = hash;
        return 1;
    }
    return 0;
}

int openpete_mods_filters_set(openpete_mod_filter_own_t* own, const char* tag, int gate, int channel, const char* name) {
    char why[160] = "";
    int rc = 0;
    if (gate == 0) return 0;
    if (gate < 0) snprintf(why, sizeof why, "not in a shutdown hook or a save-record callback");
    lock();
    rc = gate < 0 ? -1 : code_put(own, channel, name, why, sizeof why);
    const int news = rc < 0 && tell(own, why);
    unlock();
    if (news) OPL_WARN_F(tag, "texture_filter_set refused: %s", why);
    if (rc > 0) openpete_texture_filter_touch();
    return rc < 0 ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* the renderer                                                        */

void openpete_texture_filter_refused(const char* key, const char* why) {
    lock();
    int known = 0;
    for (int i = 0; i < s_refusals; i++) known |= strcmp(s_refused[i].key, key) == 0;
    refused_t* p = known ? NULL : (refused_t*)realloc(s_refused, ((size_t)s_refusals + 1u) * sizeof *p);
    if (p) {
        s_refused = p;
        snprintf(p[s_refusals++].key, sizeof p[0].key, "%s", key);
    }
    unlock();
    if (known) return;
    OPL_ERROR_F("mods", "texture filter %.16s: %s - everything draws hard squares and the choice shows SHADER ERROR in the TEX FILTER row", key, why);
    openpete_texture_filter_touch();
}

void openpete_texture_filter_no_memory(uint32_t table) {
    lock();
    const int known = table != s_table.serial || s_starved == s_chosen;
    if (!known) s_starved = s_chosen;
    unlock();
    if (known) return;
    OPL_ERROR_F("mods", "%s", "texture filter: memory ran out over its pipelines, so everything draws hard squares; the next choice in the TEX FILTER row tries again");
    openpete_texture_filter_touch();
}

void openpete_texture_filter_pair_held(const char* filter, const char* owner) {
    lock();
    int known = 0;
    for (int i = 0; i < s_pairs_n; i++) known |= strcmp(s_pairs[i].filter, filter) == 0 && strcmp(s_pairs[i].owner, owner) == 0;
    pair_t* p = known ? NULL : (pair_t*)realloc(s_pairs, ((size_t)s_pairs_n + 1u) * sizeof *p);
    if (p) {
        s_pairs = p;
        snprintf(p[s_pairs_n].filter, sizeof p[0].filter, "%s", filter);
        snprintf(p[s_pairs_n++].owner, sizeof p[0].owner, "%s", owner);
    }
    unlock();
    openpete_texture_filter_touch();
}

/** @brief Return the mod of a material that a filter of a table is held from, "" for none or once the player let the mod's held ones draw. */
static const char* held_from(const openpete_texture_filter_table_t* t) OP_REQUIRES_CAP(s_lock) {
    for (int i = 0; i < s_pairs_n && !t->tried; i++)
        for (int k = 0; k < t->filters; k++)
            if (strcmp(t->filter[k]->key, s_pairs[i].filter) == 0) return s_pairs[i].owner;
    return "";
}

/** @brief Report whether a table draws with a filter that was refused in this run. */
static int refused_in(const openpete_texture_filter_table_t* t) OP_REQUIRES_CAP(s_lock) {
    for (int i = 0; i < t->filters * s_refusals; i++)
        if (strcmp(t->filter[i % t->filters]->key, s_refused[i / t->filters].key) == 0) return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* the table                                                           */

void openpete_texture_filter_table(openpete_texture_filter_table_t* out) {
    lock();
    *out = s_table;
    unlock();
}

uint32_t openpete_texture_filter_serial(void) {
    lock();
    const uint32_t n = s_table.serial;
    unlock();
    return n;
}

/** @brief Collect the loaded mods.
 *
 * @param n Receives their count.
 * @return The malloc'd rows, or NULL for none. */
static openpete_mod_filter_source_mod_t* mods_collect(const openpete_mod_filter_loader_t* loader, int* n) OP_REQUIRES_CAP(s_lock) {
    *n = loader->count();
    openpete_mod_filter_source_mod_t* rows = *n > 0 ? (openpete_mod_filter_source_mod_t*)calloc((size_t)*n, sizeof *rows) : NULL;
    if (!rows) *n = 0;
    for (int i = 0; i < *n; i++) {
        const openpete_mod_filter_mod_t m = loader->at(i);
        const openpete_mod_filter_set_t* s = m.own->armed ? m.own->set : NULL;
        const openpete_mod_filter_none_t none = !m.own->armed ? OPENPETE_MOD_FILTER_UNFINISHED
                                                : m.own->refused ? OPENPETE_MOD_FILTER_TABLE_REFUSED : OPENPETE_MOD_FILTER_NO_TABLE;
        rows[i] = (openpete_mod_filter_source_mod_t){ .mod = m.mod, .id = m.id, .dir = m.dir, .enabled = m.enabled, .load = m.own->load,
                                                      .refused = s && s->refused, .none = none, .declared = m.own->set ? &m.own->set->manifest : NULL, .manifest = s ? &s->manifest : NULL,
                                                      .filter = s ? (const openpete_filter_t* const*)s->filter : NULL, .code = &m.own->code };
    }
    return rows;
}

void openpete_mods_filters_scanned(const char* id, openpete_mod_filter_found_t what) {
    lock();
    if (!id) s_scans = 0;
    scanned_t* p = !id ? NULL : (scanned_t*)realloc(s_scanned, ((size_t)s_scans + 1u) * sizeof *p);
    if (p) {
        s_scanned = p;
        snprintf(p[s_scans].id, sizeof p[0].id, "%s", id);
        p[s_scans++].what = what;
    }
    unlock();
}

/** @brief Say how a mod that is not loaded stands. */
static openpete_mod_filter_state_t absence(const char* id) OP_REQUIRES_CAP(s_lock) {
    static const openpete_mod_filter_state_t k_state[] = { OPENPETE_MOD_FILTER_NOT_INSTALLED, OPENPETE_MOD_FILTER_OTHER_GAME, OPENPETE_MOD_FILTER_SWITCHED_OFF,
                                                           OPENPETE_MOD_FILTER_NOT_LOADED };
    int most = 0;
    for (int i = 0; i < s_scans; i++)
        if (strcmp(s_scanned[i].id, id) == 0 && (int)s_scanned[i].what + 1 > most) most = (int)s_scanned[i].what + 1;
    return k_state[most];
}

/** @brief Make the table that draws every channel with one filter, the serial left 0.
 *
 * @param f The filter.
 * @param id Its id (openpete_mod_filter_choice_id).
 * @param t Receives the table. */
static void table_of_one(const openpete_filter_t* f, const char* id, openpete_texture_filter_table_t* t) {
    openpete_mod_filter_table_blank(t, id);
    t->filters = 1;
    t->filter[0] = f;
    t->widest = f->footprint;
    for (int c = 0; c < OPENPETE_TEXTURE_FILTER_CHANNELS; c++)
        if (openpete_mod_filter_takes(c)) t->channel[c] = 0;
}

/** @brief Judge a table that could be drawn: whether the mark holds it, a driver refused one of its filters or memory ran out over it.
 *
 * @param t The table.
 * @param count The choices made so far (openpete_texture_filter_choices).
 * @return How the choice stands. */
static openpete_mod_filter_state_t table_judge(const openpete_texture_filter_table_t* t, unsigned count) OP_REQUIRES_CAP(s_lock) {
    return openpete_mod_filter_mark_holds(t) ? OPENPETE_MOD_FILTER_STOPPED : refused_in(t) ? OPENPETE_MOD_FILTER_SHADER_ERROR
           : s_starved == count ? OPENPETE_MOD_FILTER_STARVED : OPENPETE_MOD_FILTER_DRAWN;
}

/** @brief Make the table of the choice.
 *
 * @param rows The mods.
 * @param n Their count.
 * @param choice The choice.
 * @param count The choices made so far (openpete_texture_filter_choices).
 * @param t Receives the table, the serial left 0.
 * @param text Receives it as the log shows it.
 * @param cap Its size.
 * @return How the choice stands. */
static openpete_mod_filter_state_t table_make(const openpete_mod_filter_source_mod_t* rows, int n, const char* choice, unsigned count,
                                              openpete_texture_filter_table_t* t, char* text, size_t cap) OP_REQUIRES_CAP(s_lock) {
    const char* id = openpete_mod_filter_choice_id(choice);
    const openpete_filter_t* const own = openpete_mod_filter_builtin(choice);
    openpete_mod_filter_state_t state = OPENPETE_MOD_FILTER_DRAWN;
    if (!id) {
        memset(t, 0, sizeof *t);
        snprintf(text, cap, "%s", choice);
        return state;
    }
    int i = own ? n : 0;
    while (i < n && strcmp(rows[i].id, id) != 0) i++;
    if (own) table_of_one(own, id, t);
    else state = openpete_mod_filter_pick(rows, n, id, i == n ? absence(id) : OPENPETE_MOD_FILTER_DRAWN, t);
    if (state == OPENPETE_MOD_FILTER_DRAWN) state = table_judge(t, count);
    if (state != OPENPETE_MOD_FILTER_DRAWN) openpete_mod_filter_table_blank(t, id);
    else t->tried = openpete_mod_filter_mark_tried(id);
    if (own) snprintf(text, cap, "%s on every surface%s%s", choice, state == OPENPETE_MOD_FILTER_DRAWN ? "" : ", ", openpete_mod_filter_state_words(state));
    else openpete_mod_filter_table_text(t, state, i < n ? &rows[i] : NULL, text, cap);
    return state;
}

/** @brief Return the key of a mod's i-th filter that was taken, or NULL past the last; the row is a openpete_mod_filter_source_mod_t. */
static const char* key_of_row(void* ud, int i) {
    const openpete_mod_filter_source_mod_t* const m = (const openpete_mod_filter_source_mod_t*)ud;
    for (int k = 0; m->manifest && k < m->manifest->n; k++)
        if (m->filter[k] && i-- == 0) return m->filter[k]->key;
    return NULL;
}

/* The loaded mods, for key_of_any. */
typedef struct { openpete_mod_filter_source_mod_t* rows; int n; } rows_t;

/** @brief Return the key of the i-th filter of all loaded mods and of the engine, or NULL past the last. */
static const char* key_of_any(void* ud, int i) {
    const rows_t* const r = (const rows_t*)ud;
    for (int m = 0; m < r->n; m++)
        for (int k = 0; r->rows[m].manifest && k < r->rows[m].manifest->n; k++)
            if (r->rows[m].filter[k] && i-- == 0) return r->rows[m].filter[k]->key;
    const openpete_filter_t* const own = openpete_mod_filter_builtin_at(i);
    return own ? own->key : NULL;
}

/** @brief Report whether the shader caches are to be looked through, which they are once after each load of a mod.
 *
 * @param rows The loaded mods.
 * @param n Their count.
 * @return -1 when not; 1 when the filters of every mod in the folder are known, else 0. */
static int sweep_due(const openpete_mod_filter_source_mod_t* rows, int n) OP_REQUIRES_CAP(s_lock) {
    int known = 1;
    if (s_swept == s_loads) return -1;
    s_swept = s_loads;
    for (int k = 0; k < s_scans; k++) {
        int i = 0;
        while (i < n && strcmp(rows[i].id, s_scanned[k].id) != 0) i++;
        known &= i < n;
    }
    for (int i = 0; i < n; i++) known &= !rows[i].declared || rows[i].manifest;
    return known;
}

/** @brief Delete what the shader caches hold for filters that are gone; the sim thread, which alone changes a mod's filters, without the lock.
 *
 * The modules of the engine's stages lie with the filter's mod, and go by its
 * own filters. Those of a material lie with the material, and go only while
 * the filters of every mod in the folder are known: one that is switched off
 * may have the filter that a file was made for.
 * @param rows The loaded mods.
 * @param n Their count.
 * @param known What sweep_due returned. */
static void forms_sweep(openpete_mod_filter_source_mod_t* rows, int n, int known) {
    char dir[2048];
    rows_t all = { rows, n };
    for (int i = 0; i < n && known >= 0; i++) {
        if (!rows[i].dir || (!known && !rows[i].manifest)) continue;
        openpete_mods_shader_cache_path(rows[i].dir, "", "", dir, sizeof dir);
        if (rows[i].manifest) (void)openpete_mod_shader_cache_sweep_filters(dir, key_of_row, &rows[i], 1);
        if (known) (void)openpete_mod_shader_cache_sweep_filters(dir, key_of_any, &all, 0);
    }
}

/** @brief Offer the menus the mods that are on and a choice, and tell them how the choice stands.
 *
 * A chosen mod that is off is named by its label as well.
 * @param rows The mods.
 * @param n Their count.
 * @param choice The choice.
 * @param state How it stands. */
static void offers_make(const openpete_mod_filter_source_mod_t* rows, int n, const char* choice, openpete_mod_filter_state_t state) OP_REQUIRES_CAP(s_lock) {
    const openpete_mod_filter_source_mod_t** part = (const openpete_mod_filter_source_mod_t**)calloc((size_t)n + 1u, sizeof *part);   // NOLINT(bugprone-sizeof-expression): an array of pointers
    openpete_texture_filter_offer_t* offer = (openpete_texture_filter_offer_t*)calloc((size_t)n + 1u, sizeof *offer);
    openpete_texture_filter_offers_t o = { .mods = offer, .words = openpete_mod_filter_state_words(state), .held = state == OPENPETE_MOD_FILTER_STOPPED,
                                           .with = held_from(&s_table), .drawn = s_table.filters ? s_table.serial : 0u };
    const char* id = openpete_texture_filter_mod_of(choice);
    int off = -1;   /* the chosen mod, when it is none of the offers */
    snprintf(o.now.choice, sizeof o.now.choice, "%s", choice);
    snprintf(o.now.label, sizeof o.now.label, "%s", id && !openpete_mod_filter_reads_builtin(id) ? id : choice);
    for (int i = 0; part && offer && i < n; i++) {
        const int on = rows[i].enabled && rows[i].manifest;
        if (on) part[o.n++] = &rows[i];
        else if (id && rows[i].declared && strcmp(rows[i].id, id) == 0) off = i;
    }
    if (off >= 0) part[o.n] = &rows[off];
    if (part && offer) openpete_mod_filter_labels(part, o.n + (off >= 0), offer);
    for (int i = 0; offer && i < o.n + (off >= 0); i++)
        if (strcmp(offer[i].choice, choice) == 0) o.now = offer[i];
    openpete_texture_filter_offers_put(&o);
    free(offer);
    free(part);
}

void openpete_mods_filters_sync(const openpete_mod_filter_loader_t* loader) {
    static atomic_uint s_seen;
    const unsigned touched = openpete_texture_filter_touched();
    openpete_mod_filter_mark_tick();
    openpete_mod_filter_numbers_settle();
    if (atomic_exchange(&s_seen, touched) == touched) return;
    openpete_texture_filter_table_t t;
    char text[1024], choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    int n = 0;
    const unsigned count = openpete_texture_filter_choices();
    openpete_texture_filter_chosen(choice, sizeof choice);
    lock();
    openpete_mod_filter_source_mod_t* rows = mods_collect(loader, &n);
    const openpete_mod_filter_state_t state = table_make(rows, n, choice, count, &t, text, sizeof text);
    /* The table that memory ran out over, chosen again, is another one: the renderer tries it anew. */
    const int again = t.by_mod && s_starved && s_starved == s_chosen && count != s_chosen;
    const int moved = again || !openpete_mod_filter_table_same(&t, &s_table) || state != s_state;
    s_chosen = count;
    if (moved) {
        t.serial = s_table.serial + 1u;
        s_table = t;
        s_state = state;
    }
    offers_make(rows, n, choice, state);
    const int known = sweep_due(rows, n);
    unlock();
    forms_sweep(rows, n, known);
    free(rows);
    if (!moved) return;
    OPL_INFO_F("mods", "texture filter table %u: %s", t.serial, text);
    openpete_native_texture_filter_table(&t);
}
