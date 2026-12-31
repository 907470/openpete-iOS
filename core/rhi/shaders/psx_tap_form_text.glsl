/* psx_tap_form_text.glsl - the filter's own text in a module that draws with it
 * (psx_tap_form.glsl). Included at the end of the engine's text: behind its
 * names, and ahead of a material's.
 *
 * op_filter() and its helpers stand in openpete_filter_text.glsl. No file of this
 * name is staged: whoever compiles the module resolves it to the text of the
 * filter it is for. */
#ifndef OPENPETE_PSX_TAP_FORM_TEXT_GLSL
#define OPENPETE_PSX_TAP_FORM_TEXT_GLSL

#ifdef OP_FILTER_NUMBERS
/* The numbers that the filter reads from its mod's settings, 32 bits each, in the
 * order of the manifest. The block stands beside the image of set 0 in every
 * pipeline that draws with a filter; which filter's it is, the bind says. */
layout(std140, set = 0, binding = 1) uniform op_filter_numbers_ { uvec4 op_numbers_[2]; };
uint  op_num_u_(int i) { return op_numbers_[i >> 2][i & 3]; }
int   op_num_i_(int i) { return int(op_num_u_(i)); }
float op_num_f_(int i) { return uintBitsToFloat(op_num_u_(i)); }
bool  op_num_b_(int i) { return op_num_u_(i) != 0u; }
#endif
#include "openpete_filter_text.glsl"
#ifdef OP_FILTER_SPENT
bool op_form_spent_() { return OP_FILTER_SPENT; }
#endif

#endif /* OPENPETE_PSX_TAP_FORM_TEXT_GLSL */
