/* tests/unit/psxtrace_events_test.c - which words a run takes from the
 * reference's event table, and which tables it refuses.
 *
 * Works on openpete's own kernel seed: the reference's table is that seed
 * with single words changed. argv[1] is a path to write the sidecar beside. */
#include "openpete_psxtrace.h"
#include "psx_bios_kernel_seed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABLE 0xE028u
#define WORDS 154u

static uint8_t s_ram[0x200000], s_before[0x200000];
static int     s_fail = 0;
/* What a case changes in openpete's own kernel, and in the sidecar's addresses. */
static uint32_t s_used_entry = 0, s_table_bytes = 0, s_wrong_row = ~0u, s_late_row = ~0u, s_table_at = TABLE;

/** @brief Print a failed check and mark the test failed.
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    s_fail = 1;
}

/** @brief Read a word of the test's RAM.
 * @param at Its offset.
 * @return The word. */
static uint32_t ram_word(uint32_t at) {
    uint32_t v;
    memcpy(&v, s_ram + at, 4);
    return v;
}

/** @brief Set a word of the test's RAM.
 * @param at Its offset.
 * @param v The word. */
static void ram_set(uint32_t at, uint32_t v) { memcpy(s_ram + at, &v, 4); }

/** @brief Fill RAM with the kernel's seed, one more entry in use or another table size where the case asks for it. */
static void seed(void) {
    memset(s_ram, 0, sizeof(s_ram));
    for (unsigned i = 0; i < g_psx_kernel_seed_count; i++)
        memcpy(s_ram + g_psx_kernel_seed[i].addr, g_psx_kernel_seed[i].words, g_psx_kernel_seed[i].count * 4u);
    if (s_used_entry) ram_set(TABLE + (s_used_entry * 7u + 1u) * 4u, 0x1000u);
    ram_set(0x120u, 0xA0000000u + s_table_at);
    if (s_table_bytes) ram_set(0x124u, s_table_bytes == ~0u ? 0u : s_table_bytes);
}

/* One changed word of the reference's table. */
typedef struct { uint32_t word, value; } change_t;

/** @brief Write a sidecar of the seeded table with changed words, then seed RAM again and take it.
 * @param trace The golden's path.
 * @param changes The changed words, by their index in the table.
 * @param n Their count.
 * @param rows Rows to write: WORDS for a whole table.
 * @param header The first line.
 * @param from The index the first row carries.
 * @return What openpete_psxtrace_take_events returned. */
static int take(const char* trace, const change_t* changes, int n, uint32_t rows, const char* header, uint32_t from) {
    char path[4096];
    snprintf(path, sizeof(path), "%s.evcb", trace);
    seed();
    FILE* f = fopen(path, "wb");
    if (!f) exit(2);
    fprintf(f, "%s\n# idx rec addr value\n", header);
    for (uint32_t i = 0; i < rows; i++) {
        uint32_t v = ram_word(s_table_at + i * 4u);
        for (int c = 0; c < n; c++)
            if (changes[c].word == i) v = changes[c].value;
        fprintf(f, "%u %u 0x%08X 0x%08X\n", i + from, i == s_late_row ? 1u : 0u, 0xA0000000u + s_table_at + i * 4u + (i == s_wrong_row ? 4u : 0u), v);
    }
    fprintf(f, "# words=%u\n", rows);
    fclose(f);
    memcpy(s_before, s_ram, sizeof(s_ram));
    const int got = openpete_psxtrace_take_events(trace, s_ram);
    remove(path);
    return got;
}

#define HEADER "psxtrace-evcb 1 build=0123456789012345678901234567890123456789 table=0xA000E028 bytes=616"

/** @brief Run every case.
 * @param argc Argument count.
 * @param argv argv[1] is the path the sidecar is written beside.
 * @return 0 when all hold. */
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const char* trace = argv[1];
    seed();
    memcpy(s_before, s_ram, sizeof(s_ram));
    check(openpete_psxtrace_take_events(trace, s_ram) == 0 && !memcmp(s_ram, s_before, sizeof(s_ram)), "without the sidecar nothing is done");

    check(take(trace, NULL, 0, WORDS, HEADER, 0) == 1 && !memcmp(s_ram, s_before, sizeof(s_ram)), "an equal table is taken and changes nothing");

    /* Entries 17 and 21 are free and hold leftovers; 6 is free and holds none. */
    const change_t spare[] = {{17 * 7 + 2, 0x11111111u}, {21 * 7 + 6, 0x22222222u}, {6 * 7, 0x33333333u}};
    check(take(trace, spare, 3, WORDS, HEADER, 0) == 1, "leftovers are taken");
    for (int i = 0; i < 3; i++) {
        check(ram_word(TABLE + spare[i].word * 4u) == spare[i].value, "a leftover word is in RAM");
        memcpy(s_ram + TABLE + spare[i].word * 4u, s_before + TABLE + spare[i].word * 4u, 4);
    }
    check(!memcmp(s_ram, s_before, sizeof(s_ram)), "no other word changed");

    const struct { const char* what; change_t change[2]; int n; } refused[] = {
        {"a word of an entry in use", {{1 * 7 + 2, 0x21u}, {0, 0}}, 1},
        {"an entry only the reference uses", {{17 * 7 + 1, 0x2000u}, {0, 0}}, 1},
        {"an entry only the reference uses, by its status's upper half", {{17 * 7 + 1, 0x20000u}, {0, 0}}, 1},
        {"an entry only openpete uses", {{4 * 7 + 1, 0u}, {0, 0}}, 1},
        {"a used entry's word after a leftover", {{6 * 7, 5u}, {4 * 7 + 2, 5u}}, 2},
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
        check(take(trace, refused[i].change, refused[i].n, WORDS, HEADER, 0) == -1 && !memcmp(s_ram, s_before, sizeof(s_ram)), refused[i].what);

    /* Entry 20 in use on both sides, after a free one that holds a leftover. */
    s_used_entry = 20;
    const change_t late[] = {{17 * 7 + 2, 5u}, {20 * 7 + 2, 5u}};
    check(take(trace, late, 2, WORDS, HEADER, 0) == -1 && !memcmp(s_ram, s_before, sizeof(s_ram)), "nothing is written when a later entry is refused");
    check(take(trace, late, 1, WORDS, HEADER, 0) == 1, "the same table without the later change is taken");
    s_used_entry = 0;

    s_wrong_row = 100;
    check(take(trace, NULL, 0, WORDS, HEADER, 0) == -1, "a row of another address");
    s_wrong_row = ~0u;
    s_late_row = 100;
    check(take(trace, NULL, 0, WORDS, HEADER, 0) == -1, "a row of a later record");
    s_late_row = ~0u;
    check(take(trace, NULL, 0, WORDS - 1u, HEADER, 0) == -1, "a missing row");
    check(take(trace, NULL, 0, WORDS + 1u, HEADER, 0) == -1, "an extra row");
    check(take(trace, NULL, 0, WORDS, HEADER, 1) == -1, "rows that do not start at 0");
    check(take(trace, NULL, 0, WORDS, "psxtrace-evcb 1 build=0 table=0xA000E044 bytes=616", 0) == -1, "a table elsewhere");
    check(take(trace, NULL, 0, WORDS, "psxtrace-evcb 1 build=0 table=0xA000E028 bytes=588", 0) == -1, "a table of another size");
    check(take(trace, NULL, 0, WORDS, "psxtrace-vsync 3 build=0", 0) == -1, "another sidecar");

    /* A kernel whose own table has no usable size; the sidecar agrees with it. */
    const struct { uint32_t own, bytes; } sizes[] = {{~0u, 0u}, {620u, 620u}, {1960u, 1960u}};
    for (int i = 0; i < 3; i++) {
        char header[128];
        snprintf(header, sizeof(header), "psxtrace-evcb 1 build=0 table=0xA000E028 bytes=%u", sizes[i].bytes);
        s_table_bytes = sizes[i].own;
        check(take(trace, NULL, 0, sizes[i].bytes / 4u, header, 0) == -1, "openpete's table has no usable size");
    }
    s_table_bytes = 0;
    s_table_at = 0xFF00u;
    check(take(trace, NULL, 0, WORDS, "psxtrace-evcb 1 build=0 table=0xA000FF00 bytes=616", 0) == -1, "openpete's table leaves the kernel's RAM");
    if (!s_fail) printf("psxtrace_events_test: PASS\n");
    return s_fail;
}
