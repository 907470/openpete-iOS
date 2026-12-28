/* rhi_pipe_forms.h - which built object each form of a pipeline names.
 *
 * A pipeline draws in one of RHI_PIPE_FORMS forms, one for each texel filter
 * in use (rhi_tex_forms). Forms with one create info share an object. The
 * assignment here holds the rule that no form is ever without one: a form
 * whose own object is missing keeps the object it named before, and a form
 * nobody uses names that of a form in use. Pure; no Vulkan. */
#ifndef OPENPETE_RHI_PIPE_FORMS_H
#define OPENPETE_RHI_PIPE_FORMS_H

#include <stdint.h>

#include "rhi.h"

/** @brief Assign every form an object from those on hand.
 *
 * A form in use takes the first object of its wanted key. Without one it
 * keeps @p old's, and without that it takes the object of the lowest form in
 * use that has its own, else the first on hand. A form not in use takes form
 * 0's object while form 0 is in use, else the lowest used form's.
 * @param have The create-info keys of the objects on hand.
 * @param n Their count, at least 1.
 * @param used Bit f: form f is in use; at least one bit set.
 * @param want The key of each form in use.
 * @param old The object each form named before, an index into @p have, -1 for none; or NULL.
 * @param at Receives an index into @p have for every form.
 * @return Bit f for each form in use whose wanted object is not on hand. */
unsigned rhi_pipe_forms_assign(const uint64_t *have, int n, unsigned used, const uint64_t want[RHI_PIPE_FORMS],
                               const int old[RHI_PIPE_FORMS], int at[RHI_PIPE_FORMS]);

/** @brief Return the forms that need a build: in use, their key held by no object on hand and by no lower form in use.
 * @param have The create-info keys of the objects on hand.
 * @param n Their count.
 * @param used Bit f: form f is in use.
 * @param want The key of each form in use.
 * @return Bit f for each form to build. */
unsigned rhi_pipe_forms_missing(const uint64_t *have, int n, unsigned used, const uint64_t want[RHI_PIPE_FORMS]);

#endif /* OPENPETE_RHI_PIPE_FORMS_H */
