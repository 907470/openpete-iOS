// Three-point filter of the Nintendo 64.
//
// The square between four texels is cut from the upper right texel (1, 0) to
// the lower left one (0, 1). A pixel mixes the three corners of its triangle:
// those two, and the one of (0, 0) and (1, 1) that lies on its side of the cut.
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    float past = f.x + f.y - 1.0;   // above 0 on the side of (1, 1)
    bool lower = past > 0.0;

    at[0] = lower ? ivec2(1, 1) : ivec2(0, 0);
    at[1] = ivec2(1, 0);
    at[2] = ivec2(0, 1);

    w[0] = abs(past);
    w[1] = lower ? 1.0 - f.y : f.x;
    w[2] = lower ? 1.0 - f.x : f.y;
}
