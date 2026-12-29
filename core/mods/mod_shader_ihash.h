/* mod_shader_ihash.h - the shader interface hash a prebuilt module must
 * match.
 *
 * A prebuilt `<path>.spv` has no source to recompile, so it loads only
 * when its `<path>.spv.ihash` sidecar holds the hash of the interface it
 * was built against. There is one interface per contract file of
 * `<sdk>/shaders`, and a module is held to its own alone. The hash covers
 * what the stock profile of a shader compiles in from the contract file:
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
 * writes with another meaning under the same declaration, and the vertex
 * attributes a mod's vertex stage reads. A change of these raises
 * OPENPETE_MOD_IFACE_REVISION, which every hash covers. A staged file a
 * shader includes itself, although no contract file reaches it, is not
 * covered. `__LINE__` is hashed as its name; no staged file may use it.
 *
 * The mod API version is not part of the hash: it counts the C functions a
 * mod may call, none of which a shader sees. */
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

/* Raised when the engine gives a declaration of the contract files another
 * meaning, or changes what a mod's vertex stage is fed, and no token of the
 * files says so: it refuses every prebuilt module made before. */
#define OPENPETE_MOD_IFACE_REVISION 1u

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

/** @brief Hash one shader interface: OPENPETE_MOD_IFACE_REVISION and the tokens the stock profile can reach from its contract file under `<sdk_dir>/shaders`.
 *
 * A file that does not read counts as absent, which no interface with that
 * file equals.
 * @param sdk_dir The staged SDK root.
 * @param iface The OPENPETE_MOD_IFACE_* value.
 * @param out_hex Receives the 64-character hex digest and a NUL; the empty string on failure.
 * @return 0, or -1 when an allocation fails. */
int openpete_mod_shader_interface_hash(const char* sdk_dir, int iface, char out_hex[65]);

/** @brief Return whether a prebuilt module whose sidecar holds a hash is right on an interface.
 *
 * It is when the hashes are equal, or when the sidecar is a released SDK's
 * whose modules the current interface still serves (k_released in
 * mod_shader_released.h).
 * @param sidecar The sidecar's hash.
 * @param now The current hash of the module's interface.
 * @return 1 when it is, else 0. */
int openpete_mod_shader_interface_serves(const char* sidecar, const char* now);

#ifdef __cplusplus
}
#endif

#endif
