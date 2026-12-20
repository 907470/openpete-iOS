#version 450
#extension GL_GOOGLE_include_directive : require
#include "psx_viewz.glsl"
#include "psx_key_contest.glsl"

/* Opaque depth from the terrain key image, for the shadow decals when the
 * WORLD-opaque depth pre-pass is off.
 *
 * The terrain key pass writes, beside each key, the true view-Z of the face
 * that owns the pixel and its class byte (op_key_attr_store) into the key
 * image's colour. This full-target pass turns that colour into depth in the
 * pre-pass encoding (prepass.vert: z = 1 - 1/vz, a FORWARD target), texel for
 * texel, so shadow_decal.frag and shadow_decal_tex.frag read it at set 0
 * exactly as they read the pre-pass. A texel without an owner (class byte
 * OP_KEY_CLASS_NONE: the clear, nothing keyed there) takes the pre-pass far
 * backstop's view-Z, the value the pre-pass leaves where no WORLD face
 * covers. The pipeline compares ALWAYS and writes no colour. */

layout(set = 0, binding = 0) uniform sampler2D uKeyAttr;   /* terrain key image colour */

layout(location = 0) in vec2 vUV;      /* unused: the texel comes from gl_FragCoord */
layout(location = 1) in vec4 vColor;   /* unused */

layout(location = 0) out vec4 outColor;

/* The pre-pass far backstop's view-Z (NR_PREPASS_BACKSTOP_VZ). */
const float BACKSTOP_VZ = 4091956.75;

void main()
{
    vec4 c = texelFetch(uKeyAttr, ivec2(gl_FragCoord.xy), 0);
    float vz = op_key_attr_class(c) >= OP_KEY_CLASS_NONE - 0.5 ? BACKSTOP_VZ
                                                               : max(op_key_attr_z(c), 1.0);
    gl_FragDepth = 1.0 - 1.0 / vz;
    outColor = vec4(0.0);
}
