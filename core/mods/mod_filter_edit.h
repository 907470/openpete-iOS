/* mod_filter_edit.h - what the engine changes in a texture filter's text.
 *
 *   names    A name that GLSL has too becomes the file's own, wherever it
 *            stands for what the file declares.
 *   marks    Every loop's condition gets a call that names the loop, so that
 *            who runs the module can tell which loop of the text it is in.
 *   guards   Every index gets an upper bound, and every loop that is not
 *            known to end takes its steps from a budget.
 *
 * Every change stands in the line it belongs to, so all lines keep their
 * numbers. */
#ifndef OPENPETE_MOD_FILTER_EDIT_H
#define OPENPETE_MOD_FILTER_EDIT_H

#include "mod_mat_link.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The function that marks a loop: `bool op_turn_(int k)`, true whatever k is. */
#define OPENPETE_MOD_FILTER_TURN "op_turn_"

/* The steps left of a call's budget, and the function that takes some off. No
 * text can declare these names, whose rest begins like the engine's. */
#define OPENPETE_MOD_FILTER_LEFT OPENPETE_MOD_FILTER_PREFIX "op_left"
#define OPENPETE_MOD_FILTER_MORE OPENPETE_MOD_FILTER_PREFIX "op_more"

/** @brief Write a text so that the end of each call begins a line, for the compiler to tell by a call's line whose function it calls.
 *
 * @param text The text, without comments, directives and macros.
 * @param glsl Knows GLSL's own names.
 * @return The malloc'd text, "" when the file has no function with a name of GLSL's, NULL when out of memory. */
char* openpete_mod_filter_edit_calls(const char* text, const openpete_mod_link_ctx_t* glsl);

/** @brief Give the names that the file declares and GLSL has too the filter's prefix.
 *
 * A name is the file's own as a variable, a type or a parameter wherever no
 * parenthesis follows it, as a function where the compiler said so, and as a
 * member of a struct after every dot. Swizzles, `length()` and the members of
 * OpTexel stay, as do all names that GLSL does not have.
 * @param text The text.
 * @param glsl Knows GLSL's own names.
 * @param called For each line of openpete_mod_filter_edit_calls's text, from 1, whether a function with a body is called there; NULL for none.
 * @param lines The entries of @p called.
 * @return The malloc'd text, or NULL when out of memory. */
char* openpete_mod_filter_edit_names(const char* text, const openpete_mod_link_ctx_t* glsl, const uint8_t* called, size_t lines);

/** @brief Mark every loop with its number, from 0 in the order of the text.
 *
 * @param text The text.
 * @param loops Receives how many there are.
 * @return The malloc'd text, or NULL when out of memory. */
char* openpete_mod_filter_edit_marks(const char* text, int* loops);

/* A loop as its text has it. */
typedef struct {
    int line;       /* of its condition                                                              */
    int asks;       /* its condition is asked once more than it has turns: no `do` in braces, and a condition */
} openpete_mod_filter_loop_t;

/** @brief Read where each loop of a text stands.
 *
 * @param text The text.
 * @param loops Receives them, in the order of openpete_mod_filter_edit_marks.
 * @param n How many that found.
 * @return 0, or -1 when out of memory. */
int openpete_mod_filter_edit_loops(const char* text, openpete_mod_filter_loop_t* loops, int n);

/** @brief Bound every index and give each loop its cost.
 *
 * `X[E]` becomes `X[min(uint((E)),uint(X.length()-1))]`, whose length the
 * compiler takes from the type without running X, unless E is a number. The
 * condition C of a loop becomes `(op_flt_op_more(cost)&&(C))`, which is false
 * once the budget of this call of op_filter is spent.
 * @param text The text.
 * @param cost For each loop the steps of one turn, 0 for one that is known to end.
 * @param loops Their count.
 * @param budget The steps of all such loops together, for one call of op_filter and for the values of the global variables.
 * @return The malloc'd text, or NULL when out of memory. */
char* openpete_mod_filter_edit_guards(const char* text, const uint32_t* cost, int loops, uint32_t budget);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_EDIT_H */
