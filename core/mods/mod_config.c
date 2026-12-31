// core/mods/mod_config.c - per-mod user configuration (config.toml).
//
// Grown out of the spyro3 mod merge: one mod carrying several features
// (gems, chests, per-feature SFX/collision) needs a USER-editable
// on/off surface that isn't the manifest (mod.toml describes what the
// mod IS; config.toml describes what the user WANTS from it) and isn't
// env vars (they don't cross the WSL->Windows interop boundary - the
// .flame flag-file hack this replaces).
//
// Model: mods/<id>/config.toml, optional, parsed by the loader right
// before the mod's entry runs (boot AND hot reload - so a config edit
// in dev mode re-enters the mod with fresh values; the loader watches
// the file's content hash alongside the sources). Keys are addressed
// with dotted paths ("chests.collision" = key `collision` in table
// [chests]); values may be bool, integer, float, or string. Mods read
// them through api->config_* with a per-key default, so an absent file
// or key is always well-defined and a shipped config.toml documents
// the defaults instead of defining them.
//
// A parse error never disables the mod: it logs, and every getter
// returns its default (same posture as a missing file).

#include "mod_config.h"
#include "openpete_mods.h"
#include "openpete_mod_api.h"
#include "openpete_atomic_file.h"
#include "openpete_log.h"
#include "openpete_text_bom.h"

#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../third_party/tomlc99/toml.h"
#include "mod_vec.h"

/* Slots the first block holds, and keys a slot allocates up front. Both
 * tables grow past these. */
#define CFG_SLOTS_BLOCK 64
#define CFG_KEYS_INIT   128
#define CFG_KEY_LEN  96
#define CFG_STR_LEN  128

typedef struct {
    char    key[CFG_KEY_LEN];
    char    type;           /* 'b' bool, 'i' int, 'd' double, 's' string */
    int64_t i;
    double  d;
    char    s[CFG_STR_LEN];
} cfg_entry_t;

struct openpete_mod_config {
    const openpete_mod_t* mod;   /* slot owner (identity key); NULL for a table of its own */
    mod_fvec e;                  /* cfg_entry_t */
};
typedef struct openpete_mod_config cfg_slot_t;

/* Chunked: a slot is keyed by its owner's address and its entry list
 * lives inside it, so a slot must not move once handed out. */
static mod_cvec s_slots;   /* cfg_slot_t */

/** @brief Return the number of keys a slot holds. */
static int slot_keys(const cfg_slot_t* s) {
    return (int)mod_fvec_count(&s->e);
}

/** @brief Find a mod's config slot, or create an empty one.
 *
 * Slots never move once created.
 * @param mod the owning mod, compared by address.
 * @param create nonzero to create a missing slot.
 * @return the slot, or NULL when it is missing and create is 0 or the
 *         allocation fails. */
static cfg_slot_t* slot_of(const openpete_mod_t* mod, int create) {
    for (size_t i = 0; i < mod_cvec_count(&s_slots); i++) {
        cfg_slot_t* c = (cfg_slot_t*)mod_cvec_at(&s_slots, i);
        if (c->mod == mod) return c;
    }
    if (!create) return NULL;
    if (!s_slots.elem_size)
        mod_cvec_init(&s_slots, sizeof(cfg_slot_t), CFG_SLOTS_BLOCK,
                      "cfg_slots", CFG_SLOTS_BLOCK);
    cfg_slot_t* s = (cfg_slot_t*)mod_cvec_push(&s_slots);
    if (!s) return NULL;
    mod_fvec_init(&s->e, sizeof(cfg_entry_t), CFG_KEYS_INIT, NULL, 0);
    s->mod = mod;
    return s;
}

/** @brief Flatten one TOML table into slot entries, recursing into nested tables under a dotted key prefix.
 *
 * A bool is stored as type 'b' with i and d set to 0 or 1, an integer as
 * 'i' with d set too, a float as 'd' with i set to its truncation, and a
 * string as 's' truncated to 127 characters. Keys are truncated to 95
 * characters. Arrays and other value types are logged and skipped; an
 * allocation failure is logged and drops the key and the rest of this
 * table.
 * @param s the slot receiving entries.
 * @param tab the table.
 * @param prefix the dotted path of tab; "" for the root.
 * @param log_tag the mod's log tag. */
static void flatten(cfg_slot_t* s, const toml_table_t* tab,
                    const char* prefix, const char* log_tag) {
    for (int i = 0;; i++) {
        const char* k = toml_key_in(tab, i);
        if (!k) break;

        char full[CFG_KEY_LEN];
        if (prefix[0])
            snprintf(full, sizeof full, "%s.%s", prefix, k);
        else
            snprintf(full, sizeof full, "%s", k);

        toml_table_t* sub = toml_table_in(tab, k);
        if (sub) { flatten(s, sub, full, log_tag); continue; }
        if (toml_array_in(tab, k)) {
            OPL_WARN_F(log_tag, "config.toml: \"%s\" is an array - "
                       "unsupported, ignored", full);
            continue;
        }
        /* Built in a local and pushed only once the value typed: an
         * unsupported type leaves the list untouched. */
        cfg_entry_t tmp;
        cfg_entry_t* e = &tmp;
        memset(e, 0, sizeof *e);
        snprintf(e->key, sizeof e->key, "%s", full);

        toml_datum_t v;
        if ((v = toml_bool_in(tab, k)).ok)        { e->type = 'b'; e->i = v.u.b ? 1 : 0; e->d = (double)e->i; }
        else if ((v = toml_int_in(tab, k)).ok)    { e->type = 'i'; e->i = v.u.i; e->d = (double)v.u.i; }
        else if ((v = toml_double_in(tab, k)).ok) { e->type = 'd'; e->d = v.u.d; e->i = (int64_t)v.u.d; }
        else if ((v = toml_string_in(tab, k)).ok) {
            e->type = 's';
            snprintf(e->s, sizeof e->s, "%s", v.u.s);
            free(v.u.s);
        } else {
            OPL_WARN_F(log_tag, "config.toml: \"%s\" has an unsupported "
                       "value type - ignored", full);
            continue;
        }
        {
            cfg_entry_t* slot = (cfg_entry_t*)mod_fvec_push(&s->e);
            if (!slot) {
                OPL_ERROR_F(log_tag, "config.toml: key table allocation "
                            "failed - \"%s\" and the rest ignored", full);
                return;
            }
            *slot = tmp;
        }
    }
}

/** @brief Add the keys of a mod's config.toml to an empty slot.
 * @param s The slot.
 * @param mod_dir The mod's directory.
 * @param log_tag The mod's log tag.
 * @return 1 when the file was read, 0 when it is missing or does not parse. */
static int slot_read(cfg_slot_t* s, const char* mod_dir, const char* log_tag) {
    char path[1200];
    snprintf(path, sizeof path, "%s/config.toml", mod_dir);
    FILE* fp = fopen(path, "r");
    if (!fp) return 0;   /* no config file: every getter returns defaults */

    char errbuf[256];
    toml_table_t* root = toml_parse_file(fp, errbuf, sizeof errbuf);
    fclose(fp);
    if (!root) {
        OPL_ERROR_F(log_tag, "config.toml parse error: %s - all keys "
                    "fall back to defaults", errbuf);
        return 0;
    }
    flatten(s, root, "", log_tag);
    toml_free(root);
    return 1;
}

void openpete_mods_config_load(openpete_mod_t* mod, const char* mod_dir,
                               const char* log_tag) {
    cfg_slot_t* s = slot_of(mod, 1);
    if (!s) {
        OPL_ERROR_F("mods", "config slot allocation failed");
        return;
    }
    mod_fvec_clear(&s->e);   /* reload replaces (hot reload re-enters here) */
    if (slot_read(s, mod_dir, log_tag))
        OPL_INFO_F(log_tag, "config.toml: %d key(s) loaded", slot_keys(s));
}

openpete_mod_config_t* openpete_mod_config_read(const char* mod_dir, const char* log_tag) {
    cfg_slot_t* s = (cfg_slot_t*)calloc(1, sizeof *s);
    if (!s) return NULL;
    mod_fvec_init(&s->e, sizeof(cfg_entry_t), CFG_KEYS_INIT, NULL, 0);
    (void)slot_read(s, mod_dir, log_tag);
    return s;
}

const openpete_mod_config_t* openpete_mods_config_table(const struct openpete_mod* mod) { return slot_of(mod, 0); }

void openpete_mod_config_free(openpete_mod_config_t* cfg) {
    if (!cfg) return;
    mod_fvec_free(&cfg->e);
    free(cfg);
}

/** @brief Find a key in a slot.
 * @param s The slot.
 * @param key The dotted key path.
 * @return The entry, or NULL. */
static const cfg_entry_t* entry_in(const cfg_slot_t* s, const char* key) {
    for (int i = 0; i < slot_keys(s); i++) {
        const cfg_entry_t* e = (const cfg_entry_t*)mod_fvec_at(&s->e, (size_t)i);
        if (strcmp(e->key, key) == 0) return e;
    }
    return NULL;
}

/** @brief Find a key in a table that may be missing.
 *
 * @param cfg The table; NULL yields NULL.
 * @param key The dotted key path; NULL yields NULL.
 * @return The entry, or NULL. */
static const cfg_entry_t* find(const openpete_mod_config_t* cfg, const char* key) {
    return cfg && key ? entry_in(cfg, key) : NULL;
}

int openpete_mod_config_text(const openpete_mod_config_t* cfg, const char* key, char* out, size_t cap) {
    const cfg_entry_t* e = find(cfg, key);
    if (!e) return 0;
    if (e->type == 's') snprintf(out, cap, "s %s", e->s);
    else if (e->type == 'd') snprintf(out, cap, "d %.17g", e->d);
    else snprintf(out, cap, "%c %lld", e->type, (long long)e->i);
    return 1;
}

/** @brief Return a mod's slot, or NULL when the mod is NULL or has none. */
static const cfg_slot_t* slot_read_of(const openpete_mod_t* self) { return self ? slot_of(self, 0) : NULL; }

int openpete_mods_config_bool(openpete_mod_t* self, const char* key,
                              int def) {
    return openpete_mod_config_bool(slot_read_of(self), key, def);
}

int64_t openpete_mods_config_int(openpete_mod_t* self, const char* key,
                                 int64_t def) {
    return openpete_mod_config_int(slot_read_of(self), key, def);
}

double openpete_mods_config_float(openpete_mod_t* self, const char* key,
                                  double def) {
    return openpete_mod_config_float(slot_read_of(self), key, def);
}

int openpete_mods_config_str(openpete_mod_t* self, const char* key,
                             const char* def, char* buf, int cap) {
    return openpete_mod_config_str(slot_read_of(self), key, def, buf, cap);
}

int openpete_mod_config_bool(const openpete_mod_config_t* cfg, const char* key, int def) {
    const cfg_entry_t* e = find(cfg, key);
    if (!e) return def;
    if (e->type == 'b' || e->type == 'i') return e->i != 0;
    OPL_WARN_F("mods", "config key \"%s\" is not a bool - default used",
               key);
    return def;
}

int64_t openpete_mod_config_int(const openpete_mod_config_t* cfg, const char* key, int64_t def) {
    const cfg_entry_t* e = find(cfg, key);
    if (!e) return def;
    if (e->type == 'i' || e->type == 'b' || e->type == 'd') return e->i;
    OPL_WARN_F("mods", "config key \"%s\" is not a number - default used",
               key);
    return def;
}

double openpete_mod_config_float(const openpete_mod_config_t* cfg, const char* key, double def) {
    const cfg_entry_t* e = find(cfg, key);
    if (!e) return def;
    if (e->type == 'd' || e->type == 'i' || e->type == 'b') return e->d;
    OPL_WARN_F("mods", "config key \"%s\" is not a number - default used",
               key);
    return def;
}

int openpete_mod_config_str(const openpete_mod_config_t* cfg, const char* key, const char* def, char* buf, int cap) {
    if (!buf || cap <= 0) return 0;
    const cfg_entry_t* e = find(cfg, key);
    if (e && e->type == 's') {
        snprintf(buf, (size_t)cap, "%s", e->s);
        return 1;
    }
    if (e)
        OPL_WARN_F("mods", "config key \"%s\" is not a string - default "
                   "used", key);
    snprintf(buf, (size_t)cap, "%s", def ? def : "");
    return 0;
}

/* ── Comment-preserving writer (the Mods panel's Apply path) ─────────
 * config.toml is the USER's file - hand-written comments document what
 * each key means, so a rewrite that drops them is unacceptable. This
 * writer edits the file as text: for each edit it finds the dotted
 * path's section header and the `leaf = value` line inside it, and
 * replaces only the value span, keeping indentation and any trailing
 * comment. Missing keys append at the end of their section; missing
 * sections append at EOF. Scalars only - exactly the shapes the
 * [[config]] schema can declare. */

/* Headroom one edit can add to the text: a section header, the key and
 * its value, each bounded by the schema's own field sizes. */
#define CFGW_EDIT_GROWTH 1024
/* Size of one value as text. */
#define CFGW_VALUE_MAX 192

/** @brief Format an edit's value as a TOML literal.
 *
 * A bool prints as true or false, an integer in decimal, a float with
 * "%g" plus ".0" when the text has no '.', 'e' or 'E', and a string in
 * double quotes with '"' and '\\' escaped and its tail cut to fit cap. An
 * unknown type yields an empty string.
 * @param out the destination, NUL-terminated on return.
 * @param cap the destination size in bytes; at least 4.
 * @param e the edit whose value is formatted. */
static void cfgw_format_value(char* out, size_t cap,
                              const openpete_mods_cfg_edit_t* e) {
    switch (e->type) {
    case 'b': snprintf(out, cap, "%s", e->ival ? "true" : "false"); break;
    case 'i': snprintf(out, cap, "%lld", (long long)e->ival); break;
    case 'd':
        /* As few digits as bring the same float back: 9 always do. */
        for (int digits = 6; digits <= 9; digits++) {
            snprintf(out, cap, "%.*g", digits, e->fval);
            if ((float)strtod(out, NULL) == (float)e->fval) break;
        }
        /* TOML requires a float to carry '.' or an exponent - "%g" of
         * 2.0 prints "2", which would silently retype the key. */
        if (!strpbrk(out, ".eE") && strlen(out) + 2 < cap)
            strcat(out, ".0");
        break;
    case 's': {
        size_t o = 0;
        if (o < cap - 1) out[o++] = '"';
        for (const char* c = e->sval ? e->sval : ""; *c && o < cap - 3; c++) {
            if (*c == '"' || *c == '\\') out[o++] = '\\';
            out[o++] = *c;
        }
        out[o++] = '"';
        out[o] = '\0';
        break;
    }
    default: out[0] = '\0'; break;
    }
}

/** @brief Read the name of a `[table]` header line without its blanks and quotes, so every spelling of a plain name reads the same.
 * @param p The text after the opening bracket.
 * @param n Its length up to the line's end.
 * @param name Receives the name, cut to @p cap - 1 characters.
 * @param cap Its size. */
static void cfgw_header_name(const char* p, size_t n, char* name, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n && p[i] != ']' && o < cap - 1; i++)
        if (!strchr(" \t\"'", p[i])) name[o++] = p[i];
    name[o] = '\0';
}

/** @brief Whether edited config.toml text parses and holds the value of every edit.
 *
 * The editor finds a table and a key by the spellings it writes itself. A
 * file that spells one another way (an inline table, a dotted or quoted
 * key) gets a second definition, which a parse refuses, or one the reader
 * does not take; either would leave the mod without its settings.
 * @param text The NUL-terminated text.
 * @param len Its length.
 * @param n The number of edits.
 * @param e The edits.
 * @param log_tag The mod's log tag.
 * @return 1 when the reader would take every value, 0 after logging why not. */
static int cfgw_reads_back(const char* text, size_t len, int n,
                           const openpete_mods_cfg_edit_t* e, const char* log_tag) {
    char errbuf[256] = "out of memory";
    char* copy = (char*)malloc(len + 1);   /* the parser writes into its text */
    if (copy) memcpy(copy, text, len + 1);
    toml_table_t* root = copy ? toml_parse(copy, errbuf, sizeof errbuf) : NULL;
    free(copy);
    if (!root) {
        OPL_ERROR_F(log_tag, "config.toml would not parse after the edit: %s", errbuf);
        return 0;
    }
    cfg_slot_t got = { NULL, { 0 } };
    mod_fvec_init(&got.e, sizeof(cfg_entry_t), CFG_KEYS_INIT, NULL, 0);
    flatten(&got, root, "", log_tag);
    toml_free(root);
    int ok = 1;
    for (int i = 0; i < n && ok; i++) {
        const cfg_entry_t* r = entry_in(&got, e[i].key);
        char want[CFGW_VALUE_MAX], have[CFGW_VALUE_MAX] = "";
        cfgw_format_value(want, sizeof want, &e[i]);
        if (r) {
            const openpete_mods_cfg_edit_t back = { r->key, r->type, r->i, r->d, r->s };
            cfgw_format_value(have, sizeof have, &back);
        }
        ok = !strcmp(want, have);
        if (!ok)
            OPL_ERROR_F(log_tag, "config.toml: \"%s\" would read %s after the edit, not %s", e[i].key,
                        r ? have : "as absent", want);
    }
    mod_fvec_free(&got.e);
    return ok;
}

/** @brief Apply one edit to the config.toml text in place.
 *
 * The key splits at its last dot into a section name and a leaf; a key
 * with no dot is a root key, whose section is the text before the first
 * header. Only single-bracket headers delimit sections; a header's name
 * is read by cfgw_header_name. Inside the
 * section, the first line whose text after indentation is the leaf
 * followed by optional blanks and '=' has its value span replaced: a
 * quoted string through its closing quote, or a bare token up to a '#'
 * with trailing blanks trimmed. A missing key is inserted as
 * `leaf = value` after the section's last non-blank line, which gets a
 * line end when the text stops without one; a missing
 * section is appended at the end of the text with the key under it,
 * preceded by a blank line when the text is not empty. All spans are
 * byte offsets into text.
 * @param text the NUL-terminated file text.
 * @param len in: the text length; out: the new length.
 * @param cap the buffer capacity.
 * @param e the edit.
 * @return 0, or -1 when the section name is 96 characters or longer or
 *         the result would not fit in cap. */
static int cfgw_apply_one(char* text, size_t* len, size_t cap,
                          const openpete_mods_cfg_edit_t* e) {
    char section[96] = "", leaf[96];
    const char* dot = strrchr(e->key, '.');
    if (dot) {
        size_t sl = (size_t)(dot - e->key);
        if (sl >= sizeof section) return -1;
        memcpy(section, e->key, sl);
        section[sl] = '\0';
        snprintf(leaf, sizeof leaf, "%s", dot + 1);
    } else {
        snprintf(leaf, sizeof leaf, "%s", e->key);
    }

    char value[CFGW_VALUE_MAX];
    cfgw_format_value(value, sizeof value, e);

    /* Locate the section's span: [sec_start, sec_end). Root section is
     * everything before the first header. */
    size_t sec_start = 0, sec_end = *len;
    int in_target = section[0] == '\0'; /* root keys start in-section */
    size_t pos = 0;
    int found_section = in_target;
    while (pos < *len) {
        size_t eol = pos;
        while (eol < *len && text[eol] != '\n') eol++;
        const char* line = text + pos;
        size_t llen = eol - pos;
        /* A header line: optional ws, '[', name, ']' */
        size_t w = 0;
        while (w < llen && (line[w] == ' ' || line[w] == '\t')) w++;
        if (w < llen && line[w] == '[' && (w + 1 >= llen || line[w+1] != '[')) {
            char name[96];
            cfgw_header_name(line + w + 1, llen - w - 1, name, sizeof name);
            if (in_target) { sec_end = pos; break; } /* target section ended */
            if (section[0] && strcmp(name, section) == 0) {
                in_target = 1;
                found_section = 1;
                sec_start = eol < *len ? eol + 1 : eol;
                sec_end = *len;
            }
        }
        pos = eol < *len ? eol + 1 : eol;
    }

    if (found_section) {
        /* Find `leaf =` inside [sec_start, sec_end). */
        size_t p2 = sec_start;
        while (p2 < sec_end) {
            size_t eol = p2;
            while (eol < sec_end && text[eol] != '\n') eol++;
            char* line = text + p2;
            size_t llen = eol - p2;
            size_t w = 0;
            while (w < llen && (line[w] == ' ' || line[w] == '\t')) w++;
            size_t kl = strlen(leaf);
            if (w + kl <= llen && memcmp(line + w, leaf, kl) == 0) {
                size_t a = w + kl;
                while (a < llen && (line[a] == ' ' || line[a] == '\t')) a++;
                if (a < llen && line[a] == '=') {
                    a++;
                    while (a < llen && (line[a] == ' ' || line[a] == '\t'))
                        a++;
                    /* Value span: quoted string or bare token, up to a
                     * trailing comment. */
                    size_t b = a;
                    if (b < llen && line[b] == '"') {
                        b++;
                        while (b < llen &&
                               !(line[b] == '"' && line[b-1] != '\\'))
                            b++;
                        if (b < llen) b++;
                    } else {
                        while (b < llen && line[b] != '#') b++;
                        while (b > a && (line[b-1] == ' ' ||
                                         line[b-1] == '\t'))
                            b--;
                    }
                    size_t vlen = strlen(value);
                    size_t old_span = b - a;
                    if (*len - old_span + vlen >= cap) return -1;
                    memmove(text + p2 + a + vlen, text + p2 + b,
                            *len - (p2 + b) + 1);
                    memcpy(text + p2 + a, value, vlen);
                    *len = *len - old_span + vlen;
                    return 0;
                }
            }
            p2 = eol < sec_end ? eol + 1 : eol;
        }
        /* Key missing: insert at the section's end (before the next
         * header), after trimming trailing blank lines of the span. */
        size_t ins = sec_end;
        while (ins > sec_start &&
               (text[ins-1] == '\n' || text[ins-1] == ' ' ||
                text[ins-1] == '\t')) {
            if (text[ins-1] == '\n' && ins >= 2 && text[ins-2] != '\n')
                break;
            ins--;
        }
        char add[320];
        int alen = snprintf(add, sizeof add, "%s%s = %s\n",
                            ins && text[ins-1] != '\n' ? "\n" : "", leaf, value);
        if (alen < 0 || *len + (size_t)alen >= cap) return -1;
        memmove(text + ins + alen, text + ins, *len - ins + 1);
        memcpy(text + ins, add, (size_t)alen);
        *len += (size_t)alen;
        return 0;
    }

    /* Section missing: append it. */
    char add[448];
    int alen = snprintf(add, sizeof add, "%s%s[%s]\n%s = %s\n",
                        *len && text[*len-1] != '\n' ? "\n" : "",
                        *len ? "\n" : "", section, leaf, value);
    if (alen < 0 || *len + (size_t)alen >= cap) return -1;
    memcpy(text + *len, add, (size_t)alen + 1);
    *len += (size_t)alen;
    return 0;
}

/** @brief Read a config.toml and apply edits to its text, in memory.
 * @param path The file.
 * @param log_tag The mod's log tag.
 * @param n The number of edits.
 * @param e The edits.
 * @param out Receives the whole new text, a byte order mark included; the caller frees it, also on failure.
 * @param out_len Receives its length.
 * @return 0, or -1, logged: the file cannot be read, or an edit does not take. */
static int cfgw_compose(const char* path, const char* log_tag, int n, const openpete_mods_cfg_edit_t* e,
                        mod_fvec* out, size_t* out_len) {
    memset(out, 0, sizeof *out);
    char* have = NULL;
    size_t len = 0;
    if (op_file_read_whole(path, &have, &len) == OP_FILE_UNREADABLE) {
        OPL_ERROR_F(log_tag, "config.toml: %s exists but cannot be read - "
                    "file left unchanged", path);
        return -1;
    }

    /* The buffer is the file plus what the edits can append, so the
     * editable size is the file's own size. */
    const size_t cap = len + (size_t)n * CFGW_EDIT_GROWTH + 1;
    mod_fvec_init(out, 1, cap, NULL, 0);
    if (mod_fvec_resize(out, cap) != 0) {
        free(have);
        OPL_ERROR_F(log_tag, "config.toml: edit buffer allocation failed "
                    "- file left unchanged");
        return -1;
    }
    char* text = (char*)mod_fvec_data(out);
    if (have) memcpy(text, have, len);
    free(have);
    text[len] = '\0';

    /* The edits see the text after a byte order mark, which stays. */
    const size_t bom = op_text_bom(text);
    len -= bom;
    for (int i = 0; i < n; i++) {
        if (cfgw_apply_one(text + bom, &len, cap - bom, &e[i]) != 0) {
            OPL_ERROR_F(log_tag, "config.toml: failed to write \"%s\" - "
                        "file left unchanged", e[i].key);
            return -1;
        }
    }

    len += bom;
    if (!cfgw_reads_back(text, len, n, e, log_tag)) {
        OPL_ERROR_F(log_tag, "config.toml: file left unchanged");
        return -1;
    }
    *out_len = len;
    return 0;
}

/* Held from the read of a file to its replacement: the Mods tab's Apply writes on
 * the display's thread, a slider's save on the sim thread, and neither may put
 * back what the other has just written. */
static atomic_int s_writing;   /* thread-roles: taken by any thread that writes */

/** @brief Apply edits to a mod's config.toml; one writer at a time (openpete_mods_config_write). */
static int config_write(const char* mod_dir, const char* log_tag,
                               int n, const openpete_mods_cfg_edit_t* e) {
    char path[1200];
    snprintf(path, sizeof path, "%s/config.toml", mod_dir);
    mod_fvec buf;
    size_t len = 0;
    if (cfgw_compose(path, log_tag, n, e, &buf, &len) != 0) {
        mod_fvec_free(&buf);
        return -1;
    }
    int rc = op_atomic_write_file_ex(path, mod_fvec_data(&buf), len, OP_ATOMIC_FOLLOW);
    mod_fvec_free(&buf);
    if (rc != 0) {
        OPL_ERROR_F(log_tag, "config.toml: write failed - original kept");
        return -1;
    }
    OPL_INFO_F(log_tag, "config.toml: %d key(s) written", n);
    return 0;
}

int openpete_mods_config_write(const char* mod_dir, const char* log_tag, int n, const openpete_mods_cfg_edit_t* e) {
    while (atomic_exchange_explicit(&s_writing, 1, memory_order_acquire)) sched_yield();   /* the other one is at the disk */
    const int rc = config_write(mod_dir, log_tag, n, e);
    atomic_store_explicit(&s_writing, 0, memory_order_release);
    return rc;
}

openpete_mod_config_t* openpete_mod_config_read_edited(const char* mod_dir, const char* log_tag, int n,
                                                       const openpete_mods_cfg_edit_t* e) {
    if (n <= 0) return openpete_mod_config_read(mod_dir, log_tag);
    char path[1200], errbuf[256];
    snprintf(path, sizeof path, "%s/config.toml", mod_dir);
    mod_fvec buf;
    size_t len = 0;
    openpete_mod_config_t* s = NULL;
    if (cfgw_compose(path, log_tag, n, e, &buf, &len) == 0 && (s = (openpete_mod_config_t*)calloc(1, sizeof *s)) != NULL) {
        char* text = (char*)mod_fvec_data(&buf);
        toml_table_t* root = toml_parse(text + op_text_bom(text), errbuf, sizeof errbuf);
        mod_fvec_init(&s->e, sizeof(cfg_entry_t), CFG_KEYS_INIT, NULL, 0);
        if (root) flatten(s, root, "", log_tag);   /* it parsed while it was composed */
        toml_free(root);
    }
    mod_fvec_free(&buf);
    return s;
}
