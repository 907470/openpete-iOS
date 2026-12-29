/* tests/unit/state_ident_test.c - which state files the identity in their
 * header lets a build load (core/record/state_ident.c).
 *
 * A module compiled from the same disc by another recompiler build, compiler
 * or entry list has another codegen stamp and reads the same states. Another
 * disc, another layout number, another register file or a damaged field is
 * refused. The two hashed forms are pinned to values computed outside the
 * program (Python's hashlib), since files on players' disks carry them. */
#include "state_ident.h"
#include "openpete_recomp_module.h"
#include "sha256.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROM_A "fnv1a:88e7b8b0d76bd5d3"
#define ROM_B "fnv1a:8fce43053658ed81"
/* The stamps of two builds whose recompilers differ in their link time alone. */
#define CG_LINK_1 "fnv1a-9bef0677a0cc2145-O2-fno-strict-aliasing"
#define CG_LINK_2 "fnv1a-7ac0a44e8e2fd0de-O2-fno-strict-aliasing"
#define CG_NOW    "fnv1a-0123456789abcdef-O2-fno-strict-aliasing"

static int s_fail;

/** @brief Print a failed check and mark the test failed.
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    s_fail = 1;
}

/** @brief Fill an identity field from a source string spelled here, as the header holds it.
 * @param out Receives the field.
 * @param src The source string. */
static void field_of(char out[OPENPETE_STATE_HASH_LEN], const char* src) {
    uint8_t d[32];
    char hex[65];
    openpete_sha256_ctx c;
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, src, strlen(src));
    openpete_sha256_final(&c, d);
    openpete_sha256_hex(d, hex);
    memset(out, 0, OPENPETE_STATE_HASH_LEN);
    memcpy(out, hex, 30);
}

/** @brief Check whether a field hashed from a source string is admitted for the module (CG_NOW, ROM_A).
 * @param src The source string.
 * @param admitted The expected verdict.
 * @param what What was checked. */
static void check_src(const char* src, int admitted, const char* what) {
    char f[OPENPETE_STATE_HASH_LEN];
    field_of(f, src);
    check((state_ident_admit(f, CG_NOW, ROM_A) != NULL) == admitted, what);
}

/** @brief Check that a file of each released package loads under its own name, and only with its disc's game code. */
static void released(void) {
    static const struct { const char* stamp; const char* from; } k_files[] = {
        {"1070111964e8704c", "v0.5.0 or v0.5.1 for Linux, spyro-1"},
        {"e8021f58c6ef2c03", "v0.5.0 or v0.5.1 for Linux, spyro-2"},
        {"18e75c5bc32178d6", "v0.5.0 or v0.5.1 for Linux, spyro-3"},
        {"9bef0677a0cc2145", "v0.5.0 for Windows, spyro-1"},
        {"afec766cec828e58", "v0.5.0 for Windows, spyro-2"},
        {"f3a357dae12b08bb", "v0.5.0 for Windows, spyro-3"},
        {"7ac0a44e8e2fd0de", "v0.5.1 for Windows, spyro-1"},
        {"ae1cc920cd94c1e5", "v0.5.1 for Windows, spyro-2"},
        {"1f408012c181d648", "v0.5.1 for Windows, spyro-3"},
    };
    for (size_t i = 0; i < sizeof k_files / sizeof k_files[0]; i++) {
        char f[OPENPETE_STATE_HASH_LEN], src[160];
        snprintf(src, sizeof src, "stateabi:12|cg:fnv1a-%s-O2-fno-strict-aliasing|rom:" ROM_A, k_files[i].stamp);
        field_of(f, src);
        const char* from = state_ident_admit(f, CG_NOW, ROM_A);
        check(from && !strcmp(from, k_files[i].from), k_files[i].from);
        check(!state_ident_admit(f, CG_NOW, ROM_B), "a released file with another disc's game code is refused");
    }
}

/** @brief Run every case.
 * @return 0 when all hold. */
int main(void) {
    char a[OPENPETE_STATE_HASH_LEN], b[OPENPETE_STATE_HASH_LEN];

    state_ident_fill(a, ROM_A);
    check(state_ident_admit(a, CG_LINK_1, ROM_A) != NULL, "a state loads in the build that wrote it");
    check(state_ident_admit(a, CG_LINK_2, ROM_A) != NULL, "a state loads in a build whose recompiler has another link time");
    check(state_ident_admit(a, NULL, ROM_A) != NULL, "a state loads under a module with no codegen stamp");
    check(!state_ident_admit(a, CG_LINK_1, ROM_B), "a state of other game code is refused");
    check(!state_ident_admit(a, CG_LINK_1, ""), "a state of a disc's code is refused by a module that names none");
    check(!state_ident_admit(a, CG_LINK_1, NULL), "and by one whose stamp is missing");
    for (int i = 0; i < 30; i++) {
        memcpy(b, a, sizeof b);
        b[i] = b[i] == '0' ? '1' : '0';
        check(!state_ident_admit(b, CG_LINK_1, ROM_A), "a field with one digit changed is refused");
    }
    memcpy(b, a, sizeof b);
    b[31] = 1;
    check(!state_ident_admit(b, CG_LINK_1, ROM_A), "a field with a byte after its digits is refused");
    memset(b, 0, sizeof b);
    check(!state_ident_admit(b, CG_LINK_1, ROM_A), "an empty field is refused");

    check(OPENPETE_STATE_ABI == 12u && OPENPETE_RECOMP_ABI_VERSION == 1u, "the strings below spell the current numbers");
    check_src("state:2|abi:12|module:1|rom:" ROM_A, 1, "the current form is the one spelled here");
    check_src("state:2|abi:11|module:1|rom:" ROM_A, 0, "an older layout is refused");
    check_src("state:2|abi:13|module:1|rom:" ROM_A, 0, "a newer layout is refused");
    check_src("state:2|abi:12|module:2|rom:" ROM_A, 0, "another register file is refused");
    check_src("stateabi:12|cg:" CG_NOW "|rom:" ROM_A, 1, "a file naming this module's codegen stamp loads");
    check_src("stateabi:12|cg:fnv1a-0000000000000000-O2-fno-strict-aliasing|rom:" ROM_A, 0,
              "a file naming an unknown module's stamp is refused");
    check_src("stateabi:11|cg:" CG_NOW "|rom:" ROM_A, 0, "a file of an older layout naming this module is refused");
    check_src("stateabi:12|cg:" CG_NOW "|rom:" ROM_B, 0, "a file of other game code naming this module is refused");

    state_ident_fill(a, ROM_A);
    check(!strcmp(a, "292864d8734bc6f926c3d1ceb216ce"), "the current form's value");
    state_ident_fill_stamped(a, "fnv1a-1070111964e8704c-O2-fno-strict-aliasing", ROM_A);
    check(!strcmp(a, "e4273b41a0578e9ab096c4d23daff7"), "the value a file written by v0.5.1 carries");

    released();
    check_src("stateabi:11|cg:" CG_LINK_2 "|rom:" ROM_A, 0, "a released stamp under an older layout is refused");

    if (!s_fail) printf("state_ident_test: PASS\n");
    return s_fail;
}
