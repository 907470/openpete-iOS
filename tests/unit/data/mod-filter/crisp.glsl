// Scale2x. The texel under the pixel is cut into four quarters. A quarter takes the colour of the two
// neighbours it touches when those two are equal and each differs from the neighbour across the texel.

bool crisp_same(OpTexel a, OpTexel b)
{
    return a.on && b.on && a.key == b.key;
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel l = t[op_at(-1, 0)];
    OpTexel r = t[op_at( 1, 0)];
    OpTexel u = t[op_at( 0, -1)];
    OpTexel d = t[op_at( 0, 1)];

    // Which quarter: the neighbours it touches are (side.x, 0) and (0, side.y).
    ivec2 side = ivec2(f.x < 0.0 ? -1 : 1, f.y < 0.0 ? -1 : 1);

    // Both pairs across the texel must differ; then at most the corners of one diagonal can match.
    bool open = !crisp_same(l, r) && !crisp_same(u, d);
    bool top = side.x < 0 ? crisp_same(l, u) : crisp_same(r, u);
    bool bottom = side.x < 0 ? crisp_same(l, d) : crisp_same(r, d);
    bool take = open && (side.y < 0 ? top : bottom);

    // At a pixel per texel and beyond, a quarter is smaller than a pixel and would only flicker.
    take = take && max(px.x, px.y) <= 1.0;

    // The two neighbours have one key but may be lit differently: return the nearer.
    ivec2 beside = abs(f.x) >= abs(f.y) ? ivec2(side.x, 0) : ivec2(0, side.y);

    at[0] = take ? beside : ivec2(0, 0);
    w[0] = 1.0;
}
