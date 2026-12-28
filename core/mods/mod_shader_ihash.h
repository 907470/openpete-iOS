/* mod_shader_ihash.h - the shader interface hash a prebuilt module must
 * match.
 *
 * A prebuilt `<path>.spv` has no source to recompile, so it loads only
 * when its `<path>.spv.ihash` sidecar holds the hash of the interface it
 * was built against. There is one interface per contract file of
 * `<sdk>/shaders`, and a module is held to its own alone. The hash covers
 * the mod API version and what the stock profile of a shader compiles in
 * from the contract file:
 *
 *   - the file and every file reached from it through `#include`, each by
 *     name and content;
 *   - without the groups of an `#ifdef` or `#ifndef` that needs a define
 *     only the engine sets (the terrain, portal and actor profiles, the
 *     texture filter's twin): a prebuilt is the stock profile alone. Every
 *     other conditional counts with all its groups, since a mod's own
 *     defines decide it;
 *   - for the material and the decal, the declaration of the engine's block
 *     (op_engine_ubo) in the post-process contract. The engine binds it to
 *     them too, and a material that reads the time from it declares it
 *     itself, since it cannot include that contract.
 *
 * The content is hashed as tokens. A comment, blank space, a line break, a
 * line ending and a line continuation leave the hash as it was, except
 * where GLSL reads them: the end of a directive, and the blank that tells
 * `#define F (x)` from `#define F(x)`. Any other edit changes it: a token,
 * a macro's name or body, a condition, the order of two declarations or of
 * two includes.
 *
 * What the text does not say, the hash does not see: a value the engine
 * writes with another meaning under the same declaration, the vertex
 * attributes a mod's vertex stage reads, and a staged file a shader
 * includes itself although no contract file reaches it. `__LINE__` is
 * hashed as its name; no staged file may use it. */
#ifndef OPENPETE_MOD_SHADER_IHASH_H
#define OPENPETE_MOD_SHADER_IHASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The interfaces, each named by the contract file a shader includes. */
enum {
    OPENPETE_MOD_IFACE_POSTFX,     /* openpete_shader_api.glsl   */
    OPENPETE_MOD_IFACE_MATERIAL,   /* openpete_psx_material.glsl */
    OPENPETE_MOD_IFACE_DECAL,      /* openpete_psx_decal.glsl    */
    OPENPETE_MOD_IFACE_N
};

/** @brief Return the interface a prebuilt module was compiled against.
 *
 * The decal contract is known by its push block's name, as at the
 * module's registration. A vertex stage draws a material's geometry, and
 * both material contracts declare push constants, which a post-process
 * pass has none of.
 * @param stage OPENPETE_MOD_GLSL_STAGE_VERT or OPENPETE_MOD_GLSL_STAGE_FRAG.
 * @param words The SPIR-V words.
 * @param n The word count.
 * @return The OPENPETE_MOD_IFACE_* value. */
int openpete_mod_shader_interface_of(int stage, const uint32_t* words, size_t n);

/** @brief Hash one shader interface: the mod API version and the tokens the stock profile can reach from its contract file under `<sdk_dir>/shaders`.
 *
 * A file that does not read counts as absent, which no interface with that
 * file equals.
 * @param sdk_dir The staged SDK root.
 * @param iface The OPENPETE_MOD_IFACE_* value.
 * @param api_ver The mod API version.
 * @param out_hex Receives the 64-character hex digest and a NUL; the empty string on failure.
 * @return 0, or -1 when an allocation fails. */
int openpete_mod_shader_interface_hash(const char* sdk_dir, int iface, unsigned api_ver, char out_hex[65]);

#ifdef __cplusplus
}
#endif

#endif
