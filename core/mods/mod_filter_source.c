/* mod_filter_source.c - a texture filter's file, checked by itself (see
 * mod_filter_source.h). */

#include "mod_filter_source.h"

#include "mod_filter.h"
#include "mod_filter_text.h"
#include "mod_glsl.h"
#include "mod_glsl_tokens.h"
#include "mod_mat_link.h"
#include "mod_spv_filter.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The header, one line, so that the filter's first line can follow in the
 * same one and every line keeps its number. The struct's last member is one that no text can name: a
 * comparison of two whole OpTexel is known by it, and a constructor written
 * for the documented members does not fit. The functions return what the
 * compiler cannot know, so that nothing is concluded from it. */
static const char k_header[] =
    "struct OpTexel { uint key; bool on; uint op_whole_; }; "
    "int op_unknown_; "
    "int op_at(int x, int y) { return op_unknown_ + x + y; } "
    "vec3 op_key_rgb(uint key) { return vec3(op_unknown_ + int(key)); } ";

/* Names the text shares with the header. */
static const char k_shared[] = "OpTexel op_at op_key_rgb op_filter";

const char* openpete_mod_filter_source_header(void) { return k_header; }

/** @brief Record the refusal.
 *
 * @return -1. */
static int refuse(openpete_mod_filter_source_t* o, int line, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(o->why, sizeof o->why, fmt, ap);
    va_end(ap);
    o->line = line;
    return -1;
}

/* ------------------------------------------------------------------ */
/* the file as it is written                                           */

/** @brief Return whether a word is a directive that a filter may use. */
static int directive_listed(const char* s, size_t len) {
    static const char* const k[] = { "define", "undef", "if", "ifdef", "ifndef", "elif", "else", "endif", "error" };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (strlen(k[i]) == len && memcmp(k[i], s, len) == 0) return 1;
    return 0;
}

/** @brief Judge a directive, whose name the preprocessor would keep to itself: one a filter cannot use, or a macro with a name of the engine's.
 *
 * @param s The text after its `#`.
 * @return 0, or -1 when it is refused. */
static int directive_judge(openpete_mod_filter_source_t* o, const char* s, int line) {
    s += strspn(s, " \t");
    size_t len = 0;
    while (id_char(s[len])) len++;
    if (len && !directive_listed(s, len)) return refuse(o, line, "#%.*s cannot be used here", (int)(len > 60 ? 60 : len), s);
    if (strncmp(s, "define", len) != 0 && strncmp(s, "undef", len) != 0) return 0;
    s += len + strspn(s + len, " \t");
    for (len = 0; id_char(s[len]);) len++;
    if (!openpete_mod_filter_engine_name(s, len)) return 0;
    return refuse(o, line, "the macro name \"%.*s\" begins like op_at, OP_PICKS and OpTexel, which are the engine's", (int)(len > 60 ? 60 : len), s);
}

/** @brief Return the length of the comment at a place, with the line break that ends a line comment left out; 0 for no comment, -1 for one that does not end. */
static long comment_length(const char* s) {
    if (s[0] == '/' && s[1] == '*') {
        const char* end = strstr(s + 2, "*/");
        return end ? (long)(end + 2 - s) : -1;
    }
    if (s[0] != '/' || s[1] != '/') return 0;
    long k = 2;
    while (s[k] && (s[k] != '\n' || s[k - 1] == '\\' || (s[k - 1] == '\r' && s[k - 2] == '\\'))) k++;
    return k;
}

/** @brief Return whether a backslash at a place joins the next line to its own. */
static int joins_line(const char* s) { return s[0] == '\\' && (s[1] == '\n' || (s[1] == '\r' && s[2] == '\n')); }

/** @brief Judge a character outside of comments.
 *
 * @param directive Whether it stands in a directive, where `#error` takes any sign.
 * @return 0, or -1 when GLSL does not have it. */
static int character_judge(openpete_mod_filter_source_t* o, const char* s, int directive, int line) {
    const unsigned char c = (unsigned char)*s;
    if (c >= 127)
        return refuse(o, line, "a character that GLSL does not have (byte %02X), such as a typographic quote or a hard space", c);
    if (directive || joins_line(s) || !strchr("@$`\"'\\", c)) return 0;
    return refuse(o, line, "GLSL has no %c", c);
}

/** @brief Look through the file for what the preprocessor drops or reports in another line: directives, characters GLSL does not have, a comment without an end.
 *
 * @return 0, or -1 when the text is refused. */
static int scan(openpete_mod_filter_source_t* o, const char* s) {
    int line = 1, fresh = 1, directive = 0;   /* fresh: only blanks and comments stand before this place in its line */
    for (long skip; *s; s += skip) {
        skip = comment_length(s);
        if (skip < 0) return refuse(o, line, "the comment that begins here does not end");
        for (long k = 0; k < skip; k++) line += s[k] == '\n';
        if (skip) continue;
        if (fresh && *s == '#') {
            if (directive_judge(o, s + 1, line) != 0) return -1;
            directive = 1;
        }
        if (character_judge(o, s, directive, line) != 0) return -1;
        const int joins = joins_line(s), ends = *s == '\n';
        skip = joins ? 1 + (long)strcspn(s, "\n") : 1;
        line += ends || joins;
        directive &= !ends;
        fresh = ends || (fresh && isspace((unsigned char)*s));
    }
    return 0;
}

/** @brief Copy a file's bytes into a text, a byte order mark as blanks, and look through it.
 *
 * @return The malloc'd text, or NULL when it is refused. */
static char* read_source(openpete_mod_filter_source_t* o, const char* src, size_t len) {
    if (len > OPENPETE_MOD_FILTER_FILE_MAX) {
        refuse(o, 0, "the file is larger than %u KB", OPENPETE_MOD_FILTER_FILE_MAX / 1024u);
        return NULL;
    }
    if (memchr(src, 0, len)) { refuse(o, 0, "the file holds a zero byte: it is no text"); return NULL; }
    char* s = (char*)malloc(len + 1);
    if (!s) { refuse(o, 0, "out of memory"); return NULL; }
    memcpy(s, src, len);
    s[len] = '\0';
    if (strncmp(s, "\xEF\xBB\xBF", 3) == 0) memset(s, ' ', 3);
    if (scan(o, s) == 0) return s;
    free(s);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* the compiler's messages                                             */

/** @brief Take the filter's prefix out of a text, in place. */
static void unprefix(char* s) {
    const size_t len = strlen(OPENPETE_MOD_FILTER_PREFIX);
    for (char* p = s; (p = strstr(p, OPENPETE_MOD_FILTER_PREFIX)) != NULL;) memmove(p, p + len, strlen(p + len) + 1);
}

/** @brief Make every run of white space one space and take it off the end, in place. */
static void squeeze(char* s) {
    char* o = s;
    for (const char* p = s; *p; p++) {
        const char c = isspace((unsigned char)*p) ? ' ' : *p;
        if (c != ' ' || (o != s && o[-1] != ' ')) *o++ = c;
    }
    while (o != s && o[-1] == ' ') o--;
    *o = '\0';
}

/** @brief Return which of op_filter's arrays a line of the text indexes with a number.
 *
 * The compiler's message about an index past an array's end gives the
 * number alone.
 * @return The array's name, "" when it is none of at, w and t. */
static const char* indexed_in(const openpete_mod_filter_text_t* t, int line, int index) {
    const char* const names[] = { t->w, t->at, t->t };
    const char* s = t->text;
    for (; line > 1 && s; line--) s = strchr(s, '\n') ? strchr(s, '\n') + 1 : NULL;
    for (uint32_t len; s && *s && *s != '\n'; s += len) {
        const int kind = tok_at(s, 0, &len);
        const char* open = s + len + strspn(s + len, " ");
        if (kind != TK_ID || *open != '[' || strtol(open + 1, NULL, 0) != index) continue;
        for (int k = 0; k < 3; k++)
            if (names[k][0] && strlen(names[k]) == len && memcmp(names[k], s, len) == 0) return names[k];
    }
    return "";
}

/** @brief Refuse an index past the end of an array, naming what gives the array its size.
 *
 * @param name The array.
 * @param index The index.
 * @param size The array's size, 0 when it is not known.
 * @return -1. */
static int refuse_index(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, int line, const char* name, int index, int size) {
    if (name[0] && (strcmp(name, t->w) == 0 || strcmp(name, t->at) == 0))
        return refuse(o, line, "%s[%d] is past picks = %d: the places are 0 to %d", name, index, t->picks, t->picks - 1);
    if (name[0] && strcmp(name, t->t) == 0)
        return refuse(o, line, "%s[%d] is past the footprint's %d texels; op_at gives a texel's place", name, index, t->texels);
    if (!name[0] || strcmp(name, "indexable") == 0) name = "an array";   /* the compiler's copy of a constant */
    if (size) return refuse(o, line, "place %d of %s, which has %d", index, name, size);
    return refuse(o, line, "place %d is past the end of the array", index);
}

/** @brief Refuse a text for a function that calls itself or has no body, which the compiler reports without a line and with the function's name in the next one.
 *
 * @param e The message; changed.
 * @return -1, or 0 for any other message. */
static int refuse_function(openpete_mod_filter_source_t* o, char* e) {
    static const struct { const char *says, *line; } k[] = {
        { "Recursion detected:", "the function %.*s calls itself, which GLSL does not have" },
        { "No function definition (body) found:", "the function %.*s is declared and never written out" }
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        char* name = strstr(e, k[i].says);
        if (!name) continue;
        name += strcspn(name, "\n");
        name += strspn(name, "\n\t ");
        return refuse(o, 0, k[i].line, (int)strcspn(name, "("), name);
    }
    return 0;
}

/** @brief Turn the compiler's messages into the refusal: its first error, or a line for one that names no cause.
 *
 * @param log The messages; changed.
 * @return -1. */
static int refuse_compile(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, char* log) {
    unprefix(log);
    char* e = strstr(log, "ERROR: ");
    if (!e) {
        squeeze(log);
        return refuse(o, 0, "does not compile: %s", log[0] ? log : "the compiler gave no reason");
    }
    e += strlen("ERROR: ");
    int line = 0, at = 0;
    if (sscanf(e, "%*d:%d: %n", &line, &at) != 1 || !at) line = at = 0;
    if (!line && refuse_function(o, e) != 0) return -1;
    e += at;
    e[strcspn(e, "\n")] = '\0';
    squeeze(e);
    const char* past = strstr(e, "array index out of range '");
    if (past) {
        const int index = atoi(past + strlen("array index out of range '"));
        return refuse_index(o, t, line, indexed_in(t, line, index), index, 0);
    }
    if (strncmp(e, "'op_filter' :", 13) == 0) return refuse(o, 0, "op_filter needs another form: %s", openpete_mod_filter_form(t->sees_t));
    if (strncmp(e, "'' : ", 5) == 0) e += 5;   /* a message about no word */
    return refuse(o, line, "%s", e);
}

/* ------------------------------------------------------------------ */
/* the module                                                          */

/** @brief Turn what the module's reader found into the refusal.
 *
 * @return -1. */
static int refuse_module(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, openpete_mod_spv_filter_t* f) {
    unprefix(f->name);
    switch (f->why) {
    case OPENPETE_MOD_SPV_FILTER_FOREIGN:
        return refuse(o, f->line, "not one of the things a filter may use (SPIR-V instruction %d)", (int)f->number);
    case OPENPETE_MOD_SPV_FILTER_GLOBAL:
        return refuse(o, f->line, "the global variable %s is written: a filter keeps nothing between two calls", f->name);
    case OPENPETE_MOD_SPV_FILTER_WHOLE:
        return refuse(o, f->line, "two whole OpTexel are compared: compare their members, such as a.key == b.key");
    case OPENPETE_MOD_SPV_FILTER_TURNS:
        return refuse(o, f->line, "nothing fixed in the file ends this loop: count from a number to a number; what depends on the pixel may only end it earlier");
    case OPENPETE_MOD_SPV_FILTER_LARGE:
        return refuse(o, 0, "%s holds more than %d numbers", !f->name[0] || strcmp(f->name, "indexable") == 0 ? "an array" : f->name, OPENPETE_MOD_SPV_FILTER_NUMBERS_MAX);
    case OPENPETE_MOD_SPV_FILTER_LONG:
        return refuse(o, f->line, "the filter takes more than %u steps for one pixel, every turn of its loops and every call counted", OPENPETE_MOD_SPV_FILTER_RUN_MAX);
    case OPENPETE_MOD_SPV_FILTER_NESTED: return refuse(o, f->line, "calls, branches and loops stand in one another too deep");
    case OPENPETE_MOD_SPV_FILTER_INDEX: return refuse_index(o, t, f->line, f->name, (int)f->number, f->size);
    default: return refuse(o, f->line, "the compiler's output cannot be read");
    }
}

/** @brief Compile the filter's own text between the header and an entry point, and judge the module.
 *
 * @return 0, or -1 when the text is refused. */
static int judge(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t) {
    static const char k_form[] = "void main() { %svec2 f = vec2(0.0), px = vec2(0.0); ivec2 at[%d]; float w[%d]; op_filter(%sf, px, at, w); }\n";
    const size_t head = strlen(k_header), len = strlen(o->text), cap = 4096;
    char* src = (char*)malloc(head + len + sizeof k_form + 64);
    char* log = (char*)calloc(1, cap);
    uint32_t* spv = NULL;
    size_t words = 0;
    if (src && log) {
        char texels[32] = "";
        if (t->sees_t) snprintf(texels, sizeof texels, "OpTexel t[%d]; ", t->texels);
        memcpy(src, k_header, head);
        memcpy(src + head, o->text, len);
        snprintf(src + head + len, sizeof k_form + 64, k_form, texels, t->picks, t->picks, t->sees_t ? "t, " : "");
        words = openpete_mod_glsl_compile_text(src, log, cap, &spv);
    }
    int rc = words ? 0 : log ? refuse_compile(o, t, log) : refuse(o, 0, "out of memory");
    openpete_mod_spv_filter_t f;
    if (rc == 0 && !openpete_mod_spv_filter_ok(spv, words, "op_filter(", "OpTexel", &f)) rc = refuse_module(o, t, &f);
    free(spv);
    free(log);
    free(src);
    return rc;
}

/** @brief Write a file's macros out.
 *
 * @param t The filter's row and its names of GLSL.
 * @return The malloc'd text, or NULL when it is refused. */
static char* expand(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, const char* src) {
    char macros[64], log[4096] = "";
    snprintf(macros, sizeof macros, "#define OP_PICKS %d\n#define OP_TEXELS %d\n", t->picks, t->texels);
    char* plain = openpete_mod_glsl_preprocess_text(src, macros, log, sizeof log);
    if (!plain) (void)refuse_compile(o, t, log);
    return plain;
}

int openpete_mod_filter_source_check(const char* src, size_t len, int footprint, int picks, int sees,
                                     openpete_mod_filter_source_t* out) {
    memset(out, 0, sizeof *out);
    char* file = read_source(out, src, len);
    if (!file) return -1;
    openpete_mod_filter_text_t t;
    memset(&t, 0, sizeof t);
    t.texels = openpete_mod_filter_texels(footprint);
    t.picks = picks;
    t.sees_t = sees != OPENPETE_MOD_FILTER_NOTHING;
    char* plain = expand(out, &t, file);
    openpete_mod_link_ctx_t* glsl = openpete_mod_link_ctx_new("");
    int rc = plain ? 0 : -1;
    if (rc == 0 && !glsl) rc = refuse(out, 0, "out of memory");
    t.text = plain;
    t.glsl = glsl;
    if (rc == 0 && openpete_mod_filter_text_judge(&t) != 0) rc = refuse(out, t.line, "%s", t.why);
    if (rc == 0) {
        out->text = openpete_mod_link_prefix(glsl, plain, OPENPETE_MOD_FILTER_PREFIX, k_shared, t.own);
        rc = out->text ? judge(out, &t) : refuse(out, 0, "out of memory");
    }
    if (rc != 0) {
        free(out->text);
        out->text = NULL;
    }
    free(t.own);
    openpete_mod_link_ctx_free(glsl);
    free(plain);
    free(file);
    return rc;
}
