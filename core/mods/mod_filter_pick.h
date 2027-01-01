/* mod_filter_pick.h - from the choice and the mods as they are, what each
 * channel is drawn with. Pure: no loader, no lock, no log. */
#ifndef OPENPETE_MOD_FILTER_PICK_H
#define OPENPETE_MOD_FILTER_PICK_H

#include "mod_filter.h"
#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How a mod's choice stands. All but OPENPETE_MOD_FILTER_DRAWN draw every
 * channel at the nearest texel. */
typedef enum {
    OPENPETE_MOD_FILTER_DRAWN,          /* the mod's table is in force                                  */
    OPENPETE_MOD_FILTER_NOT_INSTALLED,  /* no such mod in the mods folder                               */
    OPENPETE_MOD_FILTER_SWITCHED_OFF,   /* the mod is there and not on                                  */
    OPENPETE_MOD_FILTER_NOT_LOADED,     /* the loader could not load it, as its log and the Mods tab say */
    OPENPETE_MOD_FILTER_OTHER_GAME,     /* the mod is not for the running game                          */
    OPENPETE_MOD_FILTER_SHADER_ERROR,   /* one of its filters' files was refused                        */
    OPENPETE_MOD_FILTER_STOPPED,        /* the last run ended out of order while it was new             */
    OPENPETE_MOD_FILTER_STARVED,        /* memory ran out over its pipelines, until the next choice    */
    OPENPETE_MOD_FILTER_NO_FILTER       /* the mod is on and is no choice: no [texture_filter], or a
                                         * manifest that was refused, or a load that did not finish     */
} openpete_mod_filter_state_t;

/* Why a mod that is on is no choice. */
typedef enum {
    OPENPETE_MOD_FILTER_NO_TABLE,        /* its manifest has no [texture_filter] */
    OPENPETE_MOD_FILTER_TABLE_REFUSED,   /* its manifest's was refused           */
    OPENPETE_MOD_FILTER_UNFINISHED       /* its load did not finish              */
} openpete_mod_filter_none_t;

/* A mod as the choice sees it. */
typedef struct {
    const void*  mod;       /* the loader's object                                     */
    const char*  id;
    const char*  dir;       /* its directory; NULL for none                            */
    int          enabled;
    uint32_t     load;      /* counts the object's loads                               */
    int          refused;   /* a file of its filters was refused                       */
    const openpete_mod_filters_t* manifest;             /* NULL for a mod that is no choice */
    openpete_mod_filter_none_t none;                    /* why it is none, for the log      */
    const openpete_mod_filters_t* declared;             /* what its manifest says, also while
                                                         * the mod is off; NULL for nothing */
    const openpete_filter_t* const* filter;             /* one for each of the manifest's   */
    const openpete_mod_filter_choice_t* code;           /* C's values                       */
} openpete_mod_filter_source_mod_t;

/** @brief Resolve a mod's choice into a table, the serial left 0.
 *
 * filter[] holds the filters some channel is drawn with, each once, in the
 * order of the channels.
 * @param mods The loaded mods.
 * @param n Their count.
 * @param id The chosen mod's id.
 * @param absent How the choice stands when none of @p mods has the id.
 * @param out Receives the table, by_mod 1.
 * @return How the choice stands. */
openpete_mod_filter_state_t openpete_mod_filter_pick(const openpete_mod_filter_source_mod_t* mods, int n, const char* id,
                                                     openpete_mod_filter_state_t absent, openpete_texture_filter_table_t* out);

/** @brief Return whether a text reads in the menu as a built-in choice does.
 *
 * @param label The text.
 * @return 1 or 0. */
int openpete_mod_filter_reads_builtin(const char* label);

/** @brief Name every mod's choice for the menus, so that no two of them and no built-in read the same.
 *
 * A mod shows its label. One that reads as another's or as a built-in's
 * shows its id, and an id that reads as something shown shows the whole
 * value, "mod:" included. The menu draws neither small letters nor marks, so
 * two texts read the same when their letters and digits do.
 * @param mods The mods that take part, each with a manifest that declares filters.
 * @param n Their count.
 * @param out Receives one offer for each. */
void openpete_mod_filter_labels(const openpete_mod_filter_source_mod_t* const* mods, int n, openpete_texture_filter_offer_t* out);

/** @brief Make the table of a mod that is chosen and not drawn: every channel at the nearest texel, the serial 0.
 *
 * @param out Receives the table.
 * @param id The mod's id. */
void openpete_mod_filter_table_blank(openpete_texture_filter_table_t* out, const char* id);

/** @brief Report whether two tables draw the same: every member but the serial.
 *
 * @param a One table.
 * @param b The other.
 * @return 1 or 0. */
int openpete_mod_filter_table_same(const openpete_texture_filter_table_t* a, const openpete_texture_filter_table_t* b);

/** @brief Report whether a channel can be given a filter.
 *
 * @param channel OP_CHAN_*, or -1 for any.
 * @return 1 or 0. */
int openpete_mod_filter_takes(int channel);

/** @brief Return a state in the words of the menu, "" for a choice that is drawn.
 *
 * @param s The state.
 * @return A constant string. */
const char* openpete_mod_filter_state_words(openpete_mod_filter_state_t s);

/** @brief Write a table for the log: the mod, each channel and what it is drawn with, and how the choice stands unless it is drawn.
 *
 * NO FILTER comes with its reason.
 * @param t The table.
 * @param s How the choice stands.
 * @param mod The mod it was made of, for its filters' names; NULL for none.
 * @param out Receives the text.
 * @param cap Its size. */
void openpete_mod_filter_table_text(const openpete_texture_filter_table_t* t, openpete_mod_filter_state_t s,
                                    const openpete_mod_filter_source_mod_t* mod, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_PICK_H */
