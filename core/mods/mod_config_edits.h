/* core/mods/mod_config_edits.h - a list of settings to be written to a mod's
 * config.toml, one value per key, that owns its texts. It holds what a player
 * applied while the files those settings need are still being made.
 * Engine-internal; the caller keeps two threads apart. */
#ifndef OPENPETE_MODS_MOD_CONFIG_EDITS_H
#define OPENPETE_MODS_MOD_CONFIG_EDITS_H

#include "openpete_mods.h"

/** The list. All zeros is an empty one. */
typedef struct openpete_mod_edits {
    openpete_mods_cfg_edit_t* rows;
    int                       n;
} openpete_mod_edits_t;

/** @brief Report whether two edits write the same value for the same key.
 * @param a An edit.
 * @param b Another.
 * @return 1 when they do. */
int openpete_mod_edit_same(const openpete_mods_cfg_edit_t* a, const openpete_mods_cfg_edit_t* b);

/** @brief Find a key's edit.
 * @param list The list.
 * @param key The dotted key.
 * @return The edit, valid until the list changes, or NULL. */
const openpete_mods_cfg_edit_t* openpete_mod_edits_find(const openpete_mod_edits_t* list, const char* key);

/** @brief Add an edit, in place of the one its key has.
 * @param list The list.
 * @param e The edit, copied.
 * @return 1, 0 when the list holds the same one already, or -1 when out of memory with the list as it was. */
int openpete_mod_edits_set(openpete_mod_edits_t* list, const openpete_mods_cfg_edit_t* e);

/** @brief Remove a key's edit.
 * @param list The list.
 * @param key The dotted key.
 * @return 1, or 0 when there was none. */
int openpete_mod_edits_drop(openpete_mod_edits_t* list, const char* key);

/** @brief Copy a list.
 * @param out Receives the copy; what it held is not freed.
 * @param from The list.
 * @return 0, or -1 when out of memory with an empty copy. */
int openpete_mod_edits_copy(openpete_mod_edits_t* out, const openpete_mod_edits_t* from);

/** @brief Free a list's rows and leave it empty.
 * @param list The list. */
void openpete_mod_edits_clear(openpete_mod_edits_t* list);

#endif /* OPENPETE_MODS_MOD_CONFIG_EDITS_H */
