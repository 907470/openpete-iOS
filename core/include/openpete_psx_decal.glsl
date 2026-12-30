/* openpete_psx_decal.glsl - the material contract for moby drop-shadows.
 *
 * Same mod-facing function as openpete_psx_material.glsl: the engine owns
 * main(), the mod supplies op_material(base).
 *
 *     #version 450
 *     #extension GL_GOOGLE_include_directive : require
 *     #include "openpete_psx_decal.glsl"
 *
 *     layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint; };
 *
 *     vec4 op_material(vec4 base) { return vec4(base.rgb * tint.rgb, base.a); }
 *
 * A separate include because the draw path differs. Moby drop-shadows are
 * flat fans drawn with the depth test off; their fragment stage decides per
 * pixel whether the shadow is occluded by reconstructing the terrain's
 * world height from the opaque depth pre-pass and rejecting walls, steep
 * faces, raised platforms in front, and any terrain nearer than the fan
 * when the camera is under the fan's plane. That path has its own vertex stage,
 * push block and samplers. A mod that writes one op_material() can be
 * pointed at either contract.
 *
 * main() applies the occlusion verdict before op_material() runs; a
 * material cannot paint a shadow through a wall.
 *
 * Under the texture filter op_material() runs once per filter tap, as in
 * openpete_psx_material.glsl: op_uv() lies in the run's texel, base
 * is that texel's, and op_uv_exact() is the pixel's own position. The sprite
 * fades out at its transparent texels: main() scales the blended result by
 * the share of the runs that drew, so a material scales nothing. The source
 * is compiled once more with OP_SCENE_FILT defined for it, and with
 * OP_FILTER_FORM besides where the filter is one a mod supplies
 * (psx_tap_form.glsl).
 *
 * Reserved for the engine: push constants, sets 0-1, input locations 0-2.
 * The material's own uniform block is set 3 binding 1 (std140). */

#ifndef OPENPETE_PSX_DECAL_GLSL
#define OPENPETE_PSX_DECAL_GLSL

/* Defined where op_uv_exact() exists, for a source that also compiles against
 * an SDK without it. */
#define OP_HAS_UV_EXACT 1

#include "psx_key_contest.glsl"
#include "depth_slope.glsl"
#include "shadow_circle.glsl"

layout(set = 0, binding = 0) uniform sampler2D  op_opaque_depth; /* terrain-opaque pre-pass */

/* Engine-selected scene depth convention of the fan's own gl_FragCoord.z
 * (reversed 1/vz or forward 1 - 1/vz). The stored value is not an
 * interface; op_viewz_scene returns the fan's view-Z. */
layout(constant_id = 0) const bool OP_DEPTH_REVERSED = false;
/* The earlier name of OP_DEPTH_REVERSED, kept for shaders written against
 * it; it reads the pipeline's own depth convention. */
#define OP_DEPTH_AFFINE OP_DEPTH_REVERSED
layout(set = 1, binding = 0) uniform usampler2D op_vram;         /* R16_UINT 1024x512       */
layout(set = 1, binding = 1) uniform sampler2D  op_terrain_key;  /* terrain og-key image    */

layout(push_constant) uniform OP_DECAL_PC {
    float col0x, col0y, col0z;   /* camera rows 4096^2 * C^-1 (world reconstruct) */
    float col1x, col1y, col1z;
    float col2x, col2y, col2z;
    float cam_pos_up;            /* camera world height (the game's z field) */
    float ofx, ofy, h;           /* GTE projection registers */
    float wall_height;           /* height slack above ground before "wall" */
    float steep_nup;             /* |up normal| below which a surface is a wall face */
    float mode;                  /* 0 = draw all (band), 1 = height and steepness test */
    float band;                  /* fallback view-Z band (mode 0) */
    float plat_eps;              /* raised occluder in front: min rise above the plane */
    float plat_slack;            /* raised occluder in front: view-Z slack */
    float uax, ubx, vay, vby;    /* PSX screen -> pre-pass uv affine */
    float pvw, pvh;              /* pre-pass raster extent within the depth image */
    float fax, fbx, fay, fby;    /* gl_FragCoord -> PSX screen affine, this pass */
    int   tpage;                 /* texture page origin, x | y << 10 */
    int   clut;                  /* CLUT origin x | y << 10, bpp code << 20 */
    float key_contest;           /* 1 = op_terrain_key holds this target's keys; unread */
} op_pc;

/* The material block is 30 floats + 2 ints = 128 bytes, the guaranteed
 * maxPushConstantsSize. key_contest follows the earlier block at the end;
 * the engine's occlusion test does not read it. VRAM coordinates are 10 bits of
 * x (0..1023) and 9 bits of y (0..511), and the bpp code is 2 bits, so the
 * five PSX material fields ride two words and leave room for the affine. */
int op_tpage_x() { return  op_pc.tpage        & 0x3FF; }
int op_tpage_y() { return (op_pc.tpage >> 10) & 0x1FF; }
int op_clut_x()  { return  op_pc.clut         & 0x3FF; }
int op_clut_y()  { return (op_pc.clut  >> 10) & 0x1FF; }
int op_bpp()     { return 4 << ((op_pc.clut >> 20) & 3); }   /* 0/1/2 -> 4/8/16 */

layout(location = 0) in vec2 vUV;
#ifdef OP_SCENE_FILT
/* vUV, or in a filter run the coordinate of the run's texel. */
vec2 op_run_uv_ = vUV;
#define OP_RUN_UV_ op_run_uv_
#else
#define OP_RUN_UV_ vUV
#endif
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float op_vkoff;   /* the fan triangle's slot key; below 0 = a circle */

/* Texel coords within the texture page; in a filter run the run's texel. */
vec2 op_uv() { return OP_RUN_UV_; }
/* The same of the pixel itself, in every run: without a filter, op_uv(). */
vec2 op_uv_exact() { return vUV; }

/* ---- PSX VRAM decode ------------------------------------------------ */
uint  op_vram_at(int x, int y) { return texelFetch(op_vram, ivec2(x, y), 0).r; }
#ifdef OP_FILTER_FORM
#include "psx_clut.glsl"      /* op_decode555 and op_clut_index */
#include "psx_hq_fog.glsl"
#else
float op_expand5(uint v) { return float((v << 3) | (v >> 2)) / 255.0; }
vec4  op_decode555(uint p)
{
    if (p == 0u) return vec4(0.0);                /* PSX transparent sentinel */
    return vec4(op_expand5( p        & 31u),
                op_expand5((p >> 5)  & 31u),
                op_expand5((p >> 10) & 31u),
                1.0 - 0.5 * float((p >> 15) & 1u));
}
#endif
uint op_decal_word(int u, int v)
{
    int tx = op_tpage_x(), ty = op_tpage_y();
    int bpp = op_bpp();
    if (bpp == 16) {
        return op_vram_at(tx + u, ty + v);
    } else if (bpp == 8) {
        uint word = op_vram_at(tx + (u >> 1), ty + v);
        uint idx  = (word >> (8 * (u & 1))) & 0xFFu;
        return op_vram_at(op_clut_x() + int(idx), op_clut_y());
    } else { /* 4bpp */
        uint word = op_vram_at(tx + (u >> 2), ty + v);
        uint nib  = (word >> (4 * (u & 3))) & 0xFu;
        return op_vram_at(op_clut_x() + int(nib), op_clut_y());
    }
}

#ifdef OP_SCENE_FILT
/* The texel filter of the shadow sprite (psx_filter_scene.glsl), its page,
 * CLUT and depth this draw's. */
#define u_vram op_vram
#define OP_SF_PAGE ivec2(op_tpage_x(), op_tpage_y())
#define OP_SF_CLUT ivec2(op_clut_x(), op_clut_y())
#define OP_SF_BPP op_bpp()
#include "psx_filter_scene.glsl"
#undef u_vram
/* A shadow has no distance fade. */
#define OP_TAP_MAX 4
#define OP_TAP_FADE(c) (c)
#define OP_TAP_UNFADE(c) (c)
#include "psx_tap_run.glsl"
/* The upper bound of a modulated colour. */
#define OP_HI_ op_tap_hi_
#else
#define OP_HI_ 1.0
#endif

/* The stock shadow colour: sprite texel * vertexColour / 128, or under the high
 * shadow quality the smooth circle's colour in the texel's place. Alpha 0 is
 * the transparent sentinel; main() discards it, otherwise the whole fan
 * quad would paint. */
vec4 op_decal_shade()
{
    vec4 c = op_circle_on(op_vkoff) ? op_circle_texel(vUV, op_vkoff)
                                    : op_decode555(op_decal_word(int(OP_RUN_UV_.x), int(OP_RUN_UV_.y)));
    if (c.a == 0.0) return c;
    return vec4(clamp(c.rgb * vColor.rgb * (255.0 / 128.0), 0.0, OP_HI_), c.a);
}

/* ---- world reconstruction ------------------------------------------- */
float op_viewz_scene(float d)
{
    return OP_DEPTH_REVERSED ? 1.0 / max(d, 1e-12) : 1.0 / max(1.0 - d, 1e-9);
}
float op_viewz_prepass(float d) { return 1.0 / max(1.0 - d, 1e-9); }

vec2 op_screen_of_texel(ivec2 t)
{
    return vec2(((float(t.x) + 0.5) / op_pc.pvw - op_pc.ubx) / op_pc.uax,
                ((float(t.y) + 0.5) / op_pc.pvh - op_pc.vby) / op_pc.vay);
}
/* Camera-relative world position of screen point s at view-Z vz:
 * (V2, -V0, -V1), world up in .z. */
vec3 op_world_at(vec2 s, float vz)
{
    float M1 = (s.x - op_pc.ofx) * vz / op_pc.h;
    float M2 = (s.y - op_pc.ofy) * vz / op_pc.h;
    float M3 = vz;
    float V0 = (op_pc.col0x * M1 + op_pc.col0y * M2 + op_pc.col0z * M3) / 4096.0;
    float V1 = (op_pc.col1x * M1 + op_pc.col1y * M2 + op_pc.col1z * M3) / 4096.0;
    float V2 = (op_pc.col2x * M1 + op_pc.col2y * M2 + op_pc.col2z * M3) / 4096.0;
    return vec3(V2, -V0, -V1);
}
vec3 op_world_of_texel(ivec2 t)
{
    return op_world_at(op_screen_of_texel(t),
                       op_viewz_prepass(texelFetch(op_opaque_depth, t, 0).r));
}
/* Whether the camera lies under the plane of the fan triangle this fragment
 * rasterizes: the screen derivatives of the fan's camera-relative position
 * span the plane, their cross product turned up is its normal n, and the
 * camera (the origin) is under it when dot(n, p) > 0. Evaluated before any
 * discard, so the derivatives see the whole 2x2 quad. */
bool op_camera_below_fan(vec2 s, float fanViewZ)
{
    vec3 p = op_world_at(s, fanViewZ);
    vec3 n = cross(dFdx(p), dFdy(p));
    if (n.z < 0.0) n = -n;
    return n.z > 0.0 && dot(n, p) > 0.0;
}
/* This fragment's own PSX screen position, recovered from its window
 * coordinate through the pass's inverse affine. The position is exact per
 * fragment; an interpolated vertex attribute carrying it disagreed with the
 * fragment's own position on triangles the rasterizer clipped to thin
 * slivers, and the lookups below then read a neighbouring surface. */
vec2 op_screen_own()
{
    return vec2(op_pc.fax * gl_FragCoord.x + op_pc.fbx,
                op_pc.fay * gl_FragCoord.y + op_pc.fby);
}

float op_worldup_at(vec2 s, float vz)
{
    float M1 = (s.x - op_pc.ofx) * vz / op_pc.h;
    float M2 = (s.y - op_pc.ofy) * vz / op_pc.h;
    float M3 = vz;
    float V1 = (op_pc.col1x * M1 + op_pc.col1y * M2 + op_pc.col1z * M3) / 4096.0;
    return op_pc.cam_pos_up - V1;
}

/* The engine's occlusion verdict: false = this pixel is occluded and the
 * decal must not paint. main() applies it; a material never sees the
 * fragments it rejects. */
bool op_decal_visible()
{
    vec2  sOwn = op_screen_own();
    vec2  uv = vec2(op_pc.uax * sOwn.x + op_pc.ubx,
                    op_pc.vay * sOwn.y + op_pc.vby);
    ivec2 hi = ivec2(int(op_pc.pvw) - 1, int(op_pc.pvh) - 1);
    ivec2 tx = min(ivec2(clamp(uv, vec2(0.0), vec2(1.0)) * vec2(op_pc.pvw, op_pc.pvh)), hi);
    float viewZ    = op_viewz_prepass(texelFetch(op_opaque_depth, tx, 0).r);
    float fanViewZ = op_viewz_scene(gl_FragCoord.z);
    bool  camBelow = op_camera_below_fan(sOwn, fanViewZ);

    float worldUpTerrain = op_worldup_at(sOwn, viewZ);
    float worldUpGround  = op_worldup_at(sOwn, fanViewZ);
    float height = worldUpTerrain - worldUpGround;

    if (op_pc.mode > 0.5) {
        if (viewZ + op_pc.plat_slack < fanViewZ && height > op_pc.plat_eps) return false;
        /* camera under the fan's plane: nearer terrain lies between them */
        if (camBelow && viewZ + op_pc.plat_slack < fanViewZ) return false;
        if (op_pc.steep_nup > 0.0) {
            /* the most height any receiver is forgiven; the normal takes 22 depth reads */
            if (height > max(op_pc.wall_height, 0.0)) return false;
            /* up component of the terrain surface's unit normal */
            float nup = abs(op_surface_normal(op_opaque_depth, tx, hi,
                                              op_screen_of_texel(tx) - vec2(op_pc.ofx, op_pc.ofy),
                                              1.0 / vec2(op_pc.uax * op_pc.pvw, op_pc.vay * op_pc.pvh),
                                              op_pc.h,
                                              vec3(op_pc.col2x, op_pc.col2y, op_pc.col2z),
                                              -vec3(op_pc.col0x, op_pc.col0y, op_pc.col0z),
                                              -vec3(op_pc.col1x, op_pc.col1y, op_pc.col1z)).z);
            if (nup < op_pc.steep_nup) return false;
            float flat01 = clamp((nup - op_pc.steep_nup) / (0.9 - op_pc.steep_nup), 0.0, 1.0);
            if (height > op_pc.wall_height * flat01) return false;
        } else {
            if (height > op_pc.wall_height) return false;
        }
    } else {
        if (viewZ + op_pc.band < fanViewZ) return false;
    }
    return true;
}

/* ---- the mod's half --------------------------------------------------
 * Supplied by the material, with the main contract's signature. base =
 * op_decal_shade(); return the colour to write. */
vec4 op_material(vec4 base);

layout(location = 0) out vec4 op_out_color;

#ifdef OP_SCENE_FILT
/* The first of the four taps. */
ivec2 op_tap_t_;

/* A tap at -1, whose weight is 0 (op_sf_indices), runs on texel 0: the
 * material sees no coordinate below 0. */
void op_tap_at_(int i) { op_run_uv_ = vec2(max(op_tap_t_ + ivec2(i & 1, i >> 1), ivec2(0))) + OP_TAP_AT; }

vec4 op_tap_base_() { return op_decal_shade(); }

#ifdef OP_FILTER_FORM
/* A filter of a mod (psx_tap_form.glsl). A shadow has no fade words and no fog
 * band, so its factors stay 1. */
bool op_band_run_ = false;
vec3 op_band_own_ = vec3(1.0), op_band_next_ = vec3(1.0);
#define OP_FORM_SHARE_ 1
#include "psx_tap_form.glsl"
#include "psx_filter_counts_n.glsl"
#define OP_FS_ON (!op_circle_on(op_vkoff))   /* a circle has no texels to filter */
#define OP_FS_UV op_run_uv_
#define OP_FS_TEXEL ivec2(op_run_uv_)
#define OP_FS_RGB vColor.rgb
#define OP_FS_ALPHA 1.0
#define OP_FS_FOG_A 0u
#define OP_FS_FOG_B 0u
#define OP_FS_RAMP vec2(0.0)
#define OP_FS_VZ 1.0
#define OP_FS_CLUT_X op_clut_x()
#define OP_FS_CLUT_Y op_clut_y()
#define u_vram op_vram
#include "psx_tap_form_scene.glsl"
#undef u_vram
#endif

/* The material's colour under the texture filter, cov its coverage: a run per
 * tap op_sf_shade reads (op_sf_taps). */
vec4 op_decal_runs_(out float cov)
{
    const bool on = op_sf_on(false) && !op_circle_on(op_vkoff);   /* a circle has no texels: one run */
    int near;
    const vec4 w = op_sf_taps(vUV, ivec2(vUV), op_tap_t_, near);
#if defined(OP_FILTER_FORM) && !OP_FORM_WORDS_
    vec4 v = vec4(1.0, 0.0, 0.0, 0.0);
    if (on) {
        v = op_form_weights_(op_sf_f_, op_form_px_);
        if (OP_SCENE_FILTER != OP_SF_FREE) v *= op_sf_counts(op_tap_t_, near);
    }
    const ivec2 nt = op_form_under_(op_sf_f_);
    return op_form_plain_(w, v, on ? 4 : 1, on ? near : 0, nt.x + 2 * nt.y, on, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
#else
    return op_tap_runs_(w, on ? 4 : 1, on ? near : 0, on, OP_SCENE_BLEND != 0, op_sf_covers(), cov);
#endif
}
#endif

void main()
{
#ifdef OP_FILTER_FORM
#ifdef OP_SCENE_FILT
    op_form_px_init_(vUV);      /* ahead of the discards: it needs every lane of the quad */
#endif
#endif
    if (!op_decal_visible()) discard;
#ifdef OP_SCENE_FILT
    float op_cov_;
#if defined(OP_FILTER_FORM) && OP_FORM_WORDS_
    vec4 c = op_scene_form_(op_cov_);
#else
    vec4 c = op_decal_runs_(op_cov_);
#endif
    c.rgb *= op_cov_;               /* the subtract blend's source factor is constant */
#else
    vec4 c = op_material(op_decal_shade());
#endif
    if (c.a == 0.0) discard;        /* PSX transparent-texel sentinel */
    op_out_color = c;
}

#ifdef OP_SCENE_FILT
#define discard OP_TAP_DISCARD
#endif

/* What the engine runs before each of composed materials (psx_tap_run.glsl);
 * nothing in a module without a filter. */
#ifndef OP_CHAIN_STEP
#define OP_CHAIN_STEP(last)
#endif

#ifdef OP_FILTER_FORM
#ifndef OP_SCENE_FILT
#error "a shadow draws with OP_FILTER_FORM only under OP_SCENE_FILT"
#endif
#include "psx_tap_form_text.glsl"
#endif

#endif /* OPENPETE_PSX_DECAL_GLSL */
