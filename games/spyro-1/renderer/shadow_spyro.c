// games/spyro-1/renderer/shadow_spyro.c - the SPYRO SILHOUETTE SHADOW
// renderer (func_80059A48 / r_shadows.s) re-derived from gamestate in float,
// plus its A/B harness. It is a separate renderer from the moby drop-shadows
// (renderer/shadow.c, shared between games): an untextured gouraud G3 fan
// (GPU code 0x32) projecting Spyro's silhouette onto the floor, drawn with
// PSX semi-transparent ABR mode 2 (B-F, SUBTRACTIVE - the shadow grey darkens
// the ground; the bundled draw-mode word 0xE1000640 carries ABR bits 0b10).
//
// STATIC ASM FINDINGS:
//   * the draw bundles an E1 draw-mode mini-packet (DMA tag len 2) ahead of
//     each G3 (DMA tag len 6); the G3 fan is (anchor, strip[i], strip[i+1])
//     with color0=0x608080 and color1=color2=0.
//
// Determinism: never writes PSX RAM. Calls the real renderer exactly once
// (behaviour-identical to normal dispatch) then only READS state afterwards.
// Gated by OPENPETE_SHADOW_VERIFY (dump/A/B) or a native renderer mode
// (--renderer vk; scene feed); inert fall-through otherwise.

#include "feature_registry.h"
#include "openpete_env_rows.h"
#include "openpete_vstream.h"
#include "reextract.h"  /* sub-tick re-extract entry */
#include "renderer/player.h"           /* per-call records of the player hooks */
#include "renderer/native_gte.h"    /* shared GTE float-mirror math */
#include "renderer/shadow.h"        /* shared prim capture, projection, decal params */
#include "psx_runtime_internal.h"   /* full CPUState (gte_ctrl, read_word, a0..) */
#include "openpete_native_render.h"
#include "renderer/render_paths.h"  /* --render-paths isolation */
#include "renderer/hook_bracket.h"  /* the shared feeder hook bracket */
#include "renderer/player_hide.h"  /* --hide-player */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spyro-1/gen/spyro1_symbols.gen.h"
#include "openpete_profile.h"   /* OP_PROF_ACCUM_SCOPE - fiber-hook cost split */
#include "openpete_thread_roles.h"

extern void     func_80059A48(CPUState* cpu);  /* the real SPYRO-shadow renderer */
extern unsigned openpete_frame;

/* ---- spyro-shadow dump ---------------------------------------------------- */
/** @brief Prints the Spyro shadow's inputs and the post-call scratchpad to stderr, read-only.
 *
 * Prints the D_SPYROSHADOW words (over-water flag +0x24, ground position
 * +0x10..+0x18, +0x08, +0x0C, +0x1C), the g_Spyro heading (+0x0E),
 * keyframe selectors (+0x18, +0x1E) and lerp factor (+0x24), the camera
 * position, the keyframe A/B navigation through g_Models[0], the ring
 * table D_8006E268, the captured prims, and the scratchpad
 * 0x1F800000..+0xA0: the .s's working buffer, holding the lerped
 * silhouette (from +0x00), the projected strip SXY/SZ (+0x08..+0x78) and
 * the ring radii and Y (+0x80, +0x90). The scratchpad is the reference
 * the native lerp and ring math were derived against.
 * @param cpu The guest CPU state, after func_80059A48 ran. */
static void shadow_spyro_dump(CPUState* cpu) {
    fprintf(stderr, "\n=== [shadow-spyro-dump f=%u] ===\n", openpete_frame);
    int overwater = (int)cpu->read_word(D_SPYROSHADOW + 0x24);
    int sx = (int)cpu->read_word(D_SPYROSHADOW + 0x10);
    int sy = (int)cpu->read_word(D_SPYROSHADOW + 0x14);
    int sz = (int)cpu->read_word(D_SPYROSHADOW + 0x18);
    fprintf(stderr, "  SpyroShadow: overwater=%d pos=(%d,%d,%d)  +0x08=%08X +0x0C=%08X +0x1C=%08X\n",
            overwater, sx, sy, sz,
            cpu->read_word(D_SPYROSHADOW+8), cpu->read_word(D_SPYROSHADOW+0xC),
            cpu->read_word(D_SPYROSHADOW+0x1C));
    int heading = (int)cpu->read_byte(G_SPYRO+0x0E);
    uint32_t selX = cpu->read_half(G_SPYRO+0x18), selY = cpu->read_half(G_SPYRO+0x1E);
    int factor = (int)cpu->read_byte(G_SPYRO+0x24);
    uint32_t models0 = cpu->read_word(G_MODELS);
    fprintf(stderr, "  g_Spyro: heading(+0x0E)=%d selX(+0x18)=%04X selY(+0x1E)=%04X factor(+0x24)=%d\n",
            heading, selX, selY, factor);
    fprintf(stderr, "  g_Models[0]=%08X  camera pos=(%d,%d,%d)\n", models0,
            (int)cpu->read_word(G_CAMERA+0x28), (int)cpu->read_word(G_CAMERA+0x2C),
            (int)cpu->read_word(G_CAMERA+0x30));

    /* model navigation: keyframe A = (selX.lo submodel, selY.lo sub); B = (.hi,.hi) */
    if (models0 >= 0x80000000u && models0 < 0x80800000u) {
        uint32_t subA = cpu->read_word(models0 + ((selX & 0xFF) << 2) + 0x38);
        uint32_t subB = cpu->read_word(models0 + (((selX >> 8) & 0xFF) << 2) + 0x38);
        uint32_t vdA = cpu->read_word(subA + ((selY & 0xFF) << 2) + 0x24);
        uint32_t vdB = cpu->read_word(subB + (((selY >> 8) & 0xFF) << 2) + 0x24);
        uint32_t vmA = openpete_vstream_addr(vdA & 0x1FFFFFu, 1), vmB = openpete_vstream_addr(vdB & 0x1FFFFFu, 1);
        fprintf(stderr, "  nav: subA=%08X subB=%08X vdA=%08X->%08X vdB=%08X->%08X\n",
                subA, subB, vdA, vmA, vdB, vmB);
        fprintf(stderr, "  keyframe A words: %08X %08X   B words: %08X %08X\n",
                cpu->read_word(vmA), cpu->read_word(vmA+4), cpu->read_word(vmB), cpu->read_word(vmB+4));
    }

    fprintf(stderr, "  ring D_8006E268[0..15]:\n   ");
    for (int i = 0; i < 16; i++) { fprintf(stderr, " %08X", cpu->read_word(D_RING + (uint32_t)i*4)); if (i==7) fprintf(stderr, "\n   "); }
    /* post-call scratchpad: the .s's working buffer */
    fprintf(stderr, "\n  scratch 0x1F800000..0xA0 (post-call):\n");
    for (int r = 0; r < 0xA0; r += 16) {
        fprintf(stderr, "    +%02X:", r);
        for (int b = 0; b < 16; b += 4) fprintf(stderr, " %08X", cpu->read_word(0x1F800000u + (uint32_t)(r+b)));
        fprintf(stderr, "\n");
    }
    shadow_dump_prims("shadow-spyro");
    fprintf(stderr, "=== end shadow-spyro-dump ===\n\n");
}

/* ===========================================================================
 *  SPYRO SILHOUETTE SHADOW - native float walk. Re-derived from gamestate: the
 *  silhouette is the model's shadow keyframes A/B (g_Models[0] + g_Spyro
 *  selectors) interpolated by g_Spyro+0x24, doubled to 16 ring points (point +
 *  midpoint); each point's direction is D_8006E268[k] scaled by its radius, its
 *  height comes from the SpyroShadow struct's first eight bytes, and the ring
 *  turns by g_Spyro+0x0E about the vertical (spsh_pose). The routine rounds
 *  every one of these to an integer; this walk keeps the fractions. A
 *  sub-tick present blends two ticks' rings (shadow_pose_ring). Emits a G3 fan
 *  (anchor, strip[k], strip[k+1]), subtractive (ABR mode 2).
 * =========================================================================== */

/* native Spyro-shadow strip tris (G3 fan, untextured) */
typedef struct { float sx[3], sy[3], sz[3]; uint32_t rgb[3]; int slot; } sptri;
#define MAX_SPTRI 64
static sptri s_sptri[MAX_SPTRI]; static int s_sptri_n;
/* The same fan in the footprint decal's form, fed in place of s_sptri. */
static shadow_fan s_fan;

#define SPSH_BLOCK_LEN 0x28u   /* bytes read of either state block */
#define SPSH_POS       0x10u   /* world position, three words */

/** @brief The eight silhouette bytes of one of Spyro's keyframes.
 *
 * @param cpu The guest CPU state.
 * @param model Spyro's model.
 * @param anim The animation index.
 * @param frame The frame index within it.
 * @param out Receives the bytes. */
static void spsh_frame_bytes(CPUState* cpu, uint32_t model, uint8_t anim, uint8_t frame, uint8_t out[8]) {
    const uint32_t sub = cpu->read_word(model + ((uint32_t)anim << 2) + 0x38);
    /* Spyro's frame words carry the stream address halved (or a handle); the resolver undoes both. */
    const uint32_t vm = openpete_vstream_addr(cpu->read_word(sub + ((uint32_t)frame << 2) + 0x24) & 0x1FFFFFu, 1);
    for (uint32_t i = 0; i < 8; i++) out[i] = cpu->read_byte(vm + i);
}

/** @brief One tick's ring pose from its state blocks, in float.
 *
 * Eight radii from keyframes A and B (the byte pairs at g_Spyro +0x18 and
 * +0x1E) blended by the sixteenths at +0x24, eight rim heights from the first
 * eight signed bytes of the shadow block, both scaled by three quarters when
 * `shrunk` is set and doubled to sixteen by midpoints. Point k is its radius
 * along the packed direction D_8006E268[k] over 1024, its height times 4, and
 * the heading at g_Spyro +0x0E turns the ring.
 * @param cpu The guest CPU state; supplies the model and the directions.
 * @param sh The tick's shadow state block.
 * @param sp The tick's g_Spyro block, for the heading.
 * @param sil The g_Spyro block the silhouette is read from.
 * @param shrunk The three-quarter scale.
 * @param o Receives the pose.
 * @return 1 when built; 0 when Spyro's model is not loaded. */
static int spsh_pose(CPUState* cpu, const uint8_t* sh, const uint8_t* sp, const uint8_t* sil,
                     int shrunk, shadow_pose* o) {
    const uint32_t model = cpu->read_word(G_MODELS);
    if (model < 0x80000000u || model >= 0x80800000u) return 0;
    uint8_t a[8], b[8];
    const float f = (float)sil[0x24] / 16.0f;
    spsh_frame_bytes(cpu, model, sil[0x18], sil[0x1E], a);
    memcpy(b, a, sizeof b);
    if (sil[0x24]) spsh_frame_bytes(cpu, model, sil[0x19], sil[0x1F], b);
    const float scale = shrunk ? 0.75f : 1.0f;
    float r[9], y[9];
    for (int i = 0; i < 8; i++) {
        r[i] = ((float)a[i] + ((float)b[i] - (float)a[i]) * f) * scale;
        y[i] = (float)(int8_t)sh[i] * scale;
    }
    r[8] = r[0]; y[8] = y[0];                       /* the doubling loop's wrap */
    o->rot[0] = (float)sp[0x0E]; o->rot[1] = 0.0f; o->rot[2] = 0.0f;
    for (int k = 0; k < 16; k++) {
        const int i = k >> 1, mid = k & 1;
        const float rk = mid ? (r[i] + r[i + 1]) / 2.0f : r[i];
        const float yk = mid ? (y[i] + y[i + 1]) / 2.0f : y[i];
        const uint32_t d = cpu->read_word(D_RING + (uint32_t)k * 4);
        o->ring[k][0] = rk * (float)shadow_s16((int)(d >> 16)) / 1024.0f;
        o->ring[k][1] = yk * 4.0f;
        o->ring[k][2] = rk * (float)shadow_s16((int)(d & 0xFFFF)) / 1024.0f;
    }
    return 1;
}

/** @brief The ring round the anchor for this feed: the live tick's, or between the record pair's two ticks.
 *
 * The three-quarter scale is the newer tick's on both, so its change shows at
 * once, as the game shows it.
 * @param cpu The guest CPU state.
 * @param pp The record pair, or NULL.
 * @param w Receives the sixteen points in the GTE's input axes.
 * @return 1 when built; 0 when Spyro's model is not loaded. */
static int spsh_ring(CPUState* cpu, const shadow_pose_pair* pp, float w[16][3]) OP_REQUIRES(sim) {
    shadow_pose prev, curr;
    if (pp) {
        if (!spsh_pose(cpu, pp->curr_sh, pp->curr_pl, pp->curr_pl, s_fan.shrunk, &curr) ||
            !spsh_pose(cpu, pp->prev_sh, pp->prev_pl, pp->shape_on ? pp->prev_pl : pp->curr_pl,
                       s_fan.shrunk, &prev)) return 0;
        shadow_pose_ring(&prev, &curr, pp->alpha, w);
        double up[2];
        shadow_pose_heights(pp, SPSH_POS, up);
        shadow_fan_set_ellipse(&s_fan, &prev, &curr, up, pp->alpha);
        return 1;
    }
    uint8_t sh[SPSH_BLOCK_LEN], sp[SPSH_BLOCK_LEN];
    for (uint32_t i = 0; i < SPSH_BLOCK_LEN; i++) {
        sh[i] = cpu->read_byte(D_SPYROSHADOW + i);
        sp[i] = cpu->read_byte(G_SPYRO + i);
    }
    if (!spsh_pose(cpu, sh, sp, sp, s_fan.shrunk, &curr)) return 0;
    shadow_pose_ring(NULL, &curr, 1.0, w);
    const double z = (double)(int32_t)cpu->read_word(D_SPYROSHADOW + SPSH_POS + 8u);
    shadow_fan_set_ellipse(&s_fan, NULL, &curr, (const double[2]){ z, z }, 1.0);
    return 1;
}

/** @brief Under OPENPETE_SHADOW_DECAL_DEBUG, checks the decal's world reconstruction on the anchor every 64th feed.
 *
 * Runs the shader's formulas with the pushed inverse on the anchor's own
 * screen point and view-Z and prints the result beside the anchor's world
 * position. The variable is read once.
 * @param v The projection view.
 * @param p The pushed parameters.
 * @param a The projected anchor.
 * @param pos The anchor's world position. */
static void spsh_decal_debug(const ngte_view* v, const openpete_shadow_decal_params* p,
                             const shadow_pt* a, const double pos[3]) OP_REQUIRES(sim) {
    static int on OP_GUARDED_BY(sim) = -1;
    static int n OP_GUARDED_BY(sim) = 0;
    if (on < 0) on = op_envrow_get("OPENPETE_SHADOW_DECAL_DEBUG") != NULL;
    if (!on || (n++ % 64) != 0) return;
    const double m[3] = { (a->sx - v->ofx) * a->sz / v->H_eff, (a->sy - v->ofy) * a->sz / v->H_eff, a->sz };
    const float* col[3] = { p->cam_col0, p->cam_col1, p->cam_col2 };
    double V[3];
    for (int j = 0; j < 3; j++) V[j] = (col[j][0] * m[0] + col[j][1] * m[1] + col[j][2] * m[2]) / 4096.0;
    fprintf(stderr, "[shdecal-dbg] recon=(%.0f %.0f %.0f) truth=(%.0f %.0f %.0f) sxy=(%.0f %.0f) vz=%.0f\n",
            v->cam[0] + V[2], v->cam[1] - V[0], v->cam[2] - V[1], pos[0], pos[1], pos[2],
            a->sx, a->sy, a->sz);
}

/** @brief Builds the Spyro shadow fan and pushes the footprint decal's parameters.
 *
 * Empties the fan and returns when Spyro is over water. The anchor and the
 * ring are the live record's, or on a sub-tick present those between the
 * record pair's two ticks; both project in float through the view's camera.
 * @param cpu The guest CPU state, read only. */
static void shadow_spyro_build(CPUState* cpu) OP_REQUIRES(sim) {
    s_sptri_n = 0;
    if ((int)cpu->read_word(D_SPYROSHADOW + 0x24) > 0) return;     /* over water: no shadow */

    ngte_view view; ngte_view_build(cpu, &view);   /* one projection view per walk */
    const ngte_view* v = &view;
    const shadow_pose_pair* pp = shadow_pose_get_pair();

    /* ground anchor: (shadowPos - camPos) swizzled, RTPS through camera (TR=0) */
    double pos[3];
    for (int i = 0; i < 3; i++) pos[i] = (double)(int32_t)cpu->read_word(D_SPYROSHADOW + SPSH_POS + 4u * (uint32_t)i);
    if (pp && pp->pos_on) shadow_pose_anchor(pp, SPSH_POS, pos);
    const double av[3] = { v->cam[1] - pos[1], v->cam[2] - pos[2], pos[0] - v->cam[0] };
    double TR[3]; shadow_ground_tr(v->cam_M, av[0], av[1], av[2], TR);
    const double ZERO[3] = {0,0,0};
    shadow_pt anchor; shadow_project(v->cam_M, ZERO, v->ofx, v->ofy, v, av[0], av[1], av[2], &anchor);

    /* The camera reconstruction the decal recovers each terrain pixel's world
     * position with, refreshed every extract, so it tracks the interpolated
     * camera. Never written to PSX RAM. */
    openpete_shadow_decal_params p;
    shadow_push_decal_params(v, v->cam_M, v->ofx, v->ofy, v->H_eff, &p);
    spsh_decal_debug(v, &p, &anchor, pos);

    /* a rim direction over an edge scales the whole ring by 3/4 */
    s_fan.shrunk = (cpu->read_word(D_SPYROSHADOW + 0x08) | cpu->read_word(D_SPYROSHADOW + 0x0C)) != 0;
    float w[16][3];
    if (!spsh_ring(cpu, pp, w)) return;
    shadow_pt strip[16];
    for (int k = 0; k < 16; k++)
        shadow_project(v->cam_M, TR, v->ofx, v->ofy, v, w[k][0], w[k][1], w[k][2], &strip[k]);

    /* G3 fan: (anchor, strip[k], strip[k+1]); color0=0x608080, c1=c2=0. Each
     * triangle's ordering-table slot is (key >> 9) - SpyroShadow+0x1C
     * (r_shadows.s 80059E9C-80059F34). */
    const int bias = (int)cpu->read_word(D_SPYROSHADOW + 0x1C);
    s_fan.anchor = anchor;
    memcpy(s_fan.ring, strip, sizeof strip);
    s_fan.tri_mask = 0xFFFFu;           /* the routine links all sixteen */
    s_fan.anchor_rgb = 0x608080u;
    s_fan.anchor_up = pos[2];
    s_fan.caster_up = shadow_caster_up(cpu, pos[2]);   /* the staged record, as the anchor */
    memcpy(s_fan.C, v->cam_M, sizeof s_fan.C);
    s_fan.ofx = v->ofx; s_fan.ofy = v->ofy; s_fan.H = v->H_eff;
    for (int k = 0; k < 16; k++) {
        if (s_sptri_n >= MAX_SPTRI) break;
        sptri* t = &s_sptri[s_sptri_n++];
        shadow_pt* p1 = &strip[k]; shadow_pt* p2 = &strip[(k+1) & 15];
        t->slot = shadow_ot_slot(anchor.sz, p1->sz, p2->sz, 9, bias);
        s_fan.slot[k] = t->slot;
        t->sx[0]=anchor.sx; t->sy[0]=anchor.sy; t->sz[0]=anchor.sz; t->rgb[0]=0x608080u;
        t->sx[1]=p1->sx;    t->sy[1]=p1->sy;    t->sz[1]=p1->sz;    t->rgb[1]=0;
        t->sx[2]=p2->sx;    t->sy[2]=p2->sy;    t->sz[2]=p2->sz;    t->rgb[2]=0;
    }
}

/** @brief Feeds the Spyro shadow to the native scene as the fan's footprint prism hull.
 *
 * Builds the fan (shadow_spyro_build) and passes it to shadow_fan_feed,
 * which draws it subtractive (ABR mode 2) and colours each pixel by the
 * footprint decal. Returns without feeding when the player shadow feed is
 * disabled, the fan is empty (Spyro over water) or the player is hidden
 * (player_hide_active).
 * @param cpu The guest CPU state.
 * @param slot The model record the shadow renders under (spyro_records.h), the player slot of its tag; negative reads as 0. */
static void shadow_spyro_feed_native(CPUState* cpu, int slot) OP_REQUIRES(sim) {
    if (!shadow_player_feed_enabled()) return;
    shadow_spyro_build(cpu);
    if (s_sptri_n <= 0) return;
    const int hide = player_hide_active();
    player_hide_count(PH_CAT_PLAYER_SHADOW, s_sptri_n, hide);
    if (hide) return;
    render_material_level_push(cpu);
    openpete_native_scene_begin_frame(openpete_frame);
    openpete_native_scene_set_tag(OPENPETE_TAG_SHADOW(OPENPETE_TAG_SHADOW_PLAYER, (uint32_t)(slot < 0 ? 0 : slot)));
    shadow_fan_feed(cpu, &s_fan);
    openpete_native_scene_set_tag(0);
}

/** @brief Compares the native Spyro shadow fan with the captured G3 prims and prints the result to stderr.
 *
 * Both are in fan order (anchor, strip[k], strip[k+1]) and are compared
 * element-wise against the prims' int16 SXY: mean and worst per-vertex L1
 * distance, triangles with a vertex over 2 px, and vertex colour
 * mismatches. Prints VACUOUS when the routine emitted no untextured
 * triangle or the native
 * fan is empty.
 * @param cpu The guest CPU state. */
static void shadow_spyro_compare(CPUState* cpu) OP_REQUIRES(sim) {
    shadow_spyro_build(cpu);
    int np = shadow_prim_count();
    int g3 = 0;
    for (int p = 0; p < np; p++) {
        const shadow_prim* pr = shadow_prim_at(p);
        if (!pr->textured && pr->nv == 3) g3++;
    }
    if (g3 == 0 || s_sptri_n == 0) {
        fprintf(stderr, "[shadow-spyro f=%u] VACUOUS native=%d G3=%d (nothing compared)\n",
                openpete_frame, s_sptri_n, g3);
        return;
    }
    int n = s_sptri_n < g3 ? s_sptri_n : g3;
    double worst = 0, sum = 0; int over2 = 0, nv = 0, qi = 0, cbad = 0;
    for (int p = 0; p < np && qi < n; p++) {
        const shadow_prim* pr = shadow_prim_at(p);
        if (!(!pr->textured && pr->nv == 3)) continue;
        sptri* c = &s_sptri[qi];
        double tw = 0;
        for (int k = 0; k < 3; k++) {
            double dx = c->sx[k]-pr->x[k], dy = c->sy[k]-pr->y[k];
            double d = (dx<0?-dx:dx) + (dy<0?-dy:dy);
            sum += d; nv++; if (d > tw) tw = d;
            if (c->rgb[k] != pr->rgb[k]) cbad++;
        }
        if (tw > worst) worst = tw;
        if (tw > 2.0) over2++;
        qi++;
    }
    fprintf(stderr, "[shadow-spyro f=%u] native=%d G3=%d cmp=%d mean|dSXY|=%.2f worst=%.1fpx "
                    "over2px=%d/%d rgbMismatch=%d\n",
            openpete_frame, s_sptri_n, g3, n, nv?sum/nv:0, worst, over2, n, cbad);
}

/** @brief Runs the guest Spyro shadow renderer func_80059A48; the hook bracket's draw callback.
 *
 * @param cpu The guest CPU state.
 * @param addr Unused. */
static void shadow_spyro_run_draw(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim); (void)addr; func_80059A48(cpu); }

static hook_bracket_state s_shadow_spyro_hb;
static const hook_bracket_desc k_shadow_spyro_bracket = {
    .path = RP_SHADOW, .prof_tag = "shadow.srend",
    .run = shadow_spyro_run_draw, .verify_enabled = shadow_verify_enabled,
    .st = &s_shadow_spyro_hb,
};

/** @brief Dispatch hook for func_80059A48: runs the guest shadow draw once, then feeds or verifies.
 *
 * The draw goes through hook_bracket_run, which runs it exactly once and
 * records the polybuf interval it emitted. When that interval is non-empty
 * the shadow record is appended for the sub-tick replay and the prims are
 * captured; the native fan is fed when the scene is live and RP_SHADOW is
 * enabled. Under the verify latch, past shadow_verify_frame, it dumps once
 * and compares the fan with the captured prims for up to 60 calls. It only
 * reads PSX RAM after the draw.
 * @param cpu The guest CPU state.
 * @param addr The hooked entry address, 0x80059A48.
 * @return 0 when the bracket declined and the ordinary dispatch runs the
 *         draw; 1 when the hook ran it. */
static int on_80059A48_shadow_spyro(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim);
    uint32_t startp, endp; int feed, verify;
    if (!hook_bracket_run(cpu, addr, &k_shadow_spyro_bracket, &startp, &endp, &feed, &verify))
        return 0;
    int slot = 0;
    if (endp > startp) slot = player_records_shadow_append(cpu);   /* the shadow record, bound to its model record */

    if ((feed || verify) && endp > startp) shadow_capture_prims(cpu, startp, endp);

    if (feed && endp > startp && render_path_enabled(RP_SHADOW)) {
        shadow_spyro_feed_native(cpu, slot);         /* native gamestate walk */
    }

    if (verify && endp > startp && openpete_frame >= shadow_verify_frame()) {
        static int s_dumped = 0, s_reports = 0;
        if (!s_dumped) { shadow_spyro_dump(cpu); s_dumped = 1; }
        if (s_reports < 60) { shadow_spyro_compare(cpu); s_reports++; }
    }
    return hook_bracket_end(&k_shadow_spyro_bracket);
}

/* Documented at its declaration in reextract.h. */
void shadow_spyro_reextract(CPUState* cpu, int slot) OP_REQUIRES(sim) {
    if (!hook_reextract_ready_held(RP_SHADOW, player_records_held_pick())) return;
    shadow_spyro_feed_native(cpu, slot);
}

static const feature_dispatch_entry_t shadow_spyro_dispatch[] = {
    { 0x80059A48u, on_80059A48_shadow_spyro, 0u },
    { 0u, NULL, 0u },
};

const feature_module_t shadow_spyro_module = {
    .name           = "shadow_spyro_native",
    .apply_options  = NULL,
    .dispatch_table = shadow_spyro_dispatch,
};
