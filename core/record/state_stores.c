/* core/record/state_stores.c - see openpete_state_stores.h. */

#include "openpete_state_stores.h"

#include "game_extras.h"
#include "openpete_log.h"

#include <stddef.h>

#define XXH_INLINE_ALL
#include "xxhash.h"

uint64_t openpete_state_image_id(const void* img, size_t len) {
    return (uint64_t)XXH3_64bits(img, len);
}

int openpete_state_file_id(FILE* fp, uint64_t* id) OP_REQUIRES(sim) {
    static uint8_t s_buf[1 << 16] OP_GUARDED_BY(sim);
    XXH3_state_t* h = XXH3_createState();
    if (!h) return -1;
    size_t n;
    int bad = XXH3_64bits_reset(h) != XXH_OK || fseek(fp, 0, SEEK_SET) != 0;
    while (!bad && (n = fread(s_buf, 1, sizeof s_buf, fp)) > 0) bad = XXH3_64bits_update(h, s_buf, n) != XXH_OK;
    *id = (uint64_t)XXH3_64bits_digest(h);
    XXH3_freeState(h);
    return bad || ferror(fp) ? -1 : 0;
}

/** @brief Run one table's rows for a load, counting each kind.
 *
 * @param s The rows.
 * @param n Their count.
 * @param id The state's id.
 * @param count Receives the rows run, by kind. */
static void run_loaded(const openpete_state_store_t* s, int n, uint64_t id, int count[3]) OP_REQUIRES(sim) {
    for (int i = 0; i < n; i++) {
        s[i].loaded(id);
        count[s[i].kind]++;
    }
}

void openpete_state_stores_saved(uint64_t id) OP_REQUIRES(sim) {
    int n = 0;
    const openpete_state_store_t* game = game_state_stores(&n);
    for (int i = 0; i < n; i++)
        if (game[i].saved) game[i].saved(id);
}

void openpete_state_stores_loaded(uint64_t id) OP_REQUIRES(sim) {
    int n = 0, count[3] = {0, 0, 0};
    const openpete_state_store_t* game = game_state_stores(&n);
    run_loaded(game, n, id, count);
    OPL_INFO_F("savestate", "host stores after the load: %d rebuilt, %d dropped",
               count[OPENPETE_STORE_REBUILD], count[OPENPETE_STORE_DROP]);
}
