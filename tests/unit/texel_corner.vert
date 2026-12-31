#version 450
#extension GL_GOOGLE_include_directive : require
#include "psx_texel_inset.glsl"
/* texel_corner_test's tiles: one corner, its coordinate in each form the test
 * judges. */
layout(location = 0) in vec4 inPos;     /* xy NDC, w view depth */
layout(location = 1) in vec2 inUV;      /* the tile's corner in the page, whole texels */
layout(location = 2) in vec2 inPacked;  /* the same through nr_uv_axis */
layout(location = 3) in uvec2 inLow;    /* the tile's lowest corner */
layout(location = 4) in vec3 inConstant; /* one coordinate over the whole tile: through nr_uv_axis, as it was, always moved */
layout(location = 0) out vec2 vShipped;
layout(location = 1) out vec2 vPacked;
layout(location = 2) out vec2 vPlain;
layout(location = 3) out vec2 vHalf;
layout(location = 4) out vec2 vOut;
layout(location = 5) flat out uvec2 vLow;
layout(location = 6) out vec3 vConstant;
layout(location = 7) flat out int vTexel;
void main()
{
    const vec2 step = op_texel_inset(mod(inUV, 32.0));
    gl_Position = vec4(inPos.xy * inPos.w, 0.5 * inPos.w, inPos.w);
    vShipped = inUV + step;
    vPacked = inPacked;
    vPlain = inUV;
    vHalf = inUV + 0.5 * step;
    vOut = inUV - step;
    vLow = inLow;
    vConstant = inConstant;
    vTexel = int(inConstant.y);
}
