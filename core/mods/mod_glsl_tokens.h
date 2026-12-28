/* mod_glsl_tokens.h - the GLSL tokeniser of the mod shader front ends.
 *
 * Reads text without comments and line continuations: glslang's
 * preprocessed text (mod_mat_link.c), or a source both were taken out of
 * (mod_shader_ihash.c). A directive line is one token. */
#ifndef OPENPETE_MOD_GLSL_TOKENS_H
#define OPENPETE_MOD_GLSL_TOKENS_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { TK_WS, TK_ID, TK_NUM, TK_PUNCT, TK_DIR };

typedef struct { const char* s; uint32_t len; int kind; } tok_t;
typedef struct { tok_t* v; int n, cap; } toks_t;

/** @brief Return whether a character can start an identifier. */
static inline int id_start(char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
/** @brief Return whether a character can continue an identifier. */
static inline int id_char(char c) { return id_start(c) || (c >= '0' && c <= '9'); }

/** @brief Return the length of the number token at a position.
 *
 * Digits, letters, `_` and `.`, and a sign right after an exponent letter
 * of a decimal number. */
static inline uint32_t num_len(const char* p) {
    const int hex = p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    uint32_t k = 0;
    for (;;) {
        const char c = p[k];
        if (id_char(c) || c == '.') { k++; continue; }
        if ((c == '+' || c == '-') && k && !hex && (p[k - 1] == 'e' || p[k - 1] == 'E')) { k++; continue; }
        return k;
    }
}

/** @brief Return the length of the punctuator at a position: a three-, two- or one-character operator. */
static inline uint32_t punct_len(const char* p) {
    static const char* const k_ops3[] = { "<<=", ">>=" };
    static const char* const k_ops2[] = { "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&",
                                          "||", "^^", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=" };
    for (size_t i = 0; i < 2; i++)
        if (strncmp(p, k_ops3[i], 3) == 0) return 3;
    for (size_t i = 0; i < sizeof k_ops2 / sizeof *k_ops2; i++)
        if (strncmp(p, k_ops2[i], 2) == 0) return 2;
    return 1;
}

/** @brief Return the kind and length of the token at a position.
 *
 * A `#` that starts a line (after blanks) begins a directive running to
 * the end of the line.
 * @param p The position.
 * @param line_start Whether only blanks precede it on its line.
 * @param len Receives the length. */
static inline int tok_at(const char* p, int line_start, uint32_t* len) {
    if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        uint32_t k = 0;
        while (p[k] == ' ' || p[k] == '\t' || p[k] == '\n' || p[k] == '\r') k++;
        *len = k;
        return TK_WS;
    }
    if (*p == '#' && line_start) {
        uint32_t k = 0;
        while (p[k] && p[k] != '\n') k++;
        *len = k;
        return TK_DIR;
    }
    if (id_start(*p)) {
        uint32_t k = 0;
        while (id_char(p[k])) k++;
        *len = k;
        return TK_ID;
    }
    if ((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9')) {
        *len = num_len(p);
        return TK_NUM;
    }
    *len = punct_len(p);
    return TK_PUNCT;
}

/** @brief Split a text into tokens; whitespace and directives are tokens, so the tokens concatenate to the text.
 *
 * @return 0, or -1 on allocation failure. */
static inline int tokenise(const char* text, toks_t* out) {
    memset(out, 0, sizeof *out);
    int line_start = 1;
    for (const char* p = text; *p;) {
        if (out->n == out->cap) {
            const int cap = out->cap ? out->cap * 2 : 1024;
            tok_t* v = (tok_t*)realloc(out->v, (size_t)cap * sizeof *v);
            if (!v) return -1;
            out->v = v;
            out->cap = cap;
        }
        uint32_t len = 0;
        const int kind = tok_at(p, line_start, &len);
        out->v[out->n++] = (tok_t){ p, len, kind };
        if (kind == TK_WS) line_start = line_start || memchr(p, '\n', len) != NULL;
        else line_start = 0;
        p += len;
    }
    return 0;
}

/** @brief Return whether a token is a given punctuator or identifier. */
static inline int tok_is(const tok_t* t, const char* s) {
    return t->len == strlen(s) && memcmp(t->s, s, t->len) == 0;
}

#endif
