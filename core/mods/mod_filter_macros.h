/* mod_filter_macros.h - how much a texture filter's macros write out.
 *
 * glslang's preprocessor has no limit: macros that use their arguments
 * several times, called in one another, take gigabytes. An estimate ahead of
 * it, from above for the ways a filter is written. */
#ifndef OPENPETE_MOD_FILTER_MACROS_H
#define OPENPETE_MOD_FILTER_MACROS_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Estimate the words a text has once its macros are written out.
 *
 * Every definition of a name counts as its largest, and a word in the
 * arguments of a call as often as the macro uses that argument, once more for
 * each call round it.
 * @param text The text as it is written.
 * @param line Receives the line that holds most of them.
 * @return The count, at most 1e30, or -1 when out of memory. */
double openpete_mod_filter_macros_words(const char* text, int* line);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_MACROS_H */
