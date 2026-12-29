/* mod_filter_words.h - a texture filter's text as words: its tokens with
 * their lines, their brackets paired, and the names it declares. What the
 * rules (mod_filter_text.c) and the changes to the text (mod_filter_edit.c)
 * both read.
 *
 * No parser: a declaration is a type followed by a name. */
#ifndef OPENPETE_MOD_FILTER_WORDS_H
#define OPENPETE_MOD_FILTER_WORDS_H

#include "mod_filter_text.h"
#include "mod_glsl_tokens.h"

#include <stdio.h>
#include <string.h>

/* A token and its line, from 1. */
typedef struct { const char* s; uint32_t len; int kind, line; } xtok_t;

typedef struct {
    openpete_mod_filter_text_t* x;     /* the text, and where a refusal goes */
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

/** @brief Split a text into words, pair its brackets and note what it declares.
 *
 * @param x Receives them; text_close frees them, also after a refusal.
 * @param o The text, and where the refusal goes.
 * @return 0, or -1 when the text is refused. */
int text_open(text_t* x, openpete_mod_filter_text_t* o);

/** @brief Free what text_open made.
 *
 * @param x The words. */
void text_close(text_t* x);

/** @brief Record a refusal unless one with a lower line, or the same, stands.
 *
 * @param x The text.
 * @param line The line, 0 for the text as a whole.
 * @param fmt The refusal.
 * @return -1. */
int text_refuse(text_t* x, int line, const char* fmt, ...);

/** @brief Return whether a word is one of GLSL's that a filter may use, a type, keyword or function.
 *
 * @param x The text.
 * @param i The token's index.
 * @return 1 or 0. */
int is_word(const text_t* x, int i);

/** @brief Return whether the text declares a name that a token has.
 *
 * @param x The text.
 * @param t The token.
 * @return 1 or 0. */
int is_declared(const text_t* x, const xtok_t* t);

/** @brief Return whether the token at an index names a type a filter may use: GLSL's, one of the text's structs, or OpTexel.
 *
 * @param x The text.
 * @param i The token's index.
 * @return 1 or 0. */
int is_type(const text_t* x, int i);

/** @brief Return the index after the array sizes that stand at an index.
 *
 * @param x The text.
 * @param j The index.
 * @return The index of the first token that is no size. */
int after_sizes(const text_t* x, int j);

/** @brief Return the index of the comma, semicolon or closing bracket that ends the expression at an index.
 *
 * @param x The text.
 * @param j The index.
 * @return The index, x->n at the end of the text. */
int expression_end(const text_t* x, int j);

/** @brief Return the printf precision that shows a token's text, at most 60 bytes. */
static inline int shown(const xtok_t* t) { return t->len > 60 ? 60 : (int)t->len; }

/** @brief Return whether the token at an index is there and has a given text. */
static inline int is(const text_t* x, int i, const char* s) {
    return i >= 0 && i < x->n && x->v[i].len == strlen(s) && memcmp(x->v[i].s, s, x->v[i].len) == 0;
}

/** @brief Return whether the token at an index is there and is a name or keyword. */
static inline int is_id(const text_t* x, int i) { return i >= 0 && i < x->n && x->v[i].kind == TK_ID; }

/** @brief Return whether a token's text begins with a given text. */
static inline int begins(const xtok_t* t, const char* s) { return t->len >= strlen(s) && memcmp(t->s, s, strlen(s)) == 0; }

/** @brief Return whether two tokens have the same text. */
static inline int tok_same(const xtok_t* a, const xtok_t* b) { return a->len == b->len && memcmp(a->s, b->s, a->len) == 0; }

/** @brief Return whether the token at an index is one of a list of words that ends in NULL. */
static inline int one_of(const text_t* x, int i, const char* const* words) {
    for (; *words; words++)
        if (is(x, i, *words)) return 1;
    return 0;
}

#endif /* OPENPETE_MOD_FILTER_WORDS_H */
