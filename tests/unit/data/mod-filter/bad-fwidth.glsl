// Hard squares whose borders are one pixel wide, whatever the size of a texel.
float ramp(float f, float px) { return clamp((f - 0.5) / max(px, 1e-4) + 0.5, 0.0, 1.0); }

void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 near = vec2(ramp(f.x, fwidth(f.x)), ramp(f.y, fwidth(f.y)));
    vec2 g = mix(near, f, smoothstep(1.0, 2.0, max(px.x, px.y)));
    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);
    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;
    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;
}
