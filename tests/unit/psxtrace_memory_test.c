/* tests/unit/psxtrace_memory_test.c - the RAM a golden's `.mem` rows compare,
 * and the sidecars that are refused. argv[1] is a path to write beside. */
#include "openpete_psxtrace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t s_ram[0x200000];
static int     s_fail = 0;

/** @brief Print a failed check and mark the test failed.
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    s_fail = 1;
}

/** @brief Write a sidecar and open it.
 * @param m Receives the rows.
 * @param trace The golden's path.
 * @param text The sidecar's text.
 * @param records The golden's record count.
 * @return What openpete_memory_rows_open returned. */
static int opened(openpete_memory_rows_t* m, const char* trace, const char* text, uint32_t records) {
    char path[4096];
    snprintf(path, sizeof(path), "%s.mem", trace);
    FILE* f = fopen(path, "wb");
    if (!f) exit(2);
    fputs(text, f);
    fclose(f);
    const int got = openpete_memory_rows_open(m, trace, records);
    remove(path);
    return got;
}

#define HEAD "psxtrace-mem 1 build=0123456789012345678901234567890123456789 fold=fnv1a64-u32"
#define PIECES " 0x80001000:0x80001004 0x80001008:0x8000100C 0x80001010:0x80001014 0x80001018:0x8000101C"
#define ROWS "\n# idx rec hash\n0 0 0000000000000001\n1 1 0000000000000002\n# rows=2 records=2\n"

/** @brief Run every case.
 * @param argc Argument count.
 * @param argv argv[1] is the path the sidecar is written beside.
 * @return 0 when all hold. */
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const char* trace = argv[1];
    openpete_memory_rows_t m;
    check(openpete_memory_rows_open(&m, trace, 2) == 0 && openpete_memory_rows_compare(&m, 0, s_ram) == 1 && m.compared == 0,
          "without the sidecar nothing is compared");

    /* Two pieces of two words and one: the words 1, 2 and 3. The hash is
     * FNV-1a's, folded by hand over three 32-bit words. */
    check(opened(&m, trace, HEAD " 0x80001000:0x80001008 0x801FFFFC:0x80200000" ROWS, 2) == 1 && m.spans == 2, "a sound sidecar is read");
    const uint32_t words[3] = {1u, 2u, 3u};
    memcpy(s_ram + 0x1000, words, 8);
    memcpy(s_ram + 0x1FFFFC, words + 2, 4);
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < 3; i++) h = (h ^ words[i]) * 0x100000001B3ull;
    check(openpete_memory_hash(&m, s_ram) == h, "the words of the pieces are hashed in order");
    m.hash[0] = m.hash[1] = h;
    check(openpete_memory_rows_compare(&m, 0, s_ram) == 1, "equal RAM is equal");
    const uint32_t outside[] = {0xFFF, 0x1008, 0x1FFFFB};
    for (int i = 0; i < 3; i++) {
        s_ram[outside[i]] ^= 1;
        check(openpete_memory_rows_compare(&m, 1, s_ram) == 1, "a byte beside a piece does not count");
        s_ram[outside[i]] ^= 1;
    }
    check(m.compared == 4 && m.differed == 0, "every compare is counted");
    const uint32_t inside[] = {0x1000, 0x1007, 0x1FFFFC, 0x1FFFFF};
    for (int i = 0; i < 4; i++) {
        s_ram[inside[i]] ^= 1;
        check(openpete_memory_rows_compare(&m, 1, s_ram) == 0, "the first and last byte of each piece count");
        s_ram[inside[i]] ^= 1;
    }
    check(openpete_memory_rows_compare(&m, 0, s_ram) == 1 && m.differed == 4 && m.first == 1 && m.last == 1, "differences are counted with their records");
    check(openpete_memory_rows_compare(&m, 2, s_ram) == 0 && m.differed == 5 && m.first == 1 && m.last == 2, "a record past the rows differs");
    openpete_memory_rows_close(&m);

    /* Eight records over a piece of 32 words: a flipped bit in any byte of it
     * is seen at every record, and a reference hash of 0 equals nothing. */
    char many[1024];
    int at = snprintf(many, sizeof(many), "%s 0x80001000:0x80001080\n", HEAD);
    for (int i = 0; i < 8; i++) at += snprintf(many + at, sizeof(many) - (size_t)at, "%d %d 0000000000000001\n", i, i);
    check(opened(&m, trace, many, 8) == 1, "eight records are read");
    for (uint32_t i = 0; i < 0x80; i++) s_ram[0x1000 + i] = (uint8_t)(i * 7u + 1u);
    h = openpete_memory_hash(&m, s_ram);
    for (uint32_t r = 0; r < 8; r++) {
        m.hash[r] = h;
        check(openpete_memory_rows_compare(&m, r, s_ram) == 1, "each record is compared with its own row");
        for (uint32_t i = 0; i < 0x80; i++) {
            s_ram[0x1000 + i] ^= 0x10;
            check(openpete_memory_rows_compare(&m, r, s_ram) == 0, "every byte of every word counts at every record");
            s_ram[0x1000 + i] ^= 0x10;
        }
        m.hash[r] = 0;
        check(openpete_memory_rows_compare(&m, r, s_ram) == 0, "a hash of 0 is compared like any other");
    }
    openpete_memory_rows_close(&m);

    check(opened(&m, trace, HEAD PIECES PIECES PIECES ROWS, 2) == 1 && m.spans == OPENPETE_MEMORY_SPANS, "as many pieces as there is room for");
    openpete_memory_rows_close(&m);

    const struct { const char *what, *text; } refused[] = {
        {"no piece", HEAD ROWS},
        {"a piece that is not aligned", HEAD " 0x80001002:0x80001008" ROWS},
        {"an end that is not aligned", HEAD " 0x80001000:0x80001006" ROWS},
        {"an empty piece", HEAD " 0x80001000:0x80001000" ROWS},
        {"a piece past RAM", HEAD " 0x80001000:0x80200004" ROWS},
        {"a piece below RAM", HEAD " 0x1000:0x80001000" ROWS},
        {"too many pieces", HEAD PIECES PIECES PIECES " 0x80001000:0x80001004" ROWS},
        {"another fold", "psxtrace-mem 1 build=0 fold=fnv1a64-u8 0x80001000:0x80001008" ROWS},
        {"another sidecar", "psxtrace-vsync 3 build=0 0x80001000:0x80001008" ROWS},
        {"an empty file", ""},
        {"a missing row", HEAD " 0x80001000:0x80001008\n0 0 0000000000000001\n"},
        {"an extra row", HEAD " 0x80001000:0x80001008\n0 0 0000000000000001\n1 1 0000000000000001\n2 2 0000000000000001\n"},
        {"a row of another record", HEAD " 0x80001000:0x80001008\n0 0 0000000000000001\n1 2 0000000000000001\n"},
        {"a row of another number", HEAD " 0x80001000:0x80001008\n0 0 0000000000000001\n2 1 0000000000000001\n"},
        {"a row without a hash", HEAD " 0x80001000:0x80001008\n0 0 0000000000000001\n1 1\n"},
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
        check(opened(&m, trace, refused[i].text, 2) == -1 && m.hash == NULL, refused[i].what);
    if (!s_fail) printf("psxtrace_memory_test: PASS\n");
    return s_fail;
}
