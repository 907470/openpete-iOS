/* mod_filter_source.c - a texture filter's file, checked by itself (see
 * mod_filter_source.h). */

#include "mod_filter_source.h"

#include "mod_filter.h"
#include "mod_filter_edit.h"
#include "mod_filter_macros.h"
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
    "vec3 op_key_rgb(uint key) { return vec3(op_unknown_ + int(key)); } "
    "int op_num_i_(int i) { return op_unknown_ + i; } "
    "float op_num_f_(int i) { return float(op_unknown_ + i); } "
    "bool op_num_b_(int i) { return op_unknown_ == i; } ";

/* Ahead of the header when the loops are marked. */
static const char k_mark[] = "bool op_turn_(int k) { return true; } ";

/* Names the text shares with the header. */
static const char k_shared[] = "OpTexel op_at op_key_rgb op_filter op_num_i_ op_num_f_ op_num_b_";

const char* openpete_mod_filter_source_header(void) { return k_header; }

/* Bytes of the compiler's messages that are read. */
#define LOG_MAX 4096

/* The words that macros may write out, by the estimate of mod_filter_macros.h,
 * which counts both arms of an #if: what the compiler still does in a moment. */
#define MACRO_WORDS_MAX (8 * OPENPETE_MOD_FILTER_WORDS_MAX)

/** @brief Record a refusal that names a cause in the file.
 *
 * @return -1. */
static int refuse(openpete_mod_filter_source_t* o, int line, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(o->why, sizeof o->why, fmt, ap);
    va_end(ap);
    o->line = line;
    o->in_file = 1;
    return -1;
}

/** @brief Record a refusal that another check of the same file may not come to, such as one for lack of memory.
 *
 * @param why It, "" when one is recorded already.
 * @return -1. */
static int refuse_unsure(openpete_mod_filter_source_t* o, const char* why) {
    if (why[0]) (void)refuse(o, 0, "%s", why);
    o->in_file = 0;
    return -1;
}

/* ------------------------------------------------------------------ */
/* the file as it is written                                           */

/** @brief Return whether a word is a directive that a filter may use. */
static int directive_listed(const char* s) {
    static const char* const k[] = { "define", "undef", "if", "ifdef", "ifndef", "elif", "else", "endif", "error" };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (strcmp(k[i], s) == 0) return 1;
    return 0;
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

/** @brief Read the word at a place as the preprocessor does, which drops comments and blanks ahead of it and joins its lines first.
 *
 * @param s The text.
 * @param word Receives the word, cut; "" when none stands there.
 * @return The text behind it. */
static const char* directive_word(const char* s, char word[64]) {
    size_t n = 0;
    for (long skip = 1; skip > 0;) {
        skip = joins_line(s) ? (long)strcspn(s, "\n") + 1 : *s == ' ' || *s == '\t' ? 1 : s[0] == '/' && s[1] == '*' ? comment_length(s) : 0;
        if (skip > 0) s += skip;
    }
    while (id_char(*s) || joins_line(s)) {
        if (joins_line(s)) { s += strcspn(s, "\n") + 1; continue; }
        if (n < 63) word[n++] = *s;
        s++;
    }
    word[n] = '\0';
    return s;
}

/** @brief Judge a directive, whose name the preprocessor would keep to itself: one a filter cannot use, or a macro with a name of the engine's.
 *
 * @param s The text after its `#`.
 * @return 0, or -1 when it is refused. */
static int directive_judge(openpete_mod_filter_source_t* o, const char* s, int line) {
    char word[64];
    s = directive_word(s, word);
    if (word[0] && !directive_listed(word)) return refuse(o, line, "#%.60s cannot be used here", word);
    if (strcmp(word, "define") != 0 && strcmp(word, "undef") != 0) return 0;
    (void)directive_word(s, word);
    if (!openpete_mod_filter_engine_name(word, strlen(word))) return 0;
    return refuse(o, line, "the macro name \"%.60s\" begins like op_at, OP_PICKS and OpTexel, which are the engine's", word);
}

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

/** @brief Refuse a number's name in a directive, where the preprocessor would take it for 0 or for a macro.
 *
 * @param s The text at the beginning of a word.
 * @return 0, or -1 when it is one. */
static int number_in_directive(openpete_mod_filter_source_t* o, const char* s, const openpete_mod_filter_text_t* t, int line) {
    size_t len = 0;
    while (id_char(s[len])) len++;
    for (int k = 0; k < t->params; k++)
        if (strlen(t->param[k].name) == len && memcmp(s, t->param[k].name, len) == 0)
            return refuse(o, line, "%s has no value yet where the lines with # are read", t->param[k].name);
    return 0;
}

/** @brief Look through the file for what the preprocessor drops or reports in another line: directives, characters GLSL does not have, a comment without an end.
 *
 * @return 0, or -1 when the text is refused. */
static int scan(openpete_mod_filter_source_t* o, const char* s, const openpete_mod_filter_text_t* t) {
    const char* const begin = s;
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
        if (directive && id_char(*s) && (s == begin || !id_char(s[-1])) && number_in_directive(o, s, t, line) != 0) return -1;
        const int joins = joins_line(s), ends = *s == '\n';
        skip = joins ? 1 + (long)strcspn(s, "\n") : 1;
        line += ends || joins;
        directive &= !ends;
        fresh = ends || (fresh && isspace((unsigned char)*s));
    }
    return 0;
}

/** @brief Copy a file's bytes into a text, a byte order mark as blanks and a lone carriage return as a line break, and look through it.
 *
 * @return The malloc'd text, or NULL when it is refused. */
static char* read_source(openpete_mod_filter_source_t* o, const char* src, size_t len, const openpete_mod_filter_text_t* t) {
    if (len > OPENPETE_MOD_FILTER_FILE_MAX) {
        refuse(o, 0, "the file is larger than %u KB", OPENPETE_MOD_FILTER_FILE_MAX / 1024u);
        return NULL;
    }
    if (memchr(src, 0, len)) { refuse(o, 0, "the file holds a zero byte: it is no text"); return NULL; }
    char* s = (char*)malloc(len + 1);
    if (!s) { refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY); return NULL; }
    memcpy(s, src, len);
    s[len] = '\0';
    if (strncmp(s, "\xEF\xBB\xBF", 3) == 0) memset(s, ' ', 3);
    for (char* p = s; (p = strchr(p, '\r')) != NULL; p++)
        if (p[1] != '\n') *p = '\n';   /* a line's end to the compiler too */
    if (scan(o, s, t) == 0) return s;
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

/** @brief Return the number of the filter's that is read in a line of the text, or NULL. */
static const char* number_in_line(const openpete_mod_filter_text_t* t, int line) {
    const char* s = t->text;
    while (--line > 0 && s) s = (s = strchr(s, '\n')) ? s + 1 : NULL;
    for (size_t at = 0; s && s[at] && s[at] != '\n'; at++) {
        if (!id_char(s[at]) || (at && id_char(s[at - 1]))) continue;
        for (int k = 0; k < t->params; k++) {
            const size_t len = strlen(t->param[k].name);
            if (strncmp(s + at, t->param[k].name, len) == 0 && !id_char(s[at + len])) return t->param[k].name;
        }
    }
    return NULL;
}

/** @brief Turn the compiler's messages into the refusal: its first error, or a line for one that names no cause.
 *
 * @param log The messages; changed.
 * @return -1. */
static int refuse_compile(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, char* log) {
    char* e = strstr(log, "ERROR: ");
    if (!e) {
        squeeze(log);
        (void)refuse(o, 0, "does not compile: %s", log[0] ? log : "the compiler gave no reason");
        return refuse_unsure(o, "");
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
    if (strstr(e, "overloaded functions must have the same"))
        return refuse(o, line, "GLSL has a function with this name and these arguments already: give yours another name");
    if (strncmp(e, "'op_filter' :", 13) == 0) return refuse(o, 0, "op_filter needs another form: %s", openpete_mod_filter_form(t->sees_t));
    const char* const number = strstr(e, "const") && line ? number_in_line(t, line) : NULL;
    if (number) return refuse(o, line, "%s is not known when the shader is compiled, and a constant has to stand here", number);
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
    case OPENPETE_MOD_SPV_FILTER_BUILT: return refuse(o, f->line, "a filter builds no OpTexel of its own");
    case OPENPETE_MOD_SPV_FILTER_TURNS: return refuse(o, f->line, "nothing ends this loop");
    case OPENPETE_MOD_SPV_FILTER_LARGE:
        return refuse(o, 0, "%s holds more than %d numbers", !f->name[0] || strcmp(f->name, "indexable") == 0 ? "an array" : f->name, OPENPETE_MOD_SPV_FILTER_NUMBERS_MAX);
    case OPENPETE_MOD_SPV_FILTER_LONG:
        return refuse(o, f->line, "the filter takes more than %u steps for one pixel, every turn of its loops and every call counted", OPENPETE_MOD_SPV_FILTER_RUN_MAX);
    case OPENPETE_MOD_SPV_FILTER_NESTED: return refuse(o, f->line, "calls, branches and loops stand in one another too deep");
    case OPENPETE_MOD_SPV_FILTER_INDEX: return refuse_index(o, t, f->line, f->name, (int)f->number, f->size);
    default: return refuse_unsure(o, "the compiler's output cannot be read");
    }
}

/** @brief Compile a filter's text between the header and an entry point that calls op_filter.
 *
 * @param ahead What stands ahead of the header.
 * @param log Receives the compiler's messages; LOG_MAX bytes.
 * @param spv Receives the malloc'd words.
 * @return Their count, or 0. */
static size_t compile(const openpete_mod_filter_text_t* t, const char* ahead, const char* text, char* log, uint32_t** spv) {
    static const char k_form[] = "void main() { %svec2 f, px; ivec2 at[%d]; float w[%d]; op_filter(%sf, px, at, w); }\n";
    const size_t cap = strlen(ahead) + strlen(k_header) + strlen(text) + sizeof k_form + 64;
    char texels[32] = "", *src = (char*)malloc(cap);
    *spv = NULL;
    log[0] = '\0';
    if (!src) return 0;
    if (t->sees_t) snprintf(texels, sizeof texels, "OpTexel t[%d]; ", t->texels);
    const int n = snprintf(src, cap, "%s%s%s", ahead, k_header, text);
    snprintf(src + n, cap - (size_t)n, k_form, texels, t->picks, t->picks, t->sees_t ? "t, " : "");
    const size_t words = openpete_mod_glsl_compile_text(src, log, LOG_MAX, spv);
    free(src);
    return words;
}

/** @brief Refuse a file because an edited form of it does not compile: by what the compiler says about the text itself.
 *
 * Where it has nothing against that the edit is at fault, or the compile of
 * the edited form had no memory.
 * @param log LOG_MAX bytes, overwritten.
 * @return -1. */
static int refuse_text(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, char* log) {
    uint32_t* spv = NULL;
    const size_t words = compile(t, "", t->text, log, &spv);
    free(spv);
    return words ? refuse_unsure(o, "the engine cannot put its guards into this file") : refuse_compile(o, t, log);
}

/** @brief Give the names that the file shares with GLSL the filter's prefix, and then every other name.
 *
 * Where a function of the file has a name of GLSL's, the compiler says which
 * calls are the file's: the text is compiled with every call in a line of its
 * own. Where that fails, the function may be one that GLSL has with the same
 * arguments, and all calls count as the file's.
 * @param log LOG_MAX bytes, overwritten.
 * @return The malloc'd text, or NULL when out of memory. */
static char* name(const openpete_mod_filter_text_t* t, char* log) {
    char* split = openpete_mod_filter_edit_calls(t->text, t->glsl);
    uint8_t* called = NULL;
    size_t lines = 2;
    if (split && split[0]) {
        for (const char* s = split; *s; s++) lines += *s == '\n';
        called = (uint8_t*)calloc(lines, 1);
        uint32_t* spv = NULL;
        const size_t words = compile(t, "", split, log, &spv);
        if (called && !words) memset(called, 1, lines);
        if (called && words) openpete_mod_spv_filter_calls(spv, words, called, lines);
        free(spv);
    }
    char *named = NULL, *text = NULL;
    if (split && (called || !split[0])) named = openpete_mod_filter_edit_names(t->text, t->glsl, called, lines);
    if (named) text = openpete_mod_link_prefix(t->glsl, named, OPENPETE_MOD_FILTER_PREFIX, k_shared);
    free(named);
    free(called);
    free(split);
    return text;
}

/** @brief Return the turns that the budget has for a counted loop when no other loop takes any: what the loops round it take for the turn it stands in is off already.
 *
 * @param round For each loop the number + 1 of the counted one round it.
 * @param at Where the loops stand. */
static int turns_of(const uint32_t* cost, const uint32_t* round, const openpete_mod_filter_loop_t* at, int k) {
    uint32_t left = OPENPETE_MOD_SPV_FILTER_RUN_MAX;
    for (uint32_t r = round[k]; r; r = round[r - 1]) left -= cost[r - 1] < left ? cost[r - 1] : left;
    return (int)(left / cost[k]) - at[k].asks;
}

/** @brief Work out how many turns the counted loops get, and note the one with the fewest.
 *
 * @param text The text with its names.
 * @param cost For each loop the steps of one turn, 0 for one that is known to end.
 * @param round As turns_of has it.
 * @return 0, or -1 when a loop would be cut in its first turn. */
static int count_turns(openpete_mod_filter_source_t* o, const char* text, const uint32_t* cost, const uint32_t* round, int loops) {
    openpete_mod_filter_loop_t* at = (openpete_mod_filter_loop_t*)calloc((size_t)loops + 1, sizeof *at);
    int rc = 0;
    if (!at || openpete_mod_filter_edit_loops(text, at, loops) != 0) {
        free(at);
        return refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY);
    }
    for (int k = 0; rc == 0 && k < loops; k++) {
        if (!cost[k]) continue;
        const int turns = turns_of(cost, round, at, k);
        if (turns < 1)
            rc = refuse(o, at[k].line, "one turn of this loop takes %u steps: too many for a loop that is not known to end, which has %u for all its turns", cost[k], OPENPETE_MOD_SPV_FILTER_RUN_MAX);
        if (!o->notes.counted++ || turns < o->notes.counted_turns) {
            o->notes.counted_turns = turns;
            o->notes.counted_line = at[k].line;
        }
    }
    free(at);
    return rc;
}

/** @brief Judge a text and find out what each of its loops costs.
 *
 * @param text The text with its names.
 * @param cost Receives the malloc'd costs, 0 for a loop that is known to end.
 * @param loops Receives their count.
 * @param log LOG_MAX bytes, overwritten.
 * @return 0, or -1 when the text is refused. */
static int judge(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, const char* text, uint32_t** cost, int* loops, char* log) {
    uint32_t* spv = NULL;
    char* marked = openpete_mod_filter_edit_marks(text, loops);
    *cost = marked ? (uint32_t*)calloc(2 * (size_t)*loops + 1, sizeof **cost) : NULL;   /* and behind them the numbers of the loops round them */
    if (!*cost) { free(marked); return refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY); }
    const size_t words = compile(t, k_mark, marked, log, &spv);
    const openpete_mod_spv_filter_ask_t ask = { "OpTexel", OPENPETE_MOD_FILTER_TURN "(", *cost, *cost + *loops, *loops };
    openpete_mod_spv_filter_t f;
    int rc = words ? 0 : refuse_text(o, t, log);
    if (rc == 0 && !openpete_mod_spv_filter_ok(spv, words, &ask, &f)) rc = refuse_module(o, t, &f);
    if (rc == 0) {
        o->notes = (openpete_mod_filter_notes_t){ .past_line = f.maybe.line, .past_index = (int)f.maybe.number, .past_size = f.maybe.size, .bare_line = f.bare };
        rc = count_turns(o, text, *cost, ask.round, *loops);
    }
    free(spv);
    free(marked);
    return rc;
}

/** @brief Put the guards into a judged text, and see in its module that each index has its bound.
 *
 * @param log LOG_MAX bytes, overwritten.
 * @return 0 with o->text and o->spent, or -1 when the text is refused. */
static int guard(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, const char* text, const uint32_t* cost, int loops, char* log) {
    o->text = openpete_mod_filter_edit_guards(text, cost, loops, OPENPETE_MOD_SPV_FILTER_RUN_MAX);
    if (!o->text || !cost) return refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY);
    for (int k = 0; k < loops; k++)
        if (cost[k]) o->spent = OPENPETE_MOD_FILTER_LEFT " < 0";
    uint32_t* spv = NULL;
    const size_t words = compile(t, "", o->text, log, &spv);
    openpete_mod_spv_filter_t f;
    int rc = words ? 0 : refuse_text(o, t, log);
    if (rc == 0 && !openpete_mod_spv_filter_bounded(spv, words, &f))
        rc = f.why == OPENPETE_MOD_SPV_FILTER_INDEX ? refuse(o, f.line, "the engine finds no way to bound an index here: write it as name[index]") : refuse_module(o, t, &f);
    free(spv);
    return rc;
}

/** @brief Write a file's macros out.
 *
 * @param t The filter's row and its names of GLSL.
 * @return The malloc'd text, or NULL when it is refused. */
static char* expand(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t, const char* src) {
    int at = 0;
    const double words = openpete_mod_filter_macros_words(src, &at);
    if (words < 0.0) {
        (void)refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY);
        return NULL;
    }
    if (words > MACRO_WORDS_MAX) {
        (void)refuse(o, at, "the macros write out more than %d words here: use a function", MACRO_WORDS_MAX);
        return NULL;
    }
    char macros[64], log[LOG_MAX] = "";
    snprintf(macros, sizeof macros, "#define OP_PICKS %d\n#define OP_TEXELS %d\n", t->picks, t->texels);
    char* plain = openpete_mod_glsl_preprocess_text(src, macros, log, sizeof log);
    if (!plain) (void)refuse_compile(o, t, log);
    return plain;
}

/** @brief Give the text its numbers: a variable for each, declared ahead of the first line, so that every line stays where it is.
 *
 * GLSL's own rules do the rest: a variable of a function hides one, and the
 * module's reader refuses a write to it as to any global variable.
 * @return The malloc'd text, or NULL when a name is refused or memory ran out. */
static char* number_text(openpete_mod_filter_source_t* o, const openpete_mod_filter_text_t* t) {
    static const struct { char type; const char* word; char call; } k[] = { { 'd', "float", 'f' }, { 'i', "int", 'i' }, { 'b', "bool", 'b' } };
    const size_t cap = strlen(t->text) + (size_t)t->params * 64u + 1u;
    char* const s = (char*)malloc(cap);
    size_t at = 0;
    if (!s) { (void)refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY); return NULL; }
    for (int i = 0; i < t->params; i++) {
        const char* const name = t->param[i].name;
        const size_t len = strlen(name);
        if (openpete_mod_filter_engine_name(name, len) || openpete_mod_link_glsl_name(t->glsl, name, len) || strcmp(name, "main") == 0) {
            (void)refuse(o, 0, "params: \"%s\" is a word of GLSL's or the engine's: take another name", name);
            free(s);
            return NULL;
        }
        int type = 0;
        while (k[type].type != t->param[i].type) type++;
        at += (size_t)snprintf(s + at, cap - at, "%s %s = op_num_%c_(%d); ", k[type].word, name, k[type].call, i);
    }
    memcpy(s + at, t->text, strlen(t->text) + 1);
    return s;
}

/** @brief Return the place, from 1, of the first number that no line of the text reads, 0 for none. */
static int number_idle(const openpete_mod_filter_text_t* t) {
    for (int k = 0; k < t->params; k++) {
        const size_t len = strlen(t->param[k].name);
        const char* s = t->text;
        while ((s = strstr(s, t->param[k].name)) != NULL && ((s > t->text && id_char(s[-1])) || id_char(s[len]))) s += len;
        if (!s) return k + 1;
    }
    return 0;
}

/** @brief Judge a file whose macros are written out, and make it ready for a module.
 *
 * @param t The filter's row and its names of GLSL.
 * @param log LOG_MAX bytes, overwritten.
 * @return 0 with o->text, or -1 when it is refused. */
static int make(openpete_mod_filter_source_t* o, openpete_mod_filter_text_t* t, char* log) {
    if (openpete_mod_filter_text_judge(t) != 0) {
        (void)refuse(o, t->line, "%s", t->why);
        return t->no_memory ? refuse_unsure(o, "") : -1;
    }
    uint32_t* cost = NULL;
    int loops = 0;
    const int idle = number_idle(t);
    char* const numbered = number_text(o, t);
    if (!numbered) return -1;
    t->text = numbered;
    char* text = name(t, log);
    int rc = text ? judge(o, t, text, &cost, &loops, log) : refuse_unsure(o, OPENPETE_MOD_FILTER_NO_MEMORY);
    if (rc == 0) rc = guard(o, t, text, cost, loops, log);
    o->notes.idle = idle;
    free(cost);
    free(text);
    free(numbered);
    return rc;
}

int openpete_mod_filter_source_check(const char* src, size_t len, int footprint, int picks, int sees,
                                     const openpete_mod_filter_param_t* param, int params,
                                     openpete_mod_filter_source_t* out) {
    openpete_mod_filter_text_t t;
    memset(out, 0, sizeof *out);
    memset(&t, 0, sizeof t);
    t.param = param;
    t.params = params;
    char* file = read_source(out, src, len, &t);
    if (!file) return -1;
    t.texels = openpete_mod_filter_texels(footprint);
    t.picks = picks;
    t.sees_t = sees != OPENPETE_MOD_FILTER_NOTHING;
    char* plain = expand(out, &t, file);
    openpete_mod_link_ctx_t* glsl = plain ? openpete_mod_link_ctx_new("") : NULL;
    char* log = glsl ? (char*)malloc(LOG_MAX) : NULL;
    t.text = plain;
    t.glsl = glsl;
    int rc = log ? make(out, &t, log) : plain ? refuse_unsure(out, OPENPETE_MOD_FILTER_NO_MEMORY) : -1;
    if (rc != 0) {
        free(out->text);
        out->text = NULL;
        out->spent = NULL;
    }
    free(log);
    openpete_mod_link_ctx_free(glsl);
    free(plain);
    free(file);
    return rc;
}
