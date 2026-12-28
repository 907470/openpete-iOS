/* mod_filter_pick.c - from the choice and the mods as they are, what each
 * channel is drawn with (mod_filter_pick.h). */

#include "mod_filter_pick.h"

#include "openpete_mod_api.h"

#include <stdio.h>
#include <string.h>

/* The channels that take a filter, in the order a table lists them. */
static const struct { int channel; const char* name; } k_channels[OPENPETE_TEXTURE_FILTERS_MAX] = {
    { OP_CHAN_TERRAIN, "terrain" }, { OP_CHAN_PLAYER, "player" }, { OP_CHAN_MOBY, "moby" }, { OP_CHAN_FLAME, "flame" },
    { OP_CHAN_PARTICLE, "particle" }, { OP_CHAN_SHADOW, "shadow" }, { OP_CHAN_TRACER, "tracer" }
};

_Static_assert(OPENPETE_TEXTURE_FILTER_CHANNELS == OPENPETE_MOD_FILTER_CHANNELS, "a table has a place for every channel");

/** @brief Return a filter's place in the table, adding it when it is new. */
static int8_t place_of(openpete_texture_filter_table_t* t, const openpete_filter_t* f) {
    int i = 0;
    while (i < t->filters && t->filter[i] != f) i++;
    if (i == t->filters) t->filter[t->filters++] = f;
    if (f->footprint > t->widest) t->widest = f->footprint;
    return (int8_t)i;
}

/** @brief Fill a table's channels from a mod's values.
 *
 * @param t The table, every channel at the nearest texel. */
static void fill(openpete_texture_filter_table_t* t, const openpete_mod_filter_source_mod_t* m) {
    for (int k = 0; k < OPENPETE_TEXTURE_FILTERS_MAX; k++) {
        const int c = k_channels[k].channel;
        const int i = openpete_mod_filter_resolve(openpete_mod_filter_parents, m->code, &m->manifest->choice, c);
        if (i >= 0 && i < m->manifest->n) t->channel[c] = place_of(t, m->filter[i]);
    }
    t->mod = m->mod;
    t->load = m->load;
}

openpete_mod_filter_state_t openpete_mod_filter_pick(const openpete_mod_filter_source_mod_t* mods, int n, const char* id,
                                                     openpete_mod_filter_state_t absent, openpete_texture_filter_table_t* out) {
    memset(out, 0, sizeof *out);
    memset(out->channel, -1, sizeof out->channel);
    out->by_mod = 1;
    out->widest = -1;
    snprintf(out->id, sizeof out->id, "%s", id);
    int i = 0;
    while (i < n && strcmp(mods[i].id, id) != 0) i++;
    if (i == n) return absent;
    if (!mods[i].enabled) return OPENPETE_MOD_FILTER_SWITCHED_OFF;
    if (!mods[i].manifest) return OPENPETE_MOD_FILTER_NO_FILTER;
    if (mods[i].refused) return OPENPETE_MOD_FILTER_SHADER_ERROR;
    fill(out, &mods[i]);
    return OPENPETE_MOD_FILTER_DRAWN;
}

int openpete_mod_filter_table_same(const openpete_texture_filter_table_t* a, const openpete_texture_filter_table_t* b) {
    if (a->by_mod != b->by_mod || a->mod != b->mod || a->load != b->load || strcmp(a->id, b->id) != 0 || a->filters != b->filters) return 0;
    if (memcmp(a->channel, b->channel, sizeof a->channel) != 0 || a->widest != b->widest) return 0;
    for (int i = 0; i < a->filters; i++)
        if (a->filter[i] != b->filter[i]) return 0;
    return 1;
}

const char* openpete_mod_filter_state_words(openpete_mod_filter_state_t s) {
    switch (s) {
    case OPENPETE_MOD_FILTER_NOT_INSTALLED: return "NOT INSTALLED";
    case OPENPETE_MOD_FILTER_SWITCHED_OFF:  return "SWITCHED OFF";
    case OPENPETE_MOD_FILTER_NOT_LOADED:    return "NOT LOADED";
    case OPENPETE_MOD_FILTER_OTHER_GAME:    return "NOT FOR THIS GAME";
    case OPENPETE_MOD_FILTER_SHADER_ERROR:  return "SHADER ERROR";
    case OPENPETE_MOD_FILTER_NO_FILTER:     return "NO FILTER";
    default:                                return "";
    }
}

/** @brief Return the name in its mod's manifest of a filter that a table draws. */
static const char* name_of(const openpete_mod_filter_source_mod_t* mod, const openpete_filter_t* f, int channel) {
    const int i = openpete_mod_filter_resolve(openpete_mod_filter_parents, mod->code, &mod->manifest->choice, channel);
    return i >= 0 && i < mod->manifest->n && mod->filter[i] == f ? mod->manifest->filter[i].name : "?";
}

void openpete_mod_filter_table_text(const openpete_texture_filter_table_t* t, openpete_mod_filter_state_t s,
                                    const openpete_mod_filter_source_mod_t* mod, char* out, size_t cap) {
    static const char* const k_none[] = { " (its manifest has no [texture_filter])", " (its manifest was refused, as the log says above)",
                                          " (its load did not finish, as the log says above)" };
    size_t at = (size_t)snprintf(out, cap, "mod:%s", t->id);
    for (int k = 0; k < OPENPETE_TEXTURE_FILTERS_MAX && at < cap; k++) {
        const int i = t->channel[k_channels[k].channel];
        const char* name = i < 0 ? "nearest" : mod && mod->manifest ? name_of(mod, t->filter[i], k_channels[k].channel) : "?";
        at += (size_t)snprintf(out + at, cap - at, " %s=%s", k_channels[k].name, name);
    }
    if (s != OPENPETE_MOD_FILTER_DRAWN && at < cap)
        snprintf(out + at, cap - at, ", %s%s", openpete_mod_filter_state_words(s), s == OPENPETE_MOD_FILTER_NO_FILTER ? k_none[mod ? mod->none : 0] : "");
}
