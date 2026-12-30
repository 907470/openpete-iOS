/* psx_tap_form.glsl - a face drawn with the texture filter of a mod.
 *
 * The filter is one function, op_filter(): it is told where the pixel lies among
 * the texels round it, and returns places among those texels with a weight for
 * each. op_material() runs on the texels at these places and the results are
 * summed by the weights. A face no material stands on takes its stock colours
 * in place of the runs (OP_FORM_STOCK). The filter returns no colour, so one
 * filter serves every material.
 *
 * Included where OP_FILTER_FORM is defined, after their inputs, by both engine
 * halves of openpete_psx_material.glsl, by openpete_psx_decal.glsl and by the
 * engine's own stages (psx_tap_form_stage.glsl, terrain.frag); a module without it holds nothing of
 * this file. The engine defines, ahead of that:
 *
 *   OP_FILTER_FORM       1
 *   OP_FILTER_FOOTPRINT  which texels the filter gets and may name:
 *                        OP_FOOT_2X2, OP_FOOT_4X4 or OP_FOOT_5X5, the last one
 *                        without its corners
 *   OP_FILTER_SEES       OP_SEES_TEXELS: op_filter() gets the texels (t) and may
 *                        decide on them. OP_SEES_NOTHING: it has no t, and its
 *                        weights go to the four texels round the pixel (2x2
 *                        alone); one that is not on is left out of the mean
 *   OP_PICKS             how many places op_filter() returns, 1 to 16
 *   OP_FILTER_LIGHT      1: the colours are summed as light. 0 when undefined
 *   OP_FILTER_TURNED     1: t is handed over turned by quarter turns, so that
 *                        the texel corner nearest to the pixel lies between
 *                        texels (0, 0) and (1, 1); f and px with it (5x5 alone).
 *                        0 when undefined
 *   OP_FILTER_HOLD       a number above 0, at most 1: how far the result is
 *                        moved into the range of the four texels round the
 *                        pixel, as far as op_filter() names them. Undefined for
 *                        none
 *   OP_FILTER_SPENT      an expression over the filter's own names, true where
 *                        the last call of op_filter() was cut short: what it
 *                        returned then counts as weights without a sum.
 *                        Undefined for a filter that cannot be
 *   OP_FORM_STOCK, OP_FORM_ALPHA_KEPT, OP_FORM_LOOPS
 *                        below
 *
 * Weights without a sum: |sum of w| at most 1e-4 of the sum of |w|, that sum at
 * most 1e-30, or a weight that is no number or passes 1e9. The pixel is then
 * drawn with the texel it lies in.
 *
 * The including half supplies the functions declared below. Not a mod-facing
 * interface but for OpTexel, op_at(), op_key_rgb() and the form of
 * op_filter(). */
#ifndef OPENPETE_PSX_TAP_FORM_GLSL
#define OPENPETE_PSX_TAP_FORM_GLSL
#extension GL_EXT_control_flow_attributes : require

#define OP_FOOT_2X2 0
#define OP_FOOT_4X4 1
#define OP_FOOT_5X5 2
#include "psx_filter_mix.glsl"

#if !defined(OP_FILTER_FOOTPRINT) || !defined(OP_FILTER_SEES) || !defined(OP_PICKS)
#error "a filter's module needs OP_FILTER_FOOTPRINT, OP_FILTER_SEES and OP_PICKS"
#endif
#if OP_FILTER_FOOTPRINT < OP_FOOT_2X2 || OP_FILTER_FOOTPRINT > OP_FOOT_5X5
#error "OP_FILTER_FOOTPRINT is none of OP_FOOT_*"
#endif
#if OP_FILTER_SEES != OP_SEES_NOTHING && OP_FILTER_SEES != OP_SEES_TEXELS
#error "OP_FILTER_SEES is none of OP_SEES_*"
#endif
#if OP_FILTER_SEES == OP_SEES_NOTHING && OP_FILTER_FOOTPRINT != OP_FOOT_2X2
#error "a filter that sees nothing has the footprint 2x2"
#endif
#if OP_PICKS < 1 || OP_PICKS > 16
#error "OP_PICKS is 1 to 16"
#endif
#ifndef OP_FILTER_TURNED
#define OP_FILTER_TURNED 0
#endif
#if OP_FILTER_TURNED && (OP_FILTER_FOOTPRINT != OP_FOOT_5X5 || OP_FILTER_SEES == OP_SEES_NOTHING)
#error "OP_FILTER_TURNED goes with the footprint 5x5 alone"
#endif
#if OP_FILTER_LIGHT
#define OP_FORM_POWER_ 2.2
#else
#define OP_FORM_POWER_ 1.0
#endif
#ifdef OP_FILTER_HOLD
#if OP_FILTER_SEES == OP_SEES_NOTHING
#error "OP_FILTER_HOLD goes with a filter that sees the texels"
#endif
#define OP_FORM_HOLD_ 1
const float op_hold_ = float(OP_FILTER_HOLD);
#else
#define OP_FORM_HOLD_ 0
const float op_hold_ = 0.0;
#endif
/* The passes over the texels and the picks. 0: written out, a copy of the
 * material for each texel and each pick, which spares the counters and the words
 * read at a place a counter gives. 1: loops, each holding one copy, for a
 * material so heavy that its copies would take a driver's compiler minutes. The
 * picture is the same.
 * OP_FORM_LOOP_ opens such a pass: n its rounds, which the loop reads; most the
 * most they can be, a number, and more the condition of round i, which the
 * written-out pass reads. */
#ifndef OP_FORM_LOOPS
#define OP_FORM_LOOPS 0
#endif
#if OP_FORM_LOOPS
#define OP_FORM_LOOP_(i, n, most, more) [[dont_unroll]] for (int i = 0; i < n; i++)
#else
#define OP_FORM_LOOP_(i, n, most, more) [[unroll]] for (int i = 0; i < most; i++) if (more)
#endif
/* 1: the texture says which texels are on, op_material() runs on the picks
 * alone, and the filter is asked once. Only for a material that hands back the
 * alpha of its base for every texel and never discards: of any other one the
 * holes are drawn, and what it paints over a hole is not. */
#ifndef OP_FORM_ALPHA_KEPT
#define OP_FORM_ALPHA_KEPT 0
#endif
/* 1: a face no material stands on, which every stage of the engine draws. The
 * texture says which texels are on, the sum takes the stock colours, and its
 * result is bounded once. No run of op_material(), which the module then need not
 * define. */
#ifndef OP_FORM_STOCK
#define OP_FORM_STOCK 0
#endif
/* In the stock form fog and light are laid over the filtered texel, once, as the
 * engine's own filtered stages do. Both are the same for all texels of a pixel,
 * so a sum of the colours as they are gives the same picture either way; a sum
 * as light does not, and takes texels that have both. */
#define OP_FORM_LATE_ (OP_FORM_STOCK && !OP_FILTER_LIGHT)
/* Whether the pixel is drawn from the texture's words (op_form_runs_) and not
 * from the taps of the bilinear filter (op_form_plain_): every form but that of
 * a filter without t under a material. */
#define OP_FORM_WORDS_ (OP_FILTER_SEES != OP_SEES_NOTHING || OP_FORM_STOCK)

/* The place of texel (x, y) in the array, which runs by rows, y down;
 * OP_FORM_EACH_ writes a statement out for every texel (place, x, y). op_at_
 * takes a texel of the footprint; op_at, a filter's, also one outside, for which
 * it gives the place of the nearest inside. */
#if OP_FILTER_FOOTPRINT == OP_FOOT_2X2
#define OP_TEXELS 4
#define OP_FORM_ODD_ 0
#define OP_FORM_REACH_ 1
int op_at_(int x, int y) { return x + 2 * y; }
int op_at(int x, int y) { return op_at_(clamp(x, 0, 1), clamp(y, 0, 1)); }
#define OP_FORM_EACH_(M) M(0, 0, 0) M(1, 1, 0) M(2, 0, 1) M(3, 1, 1)
/* For every place the sets of the other places at one distance from it, centre
 * to centre, the nearest set first. */
#define OP_FORM_FILL_(M, N) \
    M(0, N(0x6u) N(0x8u)) \
    M(1, N(0x9u) N(0x4u)) \
    M(2, N(0x9u) N(0x2u)) \
    M(3, N(0x6u) N(0x1u))
#elif OP_FILTER_FOOTPRINT == OP_FOOT_4X4
#define OP_TEXELS 16
#define OP_FORM_ODD_ 0
#define OP_FORM_REACH_ 2
int op_at_(int x, int y) { return (x + 1) + 4 * (y + 1); }
int op_at(int x, int y) { return op_at_(clamp(x, -1, 2), clamp(y, -1, 2)); }
#define OP_FORM_EACH_(M) M(0, -1, -1) M(1, 0, -1) M(2, 1, -1) M(3, 2, -1) M(4, -1, 0) M(5, 0, 0) M(6, 1, 0) M(7, 2, 0) \
    M(8, -1, 1) M(9, 0, 1) M(10, 1, 1) M(11, 2, 1) M(12, -1, 2) M(13, 0, 2) M(14, 1, 2) M(15, 2, 2)
#define OP_FORM_FILL_(M, N) \
    M(0, N(0x12u) N(0x20u) N(0x104u) N(0x240u) N(0x400u) N(0x1008u) N(0x2080u) N(0x4800u) N(0x8000u)) \
    M(1, N(0x25u) N(0x50u) N(0x208u) N(0x580u) N(0x800u) N(0x2000u) N(0x5000u) N(0x8000u)) \
    M(2, N(0x4Au) N(0xA0u) N(0x401u) N(0xA10u) N(0x100u) N(0x4000u) N(0xA000u) N(0x1000u)) \
    M(3, N(0x84u) N(0x40u) N(0x802u) N(0x420u) N(0x200u) N(0x8001u) N(0x4010u) N(0x2100u) N(0x1000u)) \
    M(4, N(0x121u) N(0x202u) N(0x1040u) N(0x2404u) N(0x4000u) N(0x80u) N(0x808u) N(0x8000u)) \
    M(5, N(0x252u) N(0x505u) N(0x2080u) N(0x5808u) N(0x8000u)) \
    M(6, N(0x4A4u) N(0xA0Au) N(0x4010u) N(0xA101u) N(0x1000u)) \
    M(7, N(0x848u) N(0x404u) N(0x8020u) N(0x4202u) N(0x2000u) N(0x10u) N(0x101u) N(0x1000u)) \
    M(8, N(0x1210u) N(0x2020u) N(0x401u) N(0x4042u) N(0x4u) N(0x800u) N(0x8080u) N(0x8u)) \
    M(9, N(0x2520u) N(0x5050u) N(0x802u) N(0x8085u) N(0x8u)) \
    M(10, N(0x4A40u) N(0xA0A0u) N(0x104u) N(0x101Au) N(0x1u)) \
    M(11, N(0x8480u) N(0x4040u) N(0x208u) N(0x2024u) N(0x2u) N(0x100u) N(0x1010u) N(0x1u)) \
    M(12, N(0x2100u) N(0x200u) N(0x4010u) N(0x420u) N(0x40u) N(0x8001u) N(0x802u) N(0x84u) N(0x8u)) \
    M(13, N(0x5200u) N(0x500u) N(0x8020u) N(0x850u) N(0x80u) N(0x2u) N(0x5u) N(0x8u)) \
    M(14, N(0xA400u) N(0xA00u) N(0x1040u) N(0x1A0u) N(0x10u) N(0x4u) N(0xAu) N(0x1u)) \
    M(15, N(0x4800u) N(0x400u) N(0x2080u) N(0x240u) N(0x20u) N(0x1008u) N(0x104u) N(0x12u) N(0x1u))
#elif OP_FILTER_FOOTPRINT == OP_FOOT_5X5
#define OP_TEXELS 21
#define OP_FORM_ODD_ 1
#define OP_FORM_REACH_ 2
int op_at_(int x, int y) { return x + 5 * y + 10 + (y == -2 ? 1 : 0) - (y == 2 ? 1 : 0); }
int op_at(int x, int y)
{
    const int cx = clamp(x, -2, 2), cy = clamp(y, -2, 2);
    const bool no = abs(cx) + abs(cy) == 4;     /* a corner: the texel op_form_inside_ takes for it */
    return op_at_(no && cy < 0 ? sign(cx) : cx, no && cy > 0 ? 1 : cy);
}
#define OP_FORM_EACH_(M) M(0, -1, -2) M(1, 0, -2) M(2, 1, -2) \
    M(3, -2, -1) M(4, -1, -1) M(5, 0, -1) M(6, 1, -1) M(7, 2, -1) \
    M(8, -2, 0) M(9, -1, 0) M(10, 0, 0) M(11, 1, 0) M(12, 2, 0) \
    M(13, -2, 1) M(14, -1, 1) M(15, 0, 1) M(16, 1, 1) M(17, 2, 1) \
    M(18, -1, 2) M(19, 0, 2) M(20, 1, 2)
#define OP_FORM_FILL_(M, N) \
    M(0, N(0x12u) N(0x28u) N(0x204u) N(0x540u) N(0x800u) N(0x4000u) N(0xA080u) N(0x11000u) N(0x40000u) N(0x80000u) N(0x20000u) N(0x100000u)) \
    M(1, N(0x25u) N(0x50u) N(0x400u) N(0xA88u) N(0x1100u) N(0x8000u) N(0x14000u) N(0x22000u) N(0x80000u) N(0x140000u)) \
    M(2, N(0x42u) N(0xA0u) N(0x801u) N(0x1410u) N(0x200u) N(0x10000u) N(0x28008u) N(0x4100u) N(0x100000u) N(0x80000u) N(0x2000u) N(0x40000u)) \
    M(3, N(0x110u) N(0x201u) N(0x2020u) N(0x4402u) N(0x8000u) N(0x40u) N(0x40804u) N(0x90000u) N(0x80u) N(0x1000u) N(0x100000u) N(0x20000u)) \
    M(4, N(0x229u) N(0x502u) N(0x4040u) N(0xA804u) N(0x10000u) N(0x40080u) N(0x81000u) N(0x120000u)) \
    M(5, N(0x452u) N(0xA05u) N(0x8088u) N(0x15100u) N(0x22000u) N(0x80000u) N(0x140000u)) \
    M(6, N(0x8A4u) N(0x1402u) N(0x10010u) N(0x28201u) N(0x4000u) N(0x100008u) N(0x80100u) N(0x42000u)) \
    M(7, N(0x1040u) N(0x804u) N(0x20020u) N(0x10402u) N(0x8000u) N(0x10u) N(0x100201u) N(0x84000u) N(0x8u) N(0x100u) N(0x40000u) N(0x2000u)) \
    M(8, N(0x2208u) N(0x4010u) N(0x400u) N(0x48021u) N(0x80002u) N(0x800u) N(0x10040u) N(0x100004u) N(0x1000u) N(0x20080u)) \
    M(9, N(0x4510u) N(0xA028u) N(0x40801u) N(0x90042u) N(0x100004u) N(0x1000u) N(0x20080u)) \
    M(10, N(0x8A20u) N(0x14050u) N(0x81102u) N(0x16208Du)) \
    M(11, N(0x11440u) N(0x280A0u) N(0x100204u) N(0x84012u) N(0x40001u) N(0x100u) N(0x2008u)) \
    M(12, N(0x20880u) N(0x10040u) N(0x400u) N(0x108024u) N(0x80002u) N(0x200u) N(0x4010u) N(0x40001u) N(0x100u) N(0x2008u)) \
    M(13, N(0x4100u) N(0x40200u) N(0x8008u) N(0x80410u) N(0x20u) N(0x10000u) N(0x100801u) N(0x42u) N(0x20000u) N(0x1000u) N(0x4u) N(0x80u)) \
    M(14, N(0x4A200u) N(0x80500u) N(0x10010u) N(0x100828u) N(0x40u) N(0x20001u) N(0x1002u) N(0x84u)) \
    M(15, N(0x94400u) N(0x140A00u) N(0x22020u) N(0x1150u) N(0x88u) N(0x2u) N(0x5u)) \
    M(16, N(0x128800u) N(0x81400u) N(0x4040u) N(0x402A0u) N(0x10u) N(0x2004u) N(0x102u) N(0x9u)) \
    M(17, N(0x11000u) N(0x100800u) N(0x8080u) N(0x80440u) N(0x20u) N(0x4000u) N(0x40204u) N(0x12u) N(0x2000u) N(0x100u) N(0x1u) N(0x8u)) \
    M(18, N(0x84000u) N(0xA000u) N(0x100200u) N(0x10500u) N(0x800u) N(0x10u) N(0x20028u) N(0x1040u) N(0x1u) N(0x2u) N(0x80u) N(0x4u)) \
    M(19, N(0x148000u) N(0x14000u) N(0x400u) N(0x22A00u) N(0x1100u) N(0x20u) N(0x50u) N(0x88u) N(0x2u) N(0x5u)) \
    M(20, N(0x90000u) N(0x28000u) N(0x40800u) N(0x5400u) N(0x200u) N(0x40u) N(0x20A0u) N(0x110u) N(0x4u) N(0x2u) N(0x8u) N(0x1u))
#endif
const uint OP_FORM_ALL_ = (1u << OP_TEXELS) - 1u;

/* The stock colour of a texel, 0 to 1: key is its 15-bit palette word. */
vec3 op_key_rgb(uint key)
{
    const uvec3 v = (uvec3(key) >> uvec3(0u, 5u, 10u)) & 31u;
    return vec3((v << 3) | (v >> 2)) * (1.0 / 255.0);
}
/* The key of a texel, e its word: the 15 colour bits, and 0x8000 for the word 0,
 * so that a hole the material paints over is not taken for black. Every other
 * texel handed over carries the word of one that is on. */
uint op_form_key_(uint e)
{
#if OP_FORM_STOCK || OP_FORM_ALPHA_KEPT
    return e & 0x7FFFu;     /* no hole is on */
#else
    return (e & 0xFFFFu) == 0u ? 0x8000u : e & 0x7FFFu;
#endif
}

struct OpTexel {
    uint key;
    bool on;
};
#if OP_FILTER_SEES == OP_SEES_TEXELS
void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]);
#else
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]);
#endif
/* Whether the last call of op_filter() was cut short (OP_FILTER_SPENT). Defined
 * after the filter's text (psx_tap_form_text.glsl), whose names the expression
 * holds. */
#ifdef OP_FILTER_SPENT
bool op_form_spent_();
#define OP_FORM_SPENT_ op_form_spent_()
#else
#define OP_FORM_SPENT_ false
#endif

/* ---- supplied by the engine half ---- */
/* The texel at (x, y): its palette word in bits 0-15, 0 the transparent
 * sentinel, and in 16-31 the word of the second row the face blends in, 0
 * where it has none. */
uint op_form_read_(int x, int y);
/* The same of the nearest texel by itself, where it is none of the footprint. */
uint op_form_read_near_();
/* Set the inputs a run reads to those of texel (x, y), or of the nearest. */
void op_form_place_(int x, int y);
void op_form_place_near_();
/* The stock colour of the words op_form_read_ returned, bounded by op_tap_hi_
 * and not by 1; alpha 0 at the sentinel, 0.5 with STP set, else 1. */
vec4 op_form_base_(uint e);
/* The light on the pixel, 1 the one that leaves a texel's colour as it is. */
vec3 op_form_light_();
/* The same in two steps, as the engine's own filtered stages work: the texel's
 * colour, c2 the one of its second palette row where that is laid over the lit
 * colour, and the shade of the filtered pair, bounded as op_form_base_. */
vec3 op_form_texel_(uint e, out vec3 c2);
vec3 op_form_shade_(vec3 c, vec3 c2);
/* OP_FORM_SHARE_ is defined by the half whose stage divides the weights by their
 * sum ahead of the colours' sum; the other divides that sum. The stock form does
 * as its stage does, so that bilinear weights give the bilinear filter's picture
 * to the last bit. */
/* In the moby fog band the stock stage filters each of the face's two palette
 * rows, bounds both and mixes them (op_sf_band). op_form_rows_ gives a texel's
 * lit colour in each, bounded by op_tap_hi_ alone, and op_form_join_ does what
 * the stage does with the filtered pair. A run has one colour a texel:
 * op_form_base_ mixes the rows, each by its factor, 1 over the filtered row
 * where that passes 1 (op_form_band_), so that the runs' sum is the stage's. */
void op_form_rows_(uint e, out vec3 a, out vec3 b);
bool op_form_banded_();
vec3 op_form_join_(vec3 a, vec3 b);
void op_form_band_(vec3 a, vec3 b);
/* Keep the factors in use under class k, or put those kept back in use. */
void op_form_band_keep_(int k);
void op_form_band_use_(int k);
/* Its alpha alone, as a result's alpha (op_form_result_). */
float op_form_alpha_(uint e);

/* How much of the texture the pixel covers along each of its axes, in texels: the
 * length of the coordinate's change along the two axes of the picture, which
 * does not depend on how the face is turned. Set before any discard. */
vec2 op_form_px_;
void op_form_px_init_(vec2 uv)
{
    const vec2 dx = dFdx(uv), dy = dFdy(uv);
    op_form_px_ = sqrt(dx * dx + dy * dy);
}

/* Whether the nearest texel lies past the footprint for a pixel of the 2x2 quad:
 * all four then run the material on it, so that a derivative the material takes
 * is defined in every run. Set before any discard; past is the pixel's own. */
bool op_form_quad_ = false;
void op_form_quad_init_(bool past)
{
    float p = past ? 1.0 : 0.0;
    p = max(p, abs(dFdxFine(p)));
    p = max(p, abs(dFdyFine(p)));
    op_form_quad_ = p > 0.0;
}

/* Whether bit i of m is set. */
bool op_form_bit_(uint m, int i) { return (m & (1u << i)) != 0u; }

/* A colour as the sum adds it up, and the sum's way back. */
vec3 op_form_lin_(vec3 v) { return OP_FORM_POWER_ == 1.0 ? v : pow(max(v, 0.0), vec3(OP_FORM_POWER_)); }
vec3 op_form_out_(vec3 v) { return OP_FORM_POWER_ == 1.0 ? v : pow(max(v, 0.0), vec3(1.0 / OP_FORM_POWER_)); }

/* Whether w is a number and lies within 1e9 either way: a test on the bits, which
 * no compiler drops for taking every value for a number. */
bool op_form_number_(float w)
{
    return (floatBitsToUint(w) & 0x7FFFFFFFu) <= floatBitsToUint(1e9);
}

/* p moved into the footprint: each axis by itself, then from a corner the
 * footprint does not have to the first of t's order among the nearest two. */
ivec2 op_form_inside_(ivec2 p)
{
#if OP_FILTER_FOOTPRINT == OP_FOOT_2X2
    return clamp(p, ivec2(0), ivec2(1));
#elif OP_FILTER_FOOTPRINT == OP_FOOT_4X4
    return clamp(p, ivec2(-1), ivec2(2));
#else
    p = clamp(p, ivec2(-2), ivec2(2));
    if (abs(p.x) + abs(p.y) == 4) {
        if (p.y < 0) p.x = p.x < 0 ? -1 : 1;
        else p.y = 1;
    }
    return p;
#endif
}

/* The texel under the pixel, of the footprint. */
ivec2 op_form_under_(vec2 f)
{
#if OP_FORM_ODD_
    return ivec2(0);
#else
    return ivec2(greaterThanEqual(f, vec2(0.5)));
#endif
}

/* The weight of a result is what is left of its share of the sum: whether
 * weights of sum s and of sizes summing to a can be divided by s. Sizes under
 * 1e-30 count as none, since a driver may keep such a sum and lose its inverse. */
bool op_form_sane_(float s, float a)
{
    return abs(s) > 1e-4 * a && a > 1e-30;
}

/* The share by which bases bounded by 1 are moved towards 1: u and b are the
 * filter's results on the unbounded and on the bounded ones. For a plain sum of
 * weights none of which is negative, the filter then draws on the moved bases
 * what it draws on the unbounded ones, bounded. Not for others: a sum in another
 * light is not linear in the bases, a hold takes its range from them, and under
 * a negative weight u can lie so far below b that the share or a base meets its
 * bound, or b be 1 where u is not. */
vec3 op_form_raise_(vec3 u, vec3 b)
{
    const vec3 room = 1.0 - b;
    const bvec3 full = lessThan(abs(room), vec3(1e-5));     /* a sum of 1, up to a float's rounding */
    const vec3 r = clamp((min(u, 1.0) - b) / mix(room, vec3(1.0), full), -1.0, 1.0);
    return mix(vec3(0.0), r, bvec3(!full.r && r.r >= -1.0, !full.g && r.g >= -1.0, !full.b && r.b >= -1.0));
}

/* The base of a run, v the texel's stock colour. */
vec3 op_form_raised_(vec3 v, vec3 r)
{
    return OP_TAP_UNFADE(max(mix(min(OP_TAP_FADE(v), 1.0), vec3(1.0), r), 0.0));
}

/* The runs' weighted sums of one STP class: colour with the filter's weights and
 * those weights' sum and sizes; coverage and alpha with the bilinear ones. */
struct OpFormSum_ { float w0, w1, m0, m1, a0, a1, clear; };
void op_form_count_(inout OpFormSum_ s, float wi, float a, bool stp)
{
    if (!(wi > 0.0)) return;
    if (a == 0.0) {
        s.clear += wi;
    } else if (stp) {
        s.w1 += wi;
        s.a1 += a * wi;
        s.m1 = max(s.m1, wi);
    } else {
        s.w0 += wi;
        s.a0 += a * wi;
        s.m0 = max(s.m0, wi);
    }
}

/* c bounded: a component under 0 counts as 0. */
vec3 op_form_bound_(vec3 c) { return OP_TAP_UNFADE(min(max(OP_TAP_FADE(c), 0.0), 1.0)); }

/* A result as a sum takes it: no number is 0, none passes 1e9. */
vec4 op_form_result_(vec4 c) { return min(mix(vec4(0.0), c, greaterThan(c, vec4(-1e9))), 1e9); }

/* The bilinear weight of texel p, 0 but on the four round the pixel. */
float op_form_tent_(vec2 f, ivec2 p)
{
#if OP_FORM_ODD_
    return max(1.0 - abs(float(p.x) - f.x), 0.0) * max(1.0 - abs(float(p.y) - f.y), 0.0);
#else
    if (p != clamp(p, ivec2(0), ivec2(1))) return 0.0;
    return (p.x == 0 ? 1.0 - f.x : f.x) * (p.y == 0 ? 1.0 - f.y : f.y);
#endif
}

#if OP_FILTER_SEES == OP_SEES_NOTHING
/* ---- a filter without t ---- */
/* op_filter()'s weights of the four texels, in the order of op_sf_counts. */
vec4 op_form_weights_(vec2 f, vec2 px)
{
    ivec2 at[OP_PICKS];
    float w[OP_PICKS];
    for (int k = 0; k < OP_PICKS; k++) { at[k] = ivec2(0); w[k] = 0.0; }
    op_filter(f, px, at, w);
    vec4 v = vec4(0.0);
    bool numbers = !OP_FORM_SPENT_;
    for (int k = 0; k < OP_PICKS; k++) {
        const ivec2 p = op_form_inside_(at[k]);
        const float x = w[k];
        numbers = numbers && op_form_number_(x);
        v += vec4(p.x == 0 && p.y == 0 ? x : 0.0, p.x == 1 && p.y == 0 ? x : 0.0, p.x == 0 && p.y == 1 ? x : 0.0, p.x == 1 && p.y == 1 ? x : 0.0);
    }
    /* One that is no number leaves no sum, nor does a call cut short: the pixel
     * takes a tap by itself. */
    return numbers ? v : vec4(0.0);
}

#if OP_FORM_IN_PLACE_
/* psx_filter_mix.glsl. Where the weights leave no sum, all of it goes to one tap:
 * of those that count and have a weight, a bilinear one or the filter's, the one
 * nearest to the tap under the pixel, the first among equals. */
vec4 op_form_mix_(vec4 w, vec4 on, vec2 f)
{
    const vec4 v = op_form_weights_(f, op_form_px_) * on;
    if (op_form_sane_(v.x + v.y + v.z + v.w, abs(v.x) + abs(v.y) + abs(v.z) + abs(v.w))) return v;
    const ivec2 u = op_form_under_(f);
    int best = 99, pick = 0;
    for (int i = 0; i < 4; i++) {
        const int d = 4 * (((i & 1) ^ u.x) + ((i >> 1) ^ u.y)) + i;
        if ((w[i] > 0.0 || v[i] != 0.0) && d < best) { best = d; pick = i; }
    }
    return vec4(equal(ivec4(0, 1, 2, 3), ivec4(pick)));
}
#elif OP_FORM_STOCK
/* A face no material stands on, under a filter without t that does not draw in
 * place (psx_filter_mix.glsl): in a stage of the engine one that sums its texels as
 * light, in a module of a material's header any. The texels that are on take fog
 * and light first, and the filter's weights sum them. Where the weights leave no
 * sum, the pixel takes the texel that is on nearest to the one under it, the first
 * among equals. */
vec4 op_form_runs_(bool filt, uint counts, vec2 f, vec2 px, int near, bool past, bool blended, bool cover, out float cov)
{
    cov = 1.0;
    if (!filt) return op_tap_base_();
    past = past && !cover;
    op_tap_hi_ = op_tap_top_ = 1e9;
    uint e[OP_TEXELS], solid = 0u, stp = 0u;
    vec4 w;
    OpFormSum_ q = OpFormSum_(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
#define OP_M_(i, x, y) e[i] = op_form_read_(x, y); \
    solid |= (e[i] & 0xFFFFu) != 0u ? 1u << i : 0u; stp |= blended ? ((e[i] >> 15) & 1u) << i : 0u; \
    w[i] = op_form_bit_(counts, i) ? op_form_tent_(f, ivec2(x, y)) : 0.0; \
    op_form_count_(q, w[i], op_form_alpha_(e[i]), op_form_bit_(stp, i));
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    const uint en = past ? op_form_read_near_() : e[near];
    const float an = op_form_alpha_(en);
    const bool set = cover ? q.m1 >= q.m0 : blended && (en & 0x8000u) != 0u, own = !((set ? q.w1 : q.w0) > 0.0);
    const uint on = solid & counts & (set ? stp : ~stp) & OP_FORM_ALL_;
    vec4 v = op_form_weights_(f, px);
#define OP_M_(i, x, y) if (!op_form_bit_(on, i)) v[i] = 0.0;
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    if (!op_form_sane_(v.x + v.y + v.z + v.w, abs(v.x) + abs(v.y) + abs(v.z) + abs(v.w))) {
        const ivec2 u = op_form_under_(f);
        const int near_x = u.x, near_y = u.y;
        int best = 99, pick = -1;
#define OP_M_(i, x, y) { \
            const int d = 4 * ((x ^ near_x) + (y ^ near_y)) + i; \
            if (op_form_bit_(on, i) && (w[i] > 0.0 || v[i] != 0.0) && d < best) { best = d; pick = i; } }
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
#define OP_M_(i, x, y) v[i] = i == pick ? 1.0 : 0.0;
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
    }
#ifdef OP_FORM_SHARE_
    v /= v.x + v.y + v.z + v.w;
#endif
    vec4 sum = vec4(0.0);
    vec3 sum2 = vec3(0.0), c, c2;
#define OP_M_(i, x, y) op_form_rows_(e[i], c, c2); sum += vec4(op_form_lin_(c), 1.0) * v[i]; sum2 += op_form_lin_(c2) * v[i];
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    const float ws = set ? q.w1 : q.w0;
    const bool drawn = cover ? ws > 0.0 : an != 0.0;
    if (cover && drawn) cov = 1.0 - q.clear / (ws + q.clear);
#ifndef OP_FORM_SHARE_
    sum.rgb /= sum.a;
    sum2 /= sum.a;
#endif
    c = op_form_out_(sum.rgb);
    c2 = op_form_out_(sum2);
    c = OP_TAP_UNFADE(op_form_join_(c, c2));
    if (own) {              /* the texel under the pixel by itself, each row bounded */
        op_form_rows_(en, c, c2);
        op_form_band_(c, c2);
        c = op_form_base_(en).rgb;
    }
    if (!drawn) return vec4(0.0);
    /* The class as the constant a texel of it has: the stages compare it, and the
     * quotient of the sums can miss 0.5 by a division's error. */
    return vec4(op_form_bound_(c), cover ? (set ? 0.5 : 1.0) : an);
}
#else
/* op_tap_runs_ (psx_tap_run.glsl) with weights of the filter's own: v sums the
 * colours, w, the bilinear weights, decides class and coverage; both 0 for a
 * tap the face's bound leaves out. Where v has no sum left on the drawn class,
 * the pixel takes the result of the drawn tap nearest to the one under it, tap
 * nt, the first among equals. */
vec4 op_form_plain_(vec4 w, vec4 v, int n, int near, int nt, bool on, bool blended, bool cover, out float cov)
{
    vec4 base[5];
    vec4 b0 = vec4(0.0), b1 = vec4(0.0), s0 = vec4(0.0), s1 = vec4(0.0), cn = vec4(0.0);
    vec3 l0 = vec3(0.0), l1 = vec3(0.0), f0 = vec3(0.0), f1 = vec3(0.0);
    float z0 = 0.0, z1 = 0.0;
    OpFormSum_ q = OpFormSum_(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    int d0 = 99, d1 = 99;
    bool sn = false;
    if (on) op_tap_hi_ = op_tap_top_ = 1e9;
    for (int i = 0; i < n; i++) {
        if (on) op_tap_at_(i);
        base[i] = op_tap_base_();
    }
    vec3 fo[5], fn[5];      /* the factors of a tap's rows in the band */
    bool banded = false;
#ifdef OP_FORM_BAND_
    if (on && op_form_tap_banded_()) {
        /* The band's two rows, each by its factor, as op_form_bands_ does it, for
         * the two STP classes apart; by itself where a class has no sum. */
        vec3 a[5], n2[5], fb[2];
        vec4 g[2];
        g[0] = g[1] = vec4(0.0);
        fb[0] = fb[1] = vec3(0.0);
        float zb[2];
        zb[0] = zb[1] = 0.0;
        for (int i = 0; i < n; i++) {
            op_tap_at_(i);
            a[i] = OP_TAP_FADE(base[i].rgb);
            n2[i] = op_form_tap_next_(a[i]);
            if (i > 3 || base[i].a == 0.0) continue;
            const int k = blended && base[i].a < 1.0 ? 1 : 0;
            g[k] += vec4(op_form_lin_(a[i]), 1.0) * v[i];
            fb[k] += op_form_lin_(n2[i]) * v[i];
            zb[k] += abs(v[i]);
        }
        banded = true;
        for (int i = 0; i < n; i++) {
            fo[i] = fn[i] = vec3(1.0);
            if (base[i].a == 0.0) continue;
            const int k = blended && base[i].a < 1.0 ? 1 : 0;
            const bool sum = op_form_sane_(g[k].a, zb[k]);
            const vec3 ra = sum ? op_form_out_(g[k].rgb / g[k].a) : a[i], rb = sum ? op_form_out_(fb[k] / g[k].a) : n2[i];
            fo[i] = 1.0 / max(ra, 1.0);
            fn[i] = 1.0 / max(rb, 1.0);
            base[i].rgb = OP_TAP_UNFADE(mix(a[i] / max(ra, 1.0), n2[i] / max(rb, 1.0), op_form_tap_part_()));
        }
    }
#endif
    for (int i = 0; on && i < 4; i++) {
        const vec3 y = OP_TAP_FADE(base[i].rgb);
        const float vi = base[i].a != 0.0 ? v[i] : 0.0;
        if (blended && base[i].a < 1.0) {
            b1 += vec4(op_form_lin_(y), 1.0) * vi;
            l1 += op_form_lin_(min(y, 1.0)) * vi;
            z1 += abs(vi);
        } else {
            b0 += vec4(op_form_lin_(y), 1.0) * vi;
            l0 += op_form_lin_(min(y, 1.0)) * vi;
            z0 += abs(vi);
        }
    }
    const vec3 r0 = op_form_sane_(b0.a, z0) ? op_form_raise_(op_form_out_(b0.rgb / b0.a), op_form_out_(l0 / b0.a)) : vec3(0.0);
    const vec3 r1 = op_form_sane_(b1.a, z1) ? op_form_raise_(op_form_out_(b1.rgb / b1.a), op_form_out_(l1 / b1.a)) : vec3(0.0);
    z0 = z1 = 0.0;
    for (int i = 0; i < n; i++) {
        if (on) op_tap_at_(i);
        op_tap_dead_ = false;
        vec4 b = base[i];
        const bool stp = blended && b.a > 0.0 && b.a < 1.0;
        if (on) b.rgb = op_form_raised_(b.rgb, stp ? r1 : r0);
#ifdef OP_FORM_BAND_
        if (banded) op_form_tap_factors_(fo[i], fn[i]);
#endif
        vec4 c = op_material(b);
        if (op_tap_dead_) c.a = 0.0;
        c = op_form_result_(c);
        if (i == near) {
            cn = c;
            sn = stp;
        }
        if (i > 3) continue;
        op_form_count_(q, w[i], c.a, stp);
        if (c.a == 0.0 || !(w[i] > 0.0 || v[i] != 0.0)) continue;
        const int d = 4 * (((i ^ nt) & 1) + ((i ^ nt) >> 1)) + i;
        if (stp) {
            s1 += vec4(op_form_lin_(c.rgb), 1.0) * v[i];
            z1 += abs(v[i]);
            if (d < d1) { d1 = d; f1 = c.rgb; }
        } else {
            s0 += vec4(op_form_lin_(c.rgb), 1.0) * v[i];
            z0 += abs(v[i]);
            if (d < d0) { d0 = d; f0 = c.rgb; }
        }
    }
    cov = 1.0;
    if (!on) return cn;
    const bool set = cover ? q.m1 >= q.m0 : sn;
    const float ws = set ? q.w1 : q.w0;
    const vec4 s = set ? s1 : s0;
    vec3 c = op_form_sane_(s.a, set ? z1 : z0) ? op_form_out_(s.rgb / s.a) : set ? f1 : f0;
    if (!(ws > 0.0)) c = cn.rgb;
    const bool drawn = cover ? ws > 0.0 : cn.a != 0.0;
    if (cover && drawn) cov = 1.0 - q.clear / (ws + q.clear);
    if (!drawn) return vec4(0.0);
    return vec4(op_form_bound_(c), cover ? (set ? q.a1 : q.a0) / ws : cn.a);
}
#endif

#else
/* ---- a filter that looks at the texels ---- */

/* The value of four that belongs to a place under OP_FILTER_TURNED; m says which
 * of f's components are negative. V names the value at (x, y). */
#define OP_ORDER_(V, x, y) (m.g ? (m.r ? V(-(x), -(y)) : V(y, -(x))) : (m.r ? V(-(y), x) : V(x, y)))
#define OP_ORDER_F_(m, f) (m.r != m.g ? abs(f).yx : abs(f))
#define OP_ORDER_PX_(m, px) (m.r != m.g ? px.yx : px)

/* Words at a place the loop counter gives: no array longer than 16, which
 * Mesa's Intel compiler would put into scratch memory. */
#if !OP_FORM_LOOPS
/* Written out, only the picks' places are known at run time: their words are
 * chosen by the place's bits, 20 choices for 21 texels, and no array is
 * indexed. */
uint op_sha_[OP_TEXELS];
#define OP_SH_SET_(i, v) op_sha_[i] = v;
#define OP_SH_2_(k) (b.x ? op_sha_[min((k) + 1, OP_TEXELS - 1)] : op_sha_[min(k, OP_TEXELS - 1)])
#define OP_SH_4_(k) (b.y ? OP_SH_2_((k) + 2) : OP_SH_2_(k))
#define OP_SH_8_(k) (b.z ? OP_SH_4_((k) + 4) : OP_SH_4_(k))
uint op_sh_e_(int i)
{
    const bvec4 b = notEqual(ivec4(i) & ivec4(1, 2, 4, 8), ivec4(0));
#if OP_TEXELS > 16
    return i >= 16 ? OP_SH_8_(16) : b.w ? OP_SH_8_(8) : OP_SH_8_(0);
#elif OP_TEXELS > 4
    return b.w ? OP_SH_8_(8) : OP_SH_8_(0);
#else
    return OP_SH_4_(0);
#endif
}
#elif OP_TEXELS > 16
uint op_sha_[11], op_shb_[10];
#define OP_SH_SET_(i, v) if (i < 11) op_sha_[clamp(i, 0, 10)] = v; else op_shb_[clamp(i - 11, 0, 9)] = v;
uint op_sh_e_(int i) { return i < 11 ? op_sha_[clamp(i, 0, 10)] : op_shb_[clamp(i - 11, 0, 9)]; }
#else
uint op_sha_[OP_TEXELS];
#define OP_SH_SET_(i, v) op_sha_[clamp(i, 0, OP_TEXELS - 1)] = v;
uint op_sh_e_(int i) { return op_sha_[clamp(i, 0, OP_TEXELS - 1)]; }
#endif

/* The texel each place is filled from, five a word of six bits each. */
uint op_from_[5];
#if OP_FORM_LOOPS
int op_form_from_(int i) { return int((op_from_[i / 5] >> (6 * (i % 5))) & 63u); }
#else
int op_form_from_(int i)
{
    const uint w = i < 5 ? op_from_[0] : i < 10 ? op_from_[1] : i < 15 ? op_from_[2] : i < 20 ? op_from_[3] : op_from_[4];
    return int((w >> (6 * (i % 5))) & 63u);
}
#endif
/* Give every texel the word of the one it is filled from. One that is on is
 * never written, so the order is free. */
void op_form_copy_()
{
    OP_FORM_LOOP_(i, OP_TEXELS, OP_TEXELS, true) {
        const int j = op_form_from_(i);
        if (j == i) continue;
        const uint v = op_sh_e_(j);
        OP_SH_SET_(i, v)
    }
}
/* Fill the texels that are not on, in op_sh_e_: each from the nearest that is on,
 * centre to centre and the first in t's order among equals. */
void op_form_fill_(uint on)
{
    for (int i = 0; i < 5; i++) op_from_[i] = 0u;
#define OP_M_(i, x, y) op_from_[i / 5] |= uint(i) << (6 * (i % 5));
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    if (on == OP_FORM_ALL_ || on == 0u) return;
    for (int i = 0; i < 5; i++) op_from_[i] = 0u;
    uint c;
#define OP_N_(m) c = c != 0u ? c : on & m;
#define OP_M_(i, N) c = on & (1u << i); N op_from_[i / 5] |= uint(findLSB(c)) << (6 * (i % 5));
    OP_FORM_FILL_(OP_M_, OP_N_)
#undef OP_M_
#undef OP_N_
    op_form_copy_();
}

/* Texel (x, y) of place i, the inverse of op_at. */
ivec2 op_form_xy_(int i)
{
#if OP_FILTER_FOOTPRINT == OP_FOOT_2X2
    return ivec2(i & 1, i >> 1);
#elif OP_FILTER_FOOTPRINT == OP_FOOT_4X4
    return ivec2(i & 3, i >> 2) - 1;
#else
    const int j = i + (i < 3 ? 1 : i < 18 ? 2 : 3);
    return ivec2(j % 5, j / 5) - 2;
#endif
}

/* Whether p is one of the four texels round the pixel, which hold keeps the
 * result between: under an odd footprint those on the side the pixel leans to,
 * op_quad_, in the texels' own order. */
ivec2 op_quad_ = ivec2(1);
bool op_form_inner_(ivec2 p)
{
    p *= op_quad_;
    return p == clamp(p, ivec2(0), ivec2(1));
}
/* Set where a weight of the filter's is negative: its result can then pass 1
 * though no colour does. */
bool op_neg_ = false;
/* The filter's places and weights for the texels in op_sh_e_, of which on
 * count: turned back and moved into the footprint; all of them the texel under
 * the pixel, the first of weight 1, where the weights have no sum. */
void op_form_pick_(uint on, vec2 f, vec2 px, out ivec2 at[OP_PICKS], out float w[OP_PICKS])
{
    OpTexel t[OP_TEXELS];
    for (int k = 0; k < OP_PICKS; k++) { at[k] = ivec2(0); w[k] = 0.0; }
    const vec2 f0 = f;
#if OP_FORM_ODD_
    op_quad_ = ivec2(f.x < 0.0 ? -1 : 1, f.y < 0.0 ? -1 : 1);
#endif
#if OP_FILTER_TURNED
    const bvec2 m = lessThan(f, vec2(0.0));
#define OP_KEY_AT_(x, y) op_form_key_(op_sh_e_(op_at_(x, y)))
#define OP_ON_AT_(x, y) op_form_bit_(on, op_at_(x, y))
#define OP_M_(i, x, y) t[i] = OpTexel(OP_ORDER_(OP_KEY_AT_, x, y), OP_ORDER_(OP_ON_AT_, x, y));
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    op_filter(t, OP_ORDER_F_(m, f), OP_ORDER_PX_(m, px), at, w);
#define OP_TURN_(x, y) ivec2(x, y)
    for (int k = 0; k < OP_PICKS; k++) { const ivec2 p = op_form_inside_(at[k]); at[k] = OP_ORDER_(OP_TURN_, p.x, p.y); }
#else
#define OP_M_(i, x, y) t[i] = OpTexel(op_form_key_(op_sh_e_(i)), op_form_bit_(on, i));
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    op_filter(t, f, px, at, w);
    for (int k = 0; k < OP_PICKS; k++) at[k] = op_form_inside_(at[k]);
#endif
    float s = 0.0, a = 0.0;
    bool numbers = !OP_FORM_SPENT_;
    op_neg_ = false;
    for (int k = 0; k < OP_PICKS; k++) {
        numbers = numbers && op_form_number_(w[k]);
        op_neg_ = op_neg_ || w[k] < 0.0;
        s += w[k];
        a += abs(w[k]);
    }
    if (!(numbers && op_form_sane_(s, a)))
        for (int k = 0; k < OP_PICKS; k++) { at[k] = op_form_under_(f0); w[k] = k == 0 ? 1.0 : 0.0; }
}

/* Set the two rows' factors from the filter's result on each. */
void op_form_bands_(ivec2 at[OP_PICKS], float w[OP_PICKS])
{
    if (!op_form_banded_()) return;
    vec4 sa = vec4(0.0);
    vec3 sb = vec3(0.0), la = vec3(1e9), ha = vec3(-1e9), lb = vec3(1e9), hb = vec3(-1e9);
    OP_FORM_LOOP_(k, OP_PICKS, OP_PICKS, true) {
        const ivec2 p = at[k];
        vec3 a, b;
        op_form_rows_(op_sh_e_(op_at_(p.x, p.y)), a, b);
        sa += vec4(op_form_lin_(a), 1.0) * w[k];
        sb += op_form_lin_(b) * w[k];
        if (op_hold_ > 0.0 && op_form_inner_(p)) { la = min(la, a); ha = max(ha, a); lb = min(lb, b); hb = max(hb, b); }
    }
    vec3 a = op_form_out_(sa.rgb / sa.a), b = op_form_out_(sb / sa.a);
    if (op_hold_ > 0.0 && ha.r >= la.r) { a = mix(a, clamp(a, la, ha), op_hold_); b = mix(b, clamp(b, lb, hb), op_hold_); }
    op_form_band_(a, b);
}
/* The same for a texel drawn by itself, e its word. */
void op_form_band_one_(uint e)
{
    if (!op_form_banded_()) return;
    vec3 a, b;
    op_form_rows_(e, a, b);
    op_form_band_(a, b);
}

/* How far the runs' bases are raised beside a highlight: the filter's result on
 * the unbounded and on the bounded stock colours of the texels in op_sh_e_. */
vec3 op_form_lift_(ivec2 at[OP_PICKS], float w[OP_PICKS])
{
    vec4 su = vec4(0.0);
    vec3 sb = vec3(0.0), lu = vec3(1e9), hu = vec3(-1e9), lb = vec3(1e9), hb = vec3(-1e9);
    OP_FORM_LOOP_(k, OP_PICKS, OP_PICKS, true) {
        const ivec2 p = at[k];
        const vec3 v = OP_TAP_FADE(op_form_base_(op_sh_e_(op_at_(p.x, p.y))).rgb), b = min(v, 1.0);
        su += vec4(op_form_lin_(v), 1.0) * w[k];
        sb += op_form_lin_(b) * w[k];
        if (op_hold_ > 0.0 && op_form_inner_(p)) { lu = min(lu, v); hu = max(hu, v); lb = min(lb, b); hb = max(hb, b); }
    }
    vec3 u = op_form_out_(su.rgb / su.a), b = op_form_out_(sb / su.a);
    if (op_hold_ > 0.0 && hu.r >= lu.r) { u = mix(u, clamp(u, lu, hu), op_hold_); b = mix(b, clamp(b, lb, hb), op_hold_); }
    return op_form_raise_(u, b);
}

#if OP_FORM_STOCK
/* The face's colour under a filter that looks at the texels, where no material
 * stands on it; the arguments are those of op_form_runs_ under a material,
 * below. The filter picks among the stock texels that are on, and the sum takes
 * their colours. */
vec4 op_form_runs_(bool filt, uint counts, vec2 f, vec2 px, int near, bool past, bool blended, bool cover, out float cov)
{
    cov = 1.0;
    if (!filt) return op_tap_base_();
    past = past && !cover;
#if OP_FORM_ODD_
    const vec2 fc = clamp(f, -0.5, 0.5);    /* op_texel()'s snap can name a texel whose edge the pixel has not reached */
#else
    const vec2 fc = f;
#endif
    op_tap_hi_ = op_tap_top_ = 1e9;
    uint e[OP_TEXELS], solid = 0u, stp = 0u;
    OpFormSum_ q = OpFormSum_(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
#define OP_M_(i, x, y) e[i] = op_form_read_(x, y); OP_SH_SET_(i, e[i]) \
    solid |= (e[i] & 0xFFFFu) != 0u ? 1u << i : 0u; stp |= blended ? ((e[i] >> 15) & 1u) << i : 0u; \
    op_form_count_(q, op_form_bit_(counts, i) ? op_form_tent_(f, ivec2(x, y)) : 0.0, op_form_alpha_(e[i]), op_form_bit_(stp, i));
    OP_FORM_EACH_(OP_M_)
#undef OP_M_
    const uint en = past ? op_form_read_near_() : e[near];
    const float an = op_form_alpha_(en);
    const bool set = cover ? q.m1 >= q.m0 : blended && (en & 0x8000u) != 0u, own = !((set ? q.w1 : q.w0) > 0.0);
    const uint on = solid & counts & (set ? stp : ~stp) & OP_FORM_ALL_;
    op_form_fill_(on);
    ivec2 at[OP_PICKS];
    float w[OP_PICKS];
    op_form_pick_(on, fc, px, at, w);
#ifdef OP_FORM_SHARE_
    float all = 0.0;
    OP_FORM_LOOP_(k, OP_PICKS, OP_PICKS, true) all += w[k];
    OP_FORM_LOOP_(k, OP_PICKS, OP_PICKS, true) w[k] /= all;
#endif
    vec4 sum = vec4(0.0);
    vec3 lo = vec3(1e9), hi = vec3(-1e9);
    vec3 sum2 = vec3(0.0), lo2 = lo, hi2 = hi;
    OP_FORM_LOOP_(k, OP_PICKS, OP_PICKS, true) {
        const uint ek = op_sh_e_(op_at_(at[k].x, at[k].y));
#if OP_FORM_LATE_
        vec3 c2;
        const vec3 c = op_form_texel_(ek, c2);
#else
        vec3 c, c2;
        op_form_rows_(ek, c, c2);
#endif
        sum2 += op_form_lin_(c2) * w[k];
        if (op_hold_ > 0.0 && op_form_inner_(at[k])) { lo2 = min(lo2, c2); hi2 = max(hi2, c2); }
        sum += vec4(op_form_lin_(c), 1.0) * w[k];
        if (op_hold_ > 0.0 && op_form_inner_(at[k])) { lo = min(lo, c); hi = max(hi, c); }
    }
    const float ws = set ? q.w1 : q.w0;
    const bool drawn = cover ? ws > 0.0 : an != 0.0;
    if (cover && drawn) cov = 1.0 - q.clear / (ws + q.clear);
#ifndef OP_FORM_SHARE_
    sum.rgb /= sum.a;
    sum2 /= sum.a;
#endif
    vec3 c = op_form_out_(sum.rgb);
    if (op_hold_ > 0.0 && hi.r >= lo.r) c = mix(c, clamp(c, lo, hi), op_hold_);
    vec3 c2 = op_form_out_(sum2);
    if (op_hold_ > 0.0 && hi.r >= lo.r) c2 = mix(c2, clamp(c2, lo2, hi2), op_hold_);
#if OP_FORM_LATE_
    c = op_form_shade_(c, c2);
#else
    c = OP_TAP_UNFADE(op_form_join_(c, c2));
#endif
    if (own) {
        op_form_band_one_(en);
        c = op_form_base_(en).rgb;
    }
    if (!drawn) return vec4(0.0);
    /* The class as the constant a texel of it has: the stages compare it, and the
     * quotient of the sums can miss 0.5 by a division's error. */
    return vec4(op_form_bound_(c), cover ? (set ? 0.5 : 1.0) : an);
}
#else
/* The face's colour under the filter function, cov its coverage. f and px as
 * op_filter takes them; counts a bit for each texel the face's bound keeps;
 * near the place of the nearest texel, or, with past, of the footprint's texel
 * nearest to it: on a terrain tile the nearest texel can be none of them
 * (ter_one_shade), it then gives the outline and the STP class of a face
 * without coverage, and where no texel round the pixel counts its own colour.
 *
 * The filter picks among the stock texels first, which gives the bases of the
 * runs (op_form_lift_, op_form_bands_). Then the material runs on every texel
 * for its alpha: which texels are on is what the material says, so that it can
 * make holes and paint over them. A texel that is not on takes the words and the
 * place of the nearest that is, centre to centre and the first in t's order
 * among equals. The filter picks again where these are not the stock texels, and
 * the material runs on the picks for its colour. A face without a filter takes
 * the last loop once. */
vec4 op_form_runs_(bool filt, uint counts, vec2 f, vec2 px, int near, bool past, bool blended, bool cover, out float cov)
{
    uint e[OP_TEXELS];
    uint on = 0u, en = 0u;
    bool set = false, own = false;
    float an = 0.0;
    vec3 r = vec3(0.0);
    OpFormSum_ q = OpFormSum_(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    int runs = 1;
    ivec2 at[OP_PICKS];
    float w[OP_PICKS];
    past = past && !cover;
    /* op_texel()'s snap can name a texel whose edge the pixel has not reached:
     * the filter gets the edge, the coverage the place itself. */
#if OP_FORM_ODD_
    const vec2 fc = clamp(f, -0.5, 0.5);
#else
    const vec2 fc = f;
#endif
    if (filt) {
        op_tap_hi_ = op_tap_top_ = 1e9;
        runs = OP_PICKS;
#define OP_M_(i, x, y) e[i] = op_form_read_(x, y);
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
        uint solid = 0u, stp = 0u;
#define OP_M_(i, x, y) solid |= (e[i] & 0xFFFFu) != 0u ? 1u << i : 0u; stp |= ((e[i] >> 15) & 1u) << i;
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
        if (!blended) stp = 0u;
        en = e[near];
        if (past) en = op_form_read_near_();
#define OP_M_(i, x, y) OP_SH_SET_(i, e[i])
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
        /* A stock colour is a texel of at most 1 times the pixel's light: only
         * where that is above the neutral light can a base pass 1, and where none
         * of the picks does the raise comes out 0. A negative weight asks for it
         * whatever the light, since the sum can then pass 1 by itself. */
        const bool hot = any(greaterThan(op_form_light_(), vec3(1.0)));
#if OP_FORM_ALPHA_KEPT
        /* The stock texture says which texels are on. */
#define OP_M_(i, x, y) op_form_count_(q, op_form_bit_(counts, i) ? op_form_tent_(f, ivec2(x, y)) : 0.0, op_form_alpha_(e[i]), op_form_bit_(stp, i));
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
        an = op_form_alpha_(en);
        set = cover ? q.m1 >= q.m0 : blended && (en & 0x8000u) != 0u;
        own = !((set ? q.w1 : q.w0) > 0.0);
        on = solid & counts & (set ? stp : ~stp) & OP_FORM_ALL_;
        op_form_fill_(on);
        op_form_pick_(on, fc, px, at, w);
        if (hot || op_neg_) {
            op_form_bands_(at, w);
            r = op_form_lift_(at, w);
        }
#else
        /* The material is asked once a texel whether it draws it, and on the very
         * base its colour run gets, since its answer may hang on the colour. So
         * the raise and the fog band's factors come first, from the filter's
         * result on the stock face; then the texels are asked; then the filter
         * picks among those that are on, where they are not the stock face's.
         *
         * The stock face has a result for each class a pixel can draw. Only a face
         * with coverage takes its class from the material's answers: round 0 is
         * the class less likely, where both can win and both have texels, round 1
         * the other one and the questions, round 2 the picture's own picks. The
         * questions stand in the round every pixel takes, so that a derivative in
         * the material is defined. */
        const uint have = solid & counts;
        uint four = 0u;
#define OP_M_(i, x, y) four |= op_form_bit_(counts, i) && op_form_tent_(f, ivec2(x, y)) > 0.0 ? 1u << i : 0u;
        OP_FORM_EACH_(OP_M_)
#undef OP_M_
        const bool can1 = (four & stp) != 0u, can0 = (four & ~stp) != 0u;
        const bool two = cover && can0 && can1 && (have & stp) != 0u && (have & ~stp) != 0u;
        const bool first = cover ? (two ? (en & 0x8000u) != 0u : can1 && (have & stp) != 0u) : blended && (en & 0x8000u) != 0u;
        /* The texel under the pixel where the face does not count it, or lies
         * past the footprint: it is drawn by itself, no filter's highlight
         * reaches it. */
        const bool lone = past || !op_form_bit_(counts, near);
        vec3 raise[2];
        raise[0] = raise[1] = vec3(0.0);
        op_form_band_(vec3(1.0), vec3(1.0));
        op_form_band_keep_(0);
        op_form_band_keep_(1);
        uint was = 0u;
        [[dont_unroll]] for (int k = 0; k < 3; k++) {
            if (k == 0 && !two) continue;
            if (k == 2 && set == first && on == was) {
#if OP_FORM_LOOPS
                op_form_copy_();
#endif
                break;
            }
            const bool cl = k == 0 ? !first : k == 1 ? first : set;
            const uint ok = k == 2 ? on : have & (cl ? stp : ~stp) & OP_FORM_ALL_;
            if (k == 1) was = ok;
#define OP_M_(i, x, y) OP_SH_SET_(i, e[i])
            OP_FORM_EACH_(OP_M_)
#undef OP_M_
            op_form_fill_(ok);
            op_form_pick_(ok, fc, px, at, w);
            if (k < 2 && ok != 0u && (hot || op_neg_)) {
                op_form_bands_(at, w);
                raise[cl ? 1 : 0] = op_form_lift_(at, w);
                op_form_band_keep_(cl ? 1 : 0);
            }
            if (k != 1) continue;
#if OP_FORM_LOOPS
#define OP_M_(i, x, y) OP_SH_SET_(i, e[i])
            OP_FORM_EACH_(OP_M_)
#undef OP_M_
#define OP_ASKED_(i) op_sh_e_(i)
#else
#define OP_ASKED_(i) e[min(i, OP_TEXELS - 1)]
#endif
            const bool extra = (op_form_quad_ || past) && !cover;     /* past by itself too: op_form_quad_ comes from another evaluation of the coordinate */
            const int asked = OP_TEXELS + (extra ? 1 : 0);
            uint live = 0u;
            OP_FORM_LOOP_(i, asked, OP_TEXELS + 1, i < OP_TEXELS || extra) {
                const bool self = i == OP_TEXELS;
                const ivec2 p = op_form_xy_(self ? near : i);
                const uint ei = self ? en : OP_ASKED_(i);
                const int c1 = op_form_bit_(stp, self ? near : i) ? 1 : 0;
                const bool by = self || (lone && !past && i == near);
                if (self) op_form_place_near_();
                else op_form_place_(p.x, p.y);
                if (by) op_form_band_one_(ei);
                else op_form_band_use_(c1);
                vec4 b = op_form_base_(ei);
                b.rgb = op_form_raised_(b.rgb, by ? vec3(0.0) : raise[c1]);
                op_tap_dead_ = false;
                const vec4 c = op_material(b);
                const float a = op_tap_dead_ ? 0.0 : op_form_result_(c).a;
                if (self ? past : !past && i == near) an = a;
                if (self) continue;
                live |= a != 0.0 ? 1u << i : 0u;
                op_form_count_(q, op_form_bit_(counts, i) ? op_form_tent_(f, p) : 0.0, a, op_form_bit_(stp, i));
            }
            set = cover ? q.m1 >= q.m0 : first;
            own = !((set ? q.w1 : q.w0) > 0.0);
            on = live & counts & (set ? stp : ~stp) & OP_FORM_ALL_;
        }
        r = raise[set ? 1 : 0];
        op_form_band_use_(set ? 1 : 0);
#endif
    }

    vec4 cn = vec4(0.0);
    vec4 sum = vec4(0.0);
    vec3 lo = vec3(1e9), hi = vec3(-1e9);
    OP_FORM_LOOP_(k, runs, OP_PICKS, k == 0 || filt) {
        vec4 b;
        op_tap_dead_ = false;
        const ivec2 p = at[k];
        if (filt && own) {
            if (past) op_form_place_near_();
            else op_form_place_(op_form_xy_(near).x, op_form_xy_(near).y);
            op_form_band_one_(en);
            b = op_form_base_(en);
            b.rgb = op_form_raised_(b.rgb, vec3(0.0));  /* the texel by itself: no filter's highlight reaches it */
        } else if (filt) {
            const int i = op_at_(p.x, p.y);
            const ivec2 s = op_form_xy_(op_form_from_(i));
            op_form_place_(s.x, s.y);
            b = op_form_base_(op_sh_e_(i));
            b.rgb = op_form_raised_(b.rgb, r);
        } else {
            b = op_tap_base_();
        }
        vec4 c = op_material(b);
        if (op_tap_dead_) c.a = 0.0;
        c = op_form_result_(c);
        if (k == 0) cn = c;
        if (filt) {
            sum += vec4(op_form_lin_(c.rgb), 1.0) * w[k];
            if (op_hold_ > 0.0 && op_form_inner_(p)) { lo = min(lo, c.rgb); hi = max(hi, c.rgb); }
        }
    }
    cov = 1.0;
    if (!filt) return cn;
    const float ws = set ? q.w1 : q.w0;
    const bool drawn = cover ? ws > 0.0 : an != 0.0;
    if (cover && drawn) cov = 1.0 - q.clear / (ws + q.clear);
    vec3 c;
    c = op_form_out_(sum.rgb / sum.a);
    if (op_hold_ > 0.0 && hi.r >= lo.r) c = mix(c, clamp(c, lo, hi), op_hold_);
    if (own) c = cn.rgb;
    if (!drawn) return vec4(0.0);
    return vec4(op_form_bound_(c), cover ? (set ? q.a1 : q.a0) / ws : an);
}
#endif
#endif

#endif /* OPENPETE_PSX_TAP_FORM_GLSL */
