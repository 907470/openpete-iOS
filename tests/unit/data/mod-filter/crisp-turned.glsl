// Scale2x, written for the quarter towards (1, 1); the engine turns the texels.

bool crisp_turned_same(OpTexel a, OpTexel b)
{
    return a.on && b.on && a.key == b.key;
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel l = t[op_at(-1, 0)];
    OpTexel r = t[op_at( 1, 0)];
    OpTexel u = t[op_at( 0, -1)];
    OpTexel d = t[op_at( 0, 1)];

    bool take = crisp_turned_same(r, d) && !crisp_turned_same(l, r) && !crisp_turned_same(u, d);

    // At a pixel per texel and beyond, a quarter is smaller than a pixel and would only flicker.
    take = take && max(px.x, px.y) <= 1.0;

    // The two neighbours have one key but may be lit differently: return the nearer.
    ivec2 beside = f.x >= f.y ? ivec2(1, 0) : ivec2(0, 1);

    at[0] = take ? beside : ivec2(0, 0);
    w[0] = 1.0;
}
