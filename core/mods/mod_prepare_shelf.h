/* core/mods/mod_prepare_shelf.h - what the results of mods' prepare steps take on the
 * disk, for the menus, and their deletion.
 *
 * A menu asks (openpete_prep_shelf_ask) and copies the list there is. The sim
 * thread lets the lookup thread count the store again at the next boundary,
 * once after each change of it, and never while nobody asks. A deletion runs on
 * the lookup thread too, so that no lookup selects a result while it goes.
 * Engine-internal. */
#ifndef OPENPETE_MODS_MOD_PREPARE_SHELF_H
#define OPENPETE_MODS_MOD_PREPARE_SHELF_H

#include <stddef.h>
#include <stdint.h>

/** The stored results of one mod and game. */
typedef struct openpete_prep_shelf_row {
    char     id[64];
    char     game[32];
    uint64_t bytes;
    int      busy;     /**< They are being deleted. */
    char     why[128]; /**< Why the last deletion left something, "" for nothing. */
} openpete_prep_shelf_row_t;

/** @brief Ask for the list to be kept current; a menu that shows it calls this on each present, from any thread. */
void openpete_prep_shelf_ask(void);

/** @brief Copy the list, sorted by mod and game; any thread may call it.
 * @param rows Receives up to @p cap rows.
 * @param cap The rows @p rows holds.
 * @return Their number in all, or -1 before the first count is over. */
int openpete_prep_shelf_list(openpete_prep_shelf_row_t* rows, int cap);

/** @brief Note that a run or a clean may have changed the store. */
void openpete_prep_shelf_changed(void);

/** @brief Start the deletion of everything stored for one mod and game; the caller has made sure that this process uses none of it.
 * @param id The mod, installed or not.
 * @param game The game.
 * @return 0, 1 while a count or another deletion runs, -1 when it could not start. */
int openpete_prep_shelf_delete(const char* id, const char* game);

/** @brief At a tick boundary, take what the lookup thread has finished and start a count when one is asked for and due.
 * @return The count or deletion that ended in this call: 1 when there was one. */
int openpete_prep_shelf_step(void);

/** @brief Report how many counts of the store this process has made.
 * @return Their number. */
int openpete_prep_shelf_counts(void);

#endif /* OPENPETE_MODS_MOD_PREPARE_SHELF_H */
