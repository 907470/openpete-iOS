/* mod_twin.h - the modules a fragment stage draws with while a texture filter is on.
 *
 * A material module (openpete_psx_material.glsl, openpete_psx_decal.glsl)
 * compiled without OP_SCENE_FILT holds no part of a texture filter. While a
 * filter covers a face, its pipeline draws with a form of the module: the same
 * source compiled with the filter in it. A stage of the engine has forms of
 * the same kind for the filters of mods; for the engine's own bilinear it has
 * modules built with the game.
 *
 * A head stands for the plain modules of one shader, of one combined module
 * set or of one stage of the engine, and holds what every form of them needs:
 * the constant tables the draw binds, whether the material hands its texel's
 * alpha back, and its size. A record stands for the forms of a head under one
 * filter, one for each profile. The first compose that needs a record claims
 * it and runs or queues its build, so nothing is compiled for a filter that is
 * off. A profile whose form fails draws plain, and the record says whose
 * failure it is: a stage of the engine with a filter in it speaks of the
 * filter, a material with one of the two together. The one place that writes
 * it down reads the kind of the head.
 *
 * mod_shader.c owns the heads and supplies the builds, mod_form.c puts filter
 * and source together; the renderer reads the records through
 * openpete_mods.h. */
#ifndef OPENPETE_MOD_TWIN_H
#define OPENPETE_MOD_TWIN_H

#include "mod_spv_cdata.h"
#include "openpete_mods.h"
#include "openpete_texture_filter.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/* What a walked profile's preamble has while a filter covers model faces. */
#define OPENPETE_MOD_TWIN_PREAMBLE "#define OP_SCENE_FILT 1\n"

/* Room for a mod's directory. */
#define OPENPETE_MOD_FORM_DIR_MAX 1024

typedef struct openpete_mod_twin openpete_mod_twin;
typedef struct openpete_mod_form openpete_mod_form;

/* Compiles every profile of a claimed record that has a plain module and hands each to mod_form_take or mod_form_fail. */
typedef void (*mod_twin_build_fn)(openpete_mod_form* f);

struct openpete_mod_form {
    openpete_mod_form* next;     /* of the head; set before the record is in the list */
    openpete_mod_twin* head;
    const openpete_filter_t* filter;   /* NULL for the engine's bilinear */
    char      mod[64];           /* the filter's mod, for log lines */
    char      dir[OPENPETE_MOD_FORM_DIR_MAX];   /* its directory, where a stage of the engine has its cache */
    atomic_int state;            /* OPENPETE_MOD_FORM_* */
    uint32_t* spv[OPENPETE_MOD_TWIN_PROFILES];     /* NULL for none */
    size_t    words[OPENPETE_MOD_TWIN_PROFILES];
    uint8_t   outcome[OPENPETE_MOD_TWIN_PROFILES]; /* OPENPETE_FORM_* */
    unsigned  alpha_kept;        /* bit p: profile p's form is proven to keep the alpha (mod_spv_alpha.h) */
    char      pair[65];          /* of a material's forms of a mod's filter: the hash of the modules, "" for none (mod_filter_mark.h) */
    int       refused;           /* display owner: the driver refused a profile, and that is in the log; the modules are kept for the run (mod_twin_trim) */
};

/* The plain module of one profile. */
typedef struct {
    openpete_mod_spv_cdata_t tables;   /* its moved tables, which the draw binds under every form */
    int     kept;                      /* proven to keep the alpha: a form of it most likely does */
    int32_t size;                      /* instructions of op_material with its calls written in; -1 for more than can be counted */
} mod_twin_plain_t;

struct openpete_mod_twin {
    atomic_int        refs;     /* the owner's, and one for each build under way */
    mod_twin_build_fn build;
    const char*       owner;    /* mod id for log lines; process lifetime */
    const char*       named;    /* the mod the menus name: the owner, or a combined module's first member's; process lifetime */
    void*             in;       /* the build's input */
    int               in_owned; /* freed with the head */
    int               engine;   /* a stage of the engine and no material */
    unsigned          has;      /* bit p: profile p has a plain module */
    uint64_t          serial;   /* from 1, never used twice (openpete_mods_twin_stage) */
    mod_twin_plain_t  plain[OPENPETE_MOD_TWIN_PROFILES];
    _Atomic(openpete_mod_form*) forms;
};

/** @brief Create a head with one reference and no records.
 *
 * @param build The build of its records.
 * @param owner Mod id for log lines, valid for the process.
 * @param in The builds' input.
 * @param in_owned Nonzero to free @p in with the head.
 * @return The head, or NULL on allocation failure (@p in is then the caller's). */
openpete_mod_twin* mod_twin_new(mod_twin_build_fn build, const char* owner, void* in, int in_owned);

/** @brief Give a head a profile's plain module: what its forms have to agree with it on.
 *
 * Without memory for the tables the profile counts as one without a module:
 * it draws plain under every filter.
 * @param t The head, not yet reachable from another thread.
 * @param profile OPENPETE_MOD_TWIN_*.
 * @param spv The module, its tables moved; not kept.
 * @param n Its word count.
 * @param tables The moved tables; copied.
 * @param kept Whether it is proven to keep the alpha. */
void mod_twin_plain(openpete_mod_twin* t, int profile, const uint32_t* spv, size_t n,
                    const openpete_mod_spv_cdata_t* tables, int kept);

/** @brief Give a record a profile's module.
 *
 * @param f The record, claimed.
 * @param profile The profile.
 * @param spv The words, malloc'd; taken.
 * @param n Their count.
 * @param kept Whether it is proven to keep the alpha. */
void mod_form_take(openpete_mod_form* f, int profile, uint32_t* spv, size_t n, int kept);

/** @brief Record that a profile has no module, of the filter or of the pair as its head says, or for want of memory.
 *
 * @param f The record, claimed.
 * @param profile The profile.
 * @param memory Nonzero when memory was all that failed. */
void mod_form_fail(openpete_mod_form* f, int profile, int memory);

/** @brief Free the modules of a head's records whose filter is not in use, so that a later claim reads them from the cache again; a refusal stays.
 *
 * @param t The head, or NULL.
 * @param use The filters in use.
 * @param n Their count. */
void mod_twin_trim(openpete_mod_twin* t, const openpete_filter_t* const* use, int n);

/** @brief Drop a reference; the last frees the head, its records and an owned input, and begins the count of the marks that are still waiting for the driver (openpete_mods_form_shown).
 *
 * @param t The head, or NULL. */
void mod_twin_release(openpete_mod_twin* t);

#endif /* OPENPETE_MOD_TWIN_H */
