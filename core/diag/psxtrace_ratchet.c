/* core/diag/psxtrace_ratchet.c - the oracle's list of tolerated rows.
 *
 * Every record at which a run differs from the golden in one of three
 * classes is a row of text that states both sides: a GTE interval, a VBL
 * delta, and a gameplay burst (a divergence in a cd_load_transient region
 * that opens outside a load span). A golden with known differences has one
 * committed file, games/<game>/manifest/tolerated/<row>.toml:
 *
 *   [gte]
 *   cause = ["1830 7419/6554b55dfbd6335b/ffff7fffff7fff77 7417/fdedf66b41db3af9/ffff7fffff7fff77"]
 *   [vbl]
 *   cause = ["1555 3 2"]
 *   [bursts]
 *   cause = ["g_Spu 1980 1980 91a2b3c4d5e6f708"]
 *
 * A row passes only when its text equals a listed one, so an entry admits
 * one difference and not another at the same record. A row the file does not
 * hold fails the run, and so does one it holds and a complete run did not
 * produce. SDL-free so tests/unit compiles it directly. */

#include "openpete_psxtrace.h"
#include "openpete_log.h"

#include "../../third_party/tomlc99/toml.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int  cls;
    int  seen;
    char row[OPENPETE_RATCHET_ROW_MAX];
} ratchet_entry_t;

static const char* const k_class_key[OPENPETE_RATCHET_CLASSES] = {"gte", "vbl", "bursts"};

static struct {
    int              armed;
    char             name[128];
    ratchet_entry_t* e;
    uint32_t         n, cap;
    uint32_t         rows[OPENPETE_RATCHET_CLASSES];
    uint32_t         fresh;
} s_rt;

/** @brief Append one listed row to the table.
 *
 * @param cls The row's class.
 * @param row The row's text.
 * @return 0 on success, -1 when the row is too long or the table cannot grow. */
static int ratchet_add(int cls, const char* row) {
    if (strlen(row) >= OPENPETE_RATCHET_ROW_MAX) return -1;
    if (s_rt.n == s_rt.cap) {
        const uint32_t cap = s_rt.cap ? s_rt.cap * 2u : 64u;
        ratchet_entry_t* e = (ratchet_entry_t*)realloc(s_rt.e, cap * sizeof(*e));
        if (!e) return -1;
        s_rt.e = e;
        s_rt.cap = cap;
    }
    ratchet_entry_t* x = &s_rt.e[s_rt.n++];
    x->cls = cls;
    x->seen = 0;
    snprintf(x->row, sizeof(x->row), "%s", row);
    return 0;
}

/** @brief Read one cause's array of rows.
 *
 * @param arr The array, or NULL for a value that is not one.
 * @param cls The rows' class.
 * @return 0 on success, -1 when it is not an array of strings. */
static int ratchet_parse_rows(const toml_array_t* arr, int cls) {
    if (!arr) return -1;
    for (int i = 0; i < toml_array_nelem(arr); i++) {
        toml_datum_t d = toml_string_at(arr, i);
        if (!d.ok) return -1;
        const int bad = ratchet_add(cls, d.u.s);
        free(d.u.s);
        if (bad) return -1;
    }
    return 0;
}

/** @brief Read one class's table, whose keys are causes and whose values are arrays of rows.
 *
 * @param root The file.
 * @param cls The class.
 * @return 0 on success, -1 on a malformed value. */
static int ratchet_parse_class(const toml_table_t* root, int cls) {
    const toml_table_t* tab = toml_table_in(root, k_class_key[cls]);
    if (!tab) return 0;
    const char* cause;
    for (int i = 0; (cause = toml_key_in(tab, i)) != NULL; i++)
        if (ratchet_parse_rows(toml_array_in(tab, cause), cls)) return -1;
    return 0;
}

/** @brief Keep a list's name: the file's name without its folder and `.toml`.
 *
 * A Windows program is given a path with either separator.
 * @param file The file's path. */
static void ratchet_set_name(const char* file) {
    const char* base = file;
    for (const char* p = file; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    snprintf(s_rt.name, sizeof(s_rt.name), "%s", base);
    char* dot = strrchr(s_rt.name, '.');
    if (dot) *dot = 0;
}

void openpete_ratchet_reset(void) {
    free(s_rt.e);
    memset(&s_rt, 0, sizeof(s_rt));
}

int openpete_ratchet_load(const char* file) {
    openpete_ratchet_reset();
    if (!file || !*file) return 0;
    s_rt.armed = 1;
    ratchet_set_name(file);
    if (strcmp(file, "strict") == 0) {
        OPL_INFO_F("psxtrace", "ratchet: strict, every differing row fails");
        return 0;
    }
    FILE* fp = fopen(file, "r");
    if (!fp) {
        OPL_ERROR_F("psxtrace", "ratchet: %s is unreadable", file);
        return -1;
    }
    char err[200];
    toml_table_t* root = toml_parse_file(fp, err, sizeof(err));
    fclose(fp);
    if (!root) {
        OPL_ERROR_F("psxtrace", "ratchet: %s: %s", file, err);
        return -1;
    }
    int rc = 0;
    for (int c = 0; c < OPENPETE_RATCHET_CLASSES && rc == 0; c++) rc = ratchet_parse_class(root, c);
    toml_free(root);
    if (rc) {
        OPL_ERROR_F("psxtrace", "ratchet: %s: malformed list", file);
        return -1;
    }
    OPL_INFO_F("psxtrace", "ratchet: %s: %u listed row(s)", file, s_rt.n);
    return 0;
}

int openpete_ratchet_armed(void) { return s_rt.armed; }

int openpete_ratchet_note(int cls, const char* row) {
    if (cls < 0 || cls >= OPENPETE_RATCHET_CLASSES) return 0;
    s_rt.rows[cls]++;
    for (uint32_t i = 0; i < s_rt.n; i++) {
        ratchet_entry_t* x = &s_rt.e[i];
        if (x->cls != cls || x->seen || strcmp(x->row, row) != 0) continue;
        x->seen = 1;
        return 1;
    }
    if (!s_rt.armed) return 1;
    s_rt.fresh++;
    return 0;
}

int openpete_ratchet_burst_opens(const char* region, uint32_t rec) {
    if (!s_rt.armed) return 1;
    char head[OPENPETE_RATCHET_ROW_MAX];
    const int n = snprintf(head, sizeof(head), "%s %u ", region, rec);
    for (uint32_t i = 0; i < s_rt.n; i++)
        if (s_rt.e[i].cls == OPENPETE_RATCHET_BURST && strncmp(s_rt.e[i].row, head, (size_t)n) == 0) return 1;
    return 0;
}

uint32_t openpete_ratchet_report(int complete) {
    uint32_t stale = 0;
    for (uint32_t i = 0; complete && i < s_rt.n; i++) {
        const ratchet_entry_t* x = &s_rt.e[i];
        if (x->seen) continue;
        stale++;
        OPL_WARN_F("psxtrace", "ratchet: stale %s row: %s", k_class_key[x->cls], x->row);
    }
    char st[16] = "-";
    if (complete) snprintf(st, sizeof(st), "%u", stale);
    OPL_INFO_F("psxtrace", "ratchet: key=%s armed=%d gte rows=%u vbl rows=%u bursts=%u; new=%u stale=%s",
               s_rt.armed ? s_rt.name : "-", s_rt.armed, s_rt.rows[OPENPETE_RATCHET_GTE],
               s_rt.rows[OPENPETE_RATCHET_VBL], s_rt.rows[OPENPETE_RATCHET_BURST], s_rt.fresh, st);
    return stale;
}

int openpete_ratchet_span_open(int read_issued, uint32_t load_bursts_open) {
    return read_issued || load_bursts_open > 0u;
}
