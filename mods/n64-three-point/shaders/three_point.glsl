/* Three-point: the corners of the triangle the pixel lies in.
 *
 * The square between the centres of four texels is cut from (1, 0) to (0, 1).
 * Two corners are the same for both halves; the third is (0, 0) or (1, 1),
 * whichever is on the pixel's side. The weights are the pixel's place in the
 * triangle: 1 at a corner, 0 on the side across from it. They meet on the cut,
 * where the third corner weighs nothing. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    bool beyond = f.x + f.y > 1.0;                 /* past the cut */
    vec2 g = beyond ? 1.0 - f.yx : f;

    at[0] = beyond ? ivec2(1, 1) : ivec2(0, 0);  w[0] = 1.0 - g.x - g.y;
    at[1] = ivec2(1, 0);                         w[1] = g.x;
    at[2] = ivec2(0, 1);                         w[2] = g.y;
}
