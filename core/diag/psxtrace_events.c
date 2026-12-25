/* core/diag/psxtrace_events.c - the kernel's event table as the reference
 * held it at the game's first instruction.
 *
 * The table's entries that no event uses hold what the BIOS boot left in
 * that memory before the kernel laid the table there. Those words differ
 * between references, and a golden hashes the whole table, so they are part
 * of the state a run starts from, like the seed of the random numbers.
 * `<trace>.evcb` holds every word of the table. An entry both sides mark free
 * (status 0) takes the reference's words; in every other entry each word must
 * be the one openpete's own table holds (core/psx/psx_bios_kernel_seed.c).
 * SDL-free so tests/unit compiles it directly. */

#include "openpete_psxtrace.h"
#include "openpete_log.h"

#include <stdio.h>
#include <string.h>

/* The kernel's table of tables holds the event table's address and size. */
#define EVENT_TABLE_AT    0x120u
#define EVENT_ENTRY_WORDS 7u
#define EVENT_STATUS_WORD 1u
#define EVENT_WORDS_MAX   (EVENT_ENTRY_WORDS * 64u)
#define KERNEL_RAM_MASK   0x1FFFFFu
#define KERNEL_RAM_END    0x10000u

/** @brief Read a little-endian word of guest RAM.
 * @param ram Guest RAM.
 * @param at The word's offset.
 * @return The word. */
static uint32_t word_at(const uint8_t* ram, uint32_t at) {
    uint32_t v;
    memcpy(&v, ram + at, 4);
    return v;
}

/** @brief Read the rows of an `.evcb` sidecar, which must name every word of the table once, in order.
 * @param fp The open sidecar.
 * @param table The table's address in openpete's kernel.
 * @param words The words the table holds.
 * @param out Receives the words.
 * @return 0 when every word was read, -1 when a row is missing, extra or names another address. */
static int event_words_read(FILE* fp, uint32_t table, uint32_t words, uint32_t* out) {
    char line[128];
    unsigned at = 0, bytes = 0, n = 0;
    if (!fgets(line, sizeof(line), fp) || sscanf(line, "psxtrace-evcb 1 build=%*40s table=%x bytes=%u", &at, &bytes) != 2 ||
        at != table || bytes != words * 4u)
        return -1;
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] == '#') continue;
        unsigned idx, rec, addr, value;
        if (sscanf(line, "%u %u %x %x", &idx, &rec, &addr, &value) != 4 || n == words || idx != n || rec != 0u || addr != table + n * 4u) return -1;
        out[n++] = value;
    }
    return n == words ? 0 : -1;
}

int openpete_psxtrace_take_events(const char* trace, uint8_t* ram) {
    char path[4096];
    snprintf(path, sizeof(path), "%s.evcb", trace);
    FILE* fp = fopen(path, "rb");
    if (!fp) return 0;
    const uint32_t table = word_at(ram, EVENT_TABLE_AT), words = word_at(ram, EVENT_TABLE_AT + 4u) / 4u, base = table & KERNEL_RAM_MASK;
    uint32_t theirs[EVENT_WORDS_MAX];
    const int sized = words != 0u && words <= EVENT_WORDS_MAX && words % EVENT_ENTRY_WORDS == 0u && base + words * 4u <= KERNEL_RAM_END;
    const int unread = !sized || event_words_read(fp, table, words, theirs);
    fclose(fp);
    if (unread) {
        OPL_ERROR_F("psxtrace", "event table: %s does not hold the %u words at 0x%08X", path, words, table);
        return -1;
    }
    uint32_t free_entries = 0, taken = 0, from = 0;
    for (uint32_t e = 0; e < words; e += EVENT_ENTRY_WORDS) {
        const int is_free = theirs[e + EVENT_STATUS_WORD] == 0u && word_at(ram, base + (e + EVENT_STATUS_WORD) * 4u) == 0u;
        const uint32_t before = taken;
        for (uint32_t w = e; w < e + EVENT_ENTRY_WORDS; w++) {
            const uint32_t ours = word_at(ram, base + w * 4u);
            if (ours == theirs[w]) continue;
            if (!is_free) {
                OPL_ERROR_F("psxtrace", "event table: 0x%08X holds 0x%08X in the reference and 0x%08X here, and its entry is in use",
                            table + w * 4u, theirs[w], ours);
                return -1;
            }
            taken++;
        }
        free_entries += is_free ? 1u : 0u;
        from += taken != before ? 1u : 0u;
    }
    /* Nothing is written before the whole table was accepted. */
    memcpy(ram + base, theirs, (size_t)words * 4u);
    OPL_INFO_F("psxtrace", "schedule: event table: %u words taken from %u free entries of %u, %u entries in use equal", taken, from, free_entries,
               words / EVENT_ENTRY_WORDS - free_entries);
    return 1;
}
