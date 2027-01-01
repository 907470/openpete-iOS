/* core/renderer/nr/nr_filter_form.h - the modules the texel filters of a plan
 * need, from their build on the compile pool to the device's store.
 *
 * A mod's filter is a text that is compiled together with each fragment stage
 * it is to be drawn by (openpete_mods.h, the records of forms). A plan is
 * asked of the device once every stage of the engine it needs has its module,
 * so that the engine's surfaces change in one present; a material's module is
 * a matter of that material alone. */
#ifndef OPENPETE_NR_FILTER_FORM_H
#define OPENPETE_NR_FILTER_FORM_H

#include "nr_filter_plan.h"
#include "openpete_mods.h"

/** @brief Return whether a record of modules is built, starting its build when nobody has.
 *
 * With @p now the build runs here, or this waits for the pool task that holds
 * it; otherwise it is queued on the compile pool and no glslang runs on this
 * thread.
 * @param dev The device.
 * @param f The record, or NULL for a stage without, which is built.
 * @param table The serial of the table that draws with it: want of memory is told of that one, and a build of one no longer in force is not tried again.
 * @param now Nonzero to finish the build before returning.
 * @return 1 when built or held (OPENPETE_MOD_FORM_HELD), 0 when not yet. */
int nr_form_built(rhi_device *dev, struct openpete_mod_form *f, uint32_t table, int now);

/** @brief Let the mark against a material and a mod's filter count its presents once the driver has answered every pipeline of the two that is out (openpete_mods_form_shown).
 *
 * All profiles are looked at, whichever the caller was about: one whose
 * pipeline is still with the driver, or found no memory, holds the count back,
 * and one without a pipeline says nothing. Made and refused are both answers.
 * @param dev The device.
 * @param t The material's head.
 * @param f Its record for the filter, built.
 * @param own The filter's id. */
void nr_form_answered(rhi_device *dev, const struct openpete_mod_twin *t, struct openpete_mod_form *f, uint64_t own);

/** @brief Tell the device how a material stands with every filter of the plan asked for and the plan drawn.
 *
 * A filter that is not on the ground says nothing of the ground's pipeline,
 * which does not draw with it.
 * @param dev The device.
 * @param t The material's head, or NULL for a material without forms.
 * @param profiles Bit p for each profile that has a pipeline.
 * @param now Nonzero to finish the builds before returning.
 * @param whole Whether the profiles are all that have one and none of their pipelines is a late compile still out, so that the pair's mark can be told (nr_form_answered).
 * @return 1 when the device has what there is, 0 when a build is still out. */
int nr_twins_of(rhi_device *dev, struct openpete_mod_twin *t, unsigned profiles, int now, int whole);

/** @brief Bring the filters of a plan to the front of the list of those drawn last; the oldest beyond its end are forgotten.
 *
 * @param last The list, the latest first, NULL where it ends.
 * @param p The plan. */
void nr_forms_note(const openpete_filter_t *last[NR_FORMS_KEPT], const nr_filter_plan *p);

/** @brief Hand the device the engine's part of a plan: for each filter of a table, a module of every engine stage that draws a surface with it.
 *
 * Builds what is missing of a mod's; a built-in's are in the binary. A filter that draws the ground alone needs the
 * ground's stages as well as the scene's, which draw the ground where it is
 * walked.
 * @param dev The device.
 * @param p The plan.
 * @param mod The id of the mod its filters come from, for log lines.
 * @param dir The mod's directory.
 * @param now Nonzero to finish every build before returning.
 * @return 1 when the device holds all of it, 0 while a build is out or when one failed. */
int nr_filter_engine_part(rhi_device *dev, const nr_filter_plan *p, const char *mod, const char *dir, int now);

/** @brief Return the filter whose module a stage gets for a form of a plan: the form's, or under a plant another one of the plan.
 *
 * OPENPETE_FILTER_STAGE_PLANT names one stage of the engine by its .spv, or
 * `material` for all of the mods'. A check gives the other filter one texel
 * moved: what then changes in the picture is what that stage draws with a
 * filter, and a stage without such a pixel was not looked at. A distribution
 * build reads no plant.
 * @param p The plan.
 * @param f The form, with a filter of a mod.
 * @param stage The stage's .spv, or NULL for a material's.
 * @return The filter. */
const openpete_filter_t *nr_filter_planted(const nr_filter_plan *p, int f, const char *stage);

#endif /* OPENPETE_NR_FILTER_FORM_H */
