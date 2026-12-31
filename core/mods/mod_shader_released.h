/* mod_shader_released.h - the prebuilt-shader hashes of released SDKs.
 *
 * A module's sidecar holds the hash its interface had in the SDK it was
 * built with. Its row names the hash the interface has now, for as long as
 * the module still draws on it what it drew on its own.
 *
 * An edit of a contract file changes the hash, and mod_shader_ihash_test then
 * asks for a decision on every row of that interface:
 *   - the declarations a pipeline is built from (bindings, blocks, push
 *     constants, inputs, outputs, constants) no longer hold what that release
 *     declared: the row gets "" and refuses its modules. The test takes no
 *     hash in its place;
 *   - they do, and only text of functions changed, which a module carries
 *     itself: the row gets the new hash. "" when the engine now means
 *     something else by a declaration, so that old modules draw wrong.
 *
 * What a module carries itself stays as its release had it, faults included:
 * a terrain material built with v0.5.0 or v0.5.1 wraps a palette row of the
 * auxiliary VRAM bank into the first bank, as it did in that release, and is
 * cured by a rebuild. So is a material's pick of the texel past the border in the
 * last pixels of a tile seen from very close (psx_texel.glsl OP_TEXEL_FLAT).
 * So is a material's base on two kinds of see-through face, which it holds
 * opaque: an untextured (B+F)/2 face, and one that shows a texture-pack image
 * (op_flat_alpha_ and op_pack_shade in openpete_psx_material.glsl).
 *
 * tools/shader_release.py adds a release's rows and its record in
 * core/mods/sdk/shader_releases/. */
#ifndef OPENPETE_MOD_SHADER_RELEASED_H
#define OPENPETE_MOD_SHADER_RELEASED_H

#include "mod_shader_ihash.h"

static const struct {
    const char* release;
    int         iface;     /* OPENPETE_MOD_IFACE_*                         */
    const char* sidecar;   /* the hash that release gave the interface     */
    const char* now;       /* the interface's hash today, or "" to refuse */
} k_released[] = {
    /* v0.5.0 and v0.5.1 staged the same files and had one hash for every
     * shader, over the mod API version and all bytes of all of them. */
    { "v0.5.1", OPENPETE_MOD_IFACE_POSTFX,
      "e5293f9f49309cee2697a428a475c2b70ad981ba78c2c863d0322aa42b2d5cb7",
      "f3a06b35afbd16a8b4f28fb2f74ea547e5dd0f6067181e705cee6bdf7801642c" },
    { "v0.5.1", OPENPETE_MOD_IFACE_MATERIAL,
      "e5293f9f49309cee2697a428a475c2b70ad981ba78c2c863d0322aa42b2d5cb7",
      "58639d439a87426200d804d4227333e95d348b6e8dceff008c19a91a15c09068" },
    { "v0.5.1", OPENPETE_MOD_IFACE_DECAL,
      "e5293f9f49309cee2697a428a475c2b70ad981ba78c2c863d0322aa42b2d5cb7",
      "2015115b6e846fa84829d73d8a948ad9f7c11b00c9b524d41a72c5afcec901f8" },
};

#endif
