/* Sharp: squares whose edges are as wide as the slider says.
 *
 * f runs from one texel's centre to the next, so the edge between them lies at
 * 0.5. px says how many texels one pixel spans: a ramp of that width on the edge
 * is one pixel wide on the screen, and strength makes it narrower. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 wide = clamp(px, 0.0001, 1.0);            /* px can be 0 */
    vec2 ramp = clamp((f - 0.5) / wide + 0.5, 0.0, 1.0);
    vec2 g = mix(step(0.5, f), ramp, strength);

    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);
    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;
    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;
}
