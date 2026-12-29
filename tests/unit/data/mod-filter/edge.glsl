// footprint = "5x5", picks = 4, sees = "texels", turned = true
float apart(OpTexel a, OpTexel b)
{
    vec3 d = abs(op_key_rgb(a.key) - op_key_rgb(b.key));
    return dot(d, vec3(0.299, 0.587, 0.114));
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel e = t[op_at(0, 0)], r = t[op_at(1, 0)], d = t[op_at(0, 1)], c = t[op_at(1, 1)];

    // How much changes along the diagonal that cuts this corner off, and across it.
    float along  = apart(e, t[op_at(1, -1)]) + apart(e, t[op_at(-1, 1)])
                 + apart(c, t[op_at(0, 2)])  + apart(c, t[op_at(2, 0)]) + 4.0 * apart(d, r);
    float across = apart(d, t[op_at(-1, 0)]) + apart(d, t[op_at(1, 2)])
                 + apart(r, t[op_at(2, 1)])  + apart(r, t[op_at(0, -1)]) + 4.0 * apart(e, c);
    bool cut = r.on && d.on && e.key != r.key && e.key != d.key && along < across;

    // The corner beyond x + y = 0.5 goes to the nearer-coloured neighbour, to both when equal.
    float soft = max(0.5 * (px.x + px.y), 0.001);
    float over = cut ? smoothstep(0.5 - soft, 0.5 + soft, f.x + f.y) : 0.0;
    float er = apart(e, r), ed = apart(e, d);
    float right = er < ed ? 1.0 : (er > ed ? 0.0 : 0.5);

    float away = smoothstep(1.0, 2.0, max(px.x, px.y));
    at[0] = ivec2(0, 0);  w[0] = mix(1.0 - over,           (1.0 - f.x) * (1.0 - f.y), away);
    at[1] = ivec2(1, 0);  w[1] = mix(over * right,         f.x * (1.0 - f.y),         away);
    at[2] = ivec2(0, 1);  w[2] = mix(over * (1.0 - right), (1.0 - f.x) * f.y,         away);
    at[3] = ivec2(1, 1);  w[3] = mix(0.0,                  f.x * f.y,                 away);
}
