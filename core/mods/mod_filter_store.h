/* mod_filter_store.h - the files of mods' texture filters, read, checked
 * (mod_filter_source.h) and kept for the session.
 *
 * A file is known by its bytes and by the keys of its [[filter]] block that
 * the check depends on, so an unchanged file is checked once, whichever mod
 * or load asks, and an edited one is another. The next start takes the result
 * from the disk (mod_filter_result.h). What is kept is never freed: a
 * drawn scene and a pipeline may hold a filter after its mod is gone. */
#ifndef OPENPETE_MOD_FILTER_STORE_H
#define OPENPETE_MOD_FILTER_STORE_H

#include "mod_files.h"
#include "mod_filter.h"
#include "mod_filter_source.h"
#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What there is to say of a file. */
typedef struct {
    int  line;       /* the refusal's line of the file, 0 for the file as a whole */
    char why[400];   /* the refusal, "" for none                                  */
    openpete_mod_filter_notes_t notes;
} openpete_mod_filter_report_t;

/** @brief Read and check the file of one [[filter]] block, or return what an equal one gave before.
 *
 * Any thread; the prepare worker calls it so that the entry finds the
 * result. The compiler recurses with the file's expressions: the calling
 * thread needs 512 KB of stack. Logs nothing.
 * @param at The mod's directories; what the check comes to is kept in its folder.
 * @param row The block.
 * @param said Receives what there is to say.
 * @return The filter, or NULL when it is refused. */
const openpete_filter_t* openpete_mod_filter_load(const openpete_mod_files_t* at, const openpete_mod_filter_t* row,
                                                  openpete_mod_filter_report_t* said);

/** @brief Return how many files were checked, those of equal bytes and keys counted once.
 *
 * @return The count since the start. */
unsigned openpete_mod_filter_checks(void);

/** @brief Return how many files had a result on the disk (mod_filter_result.h) and so were not checked, counted as openpete_mod_filter_checks counts.
 *
 * @return The count since the start. */
unsigned openpete_mod_filter_remembered(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_STORE_H */
