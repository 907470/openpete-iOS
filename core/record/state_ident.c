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

/* The codegen stamps of the released packages whose states this layout reads:
 * v0.5.0 and v0.5.1 named their module in the identity. The layout number is
 * hashed too, so no row matches under another one, and the assertion has the
 * table deleted with the bump. */
typedef char state_ident_released_layout_check[OPENPETE_STATE_ABI == 12u ? 1 : -1];
static const struct { const char* cg; const char* from; } k_released[] = {
    {"fnv1a-1070111964e8704c-O2-fno-strict-aliasing", "v0.5.0 or v0.5.1 for Linux, spyro-1"},
    {"fnv1a-e8021f58c6ef2c03-O2-fno-strict-aliasing", "v0.5.0 or v0.5.1 for Linux, spyro-2"},
    {"fnv1a-18e75c5bc32178d6-O2-fno-strict-aliasing", "v0.5.0 or v0.5.1 for Linux, spyro-3"},
    {"fnv1a-9bef0677a0cc2145-O2-fno-strict-aliasing", "v0.5.0 for Windows, spyro-1"},
    {"fnv1a-afec766cec828e58-O2-fno-strict-aliasing", "v0.5.0 for Windows, spyro-2"},
    {"fnv1a-f3a357dae12b08bb-O2-fno-strict-aliasing", "v0.5.0 for Windows, spyro-3"},
    {"fnv1a-7ac0a44e8e2fd0de-O2-fno-strict-aliasing", "v0.5.1 for Windows, spyro-1"},
    {"fnv1a-ae1cc920cd94c1e5-O2-fno-strict-aliasing", "v0.5.1 for Windows, spyro-2"},
    {"fnv1a-1f408012c181d648-O2-fno-strict-aliasing", "v0.5.1 for Windows, spyro-3"},
};

const char* state_ident_admit(const char have[OPENPETE_STATE_HASH_LEN], const char* cg, const char* rom) {
    char want[OPENPETE_STATE_HASH_LEN];
    state_ident_fill(want, rom);
    if (memcmp(have, want, sizeof want) == 0) return "this layout and disc";
    state_ident_fill_stamped(want, cg, rom);
    if (memcmp(have, want, sizeof want) == 0) return "this module's codegen stamp";
    for (size_t i = 0; i < sizeof k_released / sizeof k_released[0]; i++) {
        state_ident_fill_stamped(want, k_released[i].cg, rom);
        if (memcmp(have, want, sizeof want) == 0) return k_released[i].from;
    }
    return NULL;
}
