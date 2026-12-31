#version 450
#extension GL_GOOGLE_include_directive : require
#include "psx_texel.glsl"
/* A bit per form whose texel lies outside the tile, on an axis with a gradient, and
 * three for a coordinate constant over the tile whose texel is not the one it
 * names. */
layout(location = 0) in vec2 vShipped;
layout(location = 1) in vec2 vPacked;
layout(location = 2) in vec2 vPlain;
layout(location = 3) in vec2 vHalf;
layout(location = 4) in vec2 vOut;
layout(location = 5) flat in uvec2 vLow;
layout(location = 6) in vec3 vConstant;
layout(location = 7) flat in int vTexel;
layout(location = 0) out uint outBits;

/* 1 where texel t is outside the tile's art, 31 texels a side, on an axis of
 * gradient g that runs. */
uint outside(ivec2 t, vec2 g)
{
    const ivec2 d = t - ivec2(vLow);
    const bvec2 runs = greaterThanEqual(g, vec2(OP_TEXEL_FLAT));
    return (runs.x && (d.x < 0 || d.x > 30)) || (runs.y && (d.y < 0 || d.y > 30)) ? 1u : 0u;
}

/* The bit of coordinate uv through the shipped pick. */
uint pick(vec2 uv)
{
    const vec2 g = op_texel_grad(uv);
    return outside(op_texel(uv, g), g);
}

void main()
{
    /* The shipped corners under a constant-axis bound of 1/256 texel a pixel. */
    const vec2 g = op_texel_grad(vShipped);
    const vec2 wide = vShipped + mix(vec2(0.0), vec2(OP_TEXEL_SNAP), lessThan(g, vec2(1.0 / 256.0)));
    /* The constant coordinate without op_texel, and its moved forms through it. */
    const uvec2 off = uvec2(notEqual(ivec2(vConstant.xy), ivec2(vTexel)));
    const uvec2 snap = uvec2(notEqual(op_texel(vConstant.xz, op_texel_grad(vConstant.xz)), ivec2(vTexel)));
    outBits = 0x80000000u | pick(vShipped) | pick(vPacked) << 1 | (off.x | snap.x) << 2 | pick(vPlain) << 3 |
              pick(vHalf) << 4 | pick(vOut) << 5 | outside(ivec2(wide), g) << 6 | off.y << 7 | snap.y << 8;
}
