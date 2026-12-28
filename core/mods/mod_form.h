/* mod_form.h - one module of a texture filter and a fragment stage.
 *
 * Material and filter stand in one source: the material's own text, or a
 * combined module's, whose contract header takes the filter's text in at its
 * end (psx_tap_form.glsl). Header, filter and switches come as defines ahead
 * of the source and as a text an include finds by name, so the source is the
 * same under every filter.
 *
 * A material that hands its texel's alpha back is asked for its colour at the
 * filter's picks alone, else for every texel too. That the plain module does so
 * is a hint: the module that is bound is proven itself, and the general form,
 * which is right for any material, is taken when the proof fails.
 *
 * mod_shader.c gives the sources and the compile cache. */
#ifndef OPENPETE_MOD_FORM_H
#define OPENPETE_MOD_FORM_H

#include "mod_glsl.h"
#include "mod_twin.h"

/* What tells a source that a mod's filter is compiled into it. */
#define OPENPETE_MOD_FORM_PREAMBLE "#define OP_FILTER_FORM 1\n"

/* The name under which the shaders include a filter's text. */
#define OPENPETE_MOD_FORM_TEXT "openpete_filter_text.glsl"

/* How a compile ended. */
enum { MOD_FORM_FAILED, MOD_FORM_NO_MEMORY, MOD_FORM_MALFORMED, MOD_FORM_CACHED, MOD_FORM_COMPILED };

/* One module to make. */
typedef struct {
    openpete_mod_form* form;   /* the record, claimed */
    int profile;
    /* The source with the preamble its plain module has, or NULL. */
    const openpete_mod_glsl_input_t* in;
    /* Compiles an input through the cache under a name of the source's own and
     * the given ending, "" for none; returns MOD_FORM_* and the malloc'd words. */
    int (*compile)(void* ud, const openpete_mod_glsl_input_t* in, const char* ending, uint32_t** words, size_t* n);
    /* Deletes what the cache holds under that name and an ending the source no longer asks for; NULL for a shared name. */
    void (*forget)(void* ud, const char* ending);
    void* ud;
    const char* what;          /* the source's name, for log lines */
    const char* log;           /* where a failed compile's messages lie */
} mod_form_job_t;

/** @brief Make one profile's module and hand it, or the failure, to the record.
 *
 * Under the engine's filter it is the profile with OP_SCENE_FILT; under a
 * mod's the form for a material that keeps the alpha or the general one, and
 * for a stage of the engine the form without a material. The constant tables
 * of the plain module are moved to the places the draw binds them at.
 * @param j The job. */
void mod_form_make(const mod_form_job_t* j);

/** @brief Return whether a material is so heavy that the passes over texels and picks stay loops, for a driver's compiler takes minutes over copies.
 *
 * @param f The filter.
 * @param kept Whether the material is asked at the picks alone.
 * @param size The instructions of op_material with its calls written in; -1 for more than can be counted.
 * @return 1 for loops. */
int mod_form_loops(const openpete_filter_t* f, int kept, int32_t size);

/** @brief Write the defines a filter's module is compiled with, after the profile's own.
 *
 * @param f The filter.
 * @param stock Whether no material stands on the face.
 * @param kept Whether the material is asked at the picks alone.
 * @param loops Whether the passes stay loops.
 * @param out Receives the lines.
 * @param cap Its size.
 * @return Their length, as snprintf returns it. */
int mod_form_defines(const openpete_filter_t* f, int stock, int kept, int loops, char* out, size_t cap);

#endif /* OPENPETE_MOD_FORM_H */
