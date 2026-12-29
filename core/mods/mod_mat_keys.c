/* core/mods/mod_mat_keys.c - the keys of a manifest's [[material]] row
 * (contract in mod_mat_keys.h). */
#include "mod_mat_keys.h"

#include "../host/edit_distance.h"

#include <string.h>

static const char* const k_names[MOD_MAT_KEY_COUNT] = {
#define X(id, name) name,
    MOD_MAT_KEYS(X)
#undef X
};

const char* mod_mat_key_name(mod_mat_key_t key) { return k_names[key]; }

const char* mod_word_nearest(const char* word, const char* const* words, int n) {
    const char* best = NULL;
    int best_d = (int)strlen(word) / 2 + 1;
    for (int i = 0; i < n; i++) {
        const int d = op_edit_distance(word, words[i]);
        if (d < best_d) { best_d = d; best = words[i]; }
    }
    return best;
}

const char* mod_mat_key_nearest(const char* word) { return mod_word_nearest(word, k_names, MOD_MAT_KEY_COUNT); }

/** @brief Whether a word is a key of the list.
 * @param word The word as written.
 * @return 1 when it is. */
static int key_listed(const char* word) {
    for (int i = 0; i < MOD_MAT_KEY_COUNT; i++)
        if (strcmp(word, k_names[i]) == 0) return 1;
    return 0;
}

/** @brief Whether a row ahead of row n has a key.
 * @param rows The material array.
 * @param n The row.
 * @param key The key.
 * @return 1 when one has it. */
static int key_seen_before(const toml_array_t* rows, int n, const char* key) {
    for (int i = 0; i < n; i++) {
        const toml_table_t* t = toml_table_at(rows, i);
        if (t && toml_key_exists(t, key)) return 1;
    }
    return 0;
}

int mod_mat_keys_unknown(const toml_array_t* rows, mod_mat_unknown_fn fn, void* user) {
    int told = 0;
    const int n = toml_array_nelem(rows);
    for (int i = 0; i < n; i++) {
        const toml_table_t* t = toml_table_at(rows, i);
        const char* key;
        for (int k = 0; t && (key = toml_key_in(t, k)) != NULL; k++) {
            if (key_listed(key) || key_seen_before(rows, i, key)) continue;
            fn(user, i, key, mod_mat_key_nearest(key));
            told++;
        }
    }
    return told;
}
