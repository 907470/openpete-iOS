#ifndef OPENPETE_VALUE_WORDS_H
#define OPENPETE_VALUE_WORDS_H

/*
 * The words a setting's value was spelled with before its present one.
 *
 * A config file, a command line, a recording's args file, a bug bundle or a
 * mod may hold a former word. Each reader of a value passes it through
 * openpete_value_word before it compares, so a former word means its present
 * one everywhere, and nothing is written or offered under the former one.
 */

#include <stddef.h>
#include <string.h>

/** @brief Return the present spelling of a setting's value: the word that replaced @p word, else @p word itself.
 *
 * The comparison is case-sensitive, as every value's is.
 * @param id The setting's config key, which is its knob registry id; NULL returns @p word.
 * @param word The value as read; NULL is returned as it is.
 * @return @p word, or a static string. */
static inline const char *openpete_value_word(const char *id, const char *word) {
    static const struct { const char *id, *former, *present; } renamed[] = {
        { "lod", "original", "classic" },
        { "fog", "original", "classic" },
    };
    for (size_t i = 0; id && word && i < sizeof renamed / sizeof renamed[0]; i++)
        if (!strcmp(renamed[i].id, id) && !strcmp(renamed[i].former, word)) return renamed[i].present;
    return word;
}

#endif /* OPENPETE_VALUE_WORDS_H */
