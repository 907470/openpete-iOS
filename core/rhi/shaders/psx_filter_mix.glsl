/* psx_filter_mix.glsl - a mod's texture filter in the engine's own bilinear.
 *
 * A filter that sees no texel says two things only: which of the four texels
 * round the pixel it takes and how much of each. The engine's own functions
 * (ter_one_shade, op_sf_shade) then do all the rest as they do it for bilinear:
 * they read the texels, decide on class, coverage and the texels that count, and
 * lay fog and light over the sum. Between the two they ask op_form_mix_ for the
 * weights of that sum. So such a filter costs the pixel its own arithmetic and
 * the test of its weights over the engine's bilinear, and nothing else.
 *
 * OP_FORM_IN_PLACE_ is 1 in a stage of the engine compiled for such a filter. It
 * is 0 without a mod's filter; for one that sees the texels or sums them as light,
 * whose colours need another order of the steps; and in a module of a material's
 * header, with a material, which runs on every texel, or without one. Those are
 * drawn by psx_tap_form.glsl. */
#ifndef OPENPETE_PSX_FILTER_MIX_GLSL
#define OPENPETE_PSX_FILTER_MIX_GLSL

#define OP_SEES_NOTHING 0
#define OP_SEES_TEXELS 1

#if defined(OP_FILTER_FORM) && !defined(OP_FILTER_LIGHT)
#define OP_FILTER_LIGHT 0
#endif
#if defined(OP_FILTER_FORM) && defined(OP_FORM_STOCK) && !defined(OPENPETE_PSX_MATERIAL_GLSL) && !defined(OPENPETE_PSX_DECAL_GLSL)
#if OP_FORM_STOCK && OP_FILTER_SEES == OP_SEES_NOTHING && !OP_FILTER_LIGHT
#define OP_FORM_IN_PLACE_ 1
#endif
#endif
#ifndef OP_FORM_IN_PLACE_
#define OP_FORM_IN_PLACE_ 0
#endif

#if OP_FORM_IN_PLACE_
/* The filter's weights for the taps in the order (0,0), (1,0), (0,1), (1,1), with
 * a sum to divide by: w the bilinear ones, 0 for a tap that does not count, one of
 * them above 0; on 1 for each tap that counts, also where its bilinear weight is
 * 0; f the pixel's place between the four. */
vec4 op_form_mix_(vec4 w, vec4 on, vec2 f);
#endif

#endif /* OPENPETE_PSX_FILTER_MIX_GLSL */
