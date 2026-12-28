// Data-dependent triangulation: the square between four texel centres is cut in two
// triangles along the diagonal whose ends are more alike.
float apart(OpTexel a, OpTexel b)
{
    vec3 d = op_key_rgb(a.key) - op_key_rgb(b.key);
    return dot(abs(d), vec3(0.299, 0.587, 0.114));
}

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel a = t[op_at(0, 0)], b = t[op_at(1, 0)], c = t[op_at(0, 1)], d = t[op_at(1, 1)];
    vec2 g = clamp((f - 0.5) * 2.0 + 0.5, 0.0, 1.0);   // steeper than the plain mix

    if (t[op_at(int(f.x + 0.5), int(f.y + 0.5))].key == a.key) g *= 0.9;
    vec4 tri;                                          // weights of a, b, c, d
    if (apart(a, d) <= apart(b, c))                    // cut from a to d
        tri = g.x > g.y ? vec4(1.0 - g.x, g.x - g.y, 0.0, g.y)
                        : vec4(1.0 - g.y, 0.0, g.y - g.x, g.x);
    else                                               // cut from b to c
        tri = g.x + g.y < 1.0 ? vec4(1.0 - g.x - g.y, g.x, g.y, 0.0)
                              : vec4(0.0, 1.0 - g.y, 1.0 - g.x, g.x + g.y - 1.0);

    vec4 plain = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    vec4 m = mix(tri, plain, smoothstep(1.0, 2.0, max(px.x, px.y)));

    at[0] = ivec2(0, 0);  w[0] = m.x;
    at[1] = ivec2(1, 0);  w[1] = m.y;
    at[2] = ivec2(0, 1);  w[2] = m.z;
    at[3] = ivec2(1, 1);  w[3] = m.w;
}
