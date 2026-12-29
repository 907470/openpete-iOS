/* mod_filter_stages.c - the list of the stages a mod's texture filter is compiled into (see mod_filter_stages.h). */
#include "mod_filter_stages.h"

#include <stddef.h>
#include <string.h>

#define FORM(name) "#define " name " 1\n"
#define FILT FORM("OP_FORM_STOCK") FORM("OP_SCENE_FILT")

/* The defines of a variant are those core/rhi/CMakeLists.txt compiles it with. */
static const openpete_mod_filter_stage_t k_stages[] = {
    { "terrain.frag.spv",                  "terrain.frag",          FORM("OP_FORM_STOCK") },
    { "terrain_nofold.frag.spv",           "terrain.frag",          FORM("OP_FORM_STOCK") FORM("TERRAIN_NOFOLD") },
    { "psx_scene.frag.spv",                "psx_scene.frag",        FILT },
    { "psx_scene_cover.frag.spv",          "psx_scene.frag",        FILT FORM("OP_PORTAL_COVER") },
    { "psx_scene_key.frag.spv",            "psx_scene_key.frag",    FILT },
    { "psx_scene_key_cover.frag.spv",      "psx_scene_key.frag",    FILT FORM("OP_PORTAL_COVER") },
    { "psx_scene_key_rim.frag.spv",        "psx_scene_key.frag",    FILT FORM("OP_PORTAL_COVER") FORM("OP_PORTAL_RIM") },
    { "psx_scene_key_actor.frag.spv",      "psx_scene_key.frag",    FILT FORM("OP_ACTOR_TIE") },
    { "psx_scene_key_shell.frag.spv",      "psx_scene_key.frag",    FILT FORM("OP_ACTOR_TIE") FORM("OP_MOBY_SHELL") },
    { "psx_scene_key_actor_snap.frag.spv", "psx_scene_key.frag",    FILT FORM("OP_ACTOR_TIE") FORM("OP_MOBY_SNAP") },
    { "psx_scene_key_shell_snap.frag.spv", "psx_scene_key.frag",    FILT FORM("OP_ACTOR_TIE") FORM("OP_MOBY_SNAP") FORM("OP_MOBY_SHELL") },
    { "psx_scene_key_snapb.frag.spv",      "psx_scene_key.frag",    FILT FORM("OP_MOBY_SNAP") FORM("OP_PORTAL_COVER") },
    { "shadow_decal_tex.frag.spv",         "shadow_decal_tex.frag", FILT },
};

const openpete_mod_filter_stage_t* openpete_mod_filter_stage(int i) {
    return i >= 0 && (size_t)i < sizeof k_stages / sizeof k_stages[0] ? &k_stages[i] : NULL;
}

const openpete_mod_filter_stage_t* openpete_mod_filter_stage_find(const char* stock) {
    for (size_t i = 0; stock && i < sizeof k_stages / sizeof k_stages[0]; i++)
        if (strcmp(k_stages[i].stock, stock) == 0) return &k_stages[i];
    return NULL;
}
