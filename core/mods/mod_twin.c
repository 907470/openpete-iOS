/* mod_twin.c - the filtered twins of a material's fragment modules (see mod_twin.h). */
#include "mod_twin.h"
#include "mod_spv_alpha.h"

#include "openpete_fnv1a64.h"
#include "openpete_log.h"

#include <stdlib.h>
#include <string.h>

openpete_mod_twin* mod_twin_new(mod_twin_build_fn build, const char* owner, void* in, int in_owned) {
    static _Atomic uint64_t s_serial;
    openpete_mod_twin* t = (openpete_mod_twin*)calloc(1, sizeof *t);
    if (!t) return NULL;
    t->serial = atomic_fetch_add(&s_serial, 1u) + 1u;
    atomic_init(&t->state, OPENPETE_MOD_TWIN_NONE);
    atomic_init(&t->refs, 1);
    t->build = build;
    t->owner = owner;
    t->in = in;
    t->in_owned = in_owned;
    return t;
}

void mod_twin_plain(openpete_mod_twin* t, int profile, const openpete_mod_spv_cdata_t* tables) {
    t->has |= 1u << profile;
    t->table_len[profile] = tables->len;
    t->table_hash[profile] = tables->len ? openpete_fnv1a64(tables->bytes, tables->len) : 0u;
}

void mod_twin_take(openpete_mod_twin* t, int profile, uint32_t* spv, size_t n, const char* what) {
    if (!n) {
        OPL_ERROR_F("mods", "%s: %s: the texture filter's module failed to compile - its draws stay "
                    "unfiltered", t->owner, what);
        free(spv);
        return;
    }
    openpete_mod_spv_cdata_t data;
    memset(&data, 0, sizeof data);
    uint32_t* moved = NULL;
    size_t moved_n = 0;
    if (t->table_len[profile] && openpete_mod_spv_cdata_extract(spv, n, &moved, &moved_n, &data) > 0) {
        free(spv);
        spv = moved;
        n = moved_n;
    }
    const int same = data.len == t->table_len[profile] &&
                     (!data.len || openpete_fnv1a64(data.bytes, data.len) == t->table_hash[profile]);
    free(data.bytes);
    if (!same) {
        OPL_ERROR_F("mods", "%s: %s: the texture filter's module reads other constant tables than the plain "
                    "one - its draws stay unfiltered", t->owner, what);
        free(spv);
        return;
    }
    t->spv[profile] = spv;
    t->words[profile] = n;
    if (openpete_mod_spv_alpha_kept(spv, n, OPENPETE_MOD_SPV_MATERIAL_FN, NULL)) t->alpha_kept |= 1u << profile;
}

void mod_twin_release(openpete_mod_twin* t) {
    if (!t || atomic_fetch_sub(&t->refs, 1) != 1) return;
    for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) free(t->spv[p]);
    if (t->in_owned) free(t->in);
    free(t);
}

int openpete_mods_twin_state(const openpete_mod_twin* t) {
    return t ? atomic_load_explicit(&t->state, memory_order_acquire) : OPENPETE_MOD_TWIN_READY;
}

int openpete_mods_twin_claim(openpete_mod_twin* t) {
    int want = OPENPETE_MOD_TWIN_NONE;
    if (!t || !atomic_compare_exchange_strong(&t->state, &want, OPENPETE_MOD_TWIN_BUILDING)) return 0;
    atomic_fetch_add(&t->refs, 1);
    return 1;
}

void openpete_mods_twin_build(openpete_mod_twin* t) {
    t->build(t);
    atomic_store_explicit(&t->state, OPENPETE_MOD_TWIN_READY, memory_order_release);
    mod_twin_release(t);
}

uint64_t openpete_mods_twin_stage(const openpete_mod_twin* t, int profile) {
    return t ? t->serial * OPENPETE_MOD_TWIN_PROFILES + (unsigned)profile : 0u;
}

const uint32_t* openpete_mods_twin_words(const openpete_mod_twin* t, int profile, size_t* n) {
    const int ready = t && openpete_mods_twin_state(t) == OPENPETE_MOD_TWIN_READY;
    *n = ready ? t->words[profile] : 0;
    return ready ? t->spv[profile] : NULL;
}

int openpete_mods_twin_alpha_kept(const openpete_mod_twin* t, int profile) {
    return t && profile >= 0 && profile < OPENPETE_MOD_TWIN_PROFILES &&
           openpete_mods_twin_state(t) == OPENPETE_MOD_TWIN_READY && ((t->alpha_kept >> profile) & 1u);
}
