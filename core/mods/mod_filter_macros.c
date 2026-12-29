/* mod_filter_macros.c - how much a texture filter's macros write out (see
 * mod_filter_macros.h).
 *
 * The estimate walks a text with a weight: the number of times the word it
 * stands on is written. The weight grows inside the arguments of a macro. */

#include "mod_filter_macros.h"

#include "mod_glsl_tokens.h"

#define PARAMS_MAX 16     /* a macro's parameters that are told apart          */
#define DEPTH_MAX  64     /* parentheses in one another whose weight is known  */
#define NEST_MAX   64     /* macros that name one another                      */
#define WORDS_CAP  1e30

typedef struct { const char* s; uint32_t len; } word_t;

/* One #define. */
typedef struct {
    word_t      name, param[PARAMS_MAX];
    int         params;             /* -1 for a macro without parentheses       */
    const char  *body, *end;
    int         state;              /* 0 not weighed, 1 being weighed, 2 weighed */
    double      words;              /* what its body writes                     */
    double      uses[PARAMS_MAX];   /* how often it writes each argument        */
} macro_t;

typedef struct {
    macro_t*    v;
    int         n;
    int         nest;       /* bodies being weighed                       */
    double      most;       /* the largest count of one word of the text  */
    const char* where;      /* that word                                  */
} macros_t;

/* A parenthesis that is open in a walk. */
typedef struct { double weight; const macro_t* call; int arg, calls; } level_t;

/** @brief Return the length of what stands at a place and is no word: blanks, line joins and comments. */
static size_t gap(const char* s, const char* end) {
    const char* p = s;
    for (;;) {
        if (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        else if (p + 1 < end && p[0] == '\\' && (p[1] == '\n' || p[1] == '\r')) p += 2;
        else if (p + 1 < end && p[0] == '/' && p[1] == '/') p += strcspn(p, "\n");
        else if (p + 1 < end && p[0] == '/' && p[1] == '*') { const char* e = strstr(p + 2, "*/"); p = e ? e + 2 : end; }
        else return (size_t)((p < end ? p : end) - s);
    }
}

/** @brief Return the word at a place, and step over it. */
static word_t next(const char** s, const char* end) {
    word_t w = { *s, 1 };
    if (id_start(**s) || (**s >= '0' && **s <= '9')) while (*s + w.len < end && id_char((*s)[w.len])) w.len++;
    *s += w.len;
    return w;
}

/** @brief Return whether two words are the same. */
static int same(word_t a, word_t b) { return a.len == b.len && memcmp(a.s, b.s, a.len) == 0; }

/** @brief Return the end of a directive: the first line break that no backslash joins. */
static const char* directive_end(const char* s) {
    while (*s && (*s != '\n' || s[-1] == '\\' || (s[-1] == '\r' && s[-2] == '\\'))) s++;
    return s;
}

/** @brief Read the parameters of a macro whose parenthesis stands at a place.
 *
 * @return The place behind them. */
static const char* read_params(macro_t* m, const char* s, const char* end) {
    for (s++; s < end && *s != ')';) {
        s += gap(s, end);
        if (s >= end || *s == ')') break;
        const word_t w = next(&s, end);
        if (w.s[0] != ',' && m->params < PARAMS_MAX) m->param[m->params++] = w;
    }
    return s < end ? s + 1 : end;
}

/** @brief Read a directive when it is a #define.
 *
 * @param s The text behind its `#`.
 * @param end The directive's end.
 * @param m Receives the macro.
 * @return 1, or 0 for any other directive. */
static int read_define(const char* s, const char* end, macro_t* m) {
    static const word_t k_define = { "define", 6 };
    s += gap(s, end);
    if (s >= end || !same(next(&s, end), k_define)) return 0;
    s += gap(s, end);
    if (s >= end) return 0;
    memset(m, 0, sizeof *m);
    m->name = next(&s, end);
    m->params = -1;
    if (s < end && *s == '(') {
        m->params = 0;
        s = read_params(m, s, end);
    }
    m->body = s;
    m->end = end;
    return 1;
}

static double weigh(macros_t* ms, const char* s, const char* end, macro_t* self);

/** @brief Weigh every definition of a name.
 *
 * @return The largest, whose calls stand for all, or NULL when the word is no macro. */
static const macro_t* macro_of(macros_t* ms, word_t w) {
    const macro_t* most = NULL;
    for (int i = 0; id_start(w.s[0]) && i < ms->n; i++) {
        macro_t* m = &ms->v[i];
        if (!same(m->name, w) || m->state == 1) continue;   /* inside itself a macro is a plain word */
        if (m->state == 0) {
            m->state = 1;
            ms->nest++;
            m->words = ms->nest < NEST_MAX ? weigh(ms, m->body, m->end, m) : WORDS_CAP;
            ms->nest--;
            m->state = 2;
        }
        if (!most || m->words > most->words) most = m;
    }
    return most;
}

/** @brief Count a word in the uses of the macro whose body is being weighed. */
static void note_param(macro_t* self, word_t w, double weight) {
    for (int k = 0; self && k < self->params; k++)
        if (same(self->param[k], w)) self->uses[k] += weight;
}

/** @brief Return the weight inside a level: what stands in an argument is written as often as the macro uses it. */
static double inside(const level_t* l) {
    if (!l->call || l->arg >= PARAMS_MAX || l->arg >= l->call->params) return l->weight;
    return l->weight * (l->call->uses[l->arg] > 1.0 ? l->call->uses[l->arg] : 1.0);
}

/* The parentheses open round a place. */
typedef struct {
    level_t l[DEPTH_MAX];
    int     k;          /* the innermost                                       */
    int     over;       /* those past the last level, which weigh as it does   */
} levels_t;

/** @brief Step over a word that opens or closes a parenthesis or divides arguments.
 *
 * @param weight The word's weight.
 * @param call The macro named right ahead of it, NULL for none.
 * @return 0 for a call deeper than levels are kept, 1 otherwise. */
static int step(levels_t* s, char c, double weight, const macro_t* call) {
    level_t* l = &s->l[s->k];
    if (c == ',') l->arg += l->call != NULL;
    if (c == ')') {
        if (s->over) s->over--;
        else s->k -= s->k > 0;
    }
    if (c != '(') return 1;
    if (s->k + 1 == DEPTH_MAX) { s->over++; return !call; }
    l[1] = (level_t){ weight, call, 0, l->calls + (call != NULL) };
    s->k++;
    return 1;
}

/** @brief Weigh a stretch of text.
 *
 * @param self The macro whose body it is, NULL for the text itself.
 * @return The words it writes. */
static double weigh(macros_t* ms, const char* s, const char* end, macro_t* self) {
    levels_t open = { .l = { { 1.0, NULL, 0, 0 } } };
    double sum = 0.0;
    const macro_t* call = NULL;   /* the word before this one was a macro's name */
    for (s += gap(s, end); s < end && *s && sum < WORDS_CAP; s += gap(s, end)) {
        macro_t define;
        if (*s == '#' && !self && read_define(s + 1, directive_end(s + 1), &define)) { s = define.end; continue; }
        const word_t w = next(&s, end);
        const level_t* l = &open.l[open.k];
        const double weight = inside(l);
        const macro_t* m = macro_of(ms, w);
        note_param(self, w, weight);
        const double words = weight * (m ? m->words + 1.0 : 1.0) * (l->calls + 1);
        sum += words;
        if (!self && words > ms->most) { ms->most = words; ms->where = w.s; }
        if (!step(&open, *w.s, weight, call)) return WORDS_CAP;
        call = m;
    }
    return sum < WORDS_CAP ? sum : WORDS_CAP;
}

/** @brief Read every #define of a text.
 *
 * @param ms Receives them when it has room; NULL to count.
 * @return Their count. */
static int read_defines(const char* text, macros_t* ms) {
    int n = 0;
    for (const char* s = text; s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : NULL) {
        const char* p = s + strspn(s, " \t");
        macro_t m;
        if (*p != '#') continue;
        const char* end = directive_end(p + 1);
        if (!read_define(p + 1, end, &m)) continue;
        if (ms) ms->v[n] = m;
        n++;
        s = end;
        if (!*s) break;
    }
    return n;
}

double openpete_mod_filter_macros_words(const char* text, int* line) {
    macros_t ms = { .n = read_defines(text, NULL) };
    *line = 0;
    ms.v = (macro_t*)calloc((size_t)ms.n + 1, sizeof *ms.v);
    if (!ms.v) return -1.0;
    (void)read_defines(text, &ms);
    const double words = weigh(&ms, text, text + strlen(text), NULL);
    for (const char* s = text; ms.where && s <= ms.where; s++) *line += s == text || s[-1] == '\n';
    free(ms.v);
    return words;
}
