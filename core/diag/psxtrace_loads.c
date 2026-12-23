/* core/diag/psxtrace_loads.c - when a golden's own reads allow a region to
 * differ: the load windows.
 *
 * Inside a level load the two sides fill the same memory at different
 * moments, so their regions differ until the load is over. The golden says
 * when that is: `<trace>.loads` holds every CdRead with its record and its
 * VBLANK, and either the VBLANK it completed at or, for a game whose reads
 * leave no completion, the sector count, which the drive's data rate turns
 * into a time. A read's window runs from the record it was issued in to the
 * last record stamped within OPENPETE_LOAD_SLACK_VBL of the read's end. A
 * divergence outside every window is not a load's. SDL-free so tests/unit
 * compiles it directly. */

#include "openpete_psxtrace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* VBL = 2250000/37609 Hz; the drive reads 75 sectors a second, 150 at double
 * speed (CdlModeSpeed, bit 7 of the mode). */
#define VBL_NUM            2250000u
#define VBL_DEN            37609u
#define SECTORS_PER_SECOND 75u
#define MODE_DOUBLE_SPEED  0x80u

uint32_t openpete_load_read_vbls(uint32_t sectors, uint32_t mode) {
    const uint32_t rate = (mode & MODE_DOUBLE_SPEED) ? 2u * SECTORS_PER_SECOND : SECTORS_PER_SECOND;
    const uint64_t den = (uint64_t)VBL_DEN * rate;
    return (uint32_t)(((uint64_t)sectors * VBL_NUM + den - 1u) / den);
}

/** @brief Append one read.
 * @param lw The windows.
 * @param rec The record the read was issued in.
 * @param end_vbl The VBLANK its data was in memory by.
 * @return 0 on success, -1 when the table cannot grow. */
static int load_window_add(openpete_load_windows_t* lw, uint32_t rec, uint32_t end_vbl) {
    if (lw->n == lw->cap) {
        const uint32_t cap = lw->cap ? lw->cap * 2u : 128u;
        openpete_load_read_t* r = (openpete_load_read_t*)realloc(lw->reads, cap * sizeof(*r));
        if (!r) return -1;
        lw->reads = r;
        lw->cap = cap;
    }
    lw->reads[lw->n].rec = rec;
    lw->reads[lw->n].end_vbl = end_vbl;
    lw->n++;
    return 0;
}

/** @brief Add the read a `.loads` line describes; any other line is skipped.
 * @param lw The windows.
 * @param line The line.
 * @return 0 when it was added or skipped, -1 for a read issued before the one above it or no memory. */
static int load_window_line(openpete_load_windows_t* lw, const char* line) {
    unsigned idx, rec, vbl, issue_line, sectors, dst, mode;
    unsigned long long tick;
    char done_rec[16] = "-", done_vbl[16] = "-";
    if (sscanf(line, "%u %u %u %llu %u %u %x %x %15s %15s", &idx, &rec, &vbl, &tick, &issue_line, &sectors, &dst, &mode, done_rec, done_vbl) < 8)
        return 0;
    if (lw->n && rec < lw->reads[lw->n - 1u].rec) return -1;
    const uint32_t end = done_vbl[0] != '-' ? (uint32_t)strtoul(done_vbl, NULL, 10) : vbl + openpete_load_read_vbls(sectors, mode);
    return load_window_add(lw, rec, end);
}

void openpete_load_windows_close(openpete_load_windows_t* lw) {
    free(lw->reads);
    memset(lw, 0, sizeof(*lw));
}

int openpete_load_windows_open(openpete_load_windows_t* lw, const char* trace_path) {
    memset(lw, 0, sizeof(*lw));
    char path[1024];
    if (snprintf(path, sizeof(path), "%s.loads", trace_path) >= (int)sizeof(path)) return -1;
    FILE* fp = fopen(path, "r");
    if (!fp) return -1;
    char line[512];
    int rc = 0;
    while (rc == 0 && fgets(line, sizeof(line), fp)) rc = load_window_line(lw, line);
    fclose(fp);
    if (rc == 0 && lw->n > 0) return (int)lw->n;
    openpete_load_windows_close(lw);
    return -1;
}

int openpete_load_window_contains(openpete_load_windows_t* lw, uint32_t rec, uint32_t vbl) {
    while (lw->next < lw->n && lw->reads[lw->next].rec <= rec) {
        if (lw->reads[lw->next].end_vbl > lw->end_vbl) lw->end_vbl = lw->reads[lw->next].end_vbl;
        lw->next++;
    }
    return lw->next > 0 && vbl <= lw->end_vbl + OPENPETE_LOAD_SLACK_VBL;
}

uint32_t openpete_load_window_slack_used(const openpete_load_windows_t* lw, uint32_t vbl) {
    return vbl > lw->end_vbl ? vbl - lw->end_vbl : 0u;
}
