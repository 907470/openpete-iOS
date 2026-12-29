// Catmull-Rom over texels -1 to 2 of the turned footprint, without (2, 2), which "5x5" lacks.
vec4 cubic(float x)
{
    float x2 = x * x, x3 = x2 * x;
    return vec4(-0.5 * x + x2 - 0.5 * x3,
                1.0 - 2.5 * x2 + 1.5 * x3,
                0.5 * x + 2.0 * x2 - 1.5 * x3,
                -0.5 * x2 + 0.5 * x3);
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    float away = smoothstep(1.0, 2.0, max(px.x, px.y));
    vec4 cx = mix(cubic(f.x), vec4(0.0, 1.0 - f.x, f.x, 0.0), away);
    vec4 cy = mix(cubic(f.y), vec4(0.0, 1.0 - f.y, f.y, 0.0), away);
    for (int i = 0; i < OP_PICKS; i++) {
        int x = i % 4, y = i / 4;
        at[i] = ivec2(x - 1, y - 1);
        w[i]  = cx[x] * cy[y];
    }
}
