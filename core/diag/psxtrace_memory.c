/* core/diag/psxtrace_memory.c - the RAM no region holds, compared by one hash
 * per record.
 *
 * `<trace>.mem` names up to MEMORY_SPANS pieces of main RAM and holds, for
 * every record, the hash the reference's bytes there had at the anchor
 * (FNV-1a over 32-bit words, the pieces in the header's order). openpete
 * hashes the same pieces of its own RAM. The hash tells that something
 * differs and not where: OPENPETE_PSXTRACE_RAM_DUMP writes openpete's RAM at
 * a record. SDL-free so tests/unit compiles it directly. */

#include "openpete_psxtrace.h"
#include "openpete_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FNV_BASIS 0xCBF29CE484222325ull
#define FNV_PRIME 0x100000001B3ull
#define KSEG0     0x80000000u
#define RAM_BYTES 0x200000u

/** @brief Read the pieces from the sidecar's first line.
 * @param m Receives them.
 * @param line The line, with ` LOW:HIGH` for each piece at its end.
 * @return 0 when there is a piece and each is word-aligned RAM, else -1. */
static int memory_spans_read(openpete_memory_rows_t* m, const char* line) {
    int at = 0;
    if (sscanf(line, "psxtrace-mem 1 build=%*40s fold=fnv1a64-u32%n", &at) != 0 || at == 0) return -1;
    unsigned low, high;
    int n = 0;
    for (const char* p = line + at; sscanf(p, " %x:%x%n", &low, &high, &n) == 2; p += n) {
        if (m->spans == OPENPETE_MEMORY_SPANS || low < KSEG0 || high > KSEG0 + RAM_BYTES || low >= high || ((low | high) & 3u)) return -1;
        m->low[m->spans] = low - KSEG0;
        m->high[m->spans++] = high - KSEG0;
    }
    return m->spans ? 0 : -1;
}

/** @brief Read the rows, which must number the golden's records from 0 without a gap.
 * @param m Receives the hashes.
 * @param fp The sidecar, past its first line.
 * @return 0 when every record has its row, else -1. */
static int memory_rows_read(openpete_memory_rows_t* m, FILE* fp) {
    char line[128];
    uint32_t n = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] == '#') continue;
        unsigned idx, rec;
        unsigned long long hash;
        if (sscanf(line, "%u %u %16llx", &idx, &rec, &hash) != 3 || n == m->records || idx != n || rec != n) return -1;
        m->hash[n++] = hash;
    }
    return n == m->records ? 0 : -1;
}

int openpete_memory_rows_open(openpete_memory_rows_t* m, const char* trace, uint32_t records) {
    char path[4096], line[512];
    memset(m, 0, sizeof(*m));
    snprintf(path, sizeof(path), "%s.mem", trace);
    FILE* fp = fopen(path, "rb");
    if (!fp) return 0;
    m->records = records;
    m->hash = (uint64_t*)calloc(records ? records : 1u, sizeof(uint64_t));
    const int bad = !m->hash || !fgets(line, sizeof(line), fp) || memory_spans_read(m, line) || memory_rows_read(m, fp);
    fclose(fp);
    if (bad) {
        OPL_ERROR_F("psxtrace", "memory: %s does not hold one hash for each of %u records over pieces of RAM", path, records);
        openpete_memory_rows_close(m);
        return -1;
    }
    uint32_t bytes = 0;
    for (uint32_t s = 0; s < m->spans; s++) bytes += m->high[s] - m->low[s];
    OPL_INFO_F("psxtrace", "schedule: memory: %u hashes over %u pieces of RAM, %u bytes", records, m->spans, bytes);
    return 1;
}

uint64_t openpete_memory_hash(const openpete_memory_rows_t* m, const uint8_t* ram) {
    uint64_t h = FNV_BASIS;
    for (uint32_t s = 0; s < m->spans; s++) {
        for (uint32_t at = m->low[s]; at < m->high[s]; at += 4u) {
            uint32_t w;
            memcpy(&w, ram + at, 4);
            h = (h ^ w) * FNV_PRIME;
        }
    }
    return h;
}

int openpete_memory_rows_compare(openpete_memory_rows_t* m, uint32_t record, const uint8_t* ram) {
    if (!m->hash) return 1;
    const int equal = record < m->records && openpete_memory_hash(m, ram) == m->hash[record];
    m->compared++;
    if (equal) return 1;
    if (m->differed++ == 0) m->first = record;
    m->last = record;
    return 0;
}

void openpete_memory_rows_close(openpete_memory_rows_t* m) {
    free(m->hash);
    m->hash = NULL;
}
