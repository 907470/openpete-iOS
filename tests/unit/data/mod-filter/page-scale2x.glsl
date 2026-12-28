bool same(OpTexel a, OpTexel b) { return a.on && b.on && a.key == b.key; }

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel l = t[op_at(-1, 0)], r = t[op_at(1, 0)], u = t[op_at(0, -1)], d = t[op_at(0, 1)];
    ivec2 side = ivec2(f.x < 0.0 ? -1 : 1, f.y < 0.0 ? -1 : 1);     // the quarter the pixel lies in

    bool open   = !same(l, r) && !same(u, d);
    bool top    = side.x < 0 ? same(l, u) : same(r, u);
    bool bottom = side.x < 0 ? same(l, d) : same(r, d);

    at[0] = open && (side.y < 0 ? top : bottom) ? ivec2(side.x, 0) : ivec2(0, 0);
    w[0]  = 1.0;
}
