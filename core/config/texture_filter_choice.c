/* core/config/texture_filter_choice.c - the texture filter the player chose,
 * as text (openpete_texture_filter.h).
 *
 * Knows no mod: whether the chosen one is there is the affair of the sync
 * (core/mods/mod_filter_state.c), which looks again whenever the touch count
 * moved. */

#include "openpete_texture_filter.h"

#include "openpete_native_render.h"
#include "openpete_thread_roles.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const op_lock_cap_t s_choice_lock;
static atomic_int          s_choice_busy;
static char                s_choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX] OP_GUARDED_BY_CAP(s_choice_lock) = "nearest";
static openpete_texture_filter_offer_t* s_mods OP_GUARDED_BY_CAP(s_choice_lock);   /* what the last sync offered */
static int                 s_mods_n OP_GUARDED_BY_CAP(s_choice_lock);
static openpete_texture_filter_offer_t  s_now OP_GUARDED_BY_CAP(s_choice_lock);    /* the choice it looked at    */
static const char*         s_words OP_GUARDED_BY_CAP(s_choice_lock) = "";
static int                 s_now_held OP_GUARDED_BY_CAP(s_choice_lock);
static char                s_with[64] OP_GUARDED_BY_CAP(s_choice_lock);    /* the mod of a material that the choice is held from */
static uint32_t            s_drawn OP_GUARDED_BY_CAP(s_choice_lock);       /* the serial of its table, 0 for one without filters */
static _Atomic unsigned    s_choices = 1;   /* thread-roles: raised on any thread, read on any */
static _Atomic unsigned    s_touched = 1;   /* thread-roles: raised on any thread, read by the sync */

/** @brief Lock the choice, spinning over the other side's copy of a few texts. */
static void choice_lock(void) OP_ACQUIRE_CAP(s_choice_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_choice_busy, 1, memory_order_acquire)) { }
}

/** @brief Unlock the choice. */
static void choice_unlock(void) OP_RELEASE_CAP(s_choice_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_choice_busy, 0, memory_order_release);
}

void openpete_texture_filter_touch(void) { atomic_fetch_add(&s_touched, 1u); }

unsigned openpete_texture_filter_touched(void) { return atomic_load(&s_touched); }

unsigned openpete_texture_filter_choices(void) { return atomic_load(&s_choices); }

/** @brief Put a text that is a choice in place. */
static void choice_put(const char* choice) {
    atomic_fetch_add(&s_choices, 1u);
    choice_lock();
    snprintf(s_choice, sizeof s_choice, "%s", choice);
    choice_unlock();
    openpete_texture_filter_touch();
}

int openpete_texture_filter_choose(const char* choice) {
    if (!openpete_texture_filter_valid(choice)) return -1;
    choice_put(choice);
    if (!openpete_texture_filter_mod_of(choice)) openpete_native_set_texture_filter(strcmp(choice, "bilinear") == 0);
    return 0;
}

void openpete_texture_filter_chosen(char* out, size_t cap) {
    choice_lock();
    snprintf(out, cap, "%s", s_choice);
    choice_unlock();
}

void openpete_texture_filter_boot(const openpete_options_t* opts) {
    const char* mod = opts ? opts->texture_filter_mod : NULL;
    const int bilinear = opts && opts->texture_filter == OPENPETE_TEXTURE_FILTER_BILINEAR;
    choice_put(mod ? mod : bilinear ? "bilinear" : "nearest");
}

/* ------------------------------------------------------------------ */
/* what the menus are offered                                          */

/* The values every game has. */
static const openpete_texture_filter_offer_t k_builtin[] = { { "nearest", "NEAREST" }, { "bilinear", "BILINEAR" } };
#define BUILTINS (int)(sizeof k_builtin / sizeof *k_builtin)

void openpete_texture_filter_offers_put(const openpete_texture_filter_offers_t* offers) {
    openpete_texture_filter_offer_t* mods =
        offers->n > 0 ? (openpete_texture_filter_offer_t*)malloc((size_t)offers->n * sizeof *mods) : NULL;
    if (mods) memcpy(mods, offers->mods, (size_t)offers->n * sizeof *mods);
    choice_lock();
    openpete_texture_filter_offer_t* old = s_mods;
    s_mods = mods;
    s_mods_n = mods ? offers->n : 0;
    s_now = offers->now;
    s_words = offers->words;
    s_now_held = offers->held;
    snprintf(s_with, sizeof s_with, "%s", offers->with ? offers->with : "");
    s_drawn = offers->drawn;
    choice_unlock();
    free(old);
}

/** @brief Return the label of the choice in force: a built-in's, the last sync's, or the choice itself when no sync has looked at it. */
static const char* now_label(void) OP_REQUIRES_CAP(s_choice_lock) {
    for (int i = 0; i < BUILTINS; i++)
        if (strcmp(s_choice, k_builtin[i].choice) == 0) return k_builtin[i].label;
    if (strcmp(s_choice, s_now.choice) == 0) return s_now.label;
    for (int i = 0; i < s_mods_n; i++)
        if (strcmp(s_choice, s_mods[i].choice) == 0) return s_mods[i].label;
    return s_choice;
}

int openpete_texture_filter_offer(int i, openpete_texture_filter_offer_t* out) {
    if (i < 0) return 0;
    if (i < BUILTINS) {
        *out = k_builtin[i];
        return 1;
    }
    int there = 1;
    choice_lock();
    if (i - BUILTINS < s_mods_n) {
        *out = s_mods[i - BUILTINS];
    } else {
        there = i - BUILTINS == s_mods_n && openpete_texture_filter_mod_of(s_choice) != NULL;
        for (int m = 0; there && m < s_mods_n; m++) there = strcmp(s_mods[m].choice, s_choice) != 0;
        if (there) {
            snprintf(out->choice, sizeof out->choice, "%s", s_choice);
            snprintf(out->label, sizeof out->label, "%s", now_label());
        }
    }
    choice_unlock();
    return there;
}

/** @brief Return whether the choice in force is a mod's that is drawn and not in the picture as a whole yet. */
static int under_way(void) OP_REQUIRES_CAP(s_choice_lock) {
    return s_drawn && strcmp(s_choice, s_now.choice) == 0 && openpete_native_texture_filter_whole() != s_drawn;
}

const char* openpete_texture_filter_standing(char* label, size_t cap) {
    choice_lock();
    snprintf(label, cap, "%s", now_label());
    const char* words = strcmp(s_choice, s_now.choice) == 0 ? s_words : "";
    if (!words[0] && under_way() && openpete_native_texture_filter_compiling()) words = "COMPILING";
    choice_unlock();
    return words;
}

int openpete_texture_filter_held(void) {
    choice_lock();
    const int held = (s_now_held || (s_with[0] && !under_way())) && strcmp(s_choice, s_now.choice) == 0;
    choice_unlock();
    return held;
}

int openpete_texture_filter_with(char* id, size_t cap) {
    choice_lock();
    const int held = s_with[0] && !under_way() && strcmp(s_choice, s_now.choice) == 0;
    snprintf(id, cap, "%s", held ? s_with : "");
    choice_unlock();
    return held;
}
