// Mitchell and Netravali's bicubic filter, B = C = 1/3.
// Manifest: footprint 4x4, picks 16, sees nothing.
vec4 smooth_weights(float f)
{
    // The four weights along one axis, for the texels at -1, 0, 1 and 2.
    // f is the pixel's distance from texel 0. They always sum to 1.
    return vec4(
        ((-7.0 * f + 15.0) * f - 9.0) * f + 1.0,
        (21.0 * f - 36.0) * f * f + 16.0,
        ((-21.0 * f + 27.0) * f + 9.0) * f + 1.0,
        (7.0 * f - 6.0) * f * f) / 18.0;
}

void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec4 wx = smooth_weights(f.x);
    vec4 wy = smooth_weights(f.y);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            int i = y * 4 + x;
            at[i] = ivec2(x - 1, y - 1);
            w[i] = wx[x] * wy[y];
        }
    }
}
