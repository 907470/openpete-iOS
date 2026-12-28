/* mod_filter_store.h - the files of mods' texture filters, read, checked
 * (mod_filter_source.h) and kept for the session.
 *
 * A file is known by its bytes and by the keys of its [[filter]] block that
 * the check depends on, so an unchanged file is checked once, whichever mod
 * or load asks, and an edited one is another. What is kept is never freed: a
 * drawn scene and a pipeline may hold a filter after its mod is gone. */
#ifndef OPENPETE_MOD_FILTER_STORE_H
#define OPENPETE_MOD_FILTER_STORE_H

#include "mod_filter.h"
#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Read and check the file of one [[filter]] block, or return what an equal one gave before.
 *
 * Any thread; the prepare worker calls it so that the entry finds the
 * result. The compiler recurses with the file's expressions: the calling
 * thread needs 512 KB of stack. Logs nothing.
 * @param mod_dir The mod's folder.
 * @param row The block.
 * @param line Receives the refusal's line of the file, 0 for the file as a whole.
 * @param why Receives the refusal, "" for none.
 * @param cap Size of @p why.
 * @return The filter, or NULL when it is refused. */
const openpete_filter_t* openpete_mod_filter_load(const char* mod_dir, const openpete_mod_filter_t* row,
                                                          int* line, char* why, size_t cap);

/** @brief Return how many files were checked, those of equal bytes and keys counted once.
 *
 * @return The count since the start. */
unsigned openpete_mod_filter_checks(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_STORE_H */
