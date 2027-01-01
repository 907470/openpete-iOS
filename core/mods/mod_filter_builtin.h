/* mod_filter_builtin.h - the texture filters the engine brings beside nearest
 * and bilinear: sharp-bilinear, jinc2 and xbr.
 *
 * Each is a filter like a mod's (openpete_filter_t) and takes a mod's way from
 * the table on. Two things differ: the choice is a word of its own, and the
 * engine's stages with the filter in them were compiled when openpete was built
 * (core/rhi/CMakeLists.txt rhi_filter_stages), so that only a mod's material is
 * compiled with it on the player's machine. */
#ifndef OPENPETE_MOD_FILTER_BUILTIN_H
#define OPENPETE_MOD_FILTER_BUILTIN_H

#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Return the filter a choice of the engine's own stands for.
 *
 * @param choice The choice.
 * @return The filter, or NULL for nearest, bilinear and a mod's choice. */
const openpete_filter_t* openpete_mod_filter_builtin(const char* choice);

/** @brief Return one of these filters by its place.
 *
 * @param i The place, from 0.
 * @return The filter, or NULL past the last. */
const openpete_filter_t* openpete_mod_filter_builtin_at(int i);

/** @brief Return the id under which the table, the log and the mark know the one that a choice draws with.
 *
 * The engine's read "built-in:jinc2"; no mod's id holds a colon, so a mod
 * of the same name stays apart from it.
 * @param choice The choice.
 * @return The mod's id, which lies in @p choice, or a constant string; NULL for nearest and bilinear. */
const char* openpete_mod_filter_choice_id(const char* choice);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_BUILTIN_H */
