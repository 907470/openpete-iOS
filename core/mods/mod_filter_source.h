/* mod_filter_source.h - a texture filter's file, checked by itself and made
 * ready to stand in one module with any material.
 *
 * The text goes through glslang's preprocessor, is held against the rules
 * that its words can break (mod_filter_text.h), given names of its own,
 * compiled against a header that declares what an author is promised and
 * nothing else, and the module is judged (mod_spv_filter.h). What is compiled is
 * the text that is handed out. A refusal is one line about the first cause,
 * in the terms of the author's file.
 *
 * A pure function of its arguments; any thread with 512 KB of stack, since
 * the compiler recurses with the file's expressions. The file is not opened
 * and nothing is logged. */
#ifndef OPENPETE_MOD_FILTER_SOURCE_H
#define OPENPETE_MOD_FILTER_SOURCE_H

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

typedef struct {
    /* The filter for a module, malloc'd: no comment, directive or macro,
     * every name of its own with the prefix, op_filter and the names of the
     * header as they are, OP_PICKS and OP_TEXELS as numbers, every line
     * where it stands in the file. It needs OpTexel, op_at and op_key_rgb
     * declared ahead of it, and has to stand ahead of a material's own text,
     * whose macros would otherwise reach into it. NULL when refused. */
    char* text;
    int   line;        /* the refusal's line of the file, 0 for the file as a whole */
    char  why[400];    /* the refusal without its line, "" for none                 */
} openpete_mod_filter_source_t;

/** @brief Check a filter's text and make it ready for a module.
 *
 * @param src The bytes of the file; they need no NUL.
 * @param len Their count.
 * @param footprint OPENPETE_MOD_FILTER_2X2, _4X4 or _5X5.
 * @param picks 1 to OPENPETE_MOD_FILTER_PICKS_MAX.
 * @param sees OPENPETE_MOD_FILTER_NOTHING or _TEXELS.
 * @param out Receives the text or the refusal; free out->text.
 * @return 0, or -1 when the text is refused. */
int openpete_mod_filter_source_check(const char* src, size_t len, int footprint, int picks, int sees,
                                     openpete_mod_filter_source_t* out);

/** @brief Return the declarations a filter's text is compiled against, with bodies that say nothing about the engine's; it has no line break.
 *
 * @return The GLSL text, a constant string. */
const char* openpete_mod_filter_source_header(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_SOURCE_H */
