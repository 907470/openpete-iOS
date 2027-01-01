/* mod_filter_state.h - the texture filters of each loaded mod as the loader
 * keeps them, and the table made of them and the choice
 * (openpete_texture_filter.h).
 *
 * The loader owns one openpete_mod_filter_own_t in its object of a mod and
 * hands it over at each step of a load: read with the manifest, armed where
 * the mod's other manifest rows are registered, stripped where its
 * registrations are. The sync at the end of a tick boundary makes a table of
 * what then stands, so whatever happened in the tick takes effect at once. */
#ifndef OPENPETE_MOD_FILTER_STATE_H
#define OPENPETE_MOD_FILTER_STATE_H

#include "mod_filter_numbers.h"
#include "mod_files.h"
#include "mod_filter_pick.h"

#ifdef __cplusplus
extern "C" {
#endif

struct toml_table_t;

/* The filters of one load of a mod. */
typedef struct openpete_mod_filter_set openpete_mod_filter_set_t;

/* A mod's part of the state; zeroed for a mod without filters. */
typedef struct {
    openpete_mod_filter_set_t* set;      /* what the manifest says, NULL for a mod that is no choice */
    int      refused;                    /* the manifest has filters and was refused                 */
    int      armed;                      /* the mod's rows are registered                            */
    uint32_t load;                       /* counts the times they were                               */
    openpete_mod_filter_choice_t code;   /* what the mod's C code set, unset by every load           */
    uint32_t told[8];                    /* the refusals of its C code that were logged, by hash, 0 free */
} openpete_mod_filter_own_t;

/* The version of the mod API whose engines read [[filter]] and [texture_filter]. */
#define OPENPETE_MOD_FILTER_API 14

/** @brief Read a manifest's filters into a mod's part, in place of what it held; a refusal is logged in one line, and so are filters in a mod that asks for an api below OPENPETE_MOD_FILTER_API.
 *
 * @param own The mod's part.
 * @param root The manifest's root table.
 * @param name The mod's name.
 * @param id The mod's id.
 * @param path The manifest's path, for the lines, or NULL to log none. */
void openpete_mods_filters_read(openpete_mod_filter_own_t* own, const struct toml_table_t* root, const char* name,
                                const char* id, const char* path);

/** @brief Check the files of a mod's filters and make it a choice; each refused file is logged in one line and stands in the mod's shader log.
 *
 * Needs 512 KB of stack, unless the prepare worker's openpete_mod_filter_load
 * met the same files before.
 * @param own The mod's part.
 * @param id The mod's id.
 * @param at The mod's directories.
 * @param value Returns the values of the settings that the filters read, or NULL for their defaults.
 * @param ud Passed to @p value. */
void openpete_mods_filters_arm(openpete_mod_filter_own_t* own, const char* id, const openpete_mod_files_t* at,
                               openpete_mod_filter_value_fn value, void* ud);

/** @brief Give the filters of a mod the values that its settings have now, after its config.toml was read again without a load.
 *
 * @param own The mod's part.
 * @param value Returns them, or NULL for the defaults.
 * @param ud Passed to @p value. */
void openpete_mods_filters_numbers(const openpete_mod_filter_own_t* own, openpete_mod_filter_value_fn value, void* ud);

/** @brief Take a mod out of the choices with its registrations: its table goes, and what its C code set.
 *
 * @param own The mod's part. */
void openpete_mods_filters_strip(openpete_mod_filter_own_t* own);

/** @brief Set what a channel is drawn with, for a mod's C code (openpete_mod_api::texture_filter_set); any thread.
 *
 * Each refusal is logged once, and no more than eight of them, so a tick hook
 * that repeats its mistakes does not fill the log.
 * @param own The mod's part.
 * @param tag The mod's log tag.
 * @param gate What the calling context allows (openpete_mods_hc_effect_gate).
 * @param channel OP_CHAN_*, or -1 for any.
 * @param name One of the mod's filters, "none", or NULL to unset.
 * @return 0, or -1 when it is refused. */
int openpete_mods_filters_set(openpete_mod_filter_own_t* own, const char* tag, int gate, int channel, const char* name);

/** @brief Free what the manifest gave.
 *
 * @param own The mod's part. */
void openpete_mods_filters_free(openpete_mod_filter_own_t* own);

/** @brief Return how many filters a mod's manifest declares.
 *
 * @param own The mod's part.
 * @return The count, 0 for a mod that is no choice. */
int openpete_mods_filters_count(const openpete_mod_filter_own_t* own);

/** @brief Copy the block of one filter, its name and path borrowed from the mod's part.
 *
 * @param own The mod's part.
 * @param i The filter, below openpete_mods_filters_count.
 * @return The block. */
openpete_mod_filter_t openpete_mods_filters_row(const openpete_mod_filter_own_t* own, int i);

/* What a mod in the mods folder is to the loader; the greatest of several notes counts. */
typedef enum {
    OPENPETE_MOD_FILTER_FOUND_FOR_OTHER,   /* it is for another game                       */
    OPENPETE_MOD_FILTER_FOUND,             /* it is for this one                           */
    OPENPETE_MOD_FILTER_FOUND_TO_LOAD      /* the loader sets out to load it               */
} openpete_mod_filter_found_t;

/** @brief Note a mod that lies in the mods folder, so that a choice that is not among the loaded mods can be told: for another game, switched off, not loaded, or not installed when it was never noted.
 *
 * @param id The mod's id, or NULL to forget all of them ahead of another look at the folder.
 * @param what What it is to the loader. */
void openpete_mods_filters_scanned(const char* id, openpete_mod_filter_found_t what);

/* One loaded mod, as the loader names it to the sync. */
typedef struct {
    const void*                 mod;
    const char*                 id;
    int                         enabled;
    openpete_mod_filter_own_t*  own;
    const char*                 dir;
} openpete_mod_filter_mod_t;

/* What the sync asks the loader. */
typedef struct {
    int (*count)(void);                         /* the loaded mods */
    openpete_mod_filter_mod_t (*at)(int i);     /* one of them     */
} openpete_mod_filter_loader_t;

/** @brief Make the table of the choice and the mods as they are, and put it in force when it differs from the one in force; a change is logged.
 *
 * The menus' offers are made anew with it. A table with a filter that stopped
 * an earlier run is not put in force (mod_filter_mark.h). Returns at once when
 * nothing was touched. The sim thread, between ticks.
 * @param loader The loader. */
void openpete_mods_filters_sync(const openpete_mod_filter_loader_t* loader);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_STATE_H */
