/* core/record/state_ident.c - the content identity in a state file's header
 * (state_ident.h). */
#include "state_ident.h"
#include "openpete_recomp_module.h"
#include "sha256.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/** @brief Hash an identity's source string into the header field: 30 hex digits of its SHA-256, then zeros.
 *
 * @param out Receives the field.
 * @param src The source string. */
static void ident_hash(char out[OPENPETE_STATE_HASH_LEN], const char* src) {
    uint8_t digest[32];
    openpete_sha256_ctx c;
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, src, strlen(src));
    openpete_sha256_final(&c, digest);

    memset(out, 0, OPENPETE_STATE_HASH_LEN);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < (OPENPETE_STATE_HASH_LEN - 1) / 2; ++i) {
        out[i * 2]     = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0xF];
    }
}

void state_ident_fill(char out[OPENPETE_STATE_HASH_LEN], const char* rom) {
    char src[512];
    snprintf(src, sizeof src, "state:2|abi:%u|module:%u|rom:%s", OPENPETE_STATE_ABI,
             OPENPETE_RECOMP_ABI_VERSION, rom ? rom : "?");
    ident_hash(out, src);
}

void state_ident_fill_stamped(char out[OPENPETE_STATE_HASH_LEN], const char* cg, const char* rom) {
    char src[512];
    snprintf(src, sizeof src, "stateabi:%u|cg:%s|rom:%s", OPENPETE_STATE_ABI, cg ? cg : "?", rom ? rom : "?");
    ident_hash(out, src);
}

const char* state_ident_admit(const char have[OPENPETE_STATE_HASH_LEN], const char* cg, const char* rom) {
    char want[OPENPETE_STATE_HASH_LEN];
    state_ident_fill(want, rom);
    if (memcmp(have, want, sizeof want) == 0) return "this layout and disc";
    state_ident_fill_stamped(want, cg, rom);
    if (memcmp(have, want, sizeof want) == 0) return "this module's codegen stamp";
    return NULL;
}
