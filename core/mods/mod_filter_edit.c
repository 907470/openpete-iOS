/* mod_filter_edit.c - what the engine changes in a texture filter's text (see
 * mod_filter_edit.h).
 *
 * An edit is text put ahead of or behind a word. The white space between the
 * words is copied, so that nothing but the edits is another. */

#include "mod_filter_edit.h"

#include "mod_filter_source.h"
#include "mod_filter_words.h"

#include <stdarg.h>
#include <stdlib.h>

/* A text being written. */
typedef struct { char* s; size_t n, cap; int bad; } out_t;

/* The most an edited text may grow to: indices in one another repeat what they index. */
#define OUT_MAX (4u << 20)

/** @brief Append bytes. */
static void put(out_t* o, const char* s, size_t len) {
    if (o->n + len > OUT_MAX) o->bad = 1;
    if (o->bad) return;
    if (o->n + len + 1 > o->cap) {
        const size_t cap = (o->n + len + 1) * 2;
        char* p = (char*)realloc(o->s, cap);
        if (!p) { o->bad = 1; return; }
        o->s = p;
        o->cap = cap;
    }
    memcpy(o->s + o->n, s, len);
    o->n += len;
    o->s[o->n] = '\0';
}

/** @brief Append formatted text of at most 200 bytes. */
static void putf(out_t* o, const char* fmt, ...) {
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    put(o, b, n < 0 ? 0 : (size_t)n < sizeof b ? (size_t)n : sizeof b - 1);
}

/** @brief Append the white space that stands ahead of a word. */
static void put_gap(out_t* o, const text_t* x, int i) {
    const char* from = i ? x->v[i - 1].s + x->v[i - 1].len : x->x->text;
    const char* to = i < x->n ? x->v[i].s : x->x->text + strlen(x->x->text);
    put(o, from, (size_t)(to - from));
}

/** @brief Return the finished text, or NULL when memory ran out; frees the words. */
static char* finish(out_t* o, text_t* x, int rc) {
    text_close(x);
    if (rc == 0) put(o, "", 0);
    if (rc == 0 && !o->bad) return o->s;
    free(o->s);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* names                                                               */

/** @brief Return whether a declared name is a function's or a struct's, whose uses stand before a parenthesis: 1 a function, 2 a struct, 0 neither.
 *
 * @param t The name. */
static int callable(const text_t* x, const xtok_t* t) {
    for (int k = 0; k < x->structs; k++)
        if (tok_same(x->strct[k], t)) return 2;
    for (int k = 0; k < x->names; k++) {
        const int i = (int)(x->name[k] - x->v);
        if (x->depth[i] == 0 && tok_same(x->name[k], t) && is(x, i + 1, "(")) return 1;
    }
    return 0;
}

/** @brief Return whether a word is the parenthesis that ends a call's arguments; the compiler gives a call its line. */
static int ends_call(const text_t* x, int i) { return is(x, i, ")") && is_id(x, x->match[i] - 1); }

char* openpete_mod_filter_edit_calls(const char* text, const openpete_mod_link_ctx_t* glsl) {
    openpete_mod_filter_text_t t = { .text = text };
    text_t x;
    out_t o = { NULL, 0, 0, 0 };
    const int rc = text_open(&x, &t);
    int shared = 0;
    for (int i = 0; rc == 0 && i < x.n && !shared; i++)
        shared = x.declared[i] && x.depth[i] == 0 && is(&x, i + 1, "(") && is_word(&x, i) && openpete_mod_link_glsl_name(glsl, x.v[i].s, x.v[i].len);
    for (int i = 0; rc == 0 && shared && i < x.n; i++) {
        put_gap(&o, &x, i);
        if (ends_call(&x, i)) put(&o, "\n", 1);
        put(&o, x.v[i].s, x.v[i].len);
    }
    if (rc == 0 && shared) put(&o, "\n", 1);   /* the engine's call of op_filter follows */
    return finish(&o, &x, rc);
}

/** @brief Return whether a member's name stays: a swizzle or a member of OpTexel, which a struct of the file may have too, or the method length. */
static int member_stays(const text_t* x, int i) {
    static const char* const k_sets[] = { "xyzw", "rgba", "stpq" };
    const xtok_t* t = &x->v[i];
    if (is(x, i, "key") || is(x, i, "on") || is(x, i + 1, "(")) return 1;
    for (int k = 0; k < 3; k++) {
        uint32_t j = 0;
        while (j < t->len && strchr(k_sets[k], t->s[j])) j++;
        if (j == t->len) return j <= 4;
    }
    return 0;
}

/** @brief Note the members that the text's structs declare. */
static void members(const text_t* x, uint8_t* member) {
    for (int i = 0; i < x->n; i++) {
        const int open = i + (is_id(x, i + 1) ? 2 : 1);
        if (!is(x, i, "struct") || !is(x, open, "{")) continue;
        for (int k = open; k < x->match[open]; k++) member[k] = x->declared[k] && x->depth[k] == x->depth[open] + 1;
    }
}

/** @brief Return whether a use of a name that the file declares and GLSL has too means the file's.
 *
 * @param own Whether the compiler said that the call at this place is one of a function with a body. */
static int name_is_own(const text_t* x, int i, int own) {
    if (!is_word(x, i) || !is(x, i + 1, "(")) return 1;   /* GLSL has it, and no filter may use GLSL's; or a variable */
    const int kind = callable(x, &x->v[i]);
    return kind == 2 || (kind == 1 && (own || x->declared[i]));
}

char* openpete_mod_filter_edit_names(const char* text, const openpete_mod_link_ctx_t* glsl, const uint8_t* called, size_t lines) {
    openpete_mod_filter_text_t t = { .text = text };
    text_t x;
    out_t o = { NULL, 0, 0, 0 };
    int rc = text_open(&x, &t);
    uint8_t* member = (uint8_t*)calloc((size_t)x.n + 1, 1);
    if (!member) rc = -1;
    if (rc == 0) members(&x, member);
    /* The calls' lines in the text that openpete_mod_filter_edit_calls wrote. */
    size_t* line = (size_t*)calloc((size_t)x.n + 1, sizeof *line);
    if (!line) rc = -1;
    for (int i = 0, ends = 0; rc == 0 && i < x.n; i++) line[i] = (size_t)x.v[i].line + (size_t)(ends += ends_call(&x, i));
    for (int i = 0; rc == 0 && i < x.n; i++) {
        const xtok_t* w = &x.v[i];
        const size_t at = is_id(&x, i) && is(&x, i + 1, "(") ? line[x.match[i + 1]] : 0;
        int own = 0;
        if (is_id(&x, i) && (member[i] || is(&x, i - 1, "."))) own = !member_stays(&x, i);
        else if (is_id(&x, i) && !openpete_mod_filter_engine_name(w->s, w->len) && openpete_mod_link_glsl_name(glsl, w->s, w->len) && is_declared(&x, w))
            own = name_is_own(&x, i, called && at < lines && called[at]);
        put_gap(&o, &x, i);
        if (own) put(&o, OPENPETE_MOD_FILTER_PREFIX, strlen(OPENPETE_MOD_FILTER_PREFIX));
        put(&o, w->s, w->len);
    }
    free(member);
    free(line);
    if (rc == 0) put_gap(&o, &x, x.n);
    return finish(&o, &x, rc);
}

/* ------------------------------------------------------------------ */
/* loops                                                               */

/* Where a loop's condition stands: its words from .. to - 1, none when it is
 * empty. Of a declaration, `while (bool b = E)`, it is E. */
typedef struct { int from, to; } cond_t;

/** @brief Find the condition of the loop at a word.
 *
 * @return 1, or 0 when no condition stands there. */
static int condition(const text_t* x, int i, cond_t* c) {
    if ((!is(x, i, "for") && !is(x, i, "while")) || !is(x, i + 1, "(")) return 0;
    c->from = i + 2;
    c->to = x->match[i + 1];
    if (is(x, i, "for")) {
        while (c->from < c->to && !(is(x, c->from, ";") && x->depth[c->from] == x->depth[i + 1] + 1)) c->from++;
        int end = ++c->from;
        while (end < c->to && !(is(x, end, ";") && x->depth[end] == x->depth[i + 1] + 1)) end++;
        c->to = end;
    }
    for (int k = c->from; k < c->to; k++)
        if (x->declared[k] && x->depth[k] == x->depth[i + 1] + 1 && is(x, k + 1, "=")) c->from = k + 2;
    return c->from <= c->to;
}

/* What is put ahead of and behind a word; each place is used once at most by a loop. */
typedef struct { int ahead, behind; } ends_t;   /* a loop's number + 1, 0 none */

/** @brief Find every loop's condition.
 *
 * @param at Zeroed, one for each word and one more; receives where each begins and ends.
 * @return Their count. */
static int conditions(const text_t* x, ends_t* at) {
    int n = 0;
    cond_t c;
    for (int i = 0; i < x->n; i++) {
        if (!condition(x, i, &c)) continue;
        n++;
        at[c.from].ahead = n;
        at[c.to].behind = n;   /* ahead of the semicolon or parenthesis that ends it */
    }
    return n;
}

/** @brief Write what joins a call to a loop's condition at a word.
 *
 * @param e The word's place.
 * @param fn The function called.
 * @param arg For each loop its argument, 0 for a loop that is left alone; NULL for the loop's number. */
static void put_condition(out_t* o, const ends_t* e, const char* fn, const uint32_t* arg) {
    const int empty = e->ahead && e->ahead == e->behind;
    if (e->behind && !empty && (!arg || arg[e->behind - 1])) put(o, "))", 2);
    if (!e->ahead || (arg && !arg[e->ahead - 1])) return;
    putf(o, empty ? "%s(%u)" : "(%s(%u)&&(", fn, arg ? (unsigned)arg[e->ahead - 1] : (unsigned)e->ahead - 1u);
}

char* openpete_mod_filter_edit_marks(const char* text, int* loops) {
    openpete_mod_filter_text_t t = { .text = text };
    text_t x;
    out_t o = { NULL, 0, 0, 0 };
    int rc = text_open(&x, &t);
    ends_t* at = (ends_t*)calloc((size_t)x.n + 1, sizeof *at);
    if (!at) rc = -1;
    *loops = rc == 0 ? conditions(&x, at) : 0;
    for (int i = 0; rc == 0 && i < x.n; i++) {
        put_gap(&o, &x, i);
        put_condition(&o, &at[i], OPENPETE_MOD_FILTER_TURN, NULL);
        put(&o, x.v[i].s, x.v[i].len);
    }
    free(at);
    if (rc == 0) put_gap(&o, &x, x.n);
    return finish(&o, &x, rc);
}

int openpete_mod_filter_edit_loops(const char* text, openpete_mod_filter_loop_t* loops, int n) {
    openpete_mod_filter_text_t t = { .text = text };
    text_t x;
    cond_t c;
    int rc = text_open(&x, &t), k = 0;
    for (int i = 0; rc == 0 && i < x.n && k < n; i++) {
        if (!condition(&x, i, &c)) continue;
        const int is_do = is(&x, i, "while") && is(&x, i - 1, "}") && is(&x, x.match[i - 1] - 1, "do");
        loops[k++] = (openpete_mod_filter_loop_t){ x.v[c.from < c.to ? c.from : i].line, c.from < c.to && !is_do };
    }
    text_close(&x);
    return rc == 0 && k == n ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* indices                                                             */

/** @brief Return the first word of the expression that a bracket indexes, or -1 when the bracket holds an array's size.
 *
 * Walks back over what may stand in front of an index: names, members, other
 * indices, a call or a constructor with its arguments, an expression in
 * parentheses.
 * @param i The bracket's word. */
static int indexed_from(const text_t* x, int i) {
    static const char* const k_no_call[] = { "return", "else", "do", "case", "in", "if", "while", "for", "switch", NULL };
    int j = i - 1;
    while (is(x, j, "]")) j = x->match[j] - 1;
    if (j < 0 || (is_type(x, j) && !is(x, j - 1, ".")) || x->declared[j]) return -1;
    for (j = i - 1;; j -= 2) {
        while (is(x, j, "]")) j = x->match[j] - 1;
        if (is(x, j, ")")) {
            const int open = x->match[j];
            int k = open - 1;
            while (is(x, k, "]")) k = x->match[k] - 1;
            if (!is_id(x, k) || one_of(x, k, k_no_call)) return open;
            j = k;
        }
        if (!is(x, j - 1, ".")) return j < 0 ? 0 : j;
    }
}

/** @brief Write a run of words in one line. */
static void put_flat(out_t* o, const text_t* x, int from, int to) {
    for (int i = from; i < to; i++) {
        if (i > from && x->v[i].s != x->v[i - 1].s + x->v[i - 1].len) put(o, " ", 1);
        put(o, x->v[i].s, x->v[i].len);
    }
}

/** @brief Return whether a bracket holds an index that needs a bound: no size, and no bare number, which the compiler holds against the length itself. */
static int needs_bound(const text_t* x, int i) {
    const int close = x->match[i];
    return close > i + 1 && !(close == i + 2 && x->v[i + 1].kind == TK_NUM) && indexed_from(x, i) >= 0;
}

/** @brief Return the word that opens op_filter's body, or -1. */
static int filter_body(const text_t* x) {
    for (int i = 0; i < x->n; i++)
        if (is(x, i, "op_filter") && x->depth[i] == 0 && is(x, i + 1, "(") && is(x, x->match[i + 1] + 1, "{")) return x->match[i + 1] + 1;
    return -1;
}

/** @brief Write a text's words with their guards.
 *
 * @param at The loops' conditions.
 * @param bound For each word whether it is a bracket round an index that gets a bound.
 * @param body The word that opens op_filter's body, -1 when no loop takes from the budget. */
static void put_guarded(out_t* o, const text_t* x, const ends_t* at, const uint8_t* bound, const uint32_t* cost, int body, uint32_t budget) {
    for (int i = 0; i < x->n; i++) {
        put_gap(o, x, i);
        put_condition(o, &at[i], OPENPETE_MOD_FILTER_MORE, cost);
        if (is(x, i, "]") && bound[x->match[i]]) {
            const int open = x->match[i];
            put(o, ")),uint(", 8);
            put_flat(o, x, indexed_from(x, open), open);
            put(o, ".length()-1))", 13);
        }
        put(o, x->v[i].s, x->v[i].len);
        if (bound[i]) put(o, "min(uint((", 10);
        if (i == body) putf(o, " " OPENPETE_MOD_FILTER_LEFT " = %u;", (unsigned)budget);
    }
    put_gap(o, x, x->n);
}

char* openpete_mod_filter_edit_guards(const char* text, const uint32_t* cost, int loops, uint32_t budget) {
    openpete_mod_filter_text_t t = { .text = text };
    text_t x;
    out_t o = { NULL, 0, 0, 0 };
    int rc = text_open(&x, &t), counted = 0;
    ends_t* at = (ends_t*)calloc((size_t)x.n + 1, sizeof *at);
    uint8_t* bound = (uint8_t*)calloc((size_t)x.n + 1, 1);
    if (!at || !bound || (rc == 0 && conditions(&x, at) != loops)) rc = -1;
    for (int i = 0; rc == 0 && i < x.n; i++) bound[i] = is(&x, i, "[") && needs_bound(&x, i);
    for (int k = 0; k < loops; k++) counted |= cost[k] != 0;
    if (rc == 0 && counted)
        putf(&o, "int " OPENPETE_MOD_FILTER_LEFT " = %u; bool " OPENPETE_MOD_FILTER_MORE "(int n) { " OPENPETE_MOD_FILTER_LEFT " -= n; return "
                 OPENPETE_MOD_FILTER_LEFT " >= 0; } ", (unsigned)budget);
    if (rc == 0) put_guarded(&o, &x, at, bound, cost, counted ? filter_body(&x) : -1, budget);
    free(at);
    free(bound);
    return finish(&o, &x, rc);
}
