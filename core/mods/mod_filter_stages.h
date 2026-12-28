/* mod_filter_stages.h - the engine's fragment stages that draw filtered faces no
 * material stands on, and the source each is compiled from at run time when the
 * filter is a mod's.
 *
 * A pipeline names its fragment stage by a .spv compiled with the engine. The
 * same stage with a mod's filter in it (core/rhi/shaders/psx_tap_form.glsl) has
 * the stage's descriptor sets, inputs and constants, so it takes that .spv's
 * place in the pipeline. Its sources stand in the mod SDK's shader directory,
 * which every package carries, since mods' shaders compile against it. */
#ifndef OPENPETE_MOD_FILTER_STAGES_H
#define OPENPETE_MOD_FILTER_STAGES_H

#ifdef __cplusplus
extern "C" {
#endif

/* One stage. */
typedef struct {
    const char* stock;     /* the stage's .spv, as a pipeline description names it       */
    const char* source;    /* its source, a file of <sdk>/shaders                        */
    const char* defines;   /* what the source is compiled with besides the filter's own  */
} openpete_mod_filter_stage_t;

/** @brief Return a stage by its place in the list.
 *
 * @param i The place, from 0.
 * @return The stage, or NULL past the last. */
const openpete_mod_filter_stage_t* openpete_mod_filter_stage(int i);

/** @brief Return the stage a pipeline's fragment .spv is.
 *
 * @param stock The .spv's name; NULL is none.
 * @return The stage, or NULL for one that draws no filtered face. */
const openpete_mod_filter_stage_t* openpete_mod_filter_stage_find(const char* stock);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_STAGES_H */
