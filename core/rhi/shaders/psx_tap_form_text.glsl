/* psx_tap_form_text.glsl - the filter's own text in a module that draws with it
 * (psx_tap_form.glsl). Included at the end of the engine's text: behind its
 * names, and ahead of a material's.
 *
 * op_filter() and its helpers stand in openpete_filter_text.glsl. No file of this
 * name is staged: whoever compiles the module resolves it to the text of the
 * filter it is for. */
#ifndef OPENPETE_PSX_TAP_FORM_TEXT_GLSL
#define OPENPETE_PSX_TAP_FORM_TEXT_GLSL

#include "openpete_filter_text.glsl"
#ifdef OP_FILTER_SPENT
bool op_form_spent_() { return OP_FILTER_SPENT; }
#endif

#endif /* OPENPETE_PSX_TAP_FORM_TEXT_GLSL */
