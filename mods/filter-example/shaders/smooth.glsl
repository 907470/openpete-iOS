/* Bilinear: the four texels round the pixel, each by how near its centre is.
 *
 * f is the pixel's place from the centre of texel (0, 0), in texels, 0 to 1 in
 * both directions; px, how far the texture moves from one pixel to the next,
 * is not needed. at names the texels, w their weights. */
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    at[0] = ivec2(0, 0);  w[0] = (1.0 - f.x) * (1.0 - f.y);
    at[1] = ivec2(1, 0);  w[1] = f.x * (1.0 - f.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - f.x) * f.y;
    at[3] = ivec2(1, 1);  w[3] = f.x * f.y;
}
