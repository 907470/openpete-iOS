/* mod_filter_result.h - what the check of a texture filter's file came to
 * (mod_filter_source.h), kept on the disk for the next start.
 *
 * A result is one file in the mod's `.build/shaders`, beside the compiled
 * shaders, whose names, folder and way of writing it shares. It has no `.hash`
 * stamp: a stamp names what a compile read and says nothing of what it wrote,
 * and a failed compile leaves none, while a refusal is a result here. The file
 * holds instead
 *
 *     <key>                        openpete_mod_filter_result_key
 *     <SHA-256 of what follows>
 *     <line> <length of the text, -1 for a refusal> <the numbers of openpete_mod_filter_notes_t>
 *     <the text and `spent`, or the refusal>
 *
 * so one that was cut short, changed or made under another key is no result,
 * and the file is checked again. The two hashes find damage, not intent: a mod
 * can bring a `.build` folder of its own, as it can bring code. */
#ifndef OPENPETE_MOD_FILTER_RESULT_H
#define OPENPETE_MOD_FILTER_RESULT_H

#include "mod_filter.h"
#include "mod_filter_source.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The most results of one mod that are looked through for old ones. */
#define OPENPETE_MOD_FILTER_RESULTS_MAX 256

/** @brief Return the checker that this build has: a hash of its sources, of the header that a filter is compiled against and of glslang, made by the build (tools/gen_filter_checker.py).
 *
 * @return 64 hex digits, a constant string. */
const char* openpete_mod_filter_checker(void);

/** @brief Hash all that a result depends on: the checker, the file's bytes and the keys of the block that the check reads.
 *
 * @param src The file.
 * @param len Its bytes.
 * @param row The block.
 * @param out Receives the hash in hex. */
void openpete_mod_filter_result_key(const char* src, size_t len, const openpete_mod_filter_t* row, char out[65]);

/** @brief Read a result.
 *
 * @param mod_dir The mod's folder.
 * @param row The block.
 * @param key The key the result has to have.
 * @param out Receives it as openpete_mod_filter_source_check does; `spent` lies in the allocation of `text`.
 * @return 1, or 0 with nothing written when there is none, or none that can be used. */
int openpete_mod_filter_result_read(const char* mod_dir, const openpete_mod_filter_t* row, const char* key,
                                    openpete_mod_filter_source_t* out);

/** @brief Keep a result in place of the one before it; one that cannot be written is checked again at the next start.
 *
 * @param mod_dir The mod's folder.
 * @param row The block.
 * @param key Its key.
 * @param r The result. */
void openpete_mod_filter_result_write(const char* mod_dir, const openpete_mod_filter_t* row, const char* key,
                                      const openpete_mod_filter_source_t* r);

/** @brief Remove the results in a mod's folder that no block of its manifest asks for.
 *
 * @param mod_dir The mod's folder.
 * @param f The manifest's filters. */
void openpete_mod_filter_result_sweep(const char* mod_dir, const openpete_mod_filters_t* f);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_RESULT_H */
