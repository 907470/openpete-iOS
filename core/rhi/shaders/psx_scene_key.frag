#version 450
#extension GL_GOOGLE_include_directive : require
/* OP_STAGE_WALK: the stage draws walked terrain. Undefined in the variants the
 * renderer binds for moby faces alone (<stage>_actor, _shell, _actor_snap,
 * _shell_snap, _snapb). */
#if !defined(OP_ACTOR_TIE) && !defined(OP_MOBY_SHELL) && !defined(OP_MOBY_SNAP)
#define OP_STAGE_WALK
#endif
#include "psx_key_contest.glsl"
#ifdef OP_MOBY_SHELL
/* The _shell variant (opaque ACTOR faces): moby_shell.glsl. */
#include "moby_shell.glsl"
#endif
#ifdef OP_MOBY_SNAP
/* The _snap variants (ACTOR faces): the sunk-pickup depth snap. */
#include "psx_moby_snap.glsl"
#endif
#include "psx_clut.glsl"
#include "psx_hq_fog.glsl"
#include "psx_texel.glsl"
#include "psx_src_tint.glsl"

/* Textured OPAQUE scene fragment stage with the terrain KEY-RESOLVE contest.
 *
 * Identical PSX VRAM decode + modulation to psx_scene.frag, plus: a keyed
 * terrain fragment (vKoff > 0, the face's ABSOLUTE og OT key + 0.5 sentinel)
 * survives only where no strictly-nearer key owns the pixel in the key
 * images (moby keys additionally scoped by the fragment's own TRUE view-Z
 * in free-camera mode - see the contest block). The og key of a
 * face is TRUE view-Z + 128*slots (the authored OT offsets); stored depth
 * itself is TRUE view-Z - og's keys decide WHICH terrain surface exists at
 * a pixel, true geometry decides everything against that surface. The
 * face's own key rides the flat vKoff (exact); only the image side is
 * quantised. Non-terrain fragments (vKoff == 0) never touch the sampler. */

layout(set = 0, binding = 0) uniform usampler2D u_vram; /* R16_UINT 1024x512 */
layout(set = 1, binding = 0) uniform sampler2D u_actorkey; /* moby og-key image */
/* The moby identity owning each actor key texel (op_akey_id), the actor key
 * image's colour attachment. */
layout(set = 1, binding = 1) uniform sampler2D u_actorown;
/* The per-pixel actor key image (each opaque actor face at its per-pixel
 * moby-against-moby key, op_actor_key) and its owner colour (op_akey_id). */
layout(set = 1, binding = 2) uniform sampler2D u_actorpkey;
layout(set = 1, binding = 3) uniform sampler2D u_actorpown;
layout(set = 2, binding = 0) uniform sampler2D u_hpkey;   /* terrain og-key image */
/* Drain sub-cell key records (psx_key_contest.glsl op_drain_record), the
 * terrain key image's set at binding 1. */
layout(set = 2, binding = 1) uniform usampler2D u_drain;
/* The terrain key owner's true view-Z and class (op_key_attr_store), the
 * terrain key image's colour, at the set's binding 2. */
layout(set = 2, binding = 2) uniform sampler2D u_hpattr;
layout(set = 3, binding = 0) uniform sampler2D u_mobykey; /* prop TRUE-depth image */
/* Moby og-RANK image (RGBA8): r+g*256 = the winning face's OT walk rank at
 * this pixel (max rank wins the raster), b = that face's present-local moby
 * ordinal. Same-moby painter select: og paints a moby's faces in walk order,
 * so a fragment loses its pixel iff a LATER-ranked face of the SAME moby
 * covers it - regardless of true depth. Cross-moby stays true per-pixel z
 * (the ordinal gate). Stored depth is TRUE view-Z either way - the rank
 * decides WHICH same-moby face exists at a pixel, never what depth it has. */
layout(set = 4, binding = 0) uniform sampler2D u_mobyrank;

#ifdef OP_PORTAL_COVER
/* The _cover variant (blended terrain): portal_cover_scene.glsl. */
#include "portal_cover_scene.glsl"
#endif

layout(push_constant) uniform PsxMaterial {
    int tpage_x, tpage_y;
    int clut_x,  clut_y;
    int bpp;
    /* The HQ ladder fade (psx_hq_fog.glsl): the run's fade words and the
     * published ramp. Word a's bit 31 clear leaves every texel stock. */
    uint hqfog_a, hqfog_b;
    float lad_ts, lad_tb;
} pc;

layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vQ;
layout(location = 3) flat in float vKoff;
layout(location = 4) flat in vec2 vRank;  /* x = own rank (0 = unranked), y = moby ordinal
                                           * (ranked), moby identity (unranked actor),
                                           * or drain record tag (terrain) */

layout(location = 5) flat in float vAkc; /* moby-against-moby key offset (op_actor_key) */
layout(location = 0) out vec4 outColor;
/* 1 on a walked terrain face under the source tint (psx_src_tint.glsl). */
layout(location = 10) flat in float vSrcWalk;

/* Depth convention of gl_FragCoord.z (the vertex stage's selection, see
 * op_scene_clip): needed to invert the fragment's own window depth back to
 * view-Z for the near-band per-pixel contest key. */
layout(constant_id = 0) const bool DEPTH_REVERSED = false;

/* Scope moby og-key yields by the fragment's own TRUE view-Z (see the
 * contest block). Default true; false restores og's compound painter. */
layout(constant_id = 3) const bool MOBY_TRUESCOPE = true;
/* Fragment spec-constant 4 (`SLOT_CONTEST`): the key contest compares
 * 128-world ordering-table slot indices for terrain against terrain, an
 * equal slot keeping the fragment, and leaves terrain against an actor face
 * to true depth. Set per game from game_layout.terrain.slot_ot_contest. */
layout(constant_id = 4) const bool SLOT_CONTEST = false;


/* Untextured lighting view - see psx_scene.frag. */
layout(constant_id = 2) const bool NOTEX = false;

uint sample_word(int u, int v)
{
    return op_texel_word(u_vram, ivec2(pc.tpage_x, pc.tpage_y),
                         ivec2(pc.clut_x, pc.clut_y), pc.bpp, u, v);
}

/* OP_SCENE_FILT compiles the stage's filtered twin (<stage>_filt.frag): filt
 * tells whether this fragment's face is filtered and sf holds its texel.
 * OP_SF_PICK is the filtered value where filt is set and the stage's own
 * elsewhere; without the define it is the stage's own alone, and the module
 * is that of a source without a filter. */
#ifdef OP_SCENE_FILT
#ifdef OP_STAGE_WALK
#define OP_SF_WALK
#endif
#include "psx_filter_scene.glsl"
#ifdef OP_FILTER_FORM
/* The texture filter of a mod in the bilinear one's place. */
#define OP_FS_RGB (vColor.rgb / vQ)
#define OP_FS_ALPHA (vColor.a / vQ)
#define OP_FS_FOG_A pc.hqfog_a
#define OP_FS_FOG_B pc.hqfog_b
#define OP_FS_RAMP vec2(pc.lad_ts, pc.lad_tb)
#define OP_FS_CLUT_X pc.clut_x
#define OP_FS_CLUT_Y pc.clut_y
#define OP_FS_VZ op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED)
#include "psx_tap_form_stage.glsl"
#endif
#ifdef OP_SCENE_CENSUS
#include "psx_scene_census.glsl"
#endif
#define OP_SF_PICK(filtered, own) (filt ? (filtered) : (own))
#else
#define OP_SF_PICK(filtered, own) (own)
#define OP_SF_QUAD(uv)
#endif

/* The second fogged-CLUT row of a textured face (op_clut_fog_mix); the
 * untextured lighting view keeps the vertex colour alone. */
vec3 clut_fog_mix(vec3 rgb, vec4 col, int u, int v)
{
    if (NOTEX) return rgb;
    return op_clut_fog_mix(u_vram, rgb, col, ivec2(pc.tpage_x, pc.tpage_y),
                           ivec2(pc.clut_x, pc.clut_y), pc.bpp, u, v);
}

void main()
{
#if defined(OP_MOBY_SHELL) || defined(OP_ACTOR_TIE) || defined(OP_MOBY_SNAP)
    /* Written before any discard; a discarded fragment writes nothing. */
    float zout = gl_FragCoord.z;
#ifdef OP_MOBY_SHELL
    zout = op_shell_depth(vRank, DEPTH_REVERSED);
#endif
#ifdef OP_ACTOR_TIE
    zout = op_actor_tie_depth(zout, vRank, vKoff,
        op_key_from_stored(texelFetch(u_hpkey, ivec2(gl_FragCoord.xy), 0).r),
        SLOT_CONTEST, DEPTH_REVERSED);
#endif
#ifdef OP_MOBY_SNAP
    zout = op_snap_depth(zout, vRank, vKoff,
        op_key_from_stored(texelFetch(u_hpkey, ivec2(gl_FragCoord.xy), 0).r),
        texelFetch(u_hpattr, ivec2(gl_FragCoord.xy), 0), DEPTH_REVERSED);
#endif
    gl_FragDepth = zout;
#endif
#if defined(OP_MOBY_SNAP) && defined(OP_PORTAL_COVER)
    float ckoff = op_snapb_contest_koff(vKoff, vRank);   /* the blended snap twin */
#else
    float ckoff = vKoff;
#endif
    /* Set 2 = TERRAIN og KEYS (keyed WORLD faces as their ABSOLUTE og key
     * laid flat - og's per-pixel OT occupancy). Set 1 = MOBY og KEYS
     * (keyed opaque ACTOR faces, same encoding). Set 3 = PROP TRUE DEPTH
     * (curated embedded-prop faces only). Set 4 = the moby og-RANK raster.
     * The verdicts themselves live in psx_key_contest.glsl. */
    vec2 uv = vUV / vQ;
    vec2 tg = op_texel_grad(uv);
    OP_SF_QUAD(uv);
    bool ranked = vRank.x > 0.5;
    float own = op_vz_from_depth(gl_FragCoord.z, DEPTH_REVERSED);
#ifdef OP_PORTAL_COVER
    /* A blended terrain fragment the portal preview covers. */
    if (op_portal_cover_frag(DEPTH_REVERSED)) discard;
#endif
    if (ranked &&
        op_rank_loses(texelFetch(u_mobyrank, ivec2(gl_FragCoord.xy), 0), vRank, own))
        discard;
    /* A RANKED face skips the positive-koff painter contest: rank IS og's
     * exact same-moby painter. Its rank pair carries the rank-image ordinal,
     * not the moby identity, so the contest's own-moby skip
     * (op_akey_select) cannot apply to it - large same-moby faces (jaw vs
     * chin) sit beyond the 64-world margin, so the contest would kill the
     * rank winner while the select kills everything under it (a hole to the
     * clear). The face still STAMPS its key, so keyed terrain keeps yielding
     * to it. */
    /* A drain record belongs to a walked terrain triangle, whose vRank.y is
     * its negative tag; a moby face's is an ordinal or identity, never below
     * 0 (op_drain_record), so its variants carry no lookup. */
#ifdef OP_STAGE_WALK
    float koff = op_drain_koff(ckoff, vRank.y, uv, u_drain);
    if (op_drain_discards(koff)) discard;   /* a sub-cell the drain skips */
#else
    float koff = ckoff;
#endif
#if defined(OP_PORTAL_COVER) && !defined(OP_PORTAL_RIM) && !defined(OP_MOBY_SNAP)
    /* The blended world variant: an unranked non-actor face is terrain. */
    op_key_blend_frag = !ranked && vRank.x > -0.5;
#endif
    if (!ranked && abs(koff) > 0.25) {
        /* The additive glow fan (rank -2) runs the aura contest instead -
         * see psx_key_contest.glsl. */
        if (vRank.x < -1.5) {
            if (op_aura_loses(texelFetch(u_actorkey, ivec2(gl_FragCoord.xy), 0).r,
                              koff - 0.5))
                discard;
        } else {
          if (op_key_loses(
                op_key_from_stored(texelFetch(u_hpkey,    ivec2(gl_FragCoord.xy), 0).r),
                texelFetch(u_hpattr, ivec2(gl_FragCoord.xy), 0),
                op_akey_contest(op_akey_select(
                    texelFetch(u_actorkey,  ivec2(gl_FragCoord.xy), 0).r,
                    texelFetch(u_actorown,  ivec2(gl_FragCoord.xy), 0),
                    op_akey_owner(vRank))),
                op_akey_contest(op_akey_select(
                    texelFetch(u_actorpkey, ivec2(gl_FragCoord.xy), 0).r,
                    texelFetch(u_actorpown, ivec2(gl_FragCoord.xy), 0),
                    op_akey_owner(vRank))),
                op_key_from_stored(texelFetch(u_mobykey,  ivec2(gl_FragCoord.xy), 0).r),
                own, koff, vAkc, op_key_fattr_walk(vRank.x),
                vRank.x < -0.5,     /* unranked moby faces mark rank -1 */
                op_rank_is_prop(vRank.x),
                MOBY_TRUESCOPE, SLOT_CONTEST))
            discard;
        }
    }
    /* A terrain-order moby fragment yields to terrain keyed into its slot
     * or nearer (op_terrain_order_loses). */
    if (op_terrain_order_loses(op_key_from_stored(texelFetch(u_hpkey, ivec2(gl_FragCoord.xy), 0).r),
                               koff, vRank.x, SLOT_CONTEST))
        discard;
    /* A terrain fragment (unranked, not an actor or glow-fan face) keyed
     * behind a key-order moby's key yields to it (op_key_order_yields). */
    int ko = (!ranked && vRank.x > -0.5)
        ? op_key_order_yields(texelFetch(u_actorkey, ivec2(gl_FragCoord.xy), 0).r,
                              texelFetch(u_actorown, ivec2(gl_FragCoord.xy), 0),
                              koff, SLOT_CONTEST)
        : 0;
    if (ko == 1) discard;
    vec4 col = vColor / vQ;
    ivec2 ti = op_texel(uv, tg);
    /* Per-pixel CLUT ladder (psx_hq_fog.glsl), as psx_scene.frag. */
    bool lad = !NOTEX && pc.bpp != 16 && op_hq_ladder_on(pc.hqfog_a, pc.hqfog_b);
    float lpos = lad ? op_hq_ladder_pos(pc.hqfog_a, own, pc.lad_ts, pc.lad_tb) : 0.0;
    int lrow = int(floor(lpos));
#ifdef OP_SCENE_CENSUS
    outColor = op_scene_census(uv, ti, ivec2(pc.clut_x, lad ? op_hq_ladder_row(pc.clut_y, lrow) : pc.clut_y), col);
    return;
#endif
#ifdef OP_SCENE_FILT
    const bool filt = op_sf_on(lad);
    OP_SF_LADDER(lad, lpos);
    OpSceneTexel sf;
    if (filt) sf = OP_SF_TEXEL(uv, ti, col.a);
#endif
    vec4 c = OP_SF_PICK(sf.c, op_decode555(lad ? op_texel_word(u_vram, ivec2(pc.tpage_x, pc.tpage_y),
                                                               ivec2(pc.clut_x, op_hq_ladder_row(pc.clut_y, lrow)),
                                                               pc.bpp, ti.x, ti.y)
                                               : sample_word(ti.x, ti.y)));
    if (c.a == 0.0) discard;
    if (OP_SF_PICK(false, lad) && lpos > float(lrow)) {
        uint w1 = op_texel_word(u_vram, ivec2(pc.tpage_x, pc.tpage_y),
                                ivec2(pc.clut_x, op_hq_ladder_row(pc.clut_y, lrow + 1)), pc.bpp, ti.x, ti.y);
        if (w1 != 0u) c.rgb = mix(c.rgb, op_decode555(w1).rgb, lpos - float(lrow));
    }
    if (NOTEX) c.rgb = vec3(128.0 / 255.0);
    else c.rgb = op_hq_fog(c.rgb, pc.hqfog_a, pc.hqfog_b, own, pc.lad_ts, pc.lad_tb);
    vec3 rgb = clamp(c.rgb * col.rgb * (255.0 / 128.0), 0.0, 1.0);
    rgb = OP_SF_PICK(OP_SF_LIT(rgb, sf, col), clut_fog_mix(rgb, col, ti.x, ti.y));
    outColor = ko == 2 ? vec4(1.0, 0.0, 1.0, 1.0) : OP_SF_PICK(op_sf_out(rgb, sf), vec4(rgb, c.a));
#ifdef OP_SCENE_FILT
    if (OP_SCENE_FILTER == OP_SF_PAINT && filt) outColor = op_sf_paint(uv, ti, col.a);
#endif
    if (op_key_tier_hit >= 0.0) outColor = op_key_tier_mark(op_key_tier_hit);
    outColor = op_src_tint_scene(outColor, vSrcWalk);
    outColor = op_key_blend_paint(outColor);
}

#ifdef OP_FILTER_FORM
#include "psx_tap_form_text.glsl"
#endif
