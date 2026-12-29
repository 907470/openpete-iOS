// Every texel of a 4x4 footprint, by how near it lies and how alike its colour is to that of the nearest one:
// soft within a shape, firm at its outline.
void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    ivec2 n = ivec2(step(0.5, f));
    vec3 own = op_key_rgb(t[op_at(n.x, n.y)].key);
    for (int i = 0; i < OP_PICKS; i++) {
        at[i] = ivec2(i % 4 - 1, i / 4 - 1);
        vec2 d = vec2(at[i]) - f;
        float alike = 1.0 - distance(op_key_rgb(t[op_at(at[i].x, at[i].y)].key), own) / 1.7321;
        w[i] = exp(-2.0 * dot(d, d)) * alike * alike;
    }
}
