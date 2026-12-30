#version 450
#extension GL_GOOGLE_include_directive : require
#include "psx_key_contest.glsl"
#include "psx_viewz.glsl"
#include "depth_slope.glsl"

/* Depth-aware shadow decal (UNTEXTURED) - the Spyro silhouette shadow.
 *
 * On the fan's own surface (term A below) the flat fan's look is unchanged;
 * the depth rule decides keep or discard. The flat fan sits behind the bumpy near-terrain it's cast on, so a pure depth
 * test/band can't separate "my own ground" (keep) from "a wall in front"
 * (discard) - both put terrain nearer than the fan, by the same view-Z. Instead
 * the shader reconstructs the opaque terrain per pixel from the depth pre-pass
 * and rejects two occluder classes:
 *
 *  (1) HEIGHT (shipping default) - terrain standing more than wall_height
 *      ABOVE the shadow's ground plane (a tall wall/ledge). Bumps/ramps/pits
 *      near ground height stay shadowed. (Validated: reconstructing the shadow
 *      anchor's world position from its own screen+depth recovers SpyroShadow
 *      exactly.) Carve-out: the bottom wall_height units of a wall face pass
 *      this test (small dark notch at a wall base).
 *  (2) STEEPNESS (opt-in via steep_nup) - the notch pixels differ from
 *      own-ground by surface ORIENTATION: walkable ground has a large up
 *      normal, a wall face ≈ 0. The normal comes from the pre-pass depth's
 *      slopes at the texel (depth_slope.glsl). Spyro's vertical is the z field/V1, not y/V0; fed terrain
 *      floors reconstruct flat to the unit, so the clause is sound.
 *
 * Reconstruction (the inverse of the game's GTE path, swizzle V=(-dy,-dz,dx)):
 *   viewZ from the pre-pass depth;  MAC1=(SX-ofx)*viewZ/h;  MAC2=(SY-ofy)*viewZ/h
 *   V_j = (pushed_colJ · MAC) / 4096 where pushed_colJ = 4096² · C⁻¹[j] - a TRUE
 *   numerical inverse: the Spyro camera matrix is NOT orthonormal (its Y row
 *   bakes a ~0.625 PSX aspect scale), so the orthonormal transpose-inverse
 *   silently under-weights MAC2 terms 2.56×.
 *   worldUp = cam_pos_up - V1 (z field = vertical);  P = (V2, -V0, -V1)
 *
 * The pre-pass depth is SHARED across every consumer pass (native_rtt / SSAA /
 * offscreen panel / screenshots): it is rasterized ONCE per present in the
 * full-extent PSX screen mapping, and looked up here through the same affine it
 * rasterized with (uax..vby push constants).
 *
 * The lookup's input is the fragment's OWN PSX screen position, recovered from
 * gl_FragCoord through this pass's inverse affine (fax..fby, from
 * scene_fragcoord_affine). Carrying that position as an interpolated vertex
 * attribute instead read the wrong texel wherever the rasterizer's
 * interpolation of the attribute disagreed with the fragment's own position -
 * on a triangle clipped to a thin sliver, by 1-2 PSX pixels - and the decal
 * then took a neighbouring surface's normal, so the steep test discarded a
 * 2-3 px band along the clipped edge and left a pale line across the shadow.
 * Both affines are exact and the viewport is the whole pass, so full-extent
 * (screenshot), panel (live window) and SSAA paths agree. The normal uses
 * EXPLICIT neighbour texels (not dFdx/dFdy), so it is identical in every pass
 * and immune to same-texel quad derivatives at high render res.
 *
 * Footprint. The feed draws the screen convex hull of the ring's vertical
 * prism from the fan less a margin up to the caster height, and hands the fan
 * itself to this stage (its ShadowFan of the block). A pixel is shadowed when
 *  (A) the fan's own surface covers it and the depth rule keeps it: the fan is
 *      re-rasterized here from its fed screen points, with the ordering view-Z
 *      the scene pipe would have written and the gouraud weight it would have
 *      interpolated, so (A) is the fan draw of the plain depth rule; or
 *  (B) the opaque terrain at the pixel stands under the ring's vertical
 *      projection (its world x, y inside the ring), is not steep, lies no
 *      higher than the caster and no lower than the fan less the margin. The
 *      colour is the fan's gouraud at the fan point vertically over or under
 *      the receiver.
 * (A) takes the pixel when both hold: the fan's own surface is then the
 * visible receiver. OPENPETE_SHADOW_FOOTPRINT=0 zeroes the block's term flag
 * and leaves (A) alone.
 *
 * Order. The hull is wider than the shadow: a pixel of it whose terrain lies
 * behind or beside the prism is in neither term. The scans over the ring and
 * the surface normal (22 depth reads) are the stage's cost, so a pixel first
 * has to lie in a box round the linked triangles, on the screen for (A), in
 * the world for (B); then come the scans, and last the normal, for a pixel
 * that nothing but its steepness can still reject. A point a scan accepts has
 * barycentric weights of at least -1e-5 that sum to 1, so it lies in the
 * triangle's own box but for 2e-5 of its size, and the boxes carry a wider
 * margin than that: they reject no pixel a term keeps,
 * but for rounding on a triangle without area.
 *
 * NB (viz mode 2): the pipe blends SUBTRACTIVE, so on screen the viz colours
 * are subtracted from the framebuffer - read them with a diff tool, not eyes.
 * The viz and census modes mark every hull fragment. */

layout(set = 0, binding = 0) uniform sampler2D uOpaqueDepth; /* WORLD-opaque pre-pass depth */
layout(set = 1, binding = 1) uniform sampler2D uTerrainKey;  /* terrain og-key image, this target */

/* A player fan (openpete_shadow_footprint): point 0 the anchor, 1..16 the
 * ring. scr = PSX screen x, y, ordering view-Z, perspective W as fed; wrel =
 * camera-relative world x, y, up through this stage's reconstruction. */
struct ShadowFan {
    vec4 hdr;          /* caster world height, footprint on, triangle mask, margin below */
    vec4 anchor_rgb;   /* the gouraud at the anchor; the rim is 0 */
    vec4 scr[17];
    vec4 wrel[17];
    vec4 scr_box;      /* x0, y0, x1, y1 round the linked triangles' scr */
    vec4 foot_box;     /* the same round their wrel x, y */
    vec4 foot_low;     /* x = the lowest camera-relative height (B) takes, y = the
                        * world height of the fan's ground plane, z = 1 for the
                        * smooth outline in place of the ring, w above 0 where
                        * SHADOW_GROUND triangles carry it over deeper ground:
                        * the world units they may lie below the ring */
    vec4 edge_inv;     /* world x, y from the anchor to the outline's plane s, t, row by row */
    vec4 edge_at;      /* the anchor's x, y */
    vec4 edge_r[4];    /* the outline's sixteen radii, point k at k sixteenths of a turn from s to t */
};
/* The scene's fans (OPENPETE_SHADOW_FANS); a hull triangle's koff names its own. */
layout(std140, set = 2, binding = 0) uniform ShadowFans { ShadowFan fans[16]; };
#define uf fans[int(vKoff + 0.5)]

layout(push_constant) uniform PC {
    float col0x, col0y, col0z;   /* camera rotation matrix columns (Q12 int16) */
    float col1x, col1y, col1z;
    float col2x, col2y, col2z;
    float cam_pos_up;            /* camera world HEIGHT (the game z field) */
    float ofx, ofy, h;           /* GTE projection regs */
    float wall_height;           /* height slack above ground before "wall" */
    float steep_nup;             /* |up normal| below which a surface is a wall face */
    float mode;                  /* 0 = draw all, 1 = height+steep test, 2 = viz */
    float band;                  /* fallback view-Z band (mode 0/invalid params) */
    float plat_eps;              /* min rise above the shadow plane for a raised
                                  * in-front surface to occlude (platform/curb) */
    float plat_slack;            /* view-Z slack for "meaningfully in front" */
    float key_contest;           /* 1 = uTerrainKey holds this target's keys; unread */
    float uax, ubx, vay, vby;    /* PSX screen -> pre-pass uv affine (u=uax*SX+ubx) */
    float pvw, pvh;              /* pre-pass raster extent within the depth image */
    float fax, fbx, fay, fby;    /* gl_FragCoord -> PSX screen affine, this pass */
} pc;

layout(location = 0) in vec4 vColor;  /* alpha x vQ: 1 on the fan, 0 on the hull */
layout(location = 1) in vec2 vUV;
layout(location = 3) in float vQ;
layout(location = 4) flat in float vKoff;

layout(location = 0) out vec4 outColor;

/* Scene depth convention of the FAN's own gl_FragCoord.z (RHI spec constant
 * 0, written by quad.vert through op_scene_clip): reversed z = 1/vz, forward
 * z = 1 - 1/vz. */
layout(constant_id = 0) const bool DEPTH_REVERSED = false;
/* --texture-mapping affine: the scene pipe interpolates the gouraud screen-
 * linearly (quad.vert), so the fan's re-raster does the same. */
layout(constant_id = 1) const bool AFFINE_UV = false;
/* pre-pass curve (prepass.vert): z = 1 - 1/vz - TRUE perspective, so the
 * rasterizer's screen-linear interpolation is exact on planes and the
 * neighbour-texel normal reconstruction below is trustworthy. */
float viewz_from_prepass_depth(float d) { return 1.0 / max(1.0 - d, 1e-9); }

/* PSX screen coord of a pre-pass texel centre (the uv affine, inverted). */
vec2 screen_of_texel(ivec2 t)
{
    return vec2(((float(t.x) + 0.5) / pc.pvw - pc.ubx) / pc.uax,
                ((float(t.y) + 0.5) / pc.pvh - pc.vby) / pc.vay);
}

/* Camera-relative world position of the opaque surface at a pre-pass texel
 * (constant camera-position terms omitted - used only differentially). */
vec3 world_of_texel(ivec2 t)
{
    float vz = viewz_from_prepass_depth(texelFetch(uOpaqueDepth, t, 0).r);
    vec2  s  = screen_of_texel(t);
    float M1 = (s.x - pc.ofx) * vz / pc.h;
    float M2 = (s.y - pc.ofy) * vz / pc.h;
    float M3 = vz;
    float V0 = (pc.col0x * M1 + pc.col0y * M2 + pc.col0z * M3) / 4096.0;
    float V1 = (pc.col1x * M1 + pc.col1y * M2 + pc.col1z * M3) / 4096.0;
    float V2 = (pc.col2x * M1 + pc.col2y * M2 + pc.col2z * M3) / 4096.0;
    return vec3(V2, -V0, -V1);
}

/* Unit world normal of the opaque surface at a pre-pass texel; its .z is the
 * up component (P = (V2, -V0, -V1), vertical = -V1). */
vec3 terrain_normal(ivec2 t, ivec2 hi)
{
    return op_surface_normal(uOpaqueDepth, t, hi, screen_of_texel(t) - vec2(pc.ofx, pc.ofy),
                             1.0 / vec2(pc.uax * pc.pvw, pc.vay * pc.pvh), pc.h,
                             vec3(pc.col2x, pc.col2y, pc.col2z),
                             -vec3(pc.col0x, pc.col0y, pc.col0z),
                             -vec3(pc.col1x, pc.col1y, pc.col1z));
}

/* The up component's size, 1 where the rule does not ask for it. */
float terrain_nup(ivec2 t, ivec2 hi)
{
    return pc.steep_nup > 0.0 ? abs(terrain_normal(t, hi).z) : 1.0;
}

/* p in box (x0, y0, x1, y1), its edges included. */
bool in_box(vec2 p, vec4 box)
{
    return all(greaterThanEqual(p, box.xy)) && all(lessThanEqual(p, box.zw));
}

/* The fan's own surface at PSX screen point s: the first linked triangle
 * (anchor, ring k, ring k+1) whose fed screen triangle holds s. vz is the
 * view-Z the scene pipe's depth would carry there (1/vz screen-linear over the
 * ordering view-Z), wa the anchor's gouraud weight it would interpolate. A
 * folded ring's triangles overlap, so the lowest k holding s is found by
 * trying them in order, not from the direction of s. */
bool fan_hit(vec2 s, out float vz, out float wa)
{
    int mask = int(uf.hdr.z + 0.5);
    vec4 a = uf.scr[0], c = uf.scr[1];
    for (int k = 0; k < 16; k++) {
        vec4 b = c;
        c = uf.scr[1 + ((k + 1) & 15)];
        if ((mask & (1 << k)) == 0) continue;
        float d = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (abs(d) < 1e-9) continue;
        float l1 = ((s.x - a.x) * (c.y - a.y) - (c.x - a.x) * (s.y - a.y)) / d;
        float l2 = ((b.x - a.x) * (s.y - a.y) - (s.x - a.x) * (b.y - a.y)) / d;
        float l0 = 1.0 - l1 - l2;
        if (min(l0, min(l1, l2)) < -1e-5) continue;
        vec3 z = vec3(op_scene_vz(a.z), op_scene_vz(b.z), op_scene_vz(c.z));
        vz = 1.0 / (l0 / z.x + l1 / z.y + l2 / z.z);
        vec3 w = AFFINE_UV ? vec3(1.0) : max(vec3(a.w, b.w, c.w), vec3(1.0));
        wa = (l0 / w.x) / (l0 / w.x + l1 / w.y + l2 / w.z);
        return true;
    }
    return false;
}

/* The ring's vertical projection at camera-relative world point p: the first
 * linked triangle whose world (x, y) holds p.xy. wa is the anchor's weight at
 * that (x, y), up the fan's camera-relative height there. */
bool foot_hit(vec3 p, out float wa, out float up)
{
    int mask = int(uf.hdr.z + 0.5);
    vec3 a = uf.wrel[0].xyz, c = uf.wrel[1].xyz;
    for (int k = 0; k < 16; k++) {
        vec3 b = c;
        c = uf.wrel[1 + ((k + 1) & 15)].xyz;
        if ((mask & (1 << k)) == 0) continue;
        float d = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (abs(d) < 1e-6) continue;
        float l1 = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / d;
        float l2 = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / d;
        float l0 = 1.0 - l1 - l2;
        if (min(l0, min(l1, l2)) < -1e-5) continue;
        wa = l0;
        up = l0 * a.z + l1 * b.z + l2 * c.z;
        return true;
    }
    return false;
}

/* The part of the depth rule on the fan's own surface that needs no surface
 * normal (fanVz the fan's view-Z at this pixel): the raised occluder in front,
 * then the most height the rule forgives any receiver. */
bool own_plane_near(float viewZ, float fanVz, float height)
{
    /* Raised occluder in front (curb / raised platform): terrain between
     * the camera and the fan covers it by depth. A flat raised path
     * passes both the steep test (top is flat) and the wall-height test
     * (dark-hollow platform: +368 < 400), yet must occlude. "In front" =
     * the pre-pass terrain is meaningfully nearer than the fan fragment
     * itself; "raised" = meaningfully above the shadow plane. The
     * receiving ground keeps the shadow: its bumps are below plat_eps,
     * and draped far slopes are farther, not nearer. */
    return !(viewZ + pc.plat_slack < fanVz && height > pc.plat_eps) &&
           height <= max(pc.wall_height, 0.0);
}

/* The rest of the depth rule, on a receiver of up normal nup. */
bool own_plane_keeps(float height, float nup)
{
    if (pc.steep_nup > 0.0) {
        /* ORIENTATION-AWARE tests (the default; OPENPETE_SHADOW_STEEP_NY=0
         * selects height-only).
         * (1) wall face receiver: steep surface - unconditional (the fan
         *     oval can poke THROUGH a wall, putting its near rim in front
         *     of the wall base, so no depth guard);
         * (2) rising occluder, FLATNESS-SCALED: the flatter the receiver,
         *     the more rise above the shadow plane is forgiven - catches
         *     chamfered wall SKIRTS (nup~0.5 rising 200-340). */
        if (nup < pc.steep_nup) return false;
        float flat01 = clamp((nup - pc.steep_nup) / (0.9 - pc.steep_nup), 0.0, 1.0);
        return height <= pc.wall_height * flat01;
    }
    /* HEIGHT-ONLY: terrain standing more than wall_height above the
     * shadow's ground plane is a wall/ledge; at-or-below (bumps, slopes,
     * pits) keeps the fan. The bottom wall_height units of a wall face
     * pass this test (a small dark notch where the fan meets a wall base). */
    return height <= pc.wall_height;
}

/* Whether term (B) can take the terrain point p (camera-relative world,
 * worldUp its absolute height, dT its depth): no higher than the caster and
 * inside the bounds of the ring's prism. */
bool footprint_near(float dT, vec3 p, float worldUp)
{
    return uf.hdr.y > 0.5 && dT < 1.0 && worldUp <= uf.hdr.x &&
           p.z >= uf.foot_low.x && in_box(p.xy, uf.foot_box);
}

/* The smooth outline's radius at angle a, in sixteenths of a turn: the periodic cubic
 * B-spline over the sixteen radii, a mean of the four nearest with weights of 0 or
 * more. */
float edge_radius(float a)
{
    float f = fract(a), g = 1.0 - f;
    int k = int(floor(a)) + 32;
    vec4 w = vec4(g * g * g, ((3.0 * f - 6.0) * f) * f + 4.0, ((3.0 * g - 6.0) * g) * g + 4.0, f * f * f) / 6.0;
    float r = 0.0;
    for (int i = 0; i < 4; i++) { int j = (k - 1 + i) & 15; r += w[i] * uf.edge_r[j >> 2][j & 3]; }
    return r;
}

/* Whether p lies in the smooth outline, seen from above; wa is its darkness there:
 * the fan's own, 1 at the anchor and 0 at the rim, linear along every line between
 * them. */
bool edge_on(vec3 p, out float wa)
{
    vec2 d = p.xy - uf.edge_at.xy;
    vec2 st = vec2(dot(uf.edge_inv.xy, d), dot(uf.edge_inv.zw, d));
    float len = length(st);
    wa = len > 1e-3 ? 1.0 - len / max(edge_radius(atan(st.y, st.x) * (8.0 / 3.14159265)), 1e-3) : 1.0;
    return wa > 0.0;
}

/* Term (B) but for the steepness: p under the ring and no lower than the fan
 * less the margin. wa is the anchor's weight at the receiver's (x, y). A smooth
 * outline's prism has a level floor and roof, and its shadow fades out over the
 * margin before either; what (A) would add beside it on bent ground, where no
 * flat shape lies on the ground, is left out by its empty screen box. */
bool footprint_holds(vec3 p, float worldUp, out float wa)
{
    if (uf.foot_low.z > 0.5) {
        bool on = edge_on(p, wa);
        wa *= clamp(min(p.z - uf.foot_low.x, uf.hdr.x - worldUp) / uf.hdr.w, 0.0, 1.0);
        return on;
    }
    float up;
    return foot_hit(p, wa, up) && p.z >= up - uf.hdr.w;
}

/* A SHADOW_GROUND triangle is fed nearer by this share of its view-Z
 * (SHADOW_GROUND_PULL in shadow_ground.c). */
const float GROUND_PULL = 1.0 / 1024.0;

/* The camera-relative world point at PSX screen point s and view-Z vz. */
vec3 world_at(vec2 s, float vz)
{
    vec3 m = vec3((s - vec2(pc.ofx, pc.ofy)) * vz / pc.h, vz);
    return vec3(dot(vec3(pc.col2x, pc.col2y, pc.col2z), m), -dot(vec3(pc.col0x, pc.col0y, pc.col0z), m),
                -dot(vec3(pc.col1x, pc.col1y, pc.col1z), m)) / 4096.0;
}

/* The shadow on see-through ground: this fragment lies on the ground itself.
 * It takes the pixels whose opaque ground lies below the shadow's lowest height;
 * the hull's fragments take the others, so no pixel is darkened twice. A
 * smooth shadow fades out on the opaque ground over the margin above that
 * height, and this ground takes the rest of it. Its own fade begins at the reach. */
void shade_ground(vec2 s, vec3 opaque)
{
    float z = gl_FragCoord.z;
    vec3 p = world_at(s, (DEPTH_REVERSED ? 1.0 / z : 1.0 / (1.0 - z)) / (1.0 - GROUND_PULL));
    float w, ring, up = p.z + pc.cam_pos_up;
    if (up > uf.hdr.x || !in_box(p.xy, uf.foot_box)) discard;
    if (uf.foot_low.z > 0.5) {
        vec2 low = clamp((vec2(p.z + uf.foot_low.w, opaque.z) - uf.foot_low.x) / uf.hdr.w, 0.0, 1.0);
        float roof = clamp((uf.hdr.x - up) / uf.hdr.w, 0.0, 1.0);
        if (!edge_on(p, w)) discard;
        w *= min(low.x, roof) * (1.0 - low.y);
    } else if (opaque.z >= uf.foot_low.x || !foot_hit(p, w, ring) || p.z < ring - uf.foot_low.w) discard;
    outColor = vec4(uf.anchor_rgb.rgb * w, 1.0);
}

void main()
{
    /* The feed carries the fan itself (vertex alpha 1) for the depth-tested
     * fallback pipe; this stage shades the prism hull (alpha 0) alone. */
    if (vColor.a > 0.5 * vQ) discard;
    /* This fragment's own PSX screen position, from its window coordinate
     * through the pass's inverse affine (exact; see scene_fragcoord_affine). */
    vec2 sOwn = vec2(pc.fax * gl_FragCoord.x + pc.fbx,
                     pc.fay * gl_FragCoord.y + pc.fby);
    vec2 uv = vec2(pc.uax * sOwn.x + pc.ubx,
                   pc.vay * sOwn.y + pc.vby);
    ivec2 hi = ivec2(int(pc.pvw) - 1, int(pc.pvh) - 1);
    ivec2 tx = min(ivec2(clamp(uv, vec2(0.0), vec2(1.0)) * vec2(pc.pvw, pc.pvh)), hi);
    float dT = texelFetch(uOpaqueDepth, tx, 0).r;
    float viewZ = viewz_from_prepass_depth(dT);

    /* Reconstruct the terrain point's world HEIGHT at this pixel. AXIS NOTE:
     * Spyro's vertical world axis is the z FIELD, carried by V1
     * (swizzle V=(-dy,-dz,dx) => slot 1 = -dz). The original decal used V0
     * (world y - HORIZONTAL), a proximity test that rejected walls
     * incidentally and left the wall-base notch. */
    float SX   = sOwn.x;
    float SY   = sOwn.y;
    float MAC1 = (SX - pc.ofx) * viewZ / pc.h;
    float MAC2 = (SY - pc.ofy) * viewZ / pc.h;
    float MAC3 = viewZ;
    float V0   = (pc.col0x * MAC1 + pc.col0y * MAC2 + pc.col0z * MAC3) / 4096.0;
    float V1   = (pc.col1x * MAC1 + pc.col1y * MAC2 + pc.col1z * MAC3) / 4096.0;
    float V2   = (pc.col2x * MAC1 + pc.col2y * MAC2 + pc.col2z * MAC3) / 4096.0;
    float worldUp = pc.cam_pos_up - V1;
    float height  = worldUp - uf.foot_low.y;   /* terrain height above the shadow's ground */
    vec3  Tw      = vec3(V2, -V0, -V1);       /* camera-relative world point */

    if (vColor.a > 0.125 * vQ) {
        shade_ground(sOwn, Tw);
        return;
    }
    bool nearA = in_box(sOwn, uf.scr_box) && !(uf.foot_low.w > 0.0 && Tw.z < uf.foot_low.x);
    float fanVz = 0.0, wA = 0.0;
    if ((pc.mode > 0.5 && pc.mode < 1.5) || pc.mode > 9.5) {
        /* the rule: 1 = shade, 10 = term marker, 11 = shade with the
         * footprint's colour taken from the fan at this screen pixel */
        bool mark = pc.mode > 9.5 && pc.mode < 10.5;
        bool nearB = footprint_near(dT, Tw, worldUp);
        if (pc.mode < 9.5) nearA = nearA && height <= max(pc.wall_height, 0.0);
        if (!mark && !nearA && !nearB) discard;
        float nup = -1.0;                      /* below 0: not read yet */
        bool onFan = nearA && fan_hit(sOwn, fanVz, wA);
        bool keepA = onFan && own_plane_near(viewZ, fanVz, height);
        if (keepA) {
            nup = terrain_nup(tx, hi);
            keepA = own_plane_keeps(height, nup);
        }
        float wB = 0.0;
        bool keepB = (mark || !keepA) && nearB && footprint_holds(Tw, worldUp, wB);
        if (keepB) {
            if (nup < 0.0) nup = terrain_nup(tx, hi);
            keepB = !(nup < pc.steep_nup);
        }
        if (mark) {
            /* TERM MARKER (machine-read only; subtractive): r = (A) keeps,
             * g = (B) keeps, b = every hull fragment, 0.4 on the fan's own
             * raster and 0.15 off it. */
            outColor = vec4(keepA ? 0.4 : 0.0, keepB ? 0.4 : 0.0, onFan ? 0.4 : 0.15, 1.0);
            return;
        }
        if (!keepA && !keepB) discard;
        float w = keepA ? wA : (pc.mode > 10.5 ? (onFan ? wA : 0.0) : wB);
        outColor = vec4(uf.anchor_rgb.rgb * w, 1.0);
        return;
    }
    if (pc.mode > 7.5) {                       /* lookup census (machine-read only) */
        /* Does the sampled pre-pass texel cover this fragment's own screen
         * position? The texel centre is within half a texel of it whenever the
         * lookup coordinate is the fragment's own, so >= 1 texel of error means
         * the decal read a neighbouring surface's depth and normal. g and
         * b mark every decal fragment, r only a fragment whose lookup missed;
         * mode 9 is the same marker with r forced off. Fragments that missed =
         * the r difference between the two legs; decal fragments = the
         * difference between the mode-9 leg and a stock capture. The pipe
         * blends subtractive, so each marker is read as a capture difference,
         * and neither count needs a per-game feature knob. */
        vec2 err = (screen_of_texel(tx) - sOwn) *
                   vec2(pc.uax * pc.pvw, pc.vay * pc.pvh);
        float miss = (pc.mode < 8.5 &&
                      any(greaterThanEqual(abs(err), vec2(1.0)))) ? 0.4 : 0.0;
        outColor = vec4(miss, 0.4, 0.4, 1.0);
        return;
    }
    if (pc.mode > 6.5) {                       /* RAW VIZ: vz + both neighbour dvz */
        float vzy = viewz_from_prepass_depth(texelFetch(uOpaqueDepth, min(tx + ivec2(0, 1), hi), 0).r);
        float vzx = viewz_from_prepass_depth(texelFetch(uOpaqueDepth, min(tx + ivec2(1, 0), hi), 0).r);
        outColor = vec4(0.4 * clamp(viewZ / 8192.0, 0.0, 1.0),
                        0.4 * clamp((vzy - viewZ) / 64.0 + 0.5, 0.0, 1.0),
                        0.4 * clamp((vzx - viewZ) / 64.0 + 0.5, 0.0, 1.0), 1.0);
        return;
    }
    if (pc.mode > 5.5) {                       /* Y-STEP VIZ: |Py-P0| components (world axes) */
        vec3 dy = world_of_texel(min(tx + ivec2(0, 1), hi)) - world_of_texel(tx);
        float dl = length(dy);
        vec3 dn = (dl > 1e-6) ? abs(dy) / dl : vec3(0.0);
        outColor = vec4(0.4 * dn.x, 0.4 * dn.y, 0.4 * dn.z, 1.0);
        return;
    }
    vec3 N = pc.mode > 1.5 ? terrain_normal(tx, hi) : vec3(0.0);   /* read by the vizzes below */
    if (pc.mode > 4.5) {                       /* NORMAL VIZ: |N| components (world axes) */
        outColor = vec4(0.4 * abs(N), 1.0);
        return;
    }
    if (pc.mode > 3.5) {                       /* ROUNDTRIP VIZ: screen_of_texel error */
        vec2 rt = screen_of_texel(tx) - sOwn;   /* expect |.| < ~1 PSX px */
        outColor = vec4(0.4 * clamp(abs(rt.x) / 4.0, 0.0, 1.0),
                        0.4 * clamp(abs(rt.y) / 4.0, 0.0, 1.0),
                        0.0, 1.0);
        return;
    }
    if (pc.mode > 2.5) {                       /* DELTA VIZ: neighbour depth deltas */
        float dzx = abs(texelFetch(uOpaqueDepth, min(tx + ivec2(1, 0), hi), 0).r - dT);
        float dzy = abs(texelFetch(uOpaqueDepth, min(tx + ivec2(0, 1), hi), 0).r - dT);
        outColor = vec4(0.4 * clamp(dzy * 100.0, 0.0, 1.0),
                        0.4 * clamp(dzx * 100.0, 0.0, 1.0),
                        0.4 * abs(N.z), 1.0);
        return;
    }
    if (pc.mode > 1.5) {                       /* CALIBRATION VIZ (machine-read only) */
        /* Small-amplitude channels so the SUBTRACTIVE blend rarely clamps at 0
         * on dark surfaces: recover as (terrain_px - viz_px) / 0.4 per channel.
         * r = |N.z|, g = height above plane / 1024, b = height below plane / 1024. */
        outColor = vec4(0.4 * abs(N.z),
                        0.4 * clamp(height / 1024.0, 0.0, 1.0),
                        0.4 * clamp(-height / 1024.0, 0.0, 1.0), 1.0);
        return;
    }
    /* mode 0 (parameters invalid): the fan, less terrain nearer than it by
     * more than the fallback band */
    if (!nearA || !fan_hit(sOwn, fanVz, wA) || viewZ + pc.band < fanVz) discard;
    outColor = vec4(uf.anchor_rgb.rgb * wA, 1.0);
}

