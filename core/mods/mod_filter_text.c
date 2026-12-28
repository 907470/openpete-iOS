/* mod_filter_text.c - the rules for a texture filter's text (see
 * mod_filter_text.h).
 *
 * No parser: a declaration is a type followed by a name, which is enough to
 * know every name the text declares and where op_filter stands. What this
 * misreads the compiler refuses. */

#include "mod_filter_text.h"

#include "mod_glsl_tokens.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A token and its line, from 1. */
typedef struct { const char* s; uint32_t len; int kind, line; } xtok_t;

typedef struct {
    openpete_mod_filter_text_t* x;
    xtok_t* v;          /* n tokens, white space left out */
    int     n;
    int*    match;      /* for a bracket the index of its partner */
    int*    depth;      /* how many brackets stand open round a token, an opening one's own not counted */
    uint8_t* declared;  /* the token is a name in its own declaration */
    const xtok_t** name;   /* every declared name, sorted by text */
    int     names;
    const xtok_t** strct;  /* the names of the text's structs */
    int     structs;
} text_t;

static const char* const k_form[2] = {
    "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])",
    "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])"
};

const char* openpete_mod_filter_form(int sees_t) { return k_form[sees_t != 0]; }

/** @brief Record a refusal unless one with a lower line, or the same, stands.
 *
 * @return -1. */
static int refuse(text_t* x, int line, const char* fmt, ...) {
    openpete_mod_filter_text_t* o = x->x;
    if (o->why[0] && (line == 0 || (o->line && o->line <= line))) return -1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(o->why, sizeof o->why, fmt, ap);
    va_end(ap);
    o->line = line;
    return -1;
}

/** @brief Return the printf precision that shows a token's text, at most 60 bytes. */
static int shown(const xtok_t* t) { return t->len > 60 ? 60 : (int)t->len; }

/** @brief Return whether the token at an index is there and has a given text. */
static int is(const text_t* x, int i, const char* s) {
    return i >= 0 && i < x->n && x->v[i].len == strlen(s) && memcmp(x->v[i].s, s, x->v[i].len) == 0;
}

/** @brief Return whether the token at an index is there and is a name or keyword. */
static int is_id(const text_t* x, int i) { return i >= 0 && i < x->n && x->v[i].kind == TK_ID; }

/** @brief Return whether a token's text begins with a given text. */
static int begins(const xtok_t* t, const char* s) { return t->len >= strlen(s) && memcmp(t->s, s, strlen(s)) == 0; }

/** @brief Return whether two tokens have the same text. */
static int tok_same(const xtok_t* a, const xtok_t* b) { return a->len == b->len && memcmp(a->s, b->s, a->len) == 0; }

/** @brief Return whether the token at an index is one of a list of words that ends in NULL. */
static int one_of(const text_t* x, int i, const char* const* words) {
    for (; *words; words++)
        if (is(x, i, *words)) return 1;
    return 0;
}

int openpete_mod_filter_engine_name(const char* s, size_t len) {
    if (len >= 3 && (memcmp(s, "op_", 3) == 0 || memcmp(s, "OP_", 3) == 0)) return 1;
    return len >= 3 && s[0] == 'O' && s[1] == 'p' && s[2] >= 'A' && s[2] <= 'Z';
}

/** @brief Order tokens by text, for qsort and bsearch over pointers to them. */
static int by_text(const void* a, const void* b) {
    const xtok_t* x = *(const xtok_t* const*)a;
    const xtok_t* y = *(const xtok_t* const*)b;
    const int c = memcmp(x->s, y->s, x->len < y->len ? x->len : y->len);
    return c ? c : (x->len > y->len) - (x->len < y->len);
}

/* ------------------------------------------------------------------ */
/* the words of a filter                                               */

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

/* Why a word of GLSL's is not a filter's, by what the word begins with. */
static const struct { const char* first; const char* why; } k_hints[] = {
    { "texture", "a filter reads no texture, its texels come in t" }, { "texel", "a filter reads no texture, its texels come in t" },
    { "sampler", "a filter reads no texture, its texels come in t" }, { "shadow", "a filter reads no texture, its texels come in t" },
    { "image", "a filter reads and writes no image" }, { "dFd", "px is there for that" }, { "fwidth", "px is there for that" },
    { "discard", "the engine decides which pixels are there" }, { "demote", "the engine decides which pixels are there" },
    { "terminate", "the engine decides which pixels are there" }, { "double", "its numbers are float, int, uint and bool" },
    { "dvec", "its numbers are float, int, uint and bool" }, { "dmat", "its numbers are float, int, uint and bool" },
    { "layout", "a filter has no inputs, outputs or buffers" }, { "uniform", "a filter has no inputs, outputs or buffers" },
    { "buffer", "a filter has no inputs, outputs or buffers" }, { "shared", "a filter has no inputs, outputs or buffers" },
    { "in", "a filter has no inputs, outputs or buffers" }, { "out", "a filter has no inputs, outputs or buffers" },
    { "highp", "its numbers have one precision" }, { "mediump", "its numbers have one precision" },
    { "lowp", "its numbers have one precision" }, { "precision", "its numbers have one precision" }
};

/** @brief Refuse a word of GLSL's that no filter may use, saying why where the reason is known.
 *
 * @return -1. */
static int refuse_word(text_t* x, const xtok_t* t) {
    const char* why = "it is not among the words and functions of GLSL that a filter may use";
    size_t best = 0;
    for (size_t i = 0; i < sizeof k_hints / sizeof *k_hints; i++) {
        const size_t len = strlen(k_hints[i].first);
        const int whole = len < 4 && strcmp(k_hints[i].first, "dFd") != 0;   /* in, out */
        if (len <= best || !begins(t, k_hints[i].first) || (whole && t->len != len)) continue;
        best = len;
        why = k_hints[i].why;
    }
    return refuse(x, t->line, "a filter cannot use \"%.*s\": %s", shown(t), t->s, why);
}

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
            if (open < 0) return refuse(x, x->v[i].line, "this %.1s closes nothing", x->v[i].s);
            if (x->v[open].s[0] != want)
                return refuse(x, x->v[open].line, "the %.1s that opens here is not closed before the %.1s of line %d", x->v[open].s,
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
    return open < 0 ? 0 : refuse(x, x->v[open].line, "the %.1s that opens here is not closed", x->v[open].s);
}

/* ------------------------------------------------------------------ */
/* declarations                                                        */

/** @brief Return whether the token at an index names a type a filter may use: GLSL's, one of the text's structs, or OpTexel. */
static int is_type(const text_t* x, int i) {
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

/** @brief Return the index after the array sizes that stand at an index. */
static int after_sizes(const text_t* x, int j) {
    while (is(x, j, "[")) j = x->match[j] + 1;
    return j;
}

/** @brief Return the index of the comma, semicolon or closing bracket that ends the expression at an index. */
static int expression_end(const text_t* x, int j) {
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
/* names                                                               */

/** @brief Judge a use of a name that begins as the engine's do.
 *
 * @return 0, or -1 when the text is refused. */
static int engine_name(text_t* x, int i) {
    const xtok_t* t = &x->v[i];
    const int helper = is(x, i, "op_at") || is(x, i, "op_key_rgb");
    const int member = is(x, i - 1, "."), again = x->declared[i] || is(x, i - 1, "struct");
    if (!member && is(x, i, "op_filter"))
        return x->declared[i] && x->depth[i] == 0 ? 0 : refuse(x, t->line, "the engine calls op_filter, the file cannot");
    if (!member && (helper || is(x, i, "OpTexel"))) {
        if (again) return refuse(x, t->line, "%.*s is the engine's, the file cannot declare it", shown(t), t->s);
        if (!helper && is(x, i + 1, "(")) return refuse(x, t->line, "a filter builds no OpTexel of its own");
        return 0;
    }
    return refuse(x, t->line, "the names that begin like op_at, OP_PICKS and OpTexel are the engine's, and it has no \"%.*s\" for a filter", shown(t), t->s);
}

/** @brief Judge the name or keyword at an index.
 *
 * @return 0, or -1 when the text is refused. */
static int name_judge(text_t* x, int i) {
    const xtok_t* t = &x->v[i];
    if (openpete_mod_filter_engine_name(t->s, t->len)) return engine_name(x, i);
    if (is(x, i - 1, ".")) return 0;
    if (begins(t, "gl_")) return refuse(x, t->line, "a filter cannot use \"%.*s\", nor any other name with gl_", shown(t), t->s);
    if (is(x, i, "main")) return refuse(x, t->line, "a filter has no main, the engine calls op_filter");
    if (x->depth[i] == 0 && (is(x, i, "in") || is(x, i, "out") || is(x, i, "inout"))) return refuse_word(x, t);
    if (one_of(x, i, k_types) || one_of(x, i, k_words)) return 0;
    if (!openpete_mod_link_glsl_name(x->x->glsl, t->s, t->len)) return 0;
    return bsearch(&t, x->name, (size_t)x->names, sizeof(const xtok_t*), by_text) ? 0 : refuse_word(x, t);
}

/** @brief Return whether a token holds one of some characters; in a number `l`, `h` and `s` mark a type of another width. */
static int holds_any(const xtok_t* t, const char* chars) {
    for (; *chars; chars++)
        if (memchr(t->s, *chars, t->len)) return 1;
    return 0;
}

/** @brief Judge every word of the text, up to the first that is refused.
 *
 * @return 0, or -1 when the text is refused. */
static int names(text_t* x) {
    for (int i = 0; i < x->n; i++) {
        const xtok_t* t = &x->v[i];
        if (t->kind == TK_DIR) return refuse(x, t->line, "%.*s cannot be used here", (int)strcspn(t->s, " \n"), t->s);
        if (t->kind == TK_ID && name_judge(x, i) != 0) return -1;
        if (t->kind == TK_NUM && holds_any(t, "lLhHsS"))
            return refuse(x, t->line, "a filter cannot use \"%.*s\": its numbers are float, int, uint and bool", shown(t), t->s);
    }
    return 0;
}

/** @brief Collect the names declared at global scope that GLSL has too into x->x->own.
 *
 * @return 0, or -1 on allocation failure. */
static int own_names(text_t* x) {
    size_t len = 1;
    for (int pass = 0; pass < 2; pass++) {
        char* o = x->x->own;
        for (int i = 0; i < x->n; i++) {
            const xtok_t* t = &x->v[i];
            if (!x->declared[i] || x->depth[i] != 0 || !openpete_mod_link_glsl_name(x->x->glsl, t->s, t->len)) continue;
            len += t->len + 1;
            if (!o) continue;
            memcpy(o, t->s, t->len);
            o += t->len;
            *o++ = ' ';
        }
        if (o) *o = '\0';
        else if (!(x->x->own = (char*)calloc(1, len))) return refuse(x, 0, "out of memory");
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the form of op_filter                                               */

/** @brief Copy a parameter's name, cut to 31 characters. */
static void copy_name(char out[32], const xtok_t* t) { snprintf(out, 32, "%.*s", (int)(t->len > 31 ? 31 : t->len), t->s); }

/** @brief Return whether the array sizes at two places of a parameter, after its type and after its name, are the one wanted.
 *
 * A size that is not a bare number counts as the wanted one; where it is
 * another, op_filter is no function that the engine's call finds.
 * @param size The wanted size, 0 for no array. */
static int sizes_are(const text_t* x, int type, int name, int size) {
    const int at = is(x, type, "[") ? type : name;
    if (!is(x, at, "[") || (at == type && is(x, name, "["))) return size == 0 && !is(x, at, "[");
    const int close = x->match[at];
    if (!size || close == at + 1 || is(x, close + 1, "[")) return 0;
    return close != at + 2 || x->v[at + 1].kind != TK_NUM || atoi(x->v[at + 1].s) == size;
}

/** @brief Compare one parameter with the wanted one.
 *
 * @param i Its first token.
 * @param end The index of its comma or closing parenthesis.
 * @param type The wanted type.
 * @param size The wanted array size, 0 for no array.
 * @param inout Whether the filter writes it.
 * @param name Receives its name; may be NULL.
 * @return 1 when they agree. */
static int parameter_is(const text_t* x, int i, int end, const char* type, int size, int inout, char* name) {
    int written = 0;
    for (; i < end && !is_type(x, i); i++) {
        if (is(x, i, "out")) return 0;   /* its values at the call would be lost */
        written |= is(x, i, "inout");
    }
    if (!is(x, i, type) || written != inout) return 0;
    const int nm = after_sizes(x, i + 1), after = is_id(x, nm) ? nm + 1 : nm;
    if (name && is_id(x, nm)) copy_name(name, &x->v[nm]);
    return after_sizes(x, after) == end && sizes_are(x, i + 1, after, size);
}

/** @brief Return whether the declaration of op_filter at an index has one of its two forms.
 *
 * @param sees_t Which form: whether it gets the texels.
 * @param o Receives the names of its arrays; may be NULL. */
static int form_is(const text_t* x, int i, int sees_t, openpete_mod_filter_text_t* o) {
    const struct { const char* type; int size, inout; char* name; } want[5] = {
        { "OpTexel", x->x->texels, 0, o ? o->t : NULL }, { "vec2", 0, 0, NULL }, { "vec2", 0, 0, NULL },
        { "ivec2", x->x->picks, 1, o ? o->at : NULL }, { "float", x->x->picks, 1, o ? o->w : NULL }
    };
    const int close = x->match[i + 1];
    int at = i + 2;
    for (int k = sees_t ? 0 : 1; k < 5; k++) {
        const int end = expression_end(x, at);
        if (at >= close || !parameter_is(x, at, end, want[k].type, want[k].size, want[k].inout, want[k].name)) return 0;
        if ((k == 4) != (end == close)) return 0;
        at = end + 1;
    }
    return is(x, i - 1, "void");
}

/** @brief Judge the declarations of op_filter: there is one with a body, and each has the wanted form.
 *
 * @return 0, or -1 when the text is refused. */
static int form(text_t* x) {
    const int sees_t = x->x->sees_t;
    int body = 0, line = 0;
    for (int i = 0; i < x->n; i++) {
        if (!is(x, i, "op_filter") || !x->declared[i] || x->depth[i] != 0) continue;
        line = x->v[i].line;
        if (!is(x, i + 1, "(")) return refuse(x, line, "op_filter is a function: %s", k_form[sees_t]);
        if (form_is(x, i, sees_t, x->x)) { body |= is(x, x->match[i + 1] + 1, "{"); continue; }
        if (form_is(x, i, !sees_t, NULL))
            return refuse(x, line, "this op_filter is the one for sees = \"%s\"; for sees = \"%s\", as the manifest has it, write %s",
                          sees_t ? "nothing" : "texels", sees_t ? "texels" : "nothing", k_form[sees_t]);
        return refuse(x, line, "op_filter needs another form: %s", k_form[sees_t]);
    }
    if (body) return 0;
    return line ? refuse(x, line, "op_filter is declared and never written out") : refuse(x, 0, "there is no op_filter: write %s", k_form[sees_t]);
}

/* ------------------------------------------------------------------ */
/* depth                                                               */

typedef struct { int base, chain, flat; } level_t;

/** @brief Return whether a comma in the brackets that open at an index divides members side by side, not operands of one expression. */
static int flat_inside(const text_t* x, int i) {
    static const char* const k_heads[] = { "if", "for", "while", "switch", "return", "case", NULL };
    if (is(x, i, "(")) return (is_id(x, i - 1) && !one_of(x, i - 1, k_heads)) || is(x, i - 1, "]");
    return is(x, i, "{") && (is(x, i - 1, "=") || is(x, i - 1, ",") || is(x, i - 1, "{") || is(x, i - 1, "("));
}

/** @brief Add one token to the depth of the level it stands in.
 *
 * @return What it adds; -1 when it begins a new expression. */
static int weight(const text_t* x, int i, const level_t* l) {
    static const char* const k_nest[] = { "if", "else", "for", "while", "do", "switch", NULL };
    if (is(x, i, ";")) return is(x, i + 1, "else") ? 0 : -1;
    if (is(x, i, "}")) return is(x, i + 1, "else") || is(x, i + 1, "while") ? 0 : -1;
    if (is(x, i, ",")) return l->flat || (i + 1 < x->n && x->declared[i + 1]) ? -1 : 1;
    if (is(x, i, ")") || is(x, i, "]")) return 0;
    return x->v[i].kind == TK_PUNCT || one_of(x, i, k_nest);
}

/** @brief Judge how deep the text's expressions, brackets and branches stand in one another, an upper bound of the depth of the compiler's tree.
 *
 * Every operator of an expression counts, since a sum of n terms is a tree
 * n deep.
 * @return 0, or -1 when the text is refused. */
static int depth(text_t* x) {
    level_t l[OPENPETE_MOD_FILTER_DEPTH_MAX + 2] = { { 0, 0, 0 } };
    int k = 0;
    for (int i = 0; i < x->n; i++) {
        if (is(x, i, ")") || is(x, i, "]") || is(x, i, "}")) k--;
        const int add = weight(x, i, &l[k]);
        l[k].chain = add < 0 ? 0 : l[k].chain + add;
        const int at = l[k].base + l[k].chain;
        if (at > OPENPETE_MOD_FILTER_DEPTH_MAX)
            return refuse(x, x->v[i].line, "more than %d operators, brackets and branches in one another", OPENPETE_MOD_FILTER_DEPTH_MAX);
        if (is(x, i, "(") || is(x, i, "[") || is(x, i, "{")) l[++k] = (level_t){ at, 0, flat_inside(x, i) };
    }
    return 0;
}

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
    if (!x->v) return refuse(x, 0, "out of memory");
    if (x->n <= OPENPETE_MOD_FILTER_WORDS_MAX) return 0;
    return refuse(x, 0, "the file has more than %d words and signs once its macros are written out", OPENPETE_MOD_FILTER_WORDS_MAX);
}

int openpete_mod_filter_text_judge(openpete_mod_filter_text_t* o) {
    text_t x;
    memset(&x, 0, sizeof x);
    x.x = o;
    int rc = read_tokens(&x);
    const size_t n = (size_t)x.n + 1;
    x.match = (int*)calloc(n, sizeof *x.match);
    x.depth = (int*)calloc(n, sizeof *x.depth);
    x.declared = (uint8_t*)calloc(n, 1);
    x.name = (const xtok_t**)calloc(n, sizeof(const xtok_t*));
    x.strct = (const xtok_t**)calloc(n, sizeof(const xtok_t*));
    if (!x.match || !x.depth || !x.declared || !x.name || !x.strct) rc = refuse(&x, 0, "out of memory");
    if (rc == 0) rc = brackets(&x);
    if (rc == 0) {
        declarations(&x);
        rc = names(&x);
        rc |= form(&x);
    }
    if (rc == 0) rc = depth(&x) | own_names(&x);
    free(x.v);
    free(x.match);
    free(x.depth);
    free(x.declared);
    free(x.name);
    free(x.strct);
    return rc;
}
