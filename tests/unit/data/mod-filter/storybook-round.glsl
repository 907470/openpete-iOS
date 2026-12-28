// Storybook, characters: diagonal edges become straight slopes, everything else a smooth mix.
//
// Written for the corner (1, 1). The four texels round that corner form a square. When the colours run
// along one of its diagonals the square is split there into two triangles, and each triangle is mixed from
// its own three texels. On the sides of the square both cases give the same mix, so squares join without a
// seam. The rule stays the same when x and y change places; without that, turning would make a pinwheel.

// How far apart two colours are, 0 to 1. A pair with a hole in it says nothing.
float apart(OpTexel a, OpTexel b)
{
    vec3 d = abs(op_key_rgb(a.key) - op_key_rgb(b.key));
    return (a.on && b.on) ? dot(d, vec3(0.3, 0.5, 0.2)) : 0.0;
}

// 0 to 1 over the distance between two texels, steeper than a straight line, exactly 0.5 half way.
float ramp(float x, float halfwidth)
{
    return smoothstep(0.5 - halfwidth, 0.5 + halfwidth, x);
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel own  = t[op_at(0, 0)];
    OpTexel r    = t[op_at(1, 0)];
    OpTexel d    = t[op_at(0, 1)];
    OpTexel far  = t[op_at(1, 1)];

    // Colour change along each diagonal, over the square and the texels next to it.
    float alongSides = 4.0 * apart(r, d)
                     + apart(own, t[op_at(1, -1)]) + apart(own, t[op_at(-1, 1)])
                     + apart(far, t[op_at(2, 0)])  + apart(far, t[op_at(0, 2)]);
    float alongOwn   = 4.0 * apart(own, far)
                     + apart(r, t[op_at(0, -1)])   + apart(r, t[op_at(2, 1)])
                     + apart(d, t[op_at(-1, 0)])   + apart(d, t[op_at(1, 2)]);

    float step1 = max(px.x, px.y);
    float half1 = clamp(0.5 * step1, 0.35, 0.5);
    float small = smoothstep(1.0, 2.0, step1);

    // Plain mix.
    vec2 g = vec2(ramp(f.x, half1), ramp(f.y, half1));
    vec4 plain = vec4((1.0 - g.x) * (1.0 - g.y), g.x * (1.0 - g.y), (1.0 - g.x) * g.y, g.x * g.y);

    // Split from r to d: this texel's corner is cut off.
    float s   = f.x + f.y;
    float cut = ramp(s, half1);
    vec4 cutOff = vec4(1.0 - cut, cut * f.x / max(s, 0.0001), cut * f.y / max(s, 0.0001), 0.0);

    // Split from own to far: this texel reaches over the corner.
    float hi    = max(f.x, f.y);
    float lo    = min(f.x, f.y);
    float side  = ramp(hi - lo, half1);
    float over  = lo / max(1.0 - hi + lo, 0.0001);
    vec4 reach  = vec4((1.0 - side) * (1.0 - over),
                       f.x > f.y ? side : 0.0,
                       f.x > f.y ? 0.0 : side,
                       (1.0 - side) * over);

    const float SURE = 0.0817;      // two diagonals closer than this are no edge
    vec4 m = plain;
    if (alongSides + SURE < alongOwn) m = cutOff;
    if (alongOwn + SURE < alongSides) m = reach;

    // Seen smaller than it is, single texels would flicker: go over to the plain mix.
    m = mix(m, plain, small);

    at[0] = ivec2(0, 0);  w[0] = m.x;
    at[1] = ivec2(1, 0);  w[1] = m.y;
    at[2] = ivec2(0, 1);  w[2] = m.z;
    at[3] = ivec2(1, 1);  w[3] = m.w;
}
