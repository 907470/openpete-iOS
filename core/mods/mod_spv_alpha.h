/* mod_spv_alpha.h - whether a material's compiled module keeps the alpha of
 * the texel it is given and never drops the pixel.
 *
 * Kept means: on every path through op_material the fourth component of the
 * returned vector is the fourth component of the parameter, bit for bit,
 * reached only through copies (variables, parameters, vector construction,
 * extraction, insertion and swizzle, a select or phi whose every source is
 * it), and no function the call can reach ends the invocation, writes an
 * output variable or marks a filter run as dropped. An answer of 0 says the
 * trace did not prove that, not that the material breaks it: arithmetic that
 * gives the same number (`base.a * 1.0`), a value read back from the texture
 * and an alpha carried through a struct, a matrix, an array or a global
 * variable are all "not proven".
 *
 * The answer is about the one module it is asked of. A material's profiles are
 * separate compiles whose source may differ under #ifdef, so each is asked;
 * a combined module answers for its whole chain, since its op_material passes
 * the colour through every member.
 *
 * Depends on nothing but libc. The module is untrusted: every id, operand and
 * jump target is bounds checked, call depth and total work are capped, and
 * anything malformed or unknown answers 0. */
#ifndef OPENPETE_MOD_SPV_ALPHA_H
#define OPENPETE_MOD_SPV_ALPHA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The function a material module is asked about: glslang's name for
 * `vec4 op_material(vec4)`, exact, so an overload with other parameters is
 * not taken for it. */
#define OPENPETE_MOD_SPV_MATERIAL_FN "op_material(vf4;"

/* What decided an answer. */
enum {
    OPENPETE_MOD_ALPHA_KEPT = 0,    /* proven                                                */
    OPENPETE_MOD_ALPHA_CHANGED,     /* a returned alpha is not a copy of the parameter's     */
    OPENPETE_MOD_ALPHA_DROPS,       /* a discard, demote or terminate is reachable           */
    OPENPETE_MOD_ALPHA_WRITES,      /* writes an output variable or the filter's drop mark   */
    OPENPETE_MOD_ALPHA_NO_FN,       /* no single, called function of that name and signature */
    OPENPETE_MOD_ALPHA_OPAQUE,      /* a construct the trace does not follow                 */
    OPENPETE_MOD_ALPHA_LIMIT,       /* a cap on size, depth or work, or no memory            */
    OPENPETE_MOD_ALPHA_MALFORMED,   /* the module breaks a rule the walk relies on           */
    OPENPETE_MOD_ALPHA_REASONS
};

/** @brief Test whether a material function returns its parameter's alpha unchanged on every path and never drops the pixel.
 *
 * Both sides of every branch count, whatever its condition, so the answer
 * holds under any specialization constants.
 * @param w The SPIR-V words, starting with the magic number.
 * @param n The word count.
 * @param fn_name The function's exact debug name, OPENPETE_MOD_SPV_MATERIAL_FN for a material.
 * @param why Receives the OPENPETE_MOD_ALPHA_* reason; may be NULL.
 * @return 1 when proven, 0 otherwise. */
int openpete_mod_spv_alpha_kept(const uint32_t* w, size_t n, const char* fn_name, int* why);

/** @brief Return a reason's name, such as "kept" or "drops".
 *
 * @param why An OPENPETE_MOD_ALPHA_* reason.
 * @return The name, or "?" out of range. */
const char* openpete_mod_spv_alpha_reason(int why);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_SPV_ALPHA_H */
