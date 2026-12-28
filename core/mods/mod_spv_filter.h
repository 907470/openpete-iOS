/* mod_spv_filter.h - whether a compiled function is arithmetic and nothing
 * else: what a texture filter may be.
 *
 * Read from the SPIR-V that glslang gives for the filter's text, so that no
 * spelling of the text matters. Four questions:
 *
 *   1. Every instruction, type and storage class of the module is on a list
 *      of arithmetic, control flow and local memory. A derivative, a kill,
 *      an image, an input or a type of another width is not.
 *   2. No function but the entry point writes a global variable.
 *   3. No two whole values of the engine's texel struct are compared. The
 *      compiler turns such a comparison into one of each member; the check
 *      gives the struct a last member that a text cannot name, so whoever
 *      takes that member out of a whole value is such a comparison.
 *   4. The greatest number of every loop's turns is fixed: the function is
 *      run once with its arguments unknown, where a way out of a loop that
 *      hangs on an unknown value counts as not taken, and that run ends.
 *      It meets every index that is known and past its array, and counts
 *      the instructions of all calls and turns.
 *   5. No variable holds more numbers than a filter has use for.
 *
 * Depends on libc alone. A malformed module is refused. */
#ifndef OPENPETE_MOD_SPV_FILTER_H
#define OPENPETE_MOD_SPV_FILTER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The instructions one run of the function may take, every call and turn
 * counted and both arms of a branch. */
#define OPENPETE_MOD_SPV_FILTER_RUN_MAX (1u << 18)

/* The numbers a variable may hold. */
#define OPENPETE_MOD_SPV_FILTER_NUMBERS_MAX 4096

/* What was found. */
enum {
    OPENPETE_MOD_SPV_FILTER_OK = 0,
    OPENPETE_MOD_SPV_FILTER_MALFORMED,  /* no module the reader understands                          */
    OPENPETE_MOD_SPV_FILTER_NO_FN,      /* no function of the name                                   */
    OPENPETE_MOD_SPV_FILTER_FOREIGN,    /* an instruction off the list; number holds it              */
    OPENPETE_MOD_SPV_FILTER_GLOBAL,     /* a global variable is written; name holds it               */
    OPENPETE_MOD_SPV_FILTER_WHOLE,      /* two whole texels are compared                             */
    OPENPETE_MOD_SPV_FILTER_TURNS,      /* a loop that only unknown values end                       */
    OPENPETE_MOD_SPV_FILTER_LONG,       /* more than OPENPETE_MOD_SPV_FILTER_RUN_MAX instructions    */
    OPENPETE_MOD_SPV_FILTER_NESTED,     /* calls, branches and loops too deep in one another         */
    OPENPETE_MOD_SPV_FILTER_LARGE,      /* name holds too many numbers                               */
    OPENPETE_MOD_SPV_FILTER_INDEX       /* number is past the size of name                           */
};

typedef struct {
    int     why;        /* OPENPETE_MOD_SPV_FILTER_*                                         */
    int     line;       /* the source line of the nearest OpLine before the place, 0 unknown */
    int32_t number;
    int     size;
    char    name[64];   /* the debug name, cut; "" unknown                                   */
} openpete_mod_spv_filter_t;

/** @brief Judge a module and one function of it.
 *
 * @param w The SPIR-V words, compiled with debug names and lines and not optimised.
 * @param n The word count.
 * @param fn_prefix What the function's debug name begins with, such as "op_filter(".
 * @param texel The debug name of the texel struct, whose last member the text cannot name.
 * @param out Receives what was found.
 * @return 1 when nothing was found against it, 0 otherwise. */
int openpete_mod_spv_filter_ok(const uint32_t* w, size_t n, const char* fn_prefix, const char* texel,
                               openpete_mod_spv_filter_t* out);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_SPV_FILTER_H */
