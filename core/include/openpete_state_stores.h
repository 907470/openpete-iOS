/* core/include/openpete_state_stores.h - the host stores a savestate file
 * does not carry and a load must not leave as they were.
 *
 * Such a store was derived from guest state that the load replaces: the
 * song the host plays, a cache keyed by an SPU address, a picture that
 * stands for framebuffer texels. Each has one row, which says whether the
 * load rebuilds it from the restored state or drops it. The rows of core
 * stand in state_stores.c; a game adds its own through the runtime
 * descriptor (openpete_game_runtime_t.state_stores).
 *
 * The rows run at a load from a file, after every section is applied and
 * before the discontinuity broadcast (openpete_discontinuity.h), whose
 * subscribers may read a store. The in-memory restores of rewind and
 * runahead stay on this process's timeline and do not run them. */

#ifndef OPENPETE_STATE_STORES_H
#define OPENPETE_STATE_STORES_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "openpete_thread_roles.h"   /* OP_REQUIRES */

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a load does to a store. */
typedef enum {
    OPENPETE_STORE_REBUILD = 1,   /* its new content follows from the restored state */
    OPENPETE_STORE_DROP    = 2    /* it cannot; the store starts empty */
} openpete_state_store_kind_t;

/** @brief One store.
 *
 * The id names the state file: the hash of all its bytes, so two moments
 * with the same guest RAM and other VRAM, sound or drive have two ids. A
 * store that can only be dropped remembers under it what it held at a save,
 * and keeps what the same state finds unchanged at a load in the same
 * process. */
typedef struct openpete_state_store {
    const char* name;
    openpete_state_store_kind_t kind;
    void (*loaded)(uint64_t id) OP_SLOT(sim);   /* after a load */
    void (*saved)(uint64_t id) OP_SLOT(sim);    /* after a save to a file; NULL when it needs none */
} openpete_state_store_t;

/** @brief Return the id of a state file from its bytes in memory.
 *
 * @param img The file's bytes.
 * @param len Their number.
 * @return The id. */
uint64_t openpete_state_image_id(const void* img, size_t len);

/** @brief Read the id of a state file, the one openpete_state_image_id gives for its bytes.
 *
 * @param fp The file, open for reading; left at its end.
 * @param id Receives the id.
 * @return 0, or -1 when the file cannot be read. */
int openpete_state_file_id(FILE* fp, uint64_t* id) OP_REQUIRES(sim);

/** @brief Tell every store that has to know it that a state file was written from the running state.
 *
 * @param id The file's id. */
void openpete_state_stores_saved(uint64_t id) OP_REQUIRES(sim);

/** @brief Rebuild or drop every store after a state file replaced the running state.
 *
 * @param id The file's id. */
void openpete_state_stores_loaded(uint64_t id) OP_REQUIRES(sim);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_STATE_STORES_H */
