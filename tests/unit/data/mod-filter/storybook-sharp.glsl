// Storybook, ground: the Catmull-Rom curve over 4x4 texels, without the four outer corners, whose weight
// is never above 0.004. The four texels round the pixel are always named, so that `hold` sees all of them.

// The curve's weights for the texels at -1, 0, 1 and 2, for a place x between 0 and 1.
vec4 curve(float x)
{
    float x2 = x * x;
    float x3 = x2 * x;
    return vec4(-0.5 * x + x2 - 0.5 * x3,
                1.0 - 2.5 * x2 + 1.5 * x3,
                0.5 * x + 2.0 * x2 - 1.5 * x3,
                -0.5 * x2 + 0.5 * x3);
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    // Seen smaller than it is, sharpening flickers: go over to the straight mix, which has no negative weight.
    float small = smoothstep(1.0, 2.0, max(px.x, px.y));
    vec4 a = mix(curve(f.x), vec4(0.0, 1.0 - f.x, f.x, 0.0), small);
    vec4 b = mix(curve(f.y), vec4(0.0, 1.0 - f.y, f.y, 0.0), small);

    at[0]  = ivec2( 0,  0);  w[0]  = a.y * b.y;
    at[1]  = ivec2( 1,  0);  w[1]  = a.z * b.y;
    at[2]  = ivec2( 0,  1);  w[2]  = a.y * b.z;
    at[3]  = ivec2( 1,  1);  w[3]  = a.z * b.z;
    at[4]  = ivec2( 0, -1);  w[4]  = a.y * b.x;
    at[5]  = ivec2( 1, -1);  w[5]  = a.z * b.x;
    at[6]  = ivec2( 0,  2);  w[6]  = a.y * b.w;
    at[7]  = ivec2( 1,  2);  w[7]  = a.z * b.w;
    at[8]  = ivec2(-1,  0);  w[8]  = a.x * b.y;
    at[9]  = ivec2(-1,  1);  w[9]  = a.x * b.z;
    at[10] = ivec2( 2,  0);  w[10] = a.w * b.y;
    at[11] = ivec2( 2,  1);  w[11] = a.w * b.z;
}
