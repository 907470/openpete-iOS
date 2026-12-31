/* mod_filter_text.c - the rules for a texture filter's text (see
 * mod_filter_text.h).
 *
 * What these misread the compiler refuses. */

#include "mod_filter_text.h"

#include "mod_filter_words.h"

static const char* const k_form[2] = {
    "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])",
    "void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])"
};

const char* openpete_mod_filter_form(int sees_t) { return k_form[sees_t != 0]; }

int openpete_mod_filter_engine_name(const char* s, size_t len) {
    if (len >= 3 && (memcmp(s, "op_", 3) == 0 || memcmp(s, "OP_", 3) == 0)) return 1;
    return len >= 3 && s[0] == 'O' && s[1] == 'p' && s[2] >= 'A' && s[2] <= 'Z';
}

/* ------------------------------------------------------------------ */
/* the words of a filter                                               */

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
    return text_refuse(x, t->line, "a filter cannot use \"%.*s\": %s", shown(t), t->s, why);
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
        return x->declared[i] && x->depth[i] == 0 ? 0 : text_refuse(x, t->line, "the engine calls op_filter, the file cannot");
    if (!member && (helper || is(x, i, "OpTexel"))) {
        if (again) return text_refuse(x, t->line, "%.*s is the engine's, the file cannot declare it", shown(t), t->s);
        if (!helper && is(x, i + 1, "(")) return text_refuse(x, t->line, "a filter builds no OpTexel of its own");
        return 0;
    }
    return text_refuse(x, t->line, "the names that begin like op_at, OP_PICKS and OpTexel are the engine's, and it has no \"%.*s\" for a filter", shown(t), t->s);
}

/** @brief Refuse a name that a number of the filter's has already and that the file declares outside a function; inside one it hides the number, as GLSL has it.
 *
 * @return 0, or -1 when the text is refused. */
static int number_judge(text_t* x, int i) {
    const openpete_mod_filter_param_t* p = x->x->param;
    for (int k = 0; x->declared[i] && x->depth[i] == 0 && k < x->x->params; k++)
        if (is(x, i, p[k].name)) return text_refuse(x, x->v[i].line, "the file declares \"%s\" itself, which params in mod.toml gives it", p[k].name);
    return 0;
}

/** @brief Judge the name or keyword at an index.
 *
 * @return 0, or -1 when the text is refused. */
static int name_judge(text_t* x, int i) {
    const xtok_t* t = &x->v[i];
    if (openpete_mod_filter_engine_name(t->s, t->len)) return engine_name(x, i);
    if (is(x, i - 1, ".")) return 0;
    if (number_judge(x, i) != 0) return -1;
    if (begins(t, "gl_")) return text_refuse(x, t->line, "a filter cannot use \"%.*s\", nor any other name with gl_", shown(t), t->s);
    if (is(x, i, "main")) return text_refuse(x, t->line, "a filter has no main, the engine calls op_filter");
    if (x->depth[i] == 0 && (is(x, i, "in") || is(x, i, "out") || is(x, i, "inout"))) return refuse_word(x, t);
    if (is_word(x, i)) return 0;
    if (!openpete_mod_link_glsl_name(x->x->glsl, t->s, t->len)) return 0;
    return is_declared(x, t) ? 0 : refuse_word(x, t);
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
        if (t->kind == TK_DIR) return text_refuse(x, t->line, "%.*s cannot be used here", (int)strcspn(t->s, " \n"), t->s);
        if (t->kind == TK_ID && name_judge(x, i) != 0) return -1;
        if (t->kind == TK_NUM && holds_any(t, "lLhHsS"))
            return text_refuse(x, t->line, "a filter cannot use \"%.*s\": its numbers are float, int, uint and bool", shown(t), t->s);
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
    return close != at + 2 || x->v[at + 1].kind != TK_NUM || strtol(x->v[at + 1].s, NULL, 0) == size;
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
        if (!is(x, i + 1, "(")) return text_refuse(x, line, "op_filter is a function: %s", k_form[sees_t]);
        if (form_is(x, i, sees_t, x->x)) { body |= is(x, x->match[i + 1] + 1, "{"); continue; }
        if (form_is(x, i, !sees_t, NULL))
            return text_refuse(x, line, "this op_filter is the one for sees = \"%s\"; for sees = \"%s\", as the manifest has it, write %s",
                          sees_t ? "nothing" : "texels", sees_t ? "texels" : "nothing", k_form[sees_t]);
        return text_refuse(x, line, "op_filter needs another form: %s", k_form[sees_t]);
    }
    if (body) return 0;
    return line ? text_refuse(x, line, "op_filter is declared and never written out") : text_refuse(x, 0, "there is no op_filter: write %s", k_form[sees_t]);
}

/* ------------------------------------------------------------------ */
/* depth                                                               */

typedef struct { int base, chain, flat, indices; } level_t;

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
    level_t l[OPENPETE_MOD_FILTER_DEPTH_MAX + 2] = { { 0, 0, 0, 0 } };
    int k = 0;
    for (int i = 0; i < x->n; i++) {
        if (is(x, i, ")") || is(x, i, "]") || is(x, i, "}")) k--;
        const int add = weight(x, i, &l[k]);
        l[k].chain = add < 0 ? 0 : l[k].chain + add;
        const int at = l[k].base + l[k].chain;
        if (at > OPENPETE_MOD_FILTER_DEPTH_MAX)
            return text_refuse(x, x->v[i].line, "more than %d operators, brackets and branches in one another", OPENPETE_MOD_FILTER_DEPTH_MAX);
        const int indices = l[k].indices + is(x, i, "[");
        if (indices > OPENPETE_MOD_FILTER_INDEX_MAX)
            return text_refuse(x, x->v[i].line, "more than %d indices in one another", OPENPETE_MOD_FILTER_INDEX_MAX);
        if (is(x, i, "(") || is(x, i, "[") || is(x, i, "{")) l[++k] = (level_t){ at, 0, flat_inside(x, i), indices };
    }
    return 0;
}

int openpete_mod_filter_text_judge(openpete_mod_filter_text_t* o) {
    text_t x;
    int rc = text_open(&x, o);
    if (rc == 0) {
        rc = names(&x);
        rc |= form(&x);
    }
    if (rc == 0) rc = depth(&x);
    text_close(&x);
    return rc;
}
