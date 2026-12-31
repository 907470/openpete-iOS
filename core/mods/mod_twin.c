/* mod_twin.c - the modules a fragment stage draws with while a texture filter is on (see mod_twin.h). */
#include "mod_twin.h"
#include "mod_filter_mark.h"
#include "mod_spv_reflect.h"
#include "openpete_log.h"
#include "../host/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What a record without memory for itself is: nothing writes to it, for without a head it cannot be claimed. */
static const openpete_mod_form k_no_memory = { .state = OPENPETE_MOD_FORM_NO_MEMORY };

openpete_mod_twin* mod_twin_new(mod_twin_build_fn build, const char* owner, void* in, int in_owned) {
    static _Atomic uint64_t s_serial;
    openpete_mod_twin* t = (openpete_mod_twin*)calloc(1, sizeof *t);
    if (!t) return NULL;
    t->serial = atomic_fetch_add(&s_serial, 1u) + 1u;
    atomic_init(&t->refs, 1);
    atomic_init(&t->forms, NULL);
    t->build = build;
    t->owner = t->named = owner;
    t->in = in;
    t->in_owned = in_owned;
    return t;
}

void mod_twin_plain(openpete_mod_twin* t, int profile, const uint32_t* spv, size_t n,
                    const openpete_mod_spv_cdata_t* tables, int kept) {
    mod_twin_plain_t* const p = &t->plain[profile];
    if (openpete_mod_spv_cdata_copy(&p->tables, tables) != 0) return;
    p->kept = kept;
    p->size = openpete_mod_spv_fn_size(spv, n, "op_material(");
    t->has |= 1u << profile;
}

void mod_form_take(openpete_mod_form* f, int profile, uint32_t* spv, size_t n, int kept) {
    f->spv[profile] = spv;
    f->words[profile] = n;
    f->outcome[profile] = OPENPETE_FORM_MADE;
    f->alpha_kept |= kept ? 1u << profile : 0u;
}

void mod_form_fail(openpete_mod_form* f, int profile, int memory) {
    f->outcome[profile] = (uint8_t)(memory            ? OPENPETE_FORM_NO_MEMORY
                                    : f->head->engine ? OPENPETE_FORM_FILTER_REFUSED : OPENPETE_FORM_PAIR_REFUSED);
}

/** @brief Free a record's modules and forget what became of it; its state says that nobody else reads them. */
static void form_clear(openpete_mod_form* f) {
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) {
        free(f->spv[p]);
        f->spv[p] = NULL;
        f->words[p] = 0;
        f->outcome[p] = OPENPETE_FORM_WAITS;
    }
    f->alpha_kept = 0;
    f->pair[0] = '\0';
}

void mod_twin_release(openpete_mod_twin* t) {
    if (!t || atomic_fetch_sub(&t->refs, 1) != 1) return;
    for (openpete_mod_form *f = atomic_load(&t->forms), *next; f; f = next) {
        next = f->next;
        openpete_mods_form_shown(f);   /* no pipeline asks for the pair any more: its line must not wait for an answer */
        form_clear(f);
        free(f);
    }
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) free(t->plain[p].tables.bytes);
    if (t->in_owned) free(t->in);
    free(t);
}

/** @brief Return the record of a filter in a list, or NULL. */
static openpete_mod_form* form_find(openpete_mod_form* f, const openpete_filter_t* filter) {
    while (f && f->filter != filter) f = f->next;
    return f;
}

openpete_mod_form* openpete_mods_twin_form(openpete_mod_twin* t, const openpete_filter_t* filter, const char* mod,
                                           const char* mod_dir) {
    if (!t) return NULL;
    openpete_mod_form* first = atomic_load_explicit(&t->forms, memory_order_acquire);
    openpete_mod_form* f = form_find(first, filter);
    if (f) return f;
    f = (openpete_mod_form*)calloc(1, sizeof *f);
    if (!f) return (openpete_mod_form*)(uintptr_t)&k_no_memory;
    f->head = t;
    f->filter = filter;
    snprintf(f->mod, sizeof f->mod, "%s", mod ? mod : "");
    snprintf(f->dir, sizeof f->dir, "%s", mod_dir ? mod_dir : "");
    atomic_init(&f->state, OPENPETE_MOD_FORM_NONE);
    do {
        openpete_mod_form* const other = form_find(first, filter);
        if (other) { free(f); return other; }
        f->next = first;
    } while (!atomic_compare_exchange_weak(&t->forms, &first, f));
    return f;
}

int openpete_mods_form_state(const openpete_mod_form* f) {
    const int state = f ? atomic_load_explicit(&f->state, memory_order_acquire) : OPENPETE_MOD_FORM_READY;
    return state == OPENPETE_MOD_FORM_HELD && !openpete_mod_filter_mark_pair_holds(f->pair, f->mod) ? OPENPETE_MOD_FORM_NONE : state;
}

int openpete_mods_form_claim(openpete_mod_form* f) {
    if (!f || !f->head) return 0;
    int is = atomic_load_explicit(&f->state, memory_order_acquire);
    const int free = openpete_mods_form_state(f);
    if (free != OPENPETE_MOD_FORM_NONE && free != OPENPETE_MOD_FORM_NO_MEMORY) return 0;
    if (!atomic_compare_exchange_strong(&f->state, &is, OPENPETE_MOD_FORM_BUILDING)) return 0;
    atomic_fetch_add(&f->head->refs, 1);
    return 1;
}

/** @brief Set the mark of a material and a filter of a mod whose modules were made, by the hash of the modules, or take them away when the two stopped an earlier run.
 *
 * Here and not where the pipelines are asked for: the mark may wait for the
 * disk, and a build is no thread that draws.
 * @param f The record, built.
 * @return 1 when the two are held apart, 0 when they may be drawn together, -1 without memory for the mark. */
static int form_mark(openpete_mod_form* f) {
    openpete_sha256_ctx c;
    uint8_t digest[32];
    int made = 0;
    openpete_sha256_init(&c);
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) {
        if (f->outcome[p] != OPENPETE_FORM_MADE) continue;
        openpete_sha256_update(&c, f->spv[p], f->words[p] * sizeof *f->spv[p]);
        made = 1;
    }
    openpete_sha256_final(&c, digest);
    if (!made) return 0;
    openpete_sha256_hex(digest, f->pair);
    if (!openpete_mod_filter_mark_pair_holds(f->pair, f->mod)) return openpete_mod_filter_mark_pair(f->filter->key, f->pair) - 1;
    OPL_ERROR_F("mods", "%s: a material of it and the texture filter %.16s of %s stopped the game together in an earlier run - its faces are drawn without the filter until the player lets the two draw in the TEX FILTER row",
                f->head->owner, f->filter->key, f->mod);
    char pair[65];
    snprintf(pair, sizeof pair, "%s", f->pair);
    form_clear(f);
    snprintf(f->pair, sizeof f->pair, "%s", pair);
    openpete_texture_filter_pair_held(f->filter->key, f->head->named);
    return 1;
}

void openpete_mods_form_shown(openpete_mod_form* f) {
    if (!f || !f->filter || openpete_mods_form_state(f) != OPENPETE_MOD_FORM_READY || !f->pair[0]) return;
    openpete_mod_filter_mark_pair_shown(f->pair);
}

void openpete_mods_form_refused(openpete_mod_form* f, int profile) {
    if (!f || !f->filter || f->refused || openpete_mods_form_outcome(f, profile) != OPENPETE_FORM_MADE) return;
    f->refused = 1;
    OPL_ERROR_F("mods", "%s: the graphics driver refused a material of it with the texture filter %.16s of %s twice - its faces are drawn without the filter until the next start",
                f->head->owner, f->filter->key, f->mod);
}

static atomic_uint s_form_builds;   /* builds since the start, on any thread */

unsigned openpete_mods_forms_built(void) { return atomic_load(&s_form_builds); }

void openpete_mods_form_build(openpete_mod_form* f) {
    openpete_mod_twin* const t = f->head;
    int memory = 0;
    atomic_fetch_add(&s_form_builds, 1u);
    form_clear(f);
    t->build(f);
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) {
        if (!(t->has & (1u << p)) || f->outcome[p] == OPENPETE_FORM_WAITS) f->outcome[p] = OPENPETE_FORM_PLAIN;
        memory |= f->outcome[p] == OPENPETE_FORM_NO_MEMORY;
    }
    const int held = f->filter && !t->engine && !memory ? form_mark(f) : 0;
    /* The engine's filter has no second try: what lacks a module draws plain. */
    const int again = (memory && f->filter) || held < 0;
    if (again) form_clear(f);
    atomic_store_explicit(&f->state, again ? OPENPETE_MOD_FORM_NO_MEMORY : held ? OPENPETE_MOD_FORM_HELD : OPENPETE_MOD_FORM_READY, memory_order_release);
    mod_twin_release(t);
}

int openpete_mods_form_outcome(const openpete_mod_form* f, int profile) {
    const int state = openpete_mods_form_state(f);
    if (!f) return OPENPETE_FORM_PLAIN;
    if (state == OPENPETE_MOD_FORM_NO_MEMORY) return OPENPETE_FORM_NO_MEMORY;
    if (state == OPENPETE_MOD_FORM_HELD) return OPENPETE_FORM_HELD;
    return state == OPENPETE_MOD_FORM_READY ? f->outcome[profile] : OPENPETE_FORM_WAITS;
}

uint64_t openpete_mods_twin_stage(const openpete_mod_twin* t, int profile) {
    return t ? t->serial * OPENPETE_MOD_TWIN_PROFILES + (unsigned)profile : 0u;
}

const uint32_t* openpete_mods_form_words(const openpete_mod_form* f, int profile, size_t* n) {
    const int made = openpete_mods_form_outcome(f, profile) == OPENPETE_FORM_MADE;
    *n = made ? f->words[profile] : 0;
    return made ? f->spv[profile] : NULL;
}

int openpete_mods_form_alpha_kept(const openpete_mod_form* f, int profile) {
    return openpete_mods_form_outcome(f, profile) == OPENPETE_FORM_MADE && ((f->alpha_kept >> profile) & 1u);
}

/** @brief Return whether a record holds modules that can be let go: made, of a mod's filter that is not in use, and without a refusal, the compiler's or the driver's, which would be found out again at the price of a compile. */
static int form_idle(const openpete_mod_form* f, const openpete_filter_t* const* use, int n) {
    int idle = f->filter && openpete_mods_form_state(f) == OPENPETE_MOD_FORM_READY && !f->refused;
    for (int i = 0; i < n && idle; i++) idle = use[i] != f->filter;
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES && idle; p++)
        idle = f->outcome[p] == OPENPETE_FORM_MADE || f->outcome[p] == OPENPETE_FORM_PLAIN;
    return idle;
}

void mod_twin_trim(openpete_mod_twin* t, const openpete_filter_t* const* use, int n) {
    for (openpete_mod_form* f = t ? atomic_load_explicit(&t->forms, memory_order_acquire) : NULL; f; f = f->next) {
        int want = OPENPETE_MOD_FORM_READY;
        if (!form_idle(f, use, n) || !atomic_compare_exchange_strong(&f->state, &want, OPENPETE_MOD_FORM_BUILDING)) continue;
        form_clear(f);
        atomic_store_explicit(&f->state, OPENPETE_MOD_FORM_NONE, memory_order_release);
    }
}
