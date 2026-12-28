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
#include <string.h>

static const op_lock_cap_t s_choice_lock;
static atomic_int          s_choice_busy;
static char                s_choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX] OP_GUARDED_BY_CAP(s_choice_lock) = "nearest";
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

/** @brief Put a text that is a choice in place. */
static void choice_put(const char* choice) {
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
