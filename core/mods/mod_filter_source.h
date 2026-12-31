/* mod_filter_source.h - a texture filter's file, checked by itself and made
 * ready to stand in one module with any material.
 *
 * The text goes through glslang's preprocessor, is held against the rules
 * that its words can break (mod_filter_text.h), given names of its own,
 * compiled against a header that declares what an author is promised and
 * nothing else, and the module is judged (mod_spv_filter.h). Then every index
 * gets a bound and every loop that is not known to end a counter
 * (mod_filter_edit.h), and the module of that text is read once more for an
 * index without a bound. So no filter reads or writes past an array or keeps
 * the graphics card busy without an end, whatever its text says, and whoever
 * puts the text into a module has nothing to add. A refusal is one line about
 * the first cause, in the terms of the author's file.
 *
 * A pure function of its arguments; any thread with 512 KB of stack, since
 * the compiler recurses with the file's expressions. The file is not opened
 * and nothing is logged. */
#ifndef OPENPETE_MOD_FILTER_SOURCE_H
#define OPENPETE_MOD_FILTER_SOURCE_H

#include "mod_filter_params.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes of a filter's file. */
#define OPENPETE_MOD_FILTER_FILE_MAX (256u * 1024u)

/* What every name of the filter's own begins with. The engine's shaders and
 * the names that composition gives a material (`m<k>_`, `op_chain_`) hold
 * none that begins so. */
#define OPENPETE_MOD_FILTER_PREFIX "op_flt_"

/* What there is to say of a file, though it may be accepted. A line is one of
 * the file, 0 for nothing to say. */
typedef struct {
    /* The loops that nothing in the file shows to end, and of them the one
     * with the fewest turns: its line, and the turns the budget has for it when
     * no other loop takes any. */
    int counted, counted_line, counted_turns;
    /* An index past its array's size, unless a condition that the check cannot
     * follow keeps the place from it. */
    int past_line, past_index, past_size;
    /* The end of a function that may be reached without a return, whose value
     * then is any. */
    int bare_line;
    /* A number of the filter's that the file never reads: its place in params, from 1. */
    int idle;
} openpete_mod_filter_notes_t;

typedef struct {
    /* The filter for a module, malloc'd: no comment, directive or macro,
     * every name of its own with the prefix, op_filter and the names of the
     * header as they are, OP_PICKS and OP_TEXELS as numbers, every line
     * where it stands in the file. It needs OpTexel, op_at and op_key_rgb,
     * and with numbers op_num_f_, op_num_i_ and op_num_b_, declared ahead of it, and has to stand ahead of a material's own text,
     * whose macros would otherwise reach into it. NULL when refused. */
    char* text;
    /* A GLSL expression, a constant string: whether this call of op_filter used
     * up the steps of the loops that are not known to end, for the function
     * that has just called it. What the call left in w then means nothing: the
     * pixel is drawn as for weights without a sum. NULL for a filter without
     * such a loop, which never does. */
    const char* spent;
    openpete_mod_filter_notes_t notes;   /* its counted loops are those that `spent` speaks of */
    int   line;        /* the refusal's line of the file, 0 for the file as a whole */
    char  why[400];    /* the refusal without its line, "" for none                 */
    int   in_file;     /* the refusal names a cause in the file, so another check comes to it again; 0 for one that memory running out may have caused */
} openpete_mod_filter_source_t;

/** @brief Check a filter's text and make it ready for a module.
 *
 * @param src The bytes of the file; they need no NUL.
 * @param len Their count.
 * @param footprint OPENPETE_MOD_FILTER_2X2, _4X4 or _5X5.
 * @param picks 1 to OPENPETE_MOD_FILTER_PICKS_MAX.
 * @param sees OPENPETE_MOD_FILTER_NOTHING or _TEXELS.
 * @param param The numbers it reads by name, or NULL.
 * @param params Their count.
 * @param out Receives the text or the refusal; free out->text.
 * @return 0, or -1 when the text is refused. */
int openpete_mod_filter_source_check(const char* src, size_t len, int footprint, int picks, int sees,
                                     const openpete_mod_filter_param_t* param, int params,
                                     openpete_mod_filter_source_t* out);

/** @brief Return the declarations a filter's text is compiled against, with bodies that say nothing about the engine's; it has no line break.
 *
 * @return The GLSL text, a constant string. */
const char* openpete_mod_filter_source_header(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_SOURCE_H */
