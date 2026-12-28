/* mod_filter_words.c - a texture filter's text as words (see
 * mod_filter_words.h). */

#include "mod_filter_words.h"

#include <stdarg.h>
#include <stdlib.h>

int text_refuse(text_t* x, int line, const char* fmt, ...) {
    openpete_mod_filter_text_t* o = x->x;
    if (o->why[0] && (line == 0 || (o->line && o->line <= line))) return -1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(o->why, sizeof o->why, fmt, ap);
    va_end(ap);
    o->line = line;
    return -1;
}

/** @brief Refuse the text since memory ran out.
 *
 * @return -1. */
static int refuse_memory(text_t* x) {
    x->x->no_memory = 1;
    return text_refuse(x, 0, OPENPETE_MOD_FILTER_NO_MEMORY);
}

/** @brief Order tokens by text, for qsort and bsearch over pointers to them. */
static int by_text(const void* a, const void* b) {
    const xtok_t* x = *(const xtok_t* const*)a;
    const xtok_t* y = *(const xtok_t* const*)b;
    const int c = memcmp(x->s, y->s, x->len < y->len ? x->len : y->len);
    return c ? c : (x->len > y->len) - (x->len < y->len);
}

static const char* const k_types[] = {
    "void", "float", "int", "uint", "bool", "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4",
    "bvec2", "bvec3", "bvec4", "mat2", "mat3", "mat4", "mat2x2", "mat2x3", "mat2x4", "mat3x2", "mat3x3", "mat3x4",
    "mat4x2", "mat4x3", "mat4x4", NULL
};
static const char* const k_words[] = {
    "const", "in", "out", "inout", "struct", "true", "false", "if", "else", "switch", "case", "default", "for", "while",
    "do", "break", "continue", "return",
    /* angles and powers */
    "radians", "degrees", "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
    "pow", "exp", "log", "exp2", "log2", "sqrt", "inversesqrt",
    /* numbers */
    "abs", "sign", "floor", "trunc", "round", "roundEven", "ceil", "fract", "mod", "modf", "min", "max", "clamp", "mix",
    "step", "smoothstep", "isnan", "isinf", "floatBitsToInt", "floatBitsToUint", "intBitsToFloat", "uintBitsToFloat", "fma",
    /* lengths and directions, matrices */
    "length", "distance", "dot", "cross", "normalize", "faceforward", "reflect", "refract", "matrixCompMult",
    "outerProduct", "transpose", "determinant", "inverse",
    /* comparisons of vectors, bits */
    "lessThan", "lessThanEqual", "greaterThan", "greaterThanEqual", "equal", "notEqual", "any", "all", "not",
    "uaddCarry", "usubBorrow", "umulExtended", "imulExtended", "bitfieldExtract", "bitfieldInsert", "bitfieldReverse",
    "bitCount", "findLSB", "findMSB", NULL
};

int is_word(const text_t* x, int i) { return one_of(x, i, k_types) || one_of(x, i, k_words); }

int is_declared(const text_t* x, const xtok_t* t) { return bsearch(&t, x->name, (size_t)x->names, sizeof(const xtok_t*), by_text) != NULL; }

/* ------------------------------------------------------------------ */
/* brackets                                                            */

/** @brief Pair the brackets and count the depth of every token.
 *
 * @return 0, or -1 when one has no partner. */
static int brackets(text_t* x) {
    int open = -1, depth = 0;   /* the innermost open bracket; match holds the one round it until it closes */
    for (int i = 0; i < x->n; i++) {
        const int opens = is(x, i, "(") || is(x, i, "[") || is(x, i, "{");
        const int closes = is(x, i, ")") || is(x, i, "]") || is(x, i, "}");
        if (closes) {
            const char want = is(x, i, ")") ? '(' : is(x, i, "]") ? '[' : '{';
            if (open < 0) return text_refuse(x, x->v[i].line, "this %.1s closes nothing", x->v[i].s);
            if (x->v[open].s[0] != want)
                return text_refuse(x, x->v[open].line, "the %.1s that opens here is not closed before the %.1s of line %d", x->v[open].s,
                              x->v[i].s, x->v[i].line);
            const int round = x->match[open];
            x->match[open] = i;
            x->match[i] = open;
            open = round;
            depth--;
        }
        x->depth[i] = depth;
        if (!opens) continue;
        x->match[i] = open;
        open = i;
        depth++;
    }
    return open < 0 ? 0 : text_refuse(x, x->v[open].line, "the %.1s that opens here is not closed", x->v[open].s);
}

/* ------------------------------------------------------------------ */
/* declarations                                                        */

int is_type(const text_t* x, int i) {
    if (!is_id(x, i)) return 0;
    if (one_of(x, i, k_types) || is(x, i, "OpTexel")) return 1;
    for (int k = 0; k < x->structs; k++)
        if (tok_same(x->strct[k], &x->v[i])) return 1;
    return 0;
}

/** @brief Note a declared name. */
static void declare(text_t* x, int i) {
    if (!x->declared[i]) x->name[x->names++] = &x->v[i];
    x->declared[i] = 1;
}

int after_sizes(const text_t* x, int j) {
    while (is(x, j, "[")) j = x->match[j] + 1;
    return j;
}

int expression_end(const text_t* x, int j) {
    while (j < x->n && !is(x, j, ",") && !is(x, j, ";") && !is(x, j, ")") && !is(x, j, "}") && !is(x, j, "]"))
        j = is(x, j, "(") || is(x, j, "[") || is(x, j, "{") ? x->match[j] + 1 : j + 1;
    return j;
}

/** @brief Note the names declared from an index on, up to the end of the declaration or a function's parenthesis. */
static void declarators(text_t* x, int j) {
    static const char* const k_quals[] = { "const", "in", "out", "inout", NULL };
    for (;; j++) {
        declare(x, j);
        j = after_sizes(x, j + 1);
        if (is(x, j, "=")) j = expression_end(x, j + 1);
        if (!is(x, j, ",") || !is_id(x, j + 1) || is_type(x, j + 1) || one_of(x, j + 1, k_quals)) return;
    }
}

/** @brief Note every name the text declares and sort them. */
static void declarations(text_t* x) {
    for (int i = 0; i < x->n; i++) {
        if (is(x, i, "struct")) {
            const int open = i + (is_id(x, i + 1) ? 2 : 1);
            if (open == i + 2) {
                declare(x, i + 1);
                x->strct[x->structs++] = &x->v[i + 1];
            }
            if (is(x, open, "{") && is_id(x, x->match[open] + 1)) declarators(x, x->match[open] + 1);
        } else if (is_type(x, i) && !is(x, i - 1, ".")) {
            const int j = after_sizes(x, i + 1);
            if (is_id(x, j) && !is_type(x, j)) declarators(x, j);
        }
    }
    qsort(x->name, (size_t)x->names, sizeof(const xtok_t*), by_text);
}

/* ------------------------------------------------------------------ */
/* the whole                                                           */

/** @brief Split the text into tokens with their lines.
 *
 * @return 0, or -1 when it has too many or on allocation failure. */
static int read_tokens(text_t* x) {
    toks_t tk;
    const int split = tokenise(x->x->text, &tk);
    x->v = split == 0 ? (xtok_t*)calloc((size_t)tk.n + 1, sizeof *x->v) : NULL;
    int line = 1;
    for (int i = 0; x->v && i < tk.n; i++) {
        const tok_t* t = &tk.v[i];
        if (t->kind != TK_WS) x->v[x->n++] = (xtok_t){ t->s, t->len, t->kind, line };
        for (uint32_t k = 0; t->kind == TK_WS && k < t->len; k++) line += t->s[k] == '\n';
    }
    free(tk.v);
    if (!x->v) return refuse_memory(x);
    if (x->n <= OPENPETE_MOD_FILTER_WORDS_MAX) return 0;
    return text_refuse(x, 0, "the file has more than %d words and signs once its macros are written out", OPENPETE_MOD_FILTER_WORDS_MAX);
}

int text_open(text_t* x, openpete_mod_filter_text_t* o) {
    memset(x, 0, sizeof *x);
    x->x = o;
    int rc = read_tokens(x);
    const size_t n = (size_t)x->n + 1;
    x->match = (int*)calloc(n, sizeof *x->match);
    x->depth = (int*)calloc(n, sizeof *x->depth);
    x->declared = (uint8_t*)calloc(n, 1);
    x->name = (const xtok_t**)calloc(n, sizeof(const xtok_t*));
    x->strct = (const xtok_t**)calloc(n, sizeof(const xtok_t*));
    if (!x->match || !x->depth || !x->declared || !x->name || !x->strct) rc = refuse_memory(x);
    if (rc == 0) rc = brackets(x);
    if (rc == 0) declarations(x);
    return rc;
}

void text_close(text_t* x) {
    free(x->v);
    free(x->match);
    free(x->depth);
    free(x->declared);
    free(x->name);
    free(x->strct);
}
