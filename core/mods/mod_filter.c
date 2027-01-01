/* mod_filter.c - a mod's texture filters as its manifest declares them (see
 * mod_filter.h).
 *
 * A key is read by its own function, looked up in one list per table, so a
 * key that is read is known and one that is not is refused. A refusal
 * leaves the first line that says why and ends the reading. */

#include "mod_filter.h"

#include "mod_mat_keys.h"
#include "openpete_mod_api.h"
#include "openpete_texture_filter.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The channels that take a filter; `sky` and `portal` draw no texture. */
static const struct { const char* name; int channel; } k_channels[] = {
    { "terrain", OP_CHAN_TERRAIN }, { "player", OP_CHAN_PLAYER }, { "moby", OP_CHAN_MOBY },     { "flame", OP_CHAN_FLAME },
    { "particle", OP_CHAN_PARTICLE }, { "shadow", OP_CHAN_SHADOW }, { "tracer", OP_CHAN_TRACER }, { "any", -1 }
};
#define CHANNEL_NAMES (int)(sizeof k_channels / sizeof *k_channels)
#define CHANNEL_LIST "terrain, player, moby, flame, particle, shadow, tracer and any"

_Static_assert(OPENPETE_MOD_FILTER_CHANNELS == OP_CHAN_PORTAL + 1, "a choice has a place for every channel");

const int openpete_mod_filter_parents[OPENPETE_MOD_FILTER_CHANNELS] = { 0 };

/** @brief Record why the manifest is refused, the first reason winning.
 *
 * @return -1. */
static int refuse(openpete_mod_filters_t* f, const char* fmt, ...) {
    if (f->why[0]) return -1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(f->why, sizeof f->why, fmt, ap);
    va_end(ap);
    return -1;
}

/** @brief Return whether a value as it is written in the file has the escape of a zero, which cuts the text it is read into. */
static int writes_zero(const char* raw) {
    if (!raw || raw[0] != '"') return 0;   /* no escapes between single quotes */
    for (const char* p = raw; (p = strchr(p, '\\')) != NULL && p[1]; p += 2)
        if (strncmp(p, "\\u0000", 6) == 0 || strncmp(p, "\\U00000000", 10) == 0) return 1;
    return 0;
}

/** @brief Read a text of a table; one with a control character, which would break the log's line or cut the text, is refused.
 *
 * @param where How the line names the table.
 * @return The text, whose `ok` is 0 for a value of another kind and after a refusal. */
static toml_datum_t text_in(openpete_mod_filters_t* f, const char* where, const toml_table_t* t, const char* key) {
    toml_datum_t d = toml_string_in(t, key);
    if (!d.ok) return d;
    int control = writes_zero(toml_raw_in(t, key));
    for (const char* c = d.u.s; *c; c++) control |= (unsigned char)*c < 32 || *c == 127;
    if (!control) return d;
    (void)refuse(f, "%s: the text of %s holds a control character", where, key);
    free(d.u.s);
    d.ok = 0;
    return d;
}

int openpete_mod_filter_texels(int footprint) {
    _Static_assert(OPENPETE_MOD_FILTER_2X2 == (int)OPENPETE_FILTER_2X2 && OPENPETE_MOD_FILTER_4X4 == (int)OPENPETE_FILTER_4X4 &&
                   OPENPETE_MOD_FILTER_5X5 == (int)OPENPETE_FILTER_5X5, "a footprint has one number");
    return openpete_filter_texels(footprint);
}

int openpete_mod_filter_channel(const char* name) {
    for (int i = 0; i < CHANNEL_NAMES; i++)
        if (strcmp(name, k_channels[i].name) == 0) return k_channels[i].channel;
    return -2;
}

int openpete_mod_filter_find(const openpete_mod_filters_t* f, const char* name) {
    if (strcmp(name, "none") == 0) return OPENPETE_MOD_FILTER_NEAREST;
    for (int i = 0; i < f->n; i++)
        if (f->filter[i].name && strcmp(name, f->filter[i].name) == 0) return i;
    return OPENPETE_MOD_FILTER_UNSET;
}

void openpete_mod_filter_choice_clear(openpete_mod_filter_choice_t* c) {
    for (int i = 0; i < OPENPETE_MOD_FILTER_CHANNELS; i++) c->channel[i] = OPENPETE_MOD_FILTER_UNSET;
    c->any = OPENPETE_MOD_FILTER_UNSET;
}

int openpete_mod_filter_resolve(const int parent[OPENPETE_MOD_FILTER_CHANNELS], const openpete_mod_filter_choice_t* code,
                                const openpete_mod_filter_choice_t* manifest, int channel) {
    for (int c = channel, left = OPENPETE_MOD_FILTER_CHANNELS; c > 0 && c < OPENPETE_MOD_FILTER_CHANNELS && left--; c = parent[c]) {
        if (code && code->channel[c] != OPENPETE_MOD_FILTER_UNSET) return code->channel[c];
        if (manifest->channel[c] != OPENPETE_MOD_FILTER_UNSET) return manifest->channel[c];
    }
    if (code && code->any != OPENPETE_MOD_FILTER_UNSET) return code->any;
    return manifest->any != OPENPETE_MOD_FILTER_UNSET ? manifest->any : OPENPETE_MOD_FILTER_NEAREST;
}

/* ------------------------------------------------------------------ */
/* [[filter]]                                                          */

/* What the reading of one block's key works on. */
typedef struct {
    openpete_mod_filters_t* f;
    openpete_mod_filter_t*  row;
    const toml_table_t*     t;
    const toml_table_t*     root;
    const char*             mod_id;
    char where[96];      /* how the line names the block */
} row_t;

/** @brief Read a string key that must be one of a list of words.
 *
 * @param what The words as the line lists them.
 * @return The word's index, or -1 after a refusal. */
static int read_word(const row_t* r, const char* key, const char* const* words, int n, const char* what) {
    toml_datum_t d = text_in(r->f, r->where, r->t, key);
    int i = d.ok ? 0 : n;
    while (i < n && strcmp(d.u.s, words[i]) != 0) i++;
    if (i == n) i = d.ok ? refuse(r->f, "%s: %s is %s, not \"%.60s\"", r->where, key, what, d.u.s) : refuse(r->f, "%s: %s is %s", r->where, key, what);
    if (d.ok) free(d.u.s);
    return i;
}

/** @brief Return whether a name is one that the engine keeps: "none", and those of the built-in filters, which a table may take one day. */
static int name_kept(const char* name) { return strcmp(name, "none") == 0 || strcmp(name, "nearest") == 0 || strcmp(name, "bilinear") == 0; }

/** @brief Read `name`: a text that no other block has and that the engine does not keep.
 *
 * @return 0, or -1 after a refusal. */
static int read_name(row_t* r) {
    toml_datum_t d = text_in(r->f, r->where, r->t, "name");
    if (!d.ok) return refuse(r->f, "%s: name is a text in quotes", r->where);
    const int had = openpete_mod_filter_find(r->f, d.u.s);
    r->row->name = d.u.s;
    if (!d.u.s[0]) return refuse(r->f, "%s: name is empty", r->where);
    if (name_kept(d.u.s)) return refuse(r->f, "%s: no filter can have the name \"%s\": none, nearest and bilinear are the engine's", r->where, d.u.s);
    if (had != OPENPETE_MOD_FILTER_UNSET) return refuse(r->f, "two [[filter]] blocks have the name \"%.60s\"", d.u.s);
    snprintf(r->where, sizeof r->where, "filter \"%.60s\"", d.u.s);
    return 0;
}

/** @brief Return whether a path is one of a file in the folder it starts from: relative, without a drive or a step up, and not a folder's. */
static int path_inside(const char* p) {
    const char* last = p;
    if (!p[0] || p[0] == '/' || strchr(p, ':')) return 0;
    for (const char* s = p; s; s = strchr(s, '/')) {
        s += *s == '/';
        if (s[0] == '.' && s[1] == '.' && (s[2] == '\0' || s[2] == '/')) return 0;
        last = s;
    }
    return last[0] && strcmp(last, ".") != 0;
}

/** @brief Read `shader`: a path in the mod's folder.
 *
 * @return 0, or -1 after a refusal. */
static int read_shader(row_t* r) {
    toml_datum_t d = text_in(r->f, r->where, r->t, "shader");
    if (!d.ok) return refuse(r->f, "%s: shader is the path of a file, in quotes", r->where);
    r->row->shader = d.u.s;
    if (strchr(d.u.s, '\\')) return refuse(r->f, "%s: shader divides its folders with /, not with \\ as \"%.100s\" does", r->where, d.u.s);
    return path_inside(d.u.s) ? 0 : refuse(r->f, "%s: shader is the path of a file in the mod's folder, not \"%.100s\"", r->where, d.u.s);
}

/** @brief Read `footprint`.
 *
 * @return 0, or -1 after a refusal. */
static int read_footprint(row_t* r) {
    static const char* const k[] = { "2x2", "4x4", "5x5" };   /* in the order of OPENPETE_MOD_FILTER_2X2 */
    r->row->footprint = read_word(r, "footprint", k, 3, "\"2x2\", \"4x4\" or \"5x5\"");
    return r->row->footprint < 0 ? -1 : 0;
}

/** @brief Read `picks`.
 *
 * @return 0, or -1 after a refusal. */
static int read_picks(row_t* r) {
    const toml_datum_t d = toml_int_in(r->t, "picks");
    if (!d.ok || d.u.i < 1 || d.u.i > OPENPETE_MOD_FILTER_PICKS_MAX)
        return refuse(r->f, "%s: picks is a whole number from 1 to %d", r->where, OPENPETE_MOD_FILTER_PICKS_MAX);
    r->row->picks = (int)d.u.i;
    return 0;
}

/** @brief Read `sees`.
 *
 * @return 0, or -1 after a refusal. */
static int read_sees(row_t* r) {
    static const char* const k[] = { "nothing", "texels" };   /* in the order of OPENPETE_MOD_FILTER_NOTHING */
    r->row->sees = read_word(r, "sees", k, 2, "\"nothing\" or \"texels\"");
    return r->row->sees < 0 ? -1 : 0;
}

/** @brief Read `sum`.
 *
 * @return 0, or -1 after a refusal. */
static int read_sum(row_t* r) {
    static const char* const k[] = { "plain", "light" };
    r->row->light = read_word(r, "sum", k, 2, "\"plain\" or \"light\"");
    return r->row->light < 0 ? -1 : 0;
}

/** @brief Read `hold`, a number with or without a point.
 *
 * @return 0, or -1 after a refusal. */
static int read_hold(row_t* r) {
    const toml_datum_t d = toml_double_in(r->t, "hold"), i = toml_int_in(r->t, "hold");
    const double v = i.ok ? (double)i.u.i : d.ok ? d.u.d : -1.0;
    if (!(v >= 0.0 && v <= 1.0)) return refuse(r->f, "%s: hold is a number from 0 to 1", r->where);
    r->row->hold = (float)v;
    return 0;
}

/** @brief Read `turned`.
 *
 * @return 0, or -1 after a refusal. */
static int read_turned(row_t* r) {
    const toml_datum_t d = toml_bool_in(r->t, "turned");
    if (!d.ok) return refuse(r->f, "%s: turned is true or false", r->where);
    r->row->turned = d.u.b != 0;
    return 0;
}

/** @brief Read `params`.
 *
 * @return 0, or -1 after a refusal. */
static int read_params(row_t* r) {
    char why[240];
    const int n = openpete_mod_filter_params_read(r->root, toml_table_in(r->t, "params"), r->row->param, why, sizeof why);
    if (n < 0) return refuse(r->f, "%s: %s", r->where, why);
    r->row->params = n;
    if (n) snprintf(r->row->owner, sizeof r->row->owner, "%s", r->mod_id);
    return 0;
}

/* The keys of a block, in the order of the manual's table: name first, since the lines name the block by it. */
static const struct { const char* key; int required; int (*read)(row_t*); } k_keys[] = {
    { "name", 1, read_name }, { "shader", 1, read_shader }, { "footprint", 1, read_footprint }, { "picks", 1, read_picks },
    { "sees", 1, read_sees }, { "sum", 0, read_sum }, { "hold", 0, read_hold }, { "turned", 0, read_turned },
    { "params", 0, read_params }
};
#define FILTER_KEYS (int)(sizeof k_keys / sizeof *k_keys)

/** @brief Refuse a key of a table that is not in its list.
 *
 * @param where How the line names the table.
 * @param t The table.
 * @param words The list.
 * @param n Its length.
 * @return 0, or -1 after a refusal. */
static int unknown_key(openpete_mod_filters_t* f, const char* where, const toml_table_t* t, const char* const* words, int n) {
    const char* key;
    for (int k = 0; (key = toml_key_in(t, k)) != NULL; k++) {
        int i = 0;
        while (i < n && strcmp(key, words[i]) != 0) i++;
        if (i < n) continue;
        const char* near = mod_word_nearest(key, words, n);
        return refuse(f, "%s: unknown key \"%.60s\"%s%s%s", where, key, near ? " (did you mean \"" : "", near ? near : "", near ? "\"?)" : "");
    }
    return 0;
}

/** @brief Read one [[filter]] block into the next row of the table.
 *
 * @param root The manifest, whose [[config]] rows the block may name.
 * @param mod_id The mod's id.
 * @param nth Its number, from 1.
 * @return 0, or -1 after a refusal. */
static int read_filter(openpete_mod_filters_t* f, const toml_table_t* root, const char* mod_id, const toml_table_t* t, int nth) {
    const char* words[FILTER_KEYS];
    openpete_mod_filter_t row;
    memset(&row, 0, sizeof row);
    row_t r = { f, &row, t, root, mod_id, "" };
    snprintf(r.where, sizeof r.where, "[[filter]] block %d", nth);
    for (int k = 0; k < FILTER_KEYS; k++) words[k] = k_keys[k].key;
    int rc = toml_key_exists(t, "name") ? read_name(&r) : 0;
    if (rc == 0) rc = unknown_key(f, r.where, t, words, FILTER_KEYS);
    for (int k = 0; rc == 0 && k < FILTER_KEYS; k++) {
        const int there = toml_key_exists(t, k_keys[k].key);
        if (!there && k_keys[k].required) rc = refuse(f, "%s has no %s", r.where, k_keys[k].key);
        else if (there && k_keys[k].read != read_name) rc = k_keys[k].read(&r);
    }
    if (rc == 0 && row.sees == OPENPETE_MOD_FILTER_NOTHING && row.footprint != OPENPETE_MOD_FILTER_2X2)
        rc = refuse(f, "%s: sees = \"nothing\" goes with footprint = \"2x2\" alone", r.where);
    if (rc == 0 && row.sees == OPENPETE_MOD_FILTER_NOTHING && row.hold > 0.0f)
        rc = refuse(f, "%s: hold does not go with sees = \"nothing\"", r.where);
    if (rc == 0 && row.hold > 0.0f && row.picks < 4)
        rc = refuse(f, "%s: hold goes with picks = 4 or more, the four texels round the pixel", r.where);
    if (rc == 0 && row.turned && row.footprint != OPENPETE_MOD_FILTER_5X5)
        rc = refuse(f, "%s: turned goes with footprint = \"5x5\" alone", r.where);
    f->filter[f->n++] = row;
    return rc;
}

/** @brief Read every [[filter]] block.
 *
 * @return 0, or -1 after a refusal. */
static int read_filters(openpete_mod_filters_t* f, const toml_table_t* root, const char* mod_id) {
    if (!toml_key_exists(root, "filter")) return 0;
    const toml_array_t* a = toml_array_in(root, "filter");
    const int n = a ? toml_array_nelem(a) : 0;
    if (n && toml_array_kind(a) == 't') f->filter = (openpete_mod_filter_t*)calloc((size_t)n, sizeof *f->filter);
    else return refuse(f, "a filter is a block that begins with [[filter]], in double brackets");
    if (!f->filter) return refuse(f, "out of memory");
    for (int i = 0; i < n; i++)
        if (read_filter(f, root, mod_id, toml_table_at(a, i), i + 1) != 0) return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* [texture_filter]                                                    */

/** @brief Return whether the menu can draw a character of a label: a letter, a digit, a space or a hyphen. */
static int drawn(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '-';
}

/** @brief Make a label of a name: each run of characters the menu cannot draw becomes a space, and what is too long is cut.
 *
 * @return Whether anything is left. */
static int label_from(char out[OPENPETE_MOD_FILTER_LABEL_MAX + 1], const char* name) {
    int n = 0;
    for (; *name && n < OPENPETE_MOD_FILTER_LABEL_MAX; name++) {
        const char c = drawn(*name) ? *name : ' ';
        if (c != ' ' || (n && out[n - 1] != ' ')) out[n++] = c;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = '\0';
    return n > 0;
}

/** @brief Read `label`, or make one of the mod's name.
 *
 * @return 0, or -1 after a refusal. */
static int read_label(openpete_mod_filters_t* f, const toml_table_t* t, const char* mod_name, const char* mod_id) {
    if (!toml_key_exists(t, "label")) {
        if (!label_from(f->label, mod_name)) (void)label_from(f->label, mod_id);
        return 0;
    }
    toml_datum_t d = text_in(f, "[texture_filter]", t, "label");
    if (!d.ok) return refuse(f, "[texture_filter]: label is a text in quotes");
    size_t n = 0, inked = 0;
    for (; drawn(d.u.s[n]); n++) inked += d.u.s[n] != ' ';
    int rc = 0;
    if (d.u.s[n] || n > OPENPETE_MOD_FILTER_LABEL_MAX || !inked)
        rc = refuse(f, "[texture_filter]: label is 1 to %d letters, digits, spaces and hyphens, not \"%.60s\"", OPENPETE_MOD_FILTER_LABEL_MAX, d.u.s);
    else snprintf(f->label, sizeof f->label, "%s", d.u.s);
    free(d.u.s);
    return rc;
}

/** @brief Read [texture_filter.channels].
 *
 * @return 0, or -1 after a refusal. */
static int read_channels(openpete_mod_filters_t* f, const toml_table_t* t) {
    const char* name;
    for (int k = 0; (name = toml_key_in(t, k)) != NULL; k++) {
        const int channel = openpete_mod_filter_channel(name);
        if (channel == -2) return refuse(f, "[texture_filter.channels]: there is no channel \"%.60s\", they are " CHANNEL_LIST, name);
        toml_datum_t d = text_in(f, "[texture_filter.channels]", t, name);
        if (!d.ok) return refuse(f, "[texture_filter.channels]: %s takes the name of a filter, in quotes", name);
        const int i = openpete_mod_filter_find(f, d.u.s);
        if (i == OPENPETE_MOD_FILTER_UNSET) (void)refuse(f, "[texture_filter.channels]: %s = \"%.60s\", and no [[filter]] has that name", name, d.u.s);
        free(d.u.s);
        if (i == OPENPETE_MOD_FILTER_UNSET) return -1;
        if (channel < 0) f->choice.any = i;
        else f->choice.channel[channel] = i;
    }
    return 0;
}

/** @brief Read [texture_filter] and its channels.
 *
 * @return 0, or -1 after a refusal. */
static int read_choice(openpete_mod_filters_t* f, const toml_table_t* root, const char* mod_name, const char* mod_id) {
    static const char* const k_words[] = { "label", "channels" };
    const toml_table_t* t = toml_table_in(root, "texture_filter");
    if (!t) return refuse(f, "[texture_filter] is one table, in single brackets");
    const char* key;
    for (int k = 0; (key = toml_key_in(t, k)) != NULL; k++)
        if (openpete_mod_filter_channel(key) != -2) return refuse(f, "[texture_filter]: the channel %s stands in [texture_filter.channels]", key);
    if (unknown_key(f, "[texture_filter]", t, k_words, 2) != 0 || read_label(f, t, mod_name, mod_id) != 0) return -1;
    if (!toml_key_exists(t, "channels")) return 0;
    const toml_table_t* channels = toml_table_in(t, "channels");
    return channels ? read_channels(f, channels) : refuse(f, "[texture_filter]: channels is a table, [texture_filter.channels]");
}

int openpete_mod_filters_read(const struct toml_table_t* root, const char* mod_name, const char* mod_id,
                              openpete_mod_filters_t* out) {
    memset(out, 0, sizeof *out);
    openpete_mod_filter_choice_clear(&out->choice);
    const int filters = toml_key_exists(root, "filter"), choice = toml_key_exists(root, "texture_filter");
    if (!filters && !choice) return 0;
    if (read_filters(out, root, mod_id) != 0) return -1;
    if (!choice) return refuse(out, "[[filter]] without a [texture_filter]: the mod is no choice of the TEX FILTER row");
    return read_choice(out, root, mod_name, mod_id) == 0 ? 1 : -1;
}

void openpete_mod_filters_free(openpete_mod_filters_t* f) {
    for (int i = 0; i < f->n; i++) {
        free(f->filter[i].name);
        free(f->filter[i].shader);
    }
    free(f->filter);
    f->filter = NULL;
    f->n = 0;
}
