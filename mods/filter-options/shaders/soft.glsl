/* Soft: bilinear, drawn back towards the nearest texel by the slider.
 *
 * step(0.5, f) is 0 or 1, the centre of the nearest texel; f is the pixel's own
 * place. strength, from the player's settings, goes from the one to the other. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 g = mix(step(0.5, f), f, strength);

    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);
    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;
    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;
}
