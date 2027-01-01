/* mod_filter_params.c - the numbers that a mod's texture filter reads from the
 * mod's settings (see mod_filter_params.h). */

#include "mod_filter_params.h"

#include "mod_mat_keys.h"
#include "../../third_party/tomlc99/toml.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Where a refusal goes. */
typedef struct { char* s; int cap; } why_t;

/** @brief Write a refusal.
 *
 * @return -1. */
static int refuse(const why_t* w, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(w->s, (size_t)w->cap, fmt, ap);
    va_end(ap);
    return -1;
}

/** @brief Return whether a key of the table can be a name in a shader. */
static int is_name(const char* s) {
    size_t n = 0;
    if (s[0] >= '0' && s[0] <= '9') return 0;
    while ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') || (s[n] >= '0' && s[n] <= '9') || s[n] == '_') n++;
    return n > 0 && !s[n];
}

/** @brief Return a [[config]] row's text, or NULL; the caller frees it. */
static char* row_text(const toml_table_t* row, const char* key) {
    const toml_datum_t d = row ? toml_string_in(row, key) : (toml_datum_t){ 0 };
    return d.ok ? d.u.s : NULL;
}

/** @brief Find the [[config]] row with a key.
 *
 * @param rows The rows, or NULL.
 * @param times Receives how many have it.
 * @return The first, or NULL. */
static const toml_table_t* row_find(const toml_array_t* rows, const char* key, int* times) {
    const toml_table_t* found = NULL;
    *times = 0;
    for (int i = 0; rows && i < toml_array_nelem(rows); i++) {
        const toml_table_t* const row = toml_table_at(rows, i);
        char* const is = row_text(row, "key");
        if (is && strcmp(is, key) == 0 && !(*times)++) found = row;
        free(is);
    }
    return found;
}

/** @brief Refuse a key that no row has, naming the nearest that one has.
 *
 * @return -1. */
static int refuse_unknown(const why_t* w, const toml_array_t* rows, const char* name, const char* key) {
    const int n = rows ? toml_array_nelem(rows) : 0;
    char** words = (char**)calloc((size_t)n + 1u, sizeof *words);
    int used = 0;
    for (int i = 0; words && i < n; i++)
        if ((words[used] = row_text(toml_table_at(rows, i), "key")) != NULL) used++;
    const char* near = words && used ? mod_word_nearest(key, (const char* const*)words, used) : NULL;
    (void)refuse(w, "params: %s = \"%.60s\": no [[config]] row has this key%s%.60s%s", name, key, near ? " (did you mean \"" : "", near ? near : "", near ? "\"?)" : "");
    for (int i = 0; i < used; i++) free(words[i]);
    free(words);
    return -1;
}

/** @brief Return whether [prepare] lists a key among the settings its files are made for. */
static int prepared(const toml_table_t* root, const char* key) {
    const toml_table_t* const t = toml_table_in(root, "prepare");
    const toml_array_t* const a = t ? toml_array_in(t, "config") : NULL;
    int found = 0;
    for (int i = 0; a && i < toml_array_nelem(a) && !found; i++) {
        const toml_datum_t d = toml_string_at(a, i);
        found = d.ok && strcmp(d.u.s, key) == 0;
        if (d.ok) free(d.u.s);
    }
    return found;
}

/** @brief Read a number of a row, written with or without a point.
 *
 * @return 1, or 0 when it is not there, no number or infinite. */
static int number_in(const toml_table_t* row, const char* key, double* out) {
    const toml_datum_t d = toml_double_in(row, key), i = toml_int_in(row, key);
    *out = i.ok ? (double)i.u.i : d.ok ? d.u.d : NAN;
    return isfinite(*out);
}

/** @brief Return whether a range holds more than one value in the 32 bits that a shader has. */
static int range_holds(char type, double min, double max) {
    if (type == 'd') return fabs(min) <= 3.4028234e38 && fabs(max) <= 3.4028234e38 && (float)min < (float)max;
    return min >= -2147483648.0 && max <= 2147483647.0 && floor(min) == min && floor(max) == max && min < max;
}

/** @brief Read the type, the range and the default of a number from its row.
 *
 * @return 0, or -1 after a refusal. */
static int read_row(const why_t* w, const toml_table_t* row, openpete_mod_filter_param_t* p) {
    static const struct { const char* word; char type; } k[] = { { "float", 'd' }, { "int", 'i' }, { "bool", 'b' } };
    char* const type = row_text(row, "type");
    for (size_t i = 0; type && i < sizeof k / sizeof *k; i++)
        if (strcmp(type, k[i].word) == 0) p->type = k[i].type;
    free(type);
    if (!p->type) return refuse(w, "params: %s = \"%s\" is a string; a filter reads float, int and bool", p->name, p->key);
    if (p->type == 'b') {
        const toml_datum_t d = toml_bool_in(row, "default");
        p->max = 1.0;
        p->def = d.ok && d.u.b ? 1.0 : 0.0;
        return 0;
    }
    const int bounds = number_in(row, "min", &p->min) & number_in(row, "max", &p->max);
    if (!bounds || !range_holds(p->type, p->min, p->max))
        return refuse(w, "params: %s = \"%s\" needs min and max, %s, min below max", p->name, p->key,
                      p->type == 'd' ? "two numbers" : "two whole numbers of at most 32 bits");
    if (!number_in(row, "default", &p->def)) p->def = p->min;
    p->def = p->def < p->min ? p->min : p->def > p->max ? p->max : p->def;
    return 0;
}

/** @brief Read one entry of the table.
 *
 * @return 0, or -1 after a refusal. */
static int read_param(const why_t* w, const toml_table_t* root, const toml_table_t* t, const char* name, openpete_mod_filter_param_t* p) {
    const toml_array_t* const rows = toml_array_in(root, "config");
    int times = 0;
    if (!is_name(name)) return refuse(w, "params: \"%.40s\" is no name for a shader: letters, digits and _, no digit first", name);
    if (strlen(name) >= sizeof p->name) return refuse(w, "params: the name \"%.40s\" is longer than %d letters", name, (int)sizeof p->name - 1);
    snprintf(p->name, sizeof p->name, "%s", name);
    char* const key = row_text(t, name);
    if (!key) return refuse(w, "params: %s names no setting: write the key of a [[config]] row in quotation marks", name);
    const toml_table_t* const row = strlen(key) < sizeof p->key ? row_find(rows, key, &times) : NULL;
    snprintf(p->key, sizeof p->key, "%.95s", key);
    free(key);
    if (!row) return refuse_unknown(w, rows, name, p->key);
    if (times > 1) return refuse(w, "params: %s = \"%s\": two [[config]] rows have this key", name, p->key);
    if (prepared(root, p->key)) return refuse(w, "params: %s = \"%s\" stands in [prepare] config too, whose files are made for one value", name, p->key);
    return read_row(w, row, p);
}

int openpete_mod_filter_params_read(const struct toml_table_t* root, const struct toml_table_t* params,
                                    openpete_mod_filter_param_t* out, char* why, int cap) {
    const why_t w = { why, cap };
    const char* name;
    int n = 0;
    if (!params) return refuse(&w, "params is a table from names in the shader to settings, such as { softness = \"look.softness\" }");
    for (; (name = toml_key_in(params, n)) != NULL; n++) {
        if (n == OPENPETE_MOD_FILTER_PARAMS_MAX) return refuse(&w, "params has more than %d names", OPENPETE_MOD_FILTER_PARAMS_MAX);
        memset(&out[n], 0, sizeof out[n]);
        if (read_param(&w, root, params, name, &out[n]) != 0) return -1;
    }
    return n;
}

void openpete_mod_filter_params_text(const char* owner, const openpete_mod_filter_param_t* p, int n, char out[OPENPETE_MOD_FILTER_PARAMS_TEXT]) {
    int at = 0;
    out[0] = '\0';
    if (n) at = snprintf(out, OPENPETE_MOD_FILTER_PARAMS_TEXT, "%.63s", owner);
    for (int i = 0; i < n; i++)
        at += snprintf(out + at, (size_t)(OPENPETE_MOD_FILTER_PARAMS_TEXT - at), "\n%c %s %s", p[i].type, p[i].name, p[i].key);
}

uint32_t openpete_mod_filter_param_word(const openpete_mod_filter_param_t* p, double value) {
    union { float f; int32_t i; uint32_t u; } w = { .u = 0 };
    double v = isnan(value) ? p->def : value;
    v = v < p->min ? p->min : v > p->max ? p->max : v;
    if (p->type == 'b') w.u = isnan(value) ? p->def != 0.0 : value != 0.0;
    else if (p->type == 'i') w.i = (int32_t)v;
    else w.f = (float)v;
    return w.u;
}
