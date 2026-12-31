/* core/mods/mod_config.h - a mod's config.toml read into a table of its own.
 *
 * The loader's getters (openpete_mods_config_*) read the table of the running
 * mod, which a reload clears in place. A prepare step runs on another thread
 * and before the mod does, so it reads a table made for it alone, which does
 * not change until it is freed. Engine-internal. */
#ifndef OPENPETE_MODS_MOD_CONFIG_H
#define OPENPETE_MODS_MOD_CONFIG_H

#include <stddef.h>
#include <stdint.h>

struct openpete_mod;
struct openpete_mods_cfg_edit;

/** The keys of one config.toml. Immutable, so any thread may read it. */
typedef struct openpete_mod_config openpete_mod_config_t;

/** @brief Read a mod's config.toml into a new table.
 *
 * A file that is missing or does not parse gives an empty table.
 * @param mod_dir The mod's directory.
 * @param log_tag The mod's log tag.
 * @return The table, for openpete_mod_config_free; NULL when out of memory. */
openpete_mod_config_t* openpete_mod_config_read(const char* mod_dir, const char* log_tag);

/** @brief Read a mod's config.toml as it would read once edits were written to it, without writing.
 * @param mod_dir The mod's directory.
 * @param log_tag The mod's log tag.
 * @param n The number of edits; 0 reads the file as it is.
 * @param e The edits, as for openpete_mods_config_write.
 * @return The table, for openpete_mod_config_free; NULL, logged, when that write would fail too. */
openpete_mod_config_t* openpete_mod_config_read_edited(const char* mod_dir, const char* log_tag, int n,
                                                       const struct openpete_mods_cfg_edit* e);

/** @brief Return the table a mod's own getters read (openpete_mods_config_load), to compare it with what else was made from its settings.
 * @param mod The mod.
 * @return The table, valid until the next load, or NULL when the mod has none. */
const openpete_mod_config_t* openpete_mods_config_table(const struct openpete_mod* mod);

/** @brief Free a table openpete_mod_config_read made.
 * @param cfg The table, or NULL. */
void openpete_mod_config_free(openpete_mod_config_t* cfg);

/** @brief Write a key's type and value as text, the same text for the same value.
 * @param cfg The table.
 * @param key The dotted key.
 * @param out Receives the text.
 * @param cap Size of @p out.
 * @return 1, or 0 when the key is absent. */
int openpete_mod_config_text(const openpete_mod_config_t* cfg, const char* key, char* out, size_t cap);

/** @brief Read a bool as openpete_mods_config_bool does.
 * @param cfg The table.
 * @param key The dotted key.
 * @param def Returned when the key is absent or has another type.
 * @return The value. */
int openpete_mod_config_bool(const openpete_mod_config_t* cfg, const char* key, int def);

/** @brief Read an integer as openpete_mods_config_int does.
 * @param cfg The table.
 * @param key The dotted key.
 * @param def Returned when the key is absent or has another type.
 * @return The value. */
int64_t openpete_mod_config_int(const openpete_mod_config_t* cfg, const char* key, int64_t def);

/** @brief Read a float as openpete_mods_config_float does.
 * @param cfg The table.
 * @param key The dotted key.
 * @param def Returned when the key is absent or has another type.
 * @return The value. */
double openpete_mod_config_float(const openpete_mod_config_t* cfg, const char* key, double def);

/** @brief Read a string as openpete_mods_config_str does.
 * @param cfg The table.
 * @param key The dotted key.
 * @param def Copied when the key is absent or has another type; NULL stands for "".
 * @param buf Receives the text.
 * @param cap Size of @p buf.
 * @return 1 when the key held a string, else 0. */
int openpete_mod_config_str(const openpete_mod_config_t* cfg, const char* key, const char* def, char* buf, int cap);

#endif /* OPENPETE_MODS_MOD_CONFIG_H */
