/* filter_mark_stub.c - the marks against a texture filter that stops the
 * graphics card (core/mods/mod_filter_mark.h), for tests that build the shader
 * registration without a file to keep them in: no pair is held, and none is
 * marked. */
#include "mod_filter_mark.h"

/** @brief Tell nobody of a held pair.
 *
 * @param filter Not read.
 * @param owner Not read. */
void openpete_texture_filter_pair_held(const char* filter, const char* owner) {
    (void)filter;
    (void)owner;
}

/** @brief Hold no pair.
 *
 * @param pair Not read.
 * @param id Not read.
 * @return 0. */
int openpete_mod_filter_mark_pair_holds(const char* pair, const char* id) {
    (void)pair;
    (void)id;
    return 0;
}

/** @brief Mark nothing.
 *
 * @param filter Not read.
 * @param pair Not read.
 * @return 1, as if it were marked. */
int openpete_mod_filter_mark_pair(const char* filter, const char* pair) {
    (void)filter;
    (void)pair;
    return 1;
}

/** @brief Take no note of a pair whose pipelines the driver has answered.
 *
 * @param pair Not read. */
void openpete_mod_filter_mark_pair_shown(const char* pair) { (void)pair; }
