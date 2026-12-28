// Three-point filter with the cut along the other diagonal.
//
// The square between four texels is cut from the upper left texel (0, 0) to
// the lower right one (1, 1). A pixel mixes those two, and the one of (1, 0)
// and (0, 1) that lies on its side of the cut.
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    float side = f.x - f.y;         // above 0 on the side of (1, 0)
    bool right = side > 0.0;

    at[0] = right ? ivec2(1, 0) : ivec2(0, 1);
    at[1] = ivec2(0, 0);
    at[2] = ivec2(1, 1);

    w[0] = abs(side);
    w[1] = 1.0 - max(f.x, f.y);
    w[2] = min(f.x, f.y);
}
