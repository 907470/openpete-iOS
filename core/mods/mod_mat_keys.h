/* core/mods/mod_mat_keys.h - the keys of a manifest's [[material]] row.
 *
 * One list holds every key. The loader reads a row through the accessors
 * below, which take a key of the list, and mod_mat_keys_unknown reports the
 * keys of a manifest that are not in it, so a key the loader reads is never
 * reported. A manifest pinned at an api newer than the engine's is refused
 * whole before its rows are read: a key the list lacks is unknown to every
 * api the engine serves. A key an older pin does not read (exclusive below
 * MOD_API_COMPOSE) is in the list and not reported. */
#ifndef OPENPETE_MOD_MAT_KEYS_H
#define OPENPETE_MOD_MAT_KEYS_H

#include "../../third_party/tomlc99/toml.h"

#ifdef __cplusplus
extern "C" {
#endif

/* X(enumerator, spelling), in the order of the Modding page's table. */
#define MOD_MAT_KEYS(X)     \
    X(FRAG, "frag")         \
    X(VERT, "vert")         \
    X(CHANNEL, "channel")   \
    X(IDENT, "ident")       \
    X(CLASS, "class")       \
    X(TEXTURE, "texture")   \
    X(LEVEL, "level")       \
    X(TIER, "tier")         \
    X(TEXTURED, "textured") \
    X(ENV_ANIM, "env_anim") \
    X(PARAMS, "params")     \
    X(EXCLUSIVE, "exclusive") \
    X(ENABLED, "enabled")   \
    X(GAME, "game")

typedef enum {
#define X(id, name) MOD_MAT_KEY_##id,
    MOD_MAT_KEYS(X)
#undef X
    MOD_MAT_KEY_COUNT
} mod_mat_key_t;

/** @brief Return a key's spelling in the manifest.
 * @param key The key.
 * @return The spelling, a constant string. */
const char* mod_mat_key_name(mod_mat_key_t key);

/** @brief Return the word of a list that a word outside it was probably meant as.
 *
 * The one at the smallest edit distance, the first of equals. A word that
 * has to change in more than half its characters is no misspelling.
 * @param word The word as written.
 * @param words The list.
 * @param n Its length.
 * @return The listed word, or NULL when none is near. */
const char* mod_word_nearest(const char* word, const char* const* words, int n);

/** @brief Return the listed key an unlisted word was probably meant as.
 *
 * mod_word_nearest over the keys.
 * @param word The word as written.
 * @return The key's spelling, or NULL when none is near. */
const char* mod_mat_key_nearest(const char* word);

/** @brief Receive one unknown key of a manifest's [[material]] rows.
 * @param user The caller's pointer.
 * @param row The first row the key stands in, from 0.
 * @param key The key as written.
 * @param nearest The listed key it was probably meant as, or NULL. */
typedef void (*mod_mat_unknown_fn)(void* user, int row, const char* key, const char* nearest);

/** @brief Report each key of the [[material]] rows that is not in the list, once a manifest.
 *
 * @param rows The manifest's material array.
 * @param fn Called for each unknown key, at the first row that has it.
 * @param user Passed to fn.
 * @return How many keys were reported. */
int mod_mat_keys_unknown(const toml_array_t* rows, mod_mat_unknown_fn fn, void* user);

/** @brief Read a string key of a row; toml_string_in's contract.
 * @param row The [[material]] table.
 * @param key The key.
 * @return The value, ok 0 when absent or of another type; the caller frees u.s. */
static inline toml_datum_t mod_mat_string_in(const toml_table_t* row, mod_mat_key_t key) {
    return toml_string_in(row, mod_mat_key_name(key));
}

/** @brief Read an integer key of a row; toml_int_in's contract.
 * @param row The [[material]] table.
 * @param key The key.
 * @return The value, ok 0 when absent or of another type. */
static inline toml_datum_t mod_mat_int_in(const toml_table_t* row, mod_mat_key_t key) {
    return toml_int_in(row, mod_mat_key_name(key));
}

/** @brief Read a boolean key of a row; toml_bool_in's contract.
 * @param row The [[material]] table.
 * @param key The key.
 * @return The value, ok 0 when absent or of another type. */
static inline toml_datum_t mod_mat_bool_in(const toml_table_t* row, mod_mat_key_t key) {
    return toml_bool_in(row, mod_mat_key_name(key));
}

/** @brief Read an array key of a row; toml_array_in's contract.
 * @param row The [[material]] table.
 * @param key The key.
 * @return The array, or NULL when absent or of another type. */
static inline toml_array_t* mod_mat_array_in(const toml_table_t* row, mod_mat_key_t key) {
    return toml_array_in(row, mod_mat_key_name(key));
}

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_MAT_KEYS_H */
