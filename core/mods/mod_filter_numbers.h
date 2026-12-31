/* mod_filter_numbers.h - the numbers in force of the mods' texture filters.
 *
 * Each filter that reads numbers (mod_filter_params.h) has a row here from its
 * load on, with the values of its mod's config.toml. The menu writes a value
 * while its slider is dragged; the renderer copies the rows once in each
 * present. The mod's C code does not come by here: what it reads through
 * config_* stays as it was when the mod was loaded, so no value reaches the
 * game. One list behind one lock; any thread.
 *
 * A filter with a loop may run longer with another number, be it one that the
 * engine cuts short or one that a number ends early, so the mark against a filter that stops the
 * graphics card (mod_filter_mark.h) is set for it anew at each change: its
 * numbers wait for openpete_mod_filter_numbers_settle, which writes the mark
 * first. */
#ifndef OPENPETE_MOD_FILTER_NUMBERS_H
#define OPENPETE_MOD_FILTER_NUMBERS_H

#include "mod_filter.h"
#include "openpete_texture_filter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the value that a mod's settings have for a number; a bool is 0 or 1. */
typedef double (*openpete_mod_filter_value_fn)(void* ud, const openpete_mod_filter_param_t* p);

/** @brief Give a filter its row, or a new range and new values when it has one.
 *
 * A setting that the player has changed and that is not in config.toml yet keeps
 * its value over a load of the mod, and is still to be saved.
 * @param f The filter.
 * @param row Its block of the manifest; one without params has no row.
 * @param value Returns each value, or NULL for the defaults.
 * @param ud Passed to @p value. */
void openpete_mod_filter_numbers_declare(const openpete_filter_t* f, const openpete_mod_filter_t* row, openpete_mod_filter_value_fn value, void* ud);

/** @brief Say that a mod is loaded anew: the filters it had answer for its settings no longer, and those declared from here on do.
 *
 * Their rows stay, since a filter of the load before may draw until the
 * pipelines of the new one stand; a value that is set reaches them too.
 * @param mod_id The mod's id. */
void openpete_mod_filter_numbers_retire(const char* mod_id);

/** @brief Set a setting's value for every filter of a mod that reads it.
 *
 * @param mod_id The mod's id.
 * @param key The key of the [[config]] row.
 * @param value The value; it is brought into the row's range.
 * @return How many filters of the mod's last load read it; 0 says that the row is none of theirs. */
int openpete_mod_filter_numbers_set(const char* mod_id, const char* key, double value);

/** @brief Ask that a value set since the last save is written into config.toml at the next boundary.
 *
 * @param mod_id The mod's id.
 * @param key The key of the [[config]] row. */
void openpete_mod_filter_numbers_let_go(const char* mod_id, const char* key);

/** @brief Let go of everything that is held, as when the menu closes on a drag; any thread. */
void openpete_mod_filter_numbers_let_go_all(void);

/** @brief Say that a value that was taken could not be written: the next time it is let go, or the end of the game, tries again.
 *
 * @param mod_id The mod's id.
 * @param key The key of the [[config]] row. */
void openpete_mod_filter_numbers_unsaved(const char* mod_id, const char* key);

/** @brief Return whether anything was let go since the last call; the sim thread.
 *
 * @return 1 or 0. */
int openpete_mod_filter_numbers_any_let_go(void);

/** @brief Take a value that is to be written, which then counts as saved; the sim thread.
 *
 * @param mod_id The mod's id.
 * @param key The key of the [[config]] row.
 * @param all Take one that is still held too, as at the end of the game.
 * @param out Receives the value; untouched when there is none to write.
 * @return 1 when there is one, else 0. */
int openpete_mod_filter_numbers_take(const char* mod_id, const char* key, int all, double* out);

/** @brief Read a setting's value as the filters have it.
 *
 * @param mod_id The mod's id.
 * @param key The key of the [[config]] row.
 * @param out Receives the value, inside the range; untouched when no filter reads it.
 * @return 1 when a filter reads it, else 0. */
int openpete_mod_filter_numbers_get(const char* mod_id, const char* key, double* out);

/** @brief Give the numbers that wait for a mark to their filters, once the mark is set; the sim thread, at each tick boundary and in each pass of the host loop while the game is paused.
 *
 * One atomic load when none waits; the disk is written at the first step of a
 * drag alone. */
void openpete_mod_filter_numbers_settle(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_NUMBERS_H */
