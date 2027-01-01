/* mod_filter_text.h - the rules a texture filter's text is held to before it
 * is compiled.
 *
 * They say in the author's words what the compiler says badly or not at
 * all: a word no filter may use, a name that is the engine's, a missing or
 * other form of op_filter. They also bound how deep the text's expressions
 * and branches stand in one another, since the compiler recurses on them.
 * What the text means is judged from the compiled module (mod_spv_filter.h).
 * Depends on mod_mat_link.c for GLSL's names. */
#ifndef OPENPETE_MOD_FILTER_TEXT_H
#define OPENPETE_MOD_FILTER_TEXT_H

#include "mod_filter_params.h"
#include "mod_mat_link.h"

/* The refusal that says nothing of the file. */
#define OPENPETE_MOD_FILTER_NO_MEMORY "out of memory"

#ifdef __cplusplus
extern "C" {
#endif

#define OPENPETE_MOD_FILTER_DEPTH_MAX 500     /* operators, brackets and branches in one another */
#define OPENPETE_MOD_FILTER_INDEX_MAX 40      /* indices in one another: the bound that each gets makes the tree of the compiler deeper, by some 2 KB of its stack */
#define OPENPETE_MOD_FILTER_WORDS_MAX 32768   /* words and signs of a text                       */

/* A text, what its manifest row says of it, and what was found. */
typedef struct {
    const char* text;                       /* glslang's preprocessed text, line n of the file in line n */
    const openpete_mod_link_ctx_t* glsl;    /* knows GLSL's own names                            */
    int   texels;                           /* OP_TEXELS                                         */
    int   picks;                            /* OP_PICKS                                          */
    int   sees_t;                           /* whether op_filter gets the texels                 */
    const openpete_mod_filter_param_t* param;   /* the numbers it reads by name                      */
    int   params;
    char  t[32], at[32], w[32];             /* found: the names op_filter gives its arrays, cut  */
    int   line;                             /* the refusal's line, 0 for the text as a whole     */
    char  why[320];                         /* the refusal, "" for none                          */
    int   no_memory;                        /* memory ran out, so the refusal says nothing of the text */
} openpete_mod_filter_text_t;

/** @brief Return whether a name begins as the engine's do: `op_`, `OP_`, or `Op` and a second capital letter.
 *
 * @param s The name, not NUL-terminated.
 * @param len Its length.
 * @return 1 when it does, 0 otherwise. */
int openpete_mod_filter_engine_name(const char* s, size_t len);

/** @brief Hold a text against the rules; the refusal with the lowest line is reported.
 *
 * @param x The text, its fields up to params filled and the rest zeroed.
 * @return 0, or -1 when it breaks one. */
int openpete_mod_filter_text_judge(openpete_mod_filter_text_t* x);

/** @brief Return op_filter's declaration as an author writes it.
 *
 * @param sees_t Whether it gets the texels.
 * @return The declaration without its semicolon, a constant string. */
const char* openpete_mod_filter_form(int sees_t);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_TEXT_H */
