/* N64: the corners of the triangle the pixel lies in, three texels and not four.
 *
 * The square between four centres is cut from (1, 0) to (0, 1). The third corner
 * is (0, 0) or (1, 1), whichever is on the pixel's side; the weights are the
 * pixel's place in the triangle. strength moves that place, as in soft.glsl. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 p = mix(step(0.5, f), f, strength);
    bool beyond = p.x + p.y > 1.0;                 /* past the cut */
    vec2 g = beyond ? 1.0 - p.yx : p;

    at[0] = beyond ? ivec2(1, 1) : ivec2(0, 0);  w[0] = 1.0 - g.x - g.y;
    at[1] = ivec2(1, 0);                         w[1] = g.x;
    at[2] = ivec2(0, 1);                         w[2] = g.y;
}
