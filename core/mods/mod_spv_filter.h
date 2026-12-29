/* mod_spv_filter.h - whether a compiled function is arithmetic and nothing
 * else: what a texture filter may be.
 *
 * Read from the SPIR-V that glslang gives for the filter's text, so that no
 * spelling of the text matters:
 *
 *   1. Every instruction, type and storage class of the module is on a list
 *      of arithmetic, control flow and local memory. A derivative, a kill,
 *      an image, an input or a type of another width is not.
 *   2. No function but the entry point writes a global variable.
 *   3. No two whole values of the engine's texel struct are compared, and
 *      none is built. The compiler turns such a comparison into one of each
 *      member; the check gives the struct a last member that a text cannot
 *      name, so whoever takes that member out of a whole value is such a
 *      comparison.
 *   4. The entry point is run once with every float and every argument
 *      unknown. An index that is known, past its array and met by every call
 *      is refused, a loop that nothing can end is refused, and so is a
 *      function that takes more steps than there are. The run says which
 *      loops it did not see end; those need a counter.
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

/* The instructions one run of the entry point may take, every call and turn
 * counted and both arms of a branch, and one turn of each open loop. */
#define OPENPETE_MOD_SPV_FILTER_RUN_MAX (1u << 15)

/* The numbers a variable may hold. */
#define OPENPETE_MOD_SPV_FILTER_NUMBERS_MAX 4096

/* What was found. */
enum {
    OPENPETE_MOD_SPV_FILTER_OK = 0,
    OPENPETE_MOD_SPV_FILTER_MALFORMED,  /* no module the reader understands                          */
    OPENPETE_MOD_SPV_FILTER_FOREIGN,    /* an instruction off the list; number holds it              */
    OPENPETE_MOD_SPV_FILTER_GLOBAL,     /* a global variable is written; name holds it               */
    OPENPETE_MOD_SPV_FILTER_WHOLE,      /* two whole texels are compared                             */
    OPENPETE_MOD_SPV_FILTER_BUILT,      /* a texel is built from its members                         */
    OPENPETE_MOD_SPV_FILTER_TURNS,      /* a loop that nothing can end                               */
    OPENPETE_MOD_SPV_FILTER_LONG,       /* more than OPENPETE_MOD_SPV_FILTER_RUN_MAX instructions    */
    OPENPETE_MOD_SPV_FILTER_NESTED,     /* calls, branches and loops too deep in one another         */
    OPENPETE_MOD_SPV_FILTER_LARGE,      /* name holds too many numbers                               */
    OPENPETE_MOD_SPV_FILTER_INDEX       /* number is past the size of name                           */
};

/* An index past its array. */
typedef struct {
    int     line;       /* 0 for none */
    int32_t number;
    int     size;
} openpete_mod_spv_filter_past_t;

typedef struct {
    int     why;        /* OPENPETE_MOD_SPV_FILTER_*                                         */
    int     line;       /* the source line of the nearest OpLine before the place, 0 unknown */
    int32_t number;
    int     size;
    char    name[64];   /* the debug name, cut; "" unknown                                   */
    /* What openpete_mod_spv_filter_ok has to say of a module it finds nothing against. */
    openpete_mod_spv_filter_past_t maybe;   /* the first place met with an index past its array that a condition the run cannot follow may keep away */
    int     bare;       /* the line of a function's end that the run reached without a value, 0 for none */
} openpete_mod_spv_filter_t;

/* What a judge has to know of the text behind the module. */
typedef struct {
    const char* texel;  /* the debug name of the texel struct, whose last member the text cannot name  */
    const char* mark;   /* what the debug name of the function begins with that each loop's condition calls
                         * with the loop's number, and whose value does not change the condition     */
    uint32_t*   cost;   /* for each loop: receives 0 when it is known to end, else the instructions of one turn */
    uint32_t*   round;  /* for each loop: receives the number + 1 of the loop that needs a counter round it, 0 for none */
    int         loops;  /* their count                                                               */
} openpete_mod_spv_filter_ask_t;

/** @brief Judge a module.
 *
 * @param w The SPIR-V words, compiled with debug names and lines and not optimised.
 * @param n The word count.
 * @param ask What is asked of it.
 * @param out Receives what was found.
 * @return 1 when nothing was found against it, 0 otherwise. */
int openpete_mod_spv_filter_ok(const uint32_t* w, size_t n, const openpete_mod_spv_filter_ask_t* ask, openpete_mod_spv_filter_t* out);

/** @brief Return whether every index into an array, vector or matrix of a module is a constant inside it or an unsigned minimum with one.
 *
 * @param w The words.
 * @param n Their count.
 * @param out Receives the line of the first that is not.
 * @return 1 or 0. */
int openpete_mod_spv_filter_bounded(const uint32_t* w, size_t n, openpete_mod_spv_filter_t* out);

/** @brief Note the lines on which a function with a body is called.
 *
 * @param w The words, compiled with lines.
 * @param n Their count.
 * @param called One entry a line, from line 0; those with a call are set to 1.
 * @param lines Their count. */
void openpete_mod_spv_filter_calls(const uint32_t* w, size_t n, uint8_t* called, size_t lines);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_SPV_FILTER_H */
