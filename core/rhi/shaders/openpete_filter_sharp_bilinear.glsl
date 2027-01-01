/* The texture filter "sharp-bilinear" (core/mods/mod_filter_builtin.c): bilinear
 * squeezed into the last pixel before a texel's edge.
 *
 * f runs from one texel's centre to the next, so the edge between them lies at
 * 0.5. px says how many texels one pixel spans; the ramp from one colour to the
 * other is made that wide and stands on the edge. At 1 texel to a pixel the ramp
 * is the whole way and the filter is bilinear; beyond that it stays so. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 wide = clamp(px, 0.0001, 1.0);            /* px can be 0 */
    vec2 s = clamp((f - 0.5) / wide + 0.5, 0.0, 1.0);

    at[0] = ivec2(0, 0);  w[0] = (1.0 - s.x) * (1.0 - s.y);
    at[1] = ivec2(1, 0);  w[1] = s.x * (1.0 - s.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - s.x) * s.y;
    at[3] = ivec2(1, 1);  w[3] = s.x * s.y;
}
