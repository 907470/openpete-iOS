// The Catmull-Rom bicubic filter (B = 0, C = 1/2): it passes through every texel's colour.
// Manifest: footprint 4x4, picks 16, sees nothing.
vec4 sharp_weights(float f)
{
    // The four weights along one axis, for the texels at -1, 0, 1 and 2.
    // f is the pixel's distance from texel 0. They always sum to 1.
    return vec4(
        ((-f + 2.0) * f - 1.0) * f,
        (3.0 * f - 5.0) * f * f + 2.0,
        ((-3.0 * f + 4.0) * f + 1.0) * f,
        (f - 1.0) * f * f) * 0.5;
}

void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec4 wx = sharp_weights(f.x);
    vec4 wy = sharp_weights(f.y);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            int i = y * 4 + x;
            at[i] = ivec2(x - 1, y - 1);
            w[i] = wx[x] * wy[y];
        }
    }
}
