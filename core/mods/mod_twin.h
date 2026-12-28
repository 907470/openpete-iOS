/* mod_twin.h - the filtered twins of a material's fragment modules.
 *
 * A material module (openpete_psx_material.glsl, openpete_psx_decal.glsl)
 * compiled without OP_SCENE_FILT holds no part of the texture filter. While
 * a filter covers model faces its pipelines draw with a twin: the
 * same source compiled with that define, whose bounds arrive from the engine's
 * filtered vertex stage. Terrain has none, its one module holds the filter
 * behind a specialization constant.
 *
 * One record serves one shader, or one combined module set. The first compose
 * that needs it claims it (openpete_mods_twin_claim) and runs or queues its
 * build (openpete_mods_twin_build), so no twin is compiled while the filter is
 * off. A profile whose twin fails to compile draws unfiltered.
 *
 * mod_shader.c owns the records and supplies the builds; the renderer reads
 * them through openpete_mods.h. */
#ifndef OPENPETE_MOD_TWIN_H
#define OPENPETE_MOD_TWIN_H

#include "mod_spv_cdata.h"
#include "openpete_mods.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* The filter's define, appended to a profile's preamble. */
#define OPENPETE_MOD_TWIN_PREAMBLE "#define OP_SCENE_FILT 1\n"

typedef struct openpete_mod_twin openpete_mod_twin;

/* Compiles every profile of a record that has a plain module and hands each to mod_twin_take. */
typedef void (*mod_twin_build_fn)(openpete_mod_twin* t);

struct openpete_mod_twin {
    atomic_int        state;    /* OPENPETE_MOD_TWIN_* */
    atomic_int        refs;     /* the owner's, and the build's while claimed */
    mod_twin_build_fn build;
    const char*       owner;    /* mod id for log lines; process lifetime */
    void*             in;       /* the build's input */
    int               in_owned; /* freed with the record */
    unsigned          has;      /* bit p: profile p has a plain module */
    uint64_t          serial;   /* from 1, never used twice (openpete_mods_twin_stage) */
    uint64_t          table_hash[OPENPETE_MOD_TWIN_PROFILES]; /* the plain modules' moved tables */
    size_t            table_len[OPENPETE_MOD_TWIN_PROFILES];
    uint32_t*         spv[OPENPETE_MOD_TWIN_PROFILES];        /* the twins; NULL for none */
    size_t            words[OPENPETE_MOD_TWIN_PROFILES];
    unsigned          alpha_kept; /* bit p: profile p's twin is proven to keep the alpha (mod_spv_alpha.h) */
};

/** @brief Create a twin record with one reference.
 *
 * @param build Its build.
 * @param owner Mod id for log lines, valid for the process.
 * @param in The build's input.
 * @param in_owned Nonzero to free @p in with the record.
 * @return The record, or NULL on allocation failure (@p in is then the caller's). */
openpete_mod_twin* mod_twin_new(mod_twin_build_fn build, const char* owner, void* in, int in_owned);

/** @brief Record that a profile has a plain module, and the constant tables that module reads.
 *
 * @param t The record.
 * @param profile OPENPETE_MOD_TWIN_STOCK, _PORTAL or _ACTOR.
 * @param tables The plain module's moved tables. */
void mod_twin_plain(openpete_mod_twin* t, int profile, const openpete_mod_spv_cdata_t* tables);

/** @brief Take a compiled twin: move its constant tables and keep it when they equal the plain module's, which the draw binds.
 *
 * @param t The record, claimed.
 * @param profile The profile.
 * @param spv The words, malloc'd; taken.
 * @param n Their count, 0 for a failed compile.
 * @param what The module's name for the log line. */
void mod_twin_take(openpete_mod_twin* t, int profile, uint32_t* spv, size_t n, const char* what);

/** @brief Drop a reference; the last frees the record, its twins and an owned input.
 *
 * @param t The record, or NULL. */
void mod_twin_release(openpete_mod_twin* t);

#endif /* OPENPETE_MOD_TWIN_H */
