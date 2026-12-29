bool same(OpTexel a, OpTexel b) { return a.on && b.on && a.key == b.key; }

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel here = t[op_at(0, 0)], right = t[op_at(1, 0)], down = t[op_at(0, 1)];
    float soft = max(0.5 * (px.x + px.y), 0.0001);                  // an edge one pixel wide
    float cut  = smoothstep(-soft, soft, f.x + f.y - 0.6);          // f.x + f.y is 1 in the corner

    w[0] = 1.0;                                                     // the texel itself
    if (same(right, down) && !same(here, right)) { at[1] = ivec2(1, 0);  w[1] = cut;  w[0] = 1.0 - cut; }
}
