/* core/renderer/nr/nr_overlays.c - the stats block, the version line, the
 * settings menu and the on-screen messages (nr_overlays.h).
 *
 * Overlay space: the unit is the window's height, the origin top left, y
 * down. Glyphs render into a supersampled target per block and composite
 * through one resolve pipeline; without it they draw at 1x. */

#include "nr_overlays.h"
#include "nr_device.h"
#include "nr_plain_draw.h"
#include "openpete_build_id.h"
#include "openpete_env_rows.h"
#include "openpete_interp.h"
#include "openpete_log.h"
#include "openpete_menu.h"
#include "openpete_mutex_once.h"
#include "openpete_native_render.h"
#include "openpete_osd.h"
#include "openpete_overlay_anchor.h"
#include "openpete_perf_stats.h"
#include "openpete_record.h"
#include "openpete_time.h"
#include "rhi.h"

#include <SDL3/SDL.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define OVL_MAX_VERTS 16384  /* overlay (3D text-moby glyph) vertex cap (see draw_perf_overlay);
                             * sized for the 4-line detailed readout, not a 1-line counter */

#define VER_MAX_VERTS 16384  /* build-version line glyph verts (see draw_version_overlay) */
#define MENU_MAX_VERTS 256   /* in-game menu panel/border/selection quads (see draw_menu_overlay) */
#define MENU_GLYPH_MAX OPENPETE_MENU_GLYPH_MAX /* in-game menu 3D glyph layer verts */
/* Stats-overlay supersampling: render the glyphs at OVL_SS_FACTOR× into a small
 * RGBA target covering the top-left ovl_region_w() × ovl_region_h() of the frame (in
 * win_h-fraction units, matching the glyph layout's win_h-relative coords), then
 * box-downsample + alpha-blend onto the frame so the corner counter is crisp at
 * any resolution. The region is generous enough for "FPS: 9999".
 *
 * Height follows the stats level: the detailed readout is four lines, and a
 * region sized for one would clip the rest. It is not simply always tall -
 * the supersample target holds OVL_SS_FACTOR^2 samples per pixel of it, so
 * the unused height would cost real GPU memory in the common case. */
#define OVL_SS_FACTOR  4
/* Fallback region, used only until the game-side builder pushes a real extent
 * (openpete_native_set_overlay_extent) - before the glyph font has ever
 * cached, nothing draws anyway. The builder owns the rect because it is the
 * side that can MEASURE the text; the renderer only reads it back. */
#define OVL_REGION_W   0.30f
#define OVL_REGION_H   0.05f
/* Settings-menu glyph supersample factor. The menu region is the whole (tall)
 * panel, so this is smaller than OVL_SS_FACTOR to keep the target memory sane at
 * high resolutions (2× = 4 samples/px, a clear anti-alias). */
#define MENU_SS_FACTOR 2
/* OSD toast supersample. 2x, like the menu and for the same reason: this
 * layer re-renders on EVERY sim tick (the gold shimmer is baked into vertex
 * colours at emit time, so it cannot be built once), and 4x over eight slots
 * buys nothing the eye can find. The grid is FIXED - max visible x max slot
 * extent - and reallocated only on a window resize, because every SS target
 * rebuild waits the device idle and toasts arrive, expire and repaint many
 * times a second. */
#define OSD_SS_FACTOR   2
/* Dark outline width, in output pixels, of each supersampled text surface's
 * composite (overlay_resolve.frag): the settings menu's glyphs carry one; the
 * performance readout, the version line and the OSD toasts carry none. */
#define OVL_OUTLINE_PX  0
#define MENU_OUTLINE_PX 1
#define OSD_OUTLINE_PX  0
#define OSD_SLOT_W      0.62f   /* max toast box width,  overlay units */
#define OSD_GRID_H      OPENPETE_OSD_GRID_H
#define OSD_GLYPH_MAX   OPENPETE_OSD_GLYPH_MAX

/* What the stats overlay's supersample target holds: the stats glyph list it
 * was rasterized from (the stage's take count), the target's generation, the
 * region the glyphs were projected into and the pipe that drew them. The
 * raster reads nothing else: a glyph vertex is unranked with no key offset,
 * so the pipe's key contest keeps every fragment, and the colour is the
 * vertex colour. Equal keys therefore mean an identical image. */
typedef struct { unsigned list, gen; float rw, rh; const rhi_pipeline *pipe; } ovl_ss_key_t;

/* A supersampled layer of glyphs: its render target, and the quad that composites it into the picture. */
typedef struct {
    rhi_texture *tex;
    int          w, h;    /* the target's extent */
    unsigned     gen;     /* bumped on each (re)creation of tex; the stats block's alone is counted */
    rhi_buffer  *quad;
} nr_text_surface;

/* What the stats block, the version line, the settings menu and the
 * on-screen messages own on the device. A surface without its target or its
 * quad falls back to glyphs at 1x, the messages to no layer. */
typedef struct {
    /* Stats block: the glyphs render into perf.tex at OVL_SS_FACTOR times
     * the region, and the resolve pipeline box-downsamples and blends them over
     * the picture (draw_perf_overlay). */
    rhi_buffer     *perf_vb;           /* glyph vertices (NDC), rebuilt with the raster */
    nr_text_surface perf;              /* its quad is rebuilt when one of the six below changes */
    ovl_ss_key_t    perf_held;         /* what perf.tex holds (prepare_perf_overlay_ss); gen 0: nothing */
    unsigned long long perf_rasters, perf_reused;   /* rasters run, presents that reused one */
    int             perf_quad_win_w, perf_quad_win_h;   /* the window the quad was built for */
    float           perf_quad_ox, perf_quad_oy;     /* the block's top-left it was built at, overlay space */
    float           perf_quad_rw, perf_quad_rh;     /* the region it was built at (follows the pushed extent) */

    /* Version line: the same route at its own region and placement. Its quad
     * carries the fade as its tint, so it is rebuilt every present. */
    rhi_buffer     *ver_vb;            /* glyph vertices (NDC) */
    nr_text_surface ver;

    /* Settings menu: the glyph and border layer renders into menu.tex at
     * MENU_SS_FACTOR times the panel, which is much larger than the stats
     * block, and composites through the same pipe. */
    rhi_buffer     *menu_vb;           /* the panel's quad (NDC) */
    rhi_buffer     *menu_glyph_vb;     /* glyph vertices (NDC, depth-tested) */
    nr_text_surface menu;              /* its quad is the panel rect */
    int             menu_quad_win_w, menu_quad_win_h;   /* the window the quad was built for */

    /* On-screen messages: osd.tex is one grid with room for OPENPETE_OSD_MAX
     * toasts, rebuilt on a resize alone. Each present draws one quad per
     * toast, sampling the toast's rows and tinted by its fade. osd.quad holds
     * them all and is a per-present ring: a sliding toast moves its quad
     * every present, and a single buffer rewritten under a device idle would
     * idle the device on each. */
    rhi_buffer     *osd_glyph_vb;      /* toast glyphs and borders (NDC, depth-tested) */
    rhi_buffer     *osd_panel_vb;      /* the toasts' subtractive panels */
    nr_text_surface osd;
    /* The grid's extent at 1x, in one word: width | height << 32. The present
     * thread writes it when the grid is (re)built, and the sim thread's glyph
     * builder lays out against it; two ints could pair a new width with an
     * old height for a tick. Relaxed at both ends: the word is all that is
     * published, the reader follows it to nothing else. */
    _Atomic(uint64_t) osd_slot_px;
} nr_overlays;
static nr_overlays s_ovl;

bool nr_overlays_create(rhi_device *dev)
{
    s_ovl.perf_vb = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * OVL_MAX_VERTS);
    s_ovl.perf.quad = rhi_create_vertex_buffer(dev, sizeof(rhi_vertex) * 6);
    s_ovl.menu_vb = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * MENU_MAX_VERTS);
    s_ovl.menu_glyph_vb = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * MENU_GLYPH_MAX);
    s_ovl.menu.quad = rhi_create_vertex_buffer(dev, sizeof(rhi_vertex) * 6);
    /* The toasts' glyph list is rebuilt every sim tick: the shimmer is baked
     * per vertex. */
    s_ovl.osd_glyph_vb = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * OSD_GLYPH_MAX);
    s_ovl.osd.quad = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * OPENPETE_OSD_MAX * 6);
    /* The toasts' panels have a buffer of their own beside menu_vb: a toast
     * is up while the menu is open whenever a setting changes, and a second
     * update of one buffer inside the command buffer would overwrite the
     * bytes the first draw reads at execution time. */
    s_ovl.osd_panel_vb = rhi_create_vertex_buffer_dynamic(dev, sizeof(rhi_vertex) * OPENPETE_OSD_MAX * 6);
    return s_ovl.perf_vb != NULL;
}

/** @brief Destroy a surface's target and quad; either may be missing.
 *
 * @param dev The device.
 * @param s The surface. */
static void text_surface_destroy(rhi_device *dev, const nr_text_surface *s)
{
    rhi_destroy_texture(dev, s->tex);
    rhi_destroy_buffer(dev, s->quad);
}

void nr_overlays_destroy(rhi_device *dev)
{
    text_surface_destroy(dev, &s_ovl.perf);
    text_surface_destroy(dev, &s_ovl.ver);
    text_surface_destroy(dev, &s_ovl.menu);
    text_surface_destroy(dev, &s_ovl.osd);
    rhi_destroy_buffer(dev, s_ovl.perf_vb);
    rhi_destroy_buffer(dev, s_ovl.ver_vb);
    rhi_destroy_buffer(dev, s_ovl.menu_vb);
    rhi_destroy_buffer(dev, s_ovl.menu_glyph_vb);
    rhi_destroy_buffer(dev, s_ovl.osd_glyph_vb);
    rhi_destroy_buffer(dev, s_ovl.osd_panel_vb);
    memset(&s_ovl, 0, sizeof(s_ovl));
}

static int s_fps_in_record_pref = -1;  /* --record-fps-overlay: -1 unset, 0/1 explicit */
static int s_fps_in_record = -1;       /* resolved lazily (pref, else env); setter resets */
void openpete_native_set_fps_in_record(int pref) {
    s_fps_in_record_pref = pref;
    s_fps_in_record = -1;   /* re-resolve on the next recorded frame (live toggle) */
}

/* Overlay geometry built from Spyro's own 3D HUD text mobys (see
 * openpete_native_render.h). The game-side emitter (text_moby_native) pushes a
 * triangle list each frame; draw_perf_overlay draws it on the live present, or
 * nothing when empty (the game side caches the glyph models, so this is empty
 * only before the font has ever loaded - there is no bitmap fallback). Carries
 * the performance-stats readout; reusable for other text overlays. */
/* Glyph list handoff. The stats readout, version line and settings menu
 * lists are built on the sim thread and drawn on the presenting thread. A
 * setter copies its list into the list's stage under s_glyph_mx and marks it
 * changed; nr_overlays_latch, at the start of each present's compose, copies
 * every changed stage into the arrays the draws read, under the same lock.
 * A present therefore draws one whole list, never a count from one push
 * with vertices from another. */
static void *s_glyph_mx;   /* SDL_Mutex, openpete_mutex_once */
/* taken counts the lists the draw side has copied out of the stage. */
typedef struct { openpete_hud_vert *stage; int stage_n; int changed; unsigned taken; } glyph_stage_t;

/** @brief Copy a glyph list into its stage under s_glyph_mx and mark it changed.
 *
 * @param st The list's stage.
 * @param cap The list's capacity in vertices.
 * @param verts The vertices; NULL or nverts <= 0 publishes an empty list.
 * @param nverts The vertex count, clamped to 0..cap. */
static void glyph_stage_push(glyph_stage_t *st, int cap, const openpete_hud_vert *verts, int nverts)
{
    if (nverts < 0 || !verts) nverts = 0;
    if (nverts > cap) nverts = cap;
    SDL_Mutex *mx = openpete_mutex_once(&s_glyph_mx);
    SDL_LockMutex(mx);
    if (nverts > 0) memcpy(st->stage, verts, (size_t)nverts * sizeof(verts[0]));
    st->stage_n = nverts;
    st->changed = 1;
    SDL_UnlockMutex(mx);
}

/** @brief Copy a changed stage into the draw-side list; the caller holds s_glyph_mx.
 *
 * @param st The list's stage.
 * @param dst The draw-side list.
 * @param dst_n Receives the draw-side vertex count.
 * @return true when the stage had changed and was copied. */
static bool glyph_stage_take(glyph_stage_t *st, openpete_hud_vert *dst, int *dst_n)
{
    if (!st->changed) return false;
    if (st->stage_n > 0) memcpy(dst, st->stage, (size_t)st->stage_n * sizeof(dst[0]));
    *dst_n = st->stage_n;
    st->changed = 0;
    st->taken++;
    return true;
}

static openpete_hud_vert s_overlay_glyph_verts[OVL_MAX_VERTS];   /* draw side */
static int               s_overlay_glyph_n = 0;
static openpete_hud_vert s_overlay_glyph_stage_v[OVL_MAX_VERTS];
static glyph_stage_t     s_overlay_glyph_stage = { s_overlay_glyph_stage_v, 0, 0, 0 };
void openpete_native_set_overlay_glyphs(const openpete_hud_vert *verts, int nverts) {
    glyph_stage_push(&s_overlay_glyph_stage, OVL_MAX_VERTS, verts, nverts);
}

/* ---- the build-version line ---------------------------------------------
 * Small text in a corner naming the build (core/include/openpete_build_id.h),
 * built from the same 3D glyph models as the stats readout and pushed once -
 * the string does not change. It is the cheapest way for a screenshot of a
 * build that is not a release to say which build it is.
 *
 * A tagged build shows it briefly and fades it out; an untagged one keeps it
 * up for the whole session, because that is the build whose identity nobody
 * can otherwise recover from an image.
 *
 * Not a toast: toasts are the game's bordered dialog chrome at a
 * user-chosen anchor, they expire (OPENPETE_OSD_TIMEOUT_MAX_MS), and a
 * session-long one would hold a ring slot the whole time. This is bare text
 * at a fixed anchor, drawn through the shared glyph path. */
static openpete_hud_vert s_ver_glyph_verts[VER_MAX_VERTS];   /* draw side */
static int               s_ver_glyph_n = 0;
static openpete_hud_vert s_ver_glyph_stage_v[VER_MAX_VERTS];
static glyph_stage_t     s_ver_glyph_stage = { s_ver_glyph_stage_v, 0, 0, 0 };
/* Region extent as one packed 64-bit word, like the stats block's: the
 * builder writes it on the sim thread and the compose reads it on the present
 * thread, and a torn width/height pair would claim a different rect on the
 * anchor ledger than the glyphs fill. */
static uint64_t          s_ver_extent = 0;

void openpete_native_set_version_glyphs(const openpete_hud_vert *verts, int nverts,
                                        float region_w, float region_h) {
    glyph_stage_push(&s_ver_glyph_stage, VER_MAX_VERTS, verts, nverts);
    if (region_w > 0.0f && region_h > 0.0f) {
        uint32_t bw, bh;
        memcpy(&bw, &region_w, sizeof bw);
        memcpy(&bh, &region_h, sizeof bh);
        s_ver_extent = (uint64_t)bw | ((uint64_t)bh << 32);
    }
}

/** @brief Return the version line's published region size.
 *
 * Both halves come from one read of the packed extent, so they belong to
 * the same openpete_native_set_version_glyphs call. A size never published,
 * or not positive, reads as 0.
 * @param w Receives the width; may be NULL.
 * @param h Receives the height; may be NULL. */
static void version_region(float *w, float *h) {
    const uint64_t v = s_ver_extent;   /* one read: both halves from one publish */
    uint32_t bw = (uint32_t)v, bh = (uint32_t)(v >> 32);
    float fw = 0.0f, fh = 0.0f;
    memcpy(&fw, &bw, sizeof fw);
    memcpy(&fh, &bh, sizeof fh);
    if (w) *w = (fw > 0.0f) ? fw : 0.0f;
    if (h) *h = (fh > 0.0f) ? fh : 0.0f;
}

/* --version-osd: the knob's own value. It governs the release build's brief
 * line alone - see openpete_native_version_line_enabled. */
static int s_version_osd = 1;
void openpete_native_set_version_osd(int on) { s_version_osd = on ? 1 : 0; }
int  openpete_native_version_osd(void) { return s_version_osd; }

/* The line's demo text; documented at the declaration. */
const char *openpete_native_version_demo(void) {
    const char *e = op_envrow_get("OPENPETE_VERSION_LINE_DEMO");
    return (e && *e) ? e : NULL;
}

/* Version-line gate; documented at the declaration. */
int openpete_native_version_line_enabled(void) {
    if (openpete_native_version_demo()) return 1;
    if (!openpete_build_distributed()) return 0;
    if (!openpete_build_tagged()) return 1;
    return s_version_osd;
}

/* One phrase naming the state above, for the shutdown census. */
const char *openpete_native_version_reason(void) {
    if (!openpete_build_distributed())
        return "not a distribution build, no line";
    if (!openpete_build_tagged())
        return "untagged distribution build, whole session, not suppressible";
    return s_version_osd ? "release build, brief"
                         : "release build, suppressed by --version-osd off";
}

/* Lines actually drawn, cumulative. A capture that greened with zero here
 * proved nothing about the version line. */
static unsigned s_ver_drawn = 0;
unsigned openpete_native_version_drawn(void) { return s_ver_drawn; }

float openpete_native_overlay_aspect(void) {
    const int w = s_nr.win_w, h = s_nr.win_h;
    if (w > 0 && h > 0) return (float)w / (float)h;
    return 4.0f / 3.0f;
}

float openpete_native_overlay_px_per_unit(void) {
    const int h = s_nr.win_h;
    return (h > 0) ? (float)h : 0.0f;
}

/* In-game menu glyph geometry (labels/values/title), pushed each frame by the
 * game-side builder. Drawn by draw_menu_overlay over the panel. */
static openpete_hud_vert s_menu_glyph_verts[MENU_GLYPH_MAX];   /* draw side */
static int               s_menu_glyph_n = 0;
static openpete_hud_vert s_menu_glyph_stage_v[MENU_GLYPH_MAX];
static glyph_stage_t     s_menu_glyph_stage = { s_menu_glyph_stage_v, 0, 0, 0 };
void openpete_native_set_menu_glyphs(const openpete_hud_vert *verts, int nverts) {
    glyph_stage_push(&s_menu_glyph_stage, MENU_GLYPH_MAX, verts, nverts);
}

void nr_overlays_latch(void)
{
    SDL_Mutex *mx = openpete_mutex_once(&s_glyph_mx);
    SDL_LockMutex(mx);
    glyph_stage_take(&s_overlay_glyph_stage, s_overlay_glyph_verts, &s_overlay_glyph_n);
    glyph_stage_take(&s_ver_glyph_stage, s_ver_glyph_verts, &s_ver_glyph_n);
    glyph_stage_take(&s_menu_glyph_stage, s_menu_glyph_verts, &s_menu_glyph_n);
    SDL_UnlockMutex(mx);
}

/* ---- OSD toast geometry channel ----------------------------------------
 * Synchronized like the glyph lists above, with its own lock: the OSD
 * re-emits on every sim tick a toast is live, and its table is what the
 * compositor resolves toast ids through - a half-copied table doesn't smear
 * a glyph, it points a quad at another toast's slot. Geometry and table
 * therefore move together under one lock. */
static void             *s_osd_mx;   /* SDL_Mutex, openpete_mutex_once */
static openpete_hud_vert s_osd_glyph_verts[OSD_GLYPH_MAX];
static int               s_osd_glyph_n = 0;
static openpete_osd_slot_t s_osd_slots[OPENPETE_OSD_MAX];
static int               s_osd_slot_n = 0;
static unsigned long long s_osd_glyph_clamped;   /* vertices refused at the publish */

/** @brief The OSD publish lock, created on first use without a creation race. */
static SDL_Mutex *osd_pub_mx(void) {
    return openpete_mutex_once(&s_osd_mx);
}

/* Documented at the declaration. */
void openpete_native_set_osd_glyphs(const openpete_hud_vert *verts, int nverts,
                                    const openpete_osd_slot_t *slots, int nslots) {
    if (nverts < 0) nverts = 0;
    if (nverts > OSD_GLYPH_MAX) {
        if (s_osd_glyph_clamped == 0)
            OPL_WARN_F("native", "OSD glyph publish of %d verts clamped to %d", nverts, OSD_GLYPH_MAX);
        s_osd_glyph_clamped += (unsigned long long)(nverts - OSD_GLYPH_MAX);
        nverts = OSD_GLYPH_MAX;
    }
    if (nslots < 0) nslots = 0;
    if (nslots > OPENPETE_OSD_MAX) nslots = OPENPETE_OSD_MAX;
    SDL_LockMutex(osd_pub_mx());
    if (nverts > 0 && verts)
        memcpy(s_osd_glyph_verts, verts, (size_t)nverts * sizeof(verts[0]));
    s_osd_glyph_n = nverts;
    if (nslots > 0 && slots)
        memcpy(s_osd_slots, slots, (size_t)nslots * sizeof(slots[0]));
    s_osd_slot_n = nslots;
    SDL_UnlockMutex(osd_pub_mx());
}

/** @brief Read the OSD grid size in 1x pixels that ensure_osd_ss published.
 *
 * Both halves come from one 64-bit read, so a concurrent republish cannot
 * pair a new width with a stale height. Zero in both until the grid has
 * been allocated.
 * @param w Receives the grid width in pixels; may be NULL.
 * @param h Receives the grid height in pixels; may be NULL. */
static void osd_slot_px(int *w, int *h) {
    const uint64_t v = atomic_load_explicit(&s_ovl.osd_slot_px, memory_order_relaxed);
    if (w) *w = (int)(uint32_t)v;
    if (h) *h = (int)(uint32_t)(v >> 32);
}

void openpete_native_osd_slot_extent(float *w, float *px, int *rows) {
    /* A row origin off the 1x pixel grid would make edge blocks average in
     * the neighbouring toast's texels. */
    const int   win_h = s_nr.win_h;   /* one read: a resize may land between two */
    const float ph = (win_h > 0) ? (float)win_h : 1.0f;
    int pw, phh;
    osd_slot_px(&pw, &phh);
    if (phh <= 0) phh = (int)(OSD_GRID_H * ph + 0.5f);
    if (w) *w = (pw > 0) ? (float)pw / ph : OSD_SLOT_W;
    if (px) *px = 1.0f / ph;
    if (rows) *rows = phh;
}

/** @brief Draw a list of 3D text-moby glyph vertices over the current render pass.
 *
 * Serves the stats readout, the version line and the OSD toasts. Vertices
 * arrive in overlay space, fractions of the window height with the origin
 * top-left and +y down, with a depth in [0,1); each maps to NDC as
 * ((x + ox) * ax - 1, 1 - (y + oy) * ay). With @p pipe NULL the list draws
 * depth-tested through the opaque gouraud pipe after a local depth clear, so
 * the glyphs Z-sort among their own faces on top of the whole frame, as the
 * HUD3D pass does. A caller that fades the list passes a blended HUD pipe,
 * whose depth test is off, and no depth clear runs.
 * @param c The pipelines, extent and stats level of this picture.
 * @param verts Glyph vertices, three per triangle.
 * @param nverts Vertex count.
 * @param vb Vertex buffer to upload into.
 * @param cap Vertex capacity of @p vb, clamped to the static staging array.
 * @param ax Overlay-to-NDC scale x.
 * @param ay Overlay-to-NDC scale y.
 * @param ox Overlay-space origin shift x.
 * @param oy Overlay-space origin shift y.
 * @param pipe Blended HUD pipe, or NULL for the depth-isolated opaque path.
 * @param alpha8 Scale for every vertex's alpha byte, 0 to 255, or negative
 *        to keep the alpha.
 * @return true when a triangle was drawn. */
static bool draw_glyph_list_3d(const nr_overlay_ctx *c, const openpete_hud_vert *verts, int nverts,
                               rhi_buffer *vb, int cap,
                               float ax, float ay, float ox, float oy,
                               rhi_pipeline *pipe, int alpha8) {
    /* `pipe` NULL selects the depth-isolated opaque path below; a caller that
     * wants the list to fade passes a blended HUD pipe (depth test already
     * off) and an alpha, which scales every vertex's alpha byte. */
    if (!pipe) pipe = c->gouraud;
    if (nverts < 3 || !verts || !vb || !pipe) return false;
    static rhi_vertex buf[OSD_GLYPH_MAX > OVL_MAX_VERTS ? OSD_GLYPH_MAX : OVL_MAX_VERTS];
    if (cap > (int)(sizeof buf / sizeof buf[0])) cap = (int)(sizeof buf / sizeof buf[0]);
    int n = 0;
    for (int i = 0; i < nverts && n < cap; i++) {
        const openpete_hud_vert *v = &verts[i];
        /* Glyph coords are win_h-relative; ax/ay map them into the target's NDC.
         * Offscreen 1×: ax=2·win_h/win_w, ay=2. Overlay SS: ax=2/ovl_region_w(),
         * ay=2/ovl_region_h() - both keep glyphs square (ax/ay carry the same
         * win_h scale through the target's pixel dims). (ox,oy) shifts the origin
         * in overlay space - the 1× fallback path uses it to land on the block's
         * anchored rect; the SS prepass passes (0,0), since there the composite
         * quad is what moves and the glyphs fill their region. */
        buf[n].x = (v->x + ox) * ax - 1.0f;
        buf[n].y = 1.0f - (v->y + oy) * ay;
        buf[n].z = v->z; buf[n].u = 0.0f; buf[n].v = 0.0f;
        buf[n].rgba = v->rgba; buf[n].koff = 0.0f; buf[n].w = v->z;
        if (alpha8 >= 0) {
            const uint32_t a = (uint32_t)(((buf[n].rgba >> 24) * (uint32_t)alpha8) / 255u);
            buf[n].rgba = (buf[n].rgba & 0x00FFFFFFu) | (a << 24);
        }
        buf[n].sx = 0.0f; buf[n].sy = 0.0f;   /* unranked: rank select off */
        n++;
    }
    n -= n % 3;
    if (n <= 0) return false;
    rhi_update_buffer(vb, buf, (size_t)n * sizeof(rhi_vertex));
    rhi_reset_scissor(s_nr.dev);
    /* The opaque path clears depth so the glyphs z-sort among their own faces
     * on top of the frame. A blended HUD pipe has the depth test off already,
     * and clearing under it would throw away the scene depth the rest of the
     * pass still needs. */
    if (pipe == c->gouraud) rhi_clear_depth(s_nr.dev);
    nr_bind_plain_pipe(pipe);
    rhi_bind_vertex_buffer(s_nr.dev, vb);
    rhi_draw(s_nr.dev, (uint32_t)n, 0);
    return true;
}

/** @brief Draw the stats readout's glyph list through draw_glyph_list_3d on the opaque path.
 *
 * @param c The pipelines, extent and stats level of this picture.
 * @param ax Overlay-to-NDC scale x.
 * @param ay Overlay-to-NDC scale y.
 * @param ox Overlay-space origin shift x.
 * @param oy Overlay-space origin shift y.
 * @return true when a triangle was drawn. */
static bool draw_overlay_glyphs_3d(const nr_overlay_ctx *c, float ax, float ay, float ox, float oy) {
    return draw_glyph_list_3d(c, s_overlay_glyph_verts, s_overlay_glyph_n,
                              s_ovl.perf_vb, OVL_MAX_VERTS, ax, ay, ox, oy,
                              NULL, -1);
}

/** @brief Return whether chrome is drawn into a --record video.
 *
 * The answer is --record-fps-overlay when set, else OPENPETE_FPS_IN_RECORD
 * set to a value other than 0, else no. It is resolved on first use and
 * cached; openpete_native_set_fps_in_record clears the cache so a live
 * toggle re-resolves. The stats overlay, the version line and the OSD
 * toasts read it.
 * @return 1 when chrome is recorded, else 0. */
static int fps_in_record_resolved(void) {
    if (s_fps_in_record < 0) {
        if (s_fps_in_record_pref >= 0) {
            s_fps_in_record = s_fps_in_record_pref;      /* --record-fps-overlay wins */
        } else {
            const char *e = op_envrow_get("OPENPETE_FPS_IN_RECORD");  /* env fallback */
            s_fps_in_record = (e && *e && *e != '0') ? 1 : 0;
        }
    }
    return s_fps_in_record;
}

/** @brief Return whether the stats overlay draws on this present.
 *
 * Requires the stats level to be on, a known window size and at least one
 * glyph triangle. While --record is active the overlay is kept out of the
 * video unless fps_in_record_resolved allows chrome in it.
 * @param c The pipelines, extent and stats level of this picture.
 * @return true when the overlay draws. */
static bool perf_overlay_should_draw(const nr_overlay_ctx *c) {
    if (c->perf_level == OPENPETE_PERF_OFF || c->win_w <= 0 || c->win_h <= 0 || s_overlay_glyph_n < 3) return false;
    if (openpete_record_active() && !fps_in_record_resolved()) return false;
    return true;
}

/** @brief Push overlay_resolve.frag's constants: the supersample factor and the outline width.
 *
 * @param ssaa The layer's supersample factor.
 * @param outline_px The dark outline width in output pixels; 0 draws none. */
static void push_overlay_resolve(int ssaa, int outline_px) {
    const int pc[2] = { ssaa, outline_px };
    rhi_push_constants(s_nr.dev, pc, sizeof(pc));
}

/** @brief Return whether the stats overlay's supersample path is usable.
 *
 * The path needs the overlay resolve pipeline, the composite quad buffer and
 * the s_ovl.perf.tex target at OVL_SS_FACTOR (4).
 * @param c The pipelines, extent and stats level of this picture.
 * @return true when all three exist. */
static bool ovl_ss_ready(const nr_overlay_ctx *c) {
    return c->resolve && s_ovl.perf.quad && s_ovl.perf.tex;
}

/* Overlay-x position (win_h units) for the FPS counter's region: flush top-left
 * normally, but aligned to the settings-menu panel's right edge while it's open
 * so the two don't overlap. The offset is exactly panel_x1 (no extra gap): the
 * region's left edge then sits on the panel edge just as it sits on the window's
 * left edge when closed, so the FPS text's own left bearing reproduces the SAME
 * visual gap in both cases. Only the on-screen placement moves - the glyphs (and
 * the SS target they render into) are unchanged. */
/* Overlay region for the perf readout: the rect the supersample target, the
 * composite quad and the glyph projection must ALL agree on, or the text lands
 * in a shape other than the one it was rasterized into. Exactly one side owns
 * it - the game-side builder, which is the side that can measure a string -
 * and pushes it here; the renderer reads it back and never re-derives it. */
/* Published as ONE 64-bit atomic word rather than two floats. The builder
 * writes it on the sim thread and the compose reads it on the present thread,
 * and a torn PAIR - new width, stale height - would build the composite quad
 * for a different rect than the supersample target holds, landing the
 * readout in a shape it was not rasterized into. One relaxed atomic store
 * and load carry both halves as one event. */
static _Atomic(uint64_t) s_ovl_extent = 0;   /* 0 = never pushed; the OVL_REGION_* fallback applies */

/** @brief Extract one float half of the packed overlay extent word.
 *
 * @param v Packed word: width bits in the low 32, height bits in the high 32; 0 means never pushed.
 * @param hi Non-zero selects the height half, zero the width half.
 * @param fallback Returned when v is 0 or the half is not above 0.
 * @return The selected extent in window-height units, or @p fallback. */
static float ovl_ext_unpack(uint64_t v, int hi, float fallback) {
    if (v == 0) return fallback;
    uint32_t bits = (uint32_t)(hi ? (v >> 32) : v);
    float f;
    memcpy(&f, &bits, sizeof f);
    return (f > 0.0f) ? f : fallback;
}

void openpete_native_set_overlay_extent(float w, float h) {
    if (!(w > 0.0f) || !(h > 0.0f)) return;
    uint32_t bw, bh;
    memcpy(&bw, &w, sizeof bw);
    memcpy(&bh, &h, sizeof bh);
    atomic_store_explicit(&s_ovl_extent, (uint64_t)bw | ((uint64_t)bh << 32),
                          memory_order_relaxed);
}
void openpete_native_get_overlay_extent(float *w, float *h) {
    /* One load: both halves from one publish. */
    const uint64_t v = atomic_load_explicit(&s_ovl_extent, memory_order_relaxed);
    if (w) *w = ovl_ext_unpack(v, 0, OVL_REGION_W);
    if (h) *h = ovl_ext_unpack(v, 1, OVL_REGION_H);
}
/* The extent LATCHED for this present. overlay_layout_update reads the
 * published word once, at the top of the per-present resource pass, and
 * everything downstream - the target size, the ledger claim, the composite
 * quad, the prepass projection - reads the latch. Reading the publish at each
 * of those would let a mid-present push change the rect between the target
 * that was allocated and the quad that samples it, which is the same torn-pair
 * failure one field down. */
static float s_perf_rw = OVL_REGION_W, s_perf_rh = OVL_REGION_H;
/** @brief Return the perf overlay region width latched for this present, in window-height units. */
static float ovl_region_w(void) { return s_perf_rw; }
/** @brief Return the perf overlay region height latched for this present, in window-height units. */
static float ovl_region_h(void) { return s_perf_rh; }

/* Where the user wants the perf block. Live-settable (--perf-position, the
 * knob row); the placement itself is resolved once per present below. */
static int s_perf_anchor = OPENPETE_ANCHOR_TOP_LEFT;
void openpete_native_set_perf_anchor(int a) {
    if (a >= 0 && a < OPENPETE_ANCHOR_COUNT) s_perf_anchor = a;
}
int openpete_native_perf_anchor(void) { return s_perf_anchor; }

/* The present's placement ledger. Reset at the top of the per-present resource
 * pass, then claimed in order: the persistent perf block first, the transient
 * toasts after, so chrome that is always there owns its corner and the thing
 * that comes and goes stacks away from it. */
static openpete_anchor_ledger_t s_anchor_ledger;
static float s_perf_ox, s_perf_oy;   /* the perf block's placed top-left */

/** @brief Round an overlay-space length or offset to a whole output pixel.
 *
 * Overlay-space values are in units of the window height, so the value is
 * scaled by @p win_h, rounded half away from zero, and scaled back.
 * @param v Value in overlay space.
 * @param win_h Window height in pixels; a value not above 0 returns @p v
 *        unchanged.
 * @return The snapped value. */
static float snap_px(float v, float win_h) {
    if (win_h <= 0.0f) return v;
    return (float)(int)(v * win_h + (v >= 0.0f ? 0.5f : -0.5f)) / win_h;
}

/* How long a tagged build holds its version line at full opacity, and how
 * long the fade out takes. An untagged build never leaves the hold. */
#define VER_HOLD_NS  ((op_time_t)2000 * OP_NS_PER_MS)
#define VER_FADE_NS  ((op_time_t)300  * OP_NS_PER_MS)

/* The first present at which the line HAD geometry, which is where its dwell
 * starts. The glyph models come out of the game's own font, which is not in
 * RAM until the game has loaded it; a timer started at launch would run out
 * while there was still nothing to draw. */
static op_time_t s_ver_birth = 0;
/* The alpha and placement latched for this present, resolved once in the
 * layout pass so the ledger claim and the draw cannot disagree about whether
 * the line is up. */
static int   s_ver_alpha8 = 0;
static float s_ver_ox, s_ver_oy;

/** @brief Return the smoothstep 3x^2 - 2x^3 of x clamped to 0..1. */
static float ver_smoothstep(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    return x * x * (3.0f - 2.0f * x);
}

/** @brief Return the version line's opacity for this present, 0 to 255.
 *
 * 0 while the line is disabled, has fewer than 3 glyph vertices, the window has
 * no size, or a recording without the stats override is active. The dwell clock
 * starts at the first present with geometry (s_ver_birth) and is reset if the
 * present clock goes backwards. An untagged build (openpete_build_tagged) stays
 * at 255; a tagged build holds 255 for VER_HOLD_NS then fades to 0 over
 * VER_FADE_NS along a smoothstep.
 * @param c The pipelines, extent and stats level of this picture.
 * @return Alpha, 0 to 255. */
static int version_overlay_alpha(const nr_overlay_ctx *c) {
    if (!openpete_native_version_line_enabled() || s_ver_glyph_n < 3) return 0;
    if (c->win_w <= 0 || c->win_h <= 0) return 0;
    /* Chrome stays out of a --record video under the same override the stats
     * block uses. */
    if (openpete_record_active() && !fps_in_record_resolved()) return 0;

    const op_time_t now = openpete_interp_present_now();
    if (s_ver_birth == 0 || now < s_ver_birth) s_ver_birth = now;
    if (!openpete_build_tagged()) return 255;   /* whole session */

    const op_time_t age = now - s_ver_birth;
    if (age >= VER_HOLD_NS + VER_FADE_NS) return 0;
    if (age <= VER_HOLD_NS) return 255;
    const float t = (float)((double)(age - VER_HOLD_NS) / (double)VER_FADE_NS);
    int a8 = (int)((1.0f - ver_smoothstep(t)) * 255.0f + 0.5f);
    if (a8 < 0) a8 = 0;
    if (a8 > 255) a8 = 255;
    return a8;
}

/** @brief Latch this present's overlay extents and place the stats block and the version line on the anchor ledger.
 *
 * Reads the published perf extent once into s_perf_rw and s_perf_rh, so the
 * supersample target, the composite quad and the projection agree for the
 * present, and snaps it to whole output pixels. Resets the anchor ledger to
 * the usable x range of the overlay aspect. When the stats overlay draws it
 * claims its anchor with margin 0 and snaps the placement to whole pixels.
 * It then resolves the version line's alpha (s_ver_alpha8) and, when
 * non-zero, claims the bottom-left anchor for a tagged build's line or the
 * bottom-centre anchor for an untagged build's, with margin 0, and snaps
 * that placement, before the toasts stack against what is left. Runs at the
 * top of the per-present resource pass.
 * @param c The pipelines, extent and stats level of this picture. */
static void overlay_layout_update(const nr_overlay_ctx *c) {
    const float ph = (c->win_h > 0) ? (float)c->win_h : 0.0f;
    openpete_native_get_overlay_extent(&s_perf_rw, &s_perf_rh);
    /* Quantize the REGION to whole output pixels. The supersample target is
     * allocated at round(region * win_h) * N texels, so a region whose pixel
     * size is fractional makes the composite quad cover a slightly different
     * area than the target holds - the resolve's N×N blocks then straddle
     * output pixels and the glyph edges soften. */
    s_perf_rw = snap_px(s_perf_rw, ph);
    s_perf_rh = snap_px(s_perf_rh, ph);

    float xlo, xhi;
    openpete_anchor_usable_x(openpete_native_overlay_aspect(), &xlo, &xhi);
    openpete_anchor_reset(&s_anchor_ledger, xlo, xhi);
    if (perf_overlay_should_draw(c)) {
        /* Margin 0: the perf REGION already carries its own padding
         * (PERF_ORIGIN_X/Y inset the text inside it), so the block sits flush
         * against the window edge exactly as it did before it moved onto the
         * ledger. Charging it the standard margin too moved the readout ~5 px
         * inward, off the frame edge and onto the picture - which reads as a
         * loss of crispness, because olive-gold text over a bright sky has far
         * less contrast than the same text over the frame's dark border. */
        openpete_anchor_place(&s_anchor_ledger, s_perf_anchor,
                              ovl_region_w(), ovl_region_h(), 0.0f,
                              &s_perf_ox, &s_perf_oy);
        /* And quantize the PLACEMENT. This is the half that regressed when the
         * block moved onto the ledger: it used to sit at overlay (0,0), which
         * is pixel-aligned by construction, and the ledger's margin put it at
         * a fractional offset (0.012 * 480 = 5.76 px at the default window).
         * A fractional translation shifts EVERY source block off its output
         * pixel, which reads as a soft counter - the same 1:1
         * output-pixel-to-block rule the toast quads already follow. */
        s_perf_ox = snap_px(s_perf_ox, ph);
        s_perf_oy = snap_px(s_perf_oy, ph);
    }
    /* The version line claims next: persistent chrome, so it settles before
     * the transient toasts and they stack away from it. Margin 0 for the same
     * reason as the perf block - the region carries its own inset. */
    s_ver_alpha8 = version_overlay_alpha(c);
    if (s_ver_alpha8 > 0) {
        float vw, vh;
        version_region(&vw, &vh);
        /* A release's brief line sits bottom left; an untagged build's
         * whole-session line sits bottom centre. */
        const openpete_anchor_t ver_anchor = openpete_build_tagged()
            ? OPENPETE_ANCHOR_BOTTOM_LEFT : OPENPETE_ANCHOR_BOTTOM_CENTER;
        openpete_anchor_place(&s_anchor_ledger, ver_anchor,
                              snap_px(vw, ph), snap_px(vh, ph), 0.0f,
                              &s_ver_ox, &s_ver_oy);
        s_ver_ox = snap_px(s_ver_ox, ph);
        s_ver_oy = snap_px(s_ver_oy, ph);
    }
}

/** @brief Create or resize one text block's supersample target at OVL_SS_FACTOR times its region.
 *
 * The region is converted to pixels through the window height, and each
 * dimension is clamped to the device's largest image. The target is
 * destroyed and reallocated only when the pixel size changes, with a device
 * wait-idle, so the function runs outside a frame. A NULL target afterwards
 * leaves the caller on its 1x fallback. Shared by the stats block and the
 * version line, which differ only in their region and their name.
 * @param c The pipelines, extent and stats level of this picture.
 * @param tex Target slot; replaced on a size change.
 * @param cur_w Recorded target width, updated on a size change.
 * @param cur_h Recorded target height, updated on a size change.
 * @param region_w Region width in window-height units.
 * @param region_h Region height in window-height units.
 * @param what Block name for the allocation log line.
 * @return true when the target was replaced (its contents are undefined). */
static bool ensure_text_ss_target(const nr_overlay_ctx *c, rhi_texture **tex, int *cur_w, int *cur_h,
                                  float region_w, float region_h,
                                  const char *what) {
    int rw = (int)(region_w * (float)c->win_h + 0.5f);
    int rh = (int)(region_h * (float)c->win_h + 0.5f);
    if (rw < 1) rw = 1;
    if (rh < 1) rh = 1;
    int want_w = rw * OVL_SS_FACTOR, want_h = rh * OVL_SS_FACTOR;
    uint32_t maxdim = rhi_max_image_dimension(s_nr.dev);
    if ((uint32_t)want_w > maxdim) want_w = (int)maxdim;
    if ((uint32_t)want_h > maxdim) want_h = (int)maxdim;
    if (*tex && *cur_w == want_w && *cur_h == want_h) return false;
    rhi_wait_idle(s_nr.dev);
    if (*tex) { rhi_destroy_texture(s_nr.dev, *tex); *tex = NULL; }
    *tex = rhi_create_render_target(s_nr.dev, (uint32_t)want_w, (uint32_t)want_h);
    *cur_w = want_w; *cur_h = want_h;
    if (*tex)
        OPL_INFO_F("native", "%s SS target %dx%d (%d×)", what, want_w, want_h, OVL_SS_FACTOR);
    return true;
}


/** @brief Report whether two stats-overlay raster keys are equal.
 * @param a A key.
 * @param b A key.
 * @return true when every field matches. */
static bool ovl_ss_key_eq(const ovl_ss_key_t *a, const ovl_ss_key_t *b) {
    return a->list == b->list && a->gen == b->gen && a->rw == b->rw && a->rh == b->rh &&
           a->pipe == b->pipe;
}

/** @brief Size the stats overlay supersample target and rebuild its composite quad.
 *
 * s_ovl.perf.tex is (re)created at OVL_SS_FACTOR times the overlay region. The
 * composite quad, the overlay's screen rect in offscreen NDC, is rebuilt
 * when the window size, the overlay anchor or the region size changed, never
 * per present. Creation and the quad rewrite wait for the device to idle, so
 * the call belongs outside a frame. No effect when the
 * resolve pipeline or the quad buffer failed at init (draw_perf_overlay then
 * takes the 1x path) or the window has no extent.
 * @param c The pipelines, extent and stats level of this picture. */
static void ensure_ovl_ss(const nr_overlay_ctx *c) {
    if (!c->resolve || !s_ovl.perf.quad || c->win_w <= 0 || c->win_h <= 0) return;
    if (ensure_text_ss_target(c, &s_ovl.perf.tex, &s_ovl.perf.w, &s_ovl.perf.h,
                              ovl_region_w(), ovl_region_h(), "stats overlay"))
        s_ovl.perf.gen++;
    /* Composite quad - the overlay's screen rect in offscreen NDC. Left edge sits
     * at overlay-x = want_ox (0 = flush top-left; shifted right of the panel while
     * the menu is open, see perf_overlay_ox). Rect width is win_h-relative (glyph x
     * uses win_h), so its NDC width scales by win_h/win_w; UV 0..1 maps the whole
     * SS target (v0 top, top-down). Rebuilt on resize OR when the offset changes
     * (menu open/close) - never per-frame, so the wait_idle stays rare. */
    float want_ox = s_perf_ox, want_oy = s_perf_oy;
    float want_rw = ovl_region_w();
    float want_rh = ovl_region_h();
    if (s_ovl.perf_quad_win_w != c->win_w || s_ovl.perf_quad_win_h != c->win_h ||
        s_ovl.perf_quad_ox != want_ox || s_ovl.perf_quad_oy != want_oy ||
        s_ovl.perf_quad_rw != want_rw || s_ovl.perf_quad_rh != want_rh) {
        float ax = 2.0f * (float)c->win_h / (float)c->win_w;
        float rw_ndc = want_rw * ax;
        float rh_ndc = want_rh * 2.0f;
        float nx_left = want_ox * ax - 1.0f;
        float ny_top  = 1.0f - want_oy * 2.0f;
        rhi_vertex q[6];
        nr_build_panel(q, nx_left + rw_ndc * 0.5f, ny_top - rh_ndc * 0.5f,
                    rw_ndc * 0.5f, rh_ndc * 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
        /* Single (non-ring) VB rewritten only on resize / anchor move: an
         * in-flight frame may still read it - fully sync first (like panels_vb).
         * The anchor moves on a menu open/close, a stats-level switch or a
         * user setting, never per present, so the idle stays rare. */
        rhi_wait_idle(s_nr.dev);
        rhi_update_buffer(s_ovl.perf.quad, q, sizeof(q));
        s_ovl.perf_quad_win_w = c->win_w; s_ovl.perf_quad_win_h = c->win_h;
        s_ovl.perf_quad_ox = want_ox; s_ovl.perf_quad_oy = want_oy;
        s_ovl.perf_quad_rw = want_rw; s_ovl.perf_quad_rh = want_rh;
    }
}

/** @brief Render the stats overlay glyphs into s_ovl.perf.tex at OVL_SS_FACTOR, cleared transparent, when the target does not already hold them.
 *
 * The pass is its own render-target pass, so it runs before the offscreen
 * pass opens; render passes do not nest. draw_perf_overlay composites the
 * result. The raster is skipped while its key (ovl_ss_key_t: glyph list,
 * target generation, region, pipe) equals the one the target was last
 * rasterized with, so the readout re-rasterizes when its text or layout
 * changes, not every present. No-op unless the supersample path is ready
 * and the overlay draws on this present.
 * @param c The pipelines, extent and stats level of this picture. */
static void prepare_perf_overlay_ss(const nr_overlay_ctx *c) {
    if (!ovl_ss_ready(c) || !perf_overlay_should_draw(c)) return;
    const ovl_ss_key_t key = { s_overlay_glyph_stage.taken, s_ovl.perf.gen, ovl_region_w(),
                               ovl_region_h(), c->gouraud };
    if (ovl_ss_key_eq(&key, &s_ovl.perf_held)) {
        s_ovl.perf_reused++;
        return;
    }
    rhi_begin_render_target(s_nr.dev, s_ovl.perf.tex, 0.0f, 0.0f, 0.0f, 0.0f);  /* transparent */
    draw_overlay_glyphs_3d(c, 2.0f / ovl_region_w(), 2.0f / ovl_region_h(), 0.0f, 0.0f);
    rhi_end_render_target(s_nr.dev, s_ovl.perf.tex);
    s_ovl.perf_held = key;
    s_ovl.perf_rasters++;
}

/** @brief Composite the stats overlay into the currently open offscreen pass.
 *
 * On the supersample path the s_ovl.perf.tex target the pre-pass built is
 * box-downsampled and straight-alpha-blended through the resolve pipeline.
 * Without it the glyphs draw directly at 1x, aliased, at the stats block's
 * placement offset (s_perf_ox, s_perf_oy).
 * @param c The pipelines, extent and stats level of this picture. */
static void draw_perf_overlay(const nr_overlay_ctx *c) {
    if (!perf_overlay_should_draw(c)) return;
    if (ovl_ss_ready(c)) {
        rhi_reset_scissor(s_nr.dev);
        nr_bind_plain_pipe(c->resolve);
        rhi_bind_vram(s_nr.dev, s_ovl.perf.tex);
        push_overlay_resolve(OVL_SS_FACTOR, OVL_OUTLINE_PX);
        rhi_bind_vertex_buffer(s_nr.dev, s_ovl.perf.quad);
        rhi_draw(s_nr.dev, 6, 0);
    } else {
        draw_overlay_glyphs_3d(c, 2.0f * (float)c->win_h / (float)c->win_w, 2.0f,
                               s_perf_ox, s_perf_oy);
    }
}

/** @brief Create the version line's GPU resources on the first present that draws the line.
 *
 * Creates the glyph buffer and the composite quad, then sizes the
 * supersample target to the published region when the overlay resolve
 * pipeline exists (without it the line draws at 1x and needs no target).
 * Returns early while the line's alpha is zero, so a run that never shows
 * the line allocates none of them and bring-up has no extra resources to
 * unwind; the target is sized only once a region has been published (a
 * region of zero extent leaves it unsized). It creates resources and can
 * wait the device idle, so it runs in the per-present resource pass, outside
 * a render pass.
 * @param c The pipelines, extent and stats level of this picture. */
static void ensure_version_ss(const nr_overlay_ctx *c) {
    if (!s_nr.dev || s_ver_alpha8 <= 0 || c->win_w <= 0 || c->win_h <= 0) return;
    if (!s_ovl.ver_vb)
        s_ovl.ver_vb = rhi_create_vertex_buffer_dynamic(s_nr.dev,
                                                           sizeof(rhi_vertex) * VER_MAX_VERTS);
    if (!s_ovl.ver.quad)
        s_ovl.ver.quad = rhi_create_vertex_buffer_dynamic(s_nr.dev, sizeof(rhi_vertex) * 6);
    if (!c->resolve) return;   /* 1x fallback; no target to size */
    float vw, vh;
    version_region(&vw, &vh);
    if (vw <= 0.0f || vh <= 0.0f) return;
    (void)ensure_text_ss_target(c, &s_ovl.ver.tex, &s_ovl.ver.w, &s_ovl.ver.h,
                                vw, vh, "version line");
}

/** @brief Return whether the version line's supersample resources all exist.
 *
 * @param c The pipelines, extent and stats level of this picture. */
static bool ver_ss_ready(const nr_overlay_ctx *c) {
    return c->resolve && s_ovl.ver.quad && s_ovl.ver.tex && s_ovl.ver_vb;
}

/** @brief Render the version-line glyphs into s_ovl.ver.tex at OVL_SS_FACTOR, cleared transparent.
 *
 * The pass is its own render-target pass, so it runs before the offscreen
 * pass opens, beside the stats block's. The glyphs go in opaque and
 * region-local; the fade is applied to the composite quad, so the
 * supersampled coverage is resolved once and then scaled as a whole. No-op
 * while the supersample resources are not up, the line's alpha is zero, or
 * no region has been published.
 * @param c The pipelines, extent and stats level of this picture. */
static void prepare_version_ss(const nr_overlay_ctx *c) {
    if (!ver_ss_ready(c) || s_ver_alpha8 <= 0) return;
    float vw, vh;
    version_region(&vw, &vh);
    if (vw <= 0.0f || vh <= 0.0f) return;
    rhi_begin_render_target(s_nr.dev, s_ovl.ver.tex, 0.0f, 0.0f, 0.0f, 0.0f);
    draw_glyph_list_3d(c, s_ver_glyph_verts, s_ver_glyph_n,
                       s_ovl.ver_vb, VER_MAX_VERTS,
                       2.0f / vw, 2.0f / vh, 0.0f, 0.0f, NULL, -1);
    rhi_end_render_target(s_nr.dev, s_ovl.ver.tex);
}

/** @brief Composite the version line into the currently open offscreen pass.
 *
 * The line lands at the placement and alpha the layout pass latched:
 * box-downsample the
 * supersampled target and straight-alpha-blend it, the same route the stats
 * readout takes, with the fade carried by the quad's tint. Fallback when the
 * supersample resources are not up: the glyphs at 1x through the
 * alpha-blended untextured HUD pipe, where the fade is the vertex alpha.
 * s_ver_drawn counts each draw.
 * @param c The pipelines, extent and stats level of this picture. */
static void draw_version_overlay(const nr_overlay_ctx *c) {
    if (s_ver_alpha8 <= 0) return;
    const float ax = 2.0f * (float)c->win_h / (float)c->win_w;
    if (!ver_ss_ready(c)) {
        rhi_pipeline *pipe = c->hud_avg;
        if (!pipe || !s_ovl.ver_vb) return;
        if (draw_glyph_list_3d(c, s_ver_glyph_verts, s_ver_glyph_n,
                               s_ovl.ver_vb, VER_MAX_VERTS, ax, 2.0f,
                               s_ver_ox, s_ver_oy, pipe, s_ver_alpha8))
            s_ver_drawn++;
        return;
    }
    float vw, vh;
    version_region(&vw, &vh);
    if (vw <= 0.0f || vh <= 0.0f) return;
    const float rw_ndc = vw * ax, rh_ndc = vh * 2.0f;
    const float nx_left = s_ver_ox * ax - 1.0f, ny_top = 1.0f - s_ver_oy * 2.0f;
    rhi_vertex q[6];
    nr_build_panel_tinted(q, nx_left + rw_ndc * 0.5f, ny_top - rh_ndc * 0.5f,
                       rw_ndc * 0.5f, rh_ndc * 0.5f, 0.0f, 0.0f, 1.0f, 1.0f,
                       0x00FFFFFFu | ((uint32_t)s_ver_alpha8 << 24));
    rhi_update_buffer(s_ovl.ver.quad, q, sizeof(q));
    rhi_reset_scissor(s_nr.dev);
    nr_bind_plain_pipe(c->resolve);
    rhi_bind_vram(s_nr.dev, s_ovl.ver.tex);
    push_overlay_resolve(OVL_SS_FACTOR, OVL_OUTLINE_PX);
    rhi_bind_vertex_buffer(s_nr.dev, s_ovl.ver.quad);
    rhi_draw(s_nr.dev, 6, 0);
    s_ver_drawn++;   /* engagement counter */
}

/* --- in-game settings menu overlay -----------------------------------------
 * Drawn on the live vk present's resolved 1× offscreen, same overlay space and
 * gating as the FPS overlay. Reproduces the PSX pause-menu frame: a subtractive
 * dark panel (matching the game's ABR-2 box), an opaque gold border, and an
 * alpha row highlight on the cursor. Glyph text lands in a later step. One
 * upload to menu_vb, drawn as blend-mode spans (single upload -> all spans read
 * consistent data from the per-frame ring slot). */

/** @brief Append an overlay-space rectangle to a vertex buffer as two triangles in the offscreen's NDC.
 *
 * Overlay space has x in window-height units and y in [0,1], origin top
 * left; it maps to NDC as (x * ax - 1, 1 - y * ay), the map of the FPS
 * overlay's 1x path (ax = 2 * win_h / win_w, ay = 2). The vertices carry
 * view-Z 1 (the near guard) and W 1. Colour byte order is R, G, B, A.
 * @param buf Vertex buffer of MENU_MAX_VERTS entries.
 * @param n Vertices already in @p buf.
 * @param ax Overlay-to-NDC scale x.
 * @param ay Overlay-to-NDC scale y.
 * @param x0 Left edge.
 * @param y0 Top edge.
 * @param x1 Right edge.
 * @param y1 Bottom edge.
 * @param rgba Vertex colour.
 * @return The new vertex count, @p n unchanged when six more do not fit. */
static int menu_push_quad(rhi_vertex* buf, int n, float ax, float ay,
                          float x0, float y0, float x1, float y1, uint32_t rgba) {
    if (n + 6 > MENU_MAX_VERTS) return n;
    const float nx0 = x0 * ax - 1.0f, nx1 = x1 * ax - 1.0f;
    const float ny0 = 1.0f - y0 * ay, ny1 = 1.0f - y1 * ay;
    /* Screen-space quad: view-Z 1 (the near guard), W 1. */
    const rhi_vertex tl = { .x = nx0, .y = ny0, .z = 1.0f, .rgba = rgba, .w = 1.0f };
    const rhi_vertex tr = { .x = nx1, .y = ny0, .z = 1.0f, .rgba = rgba, .w = 1.0f };
    const rhi_vertex bl = { .x = nx0, .y = ny1, .z = 1.0f, .rgba = rgba, .w = 1.0f };
    const rhi_vertex br = { .x = nx1, .y = ny1, .z = 1.0f, .rgba = rgba, .w = 1.0f };
    buf[n++] = tl; buf[n++] = tr; buf[n++] = bl;
    buf[n++] = tr; buf[n++] = br; buf[n++] = bl;
    return n;
}

/** @brief Draw the settings menu's glyph and border layer into the current render pass.
 *
 * The vertices (s_menu_glyph_verts) map from overlay space to NDC as
 * (x * ax - 1, 1 - y * ay) and draw through the opaque gouraud pipe after a
 * local depth clear, so the 3D glyph faces Z-sort among themselves on top of
 * what is already drawn. The panel is flush at the overlay origin, so one
 * map serves the 1x offscreen (ax = 2 * win_h / win_w, ay = 2) and the
 * s_ovl.menu.tex supersample pre-pass (ax = 2 / panel_w, ay = 2 / panel_h, where
 * the panel fills the target).
 * @param c The pipelines, extent and stats level of this picture.
 * @param ax Overlay-to-NDC scale x.
 * @param ay Overlay-to-NDC scale y. */
static void draw_menu_glyphs_3d(const nr_overlay_ctx *c, float ax, float ay) {
    if (s_menu_glyph_n < 3 || !s_ovl.menu_glyph_vb || !c->gouraud) return;
    static rhi_vertex gbuf[MENU_GLYPH_MAX];
    int gn = 0;
    for (int i = 0; i < s_menu_glyph_n && gn < MENU_GLYPH_MAX; i++) {
        const openpete_hud_vert *v = &s_menu_glyph_verts[i];
        gbuf[gn].x = v->x * ax - 1.0f;
        gbuf[gn].y = 1.0f - v->y * ay;
        gbuf[gn].z = v->z; gbuf[gn].u = 0.0f; gbuf[gn].v = 0.0f;
        gbuf[gn].rgba = v->rgba; gbuf[gn].koff = 0.0f; gbuf[gn].sx = 0.0f; gbuf[gn].sy = 0.0f;
        gbuf[gn].w = v->z;
        gn++;
    }
    gn -= gn % 3;
    if (gn <= 0) return;
    rhi_update_buffer(s_ovl.menu_glyph_vb, gbuf, (size_t)gn * sizeof(rhi_vertex));
    rhi_reset_scissor(s_nr.dev);
    rhi_clear_depth(s_nr.dev);
    nr_bind_plain_pipe(c->gouraud);
    rhi_bind_vertex_buffer(s_nr.dev, s_ovl.menu_glyph_vb);
    rhi_draw(s_nr.dev, (uint32_t)gn, 0);
}

/** @brief Return whether the settings-menu glyph supersample path is usable.
 *
 * @param c The pipelines, extent and stats level of this picture.
 * @return true when the resolve pipeline, s_ovl.menu.quad and s_ovl.menu.tex all exist. */
static bool menu_ss_ready(const nr_overlay_ctx *c) {
    return c->resolve && s_ovl.menu.quad && s_ovl.menu.tex;
}

/** @brief Create or resize s_ovl.menu.tex at MENU_SS_FACTOR times the settings-menu panel and rebuild its composite quad on a resize.
 *
 * The target is allocated only while the menu is open, since it is large,
 * and is kept after the menu closes. Each dimension is clamped to the
 * device's largest image. The composite quad is the panel rectangle, flush
 * top left, in offscreen NDC, with UV 0..1 over the whole target; it is
 * rebuilt when the window size changes. Creates GPU resources and waits
 * idle, so it runs outside a frame beside ensure_ovl_ss. No-op when the
 * supersample pipe or quad failed at init or the window size is unknown.
 * @param c The pipelines, extent and stats level of this picture. */
static void ensure_menu_ss(const nr_overlay_ctx *c) {
    if (!c->resolve || !s_ovl.menu.quad || c->win_w <= 0 || c->win_h <= 0) return;
    if (!openpete_menu_is_open()) return;   /* don't allocate the big target until needed */
    openpete_menu_layout_t L; openpete_menu_get_layout(&L);
    const float pw = L.panel_x1 - L.panel_x0, ph = L.panel_y1 - L.panel_y0;
    int rw = (int)(pw * (float)c->win_h + 0.5f);
    int rh = (int)(ph * (float)c->win_h + 0.5f);
    if (rw < 1) rw = 1;
    if (rh < 1) rh = 1;
    int want_w = rw * MENU_SS_FACTOR, want_h = rh * MENU_SS_FACTOR;
    uint32_t maxdim = rhi_max_image_dimension(s_nr.dev);
    if ((uint32_t)want_w > maxdim) want_w = (int)maxdim;
    if ((uint32_t)want_h > maxdim) want_h = (int)maxdim;
    if (!s_ovl.menu.tex || s_ovl.menu.w != want_w || s_ovl.menu.h != want_h) {
        rhi_wait_idle(s_nr.dev);
        if (s_ovl.menu.tex) { rhi_destroy_texture(s_nr.dev, s_ovl.menu.tex); s_ovl.menu.tex = NULL; }
        s_ovl.menu.tex = rhi_create_render_target(s_nr.dev, (uint32_t)want_w, (uint32_t)want_h);
        s_ovl.menu.w = want_w; s_ovl.menu.h = want_h;
        if (s_ovl.menu.tex)
            OPL_INFO_F("native", "settings-menu SS target %dx%d (%d×)", want_w, want_h, MENU_SS_FACTOR);
    }
    /* Composite quad - the panel rect (flush top-left) in offscreen NDC; UV 0..1
     * over the whole SS target (v0 top, top-down). Same construction as ovl_quad. */
    if (s_ovl.menu_quad_win_w != c->win_w || s_ovl.menu_quad_win_h != c->win_h) {
        float rw_ndc = pw * (float)c->win_h / (float)c->win_w * 2.0f;
        float rh_ndc = ph * 2.0f;
        rhi_vertex q[6];
        nr_build_panel(q, -1.0f + rw_ndc * 0.5f, 1.0f - rh_ndc * 0.5f,
                    rw_ndc * 0.5f, rh_ndc * 0.5f, 0.0f, 0.0f, 1.0f, 1.0f);
        rhi_wait_idle(s_nr.dev);
        rhi_update_buffer(s_ovl.menu.quad, q, sizeof(q));
        s_ovl.menu_quad_win_w = c->win_w; s_ovl.menu_quad_win_h = c->win_h;
    }
}

/** @brief Render the settings menu's glyph and border layer into s_ovl.menu.tex at MENU_SS_FACTOR, cleared transparent.
 *
 * The pass is its own render-target pass, so it runs before the offscreen
 * pass opens. The layer is mapped over the menu panel's rect. No-op unless
 * the supersample path is ready, the menu is open and at least one glyph
 * triangle is built.
 * @param c The pipelines, extent and stats level of this picture. */
static void prepare_menu_ss(const nr_overlay_ctx *c) {
    if (!menu_ss_ready(c) || !openpete_menu_is_open() || s_menu_glyph_n < 3) return;
    openpete_menu_layout_t L; openpete_menu_get_layout(&L);
    const float pw = L.panel_x1 - L.panel_x0, ph = L.panel_y1 - L.panel_y0;
    rhi_begin_render_target(s_nr.dev, s_ovl.menu.tex, 0.0f, 0.0f, 0.0f, 0.0f);  /* transparent */
    draw_menu_glyphs_3d(c, 2.0f / pw, 2.0f / ph);
    rhi_end_render_target(s_nr.dev, s_ovl.menu.tex);
}

/** @brief Draw the settings menu panel and its glyph layer over the composed image.
 *
 * Returns when the menu is closed, the menu buffer is missing or the window
 * has no extent. The panel is one subtractive gray quad (RGB 112,112,112)
 * matching the game's own message box. The glyph and border layer then
 * composites from the supersampled s_ovl.menu.tex layer that prepare_menu_ss built
 * when that path is ready, with a MENU_OUTLINE_PX dark outline around the
 * glyphs (the border's vertices carry OPENPETE_HUD_ALPHA_NO_OUTLINE and take
 * none), else draws directly as depth-isolated 3D glyphs without one.
 * @param c The pipelines, extent and stats level of this picture.
 * @return The glyph-layer vertices drawn, 0 when no glyph layer drew. */
static int draw_menu_overlay(const nr_overlay_ctx *c) {
    if (!openpete_menu_is_open() || !s_ovl.menu_vb || c->win_w <= 0 || c->win_h <= 0)
        return 0;
    openpete_menu_layout_t L;
    openpete_menu_get_layout(&L);
    const float ax = 2.0f * (float)c->win_h / (float)c->win_w;
    const float ay = 2.0f;

    static rhi_vertex buf[MENU_MAX_VERTS];
    int n = 0;

    /* Panel - subtractive gray RGB(112,112,112), the exact colour Spyro's own
     * dialog/message box uses (func_8001860C setRGB0 0x70,0x70,0x70 under ABR
     * mode 2 B-F; verified live as the Magic Crafters balloonist box: a cat=5
     * HUD_PANEL bl=3 tri, rgba=FF707070). The sub pipe ignores alpha. */
    const int sub0 = n;
    n = menu_push_quad(buf, n, ax, ay, L.panel_x0, L.panel_y0, L.panel_x1, L.panel_y1, 0xFF707070u);
    const int sub_n = n - sub0;

    /* No selection bar: the selected row is marked by its per-glyph yaw wobble
     * (like the game's pause menu), so there is no highlight quad. The gold
     * border is built game-side (text_moby_native_menu / emit_menu_border) as a
     * lit frame and arrives through the depth-isolated glyph pass below. */

    if (n <= 0) return 0;
    rhi_update_buffer(s_ovl.menu_vb, buf, (size_t)n * sizeof(rhi_vertex));
    rhi_reset_scissor(s_nr.dev);

    if (sub_n > 0 && c->hud_sub) {
        nr_bind_plain_pipe(c->hud_sub);
        rhi_bind_vertex_buffer(s_nr.dev, s_ovl.menu_vb);
        rhi_draw(s_nr.dev, (uint32_t)sub_n, (uint32_t)sub0);
    }

    /* Menu glyph text (row labels/values/title) + the lit gold frame, both pushed
     * game-side (text_moby_native_menu). SS path: composite the supersampled layer
     * that prepare_menu_ss built - box-downsample + straight-alpha blend over the
     * panel via the FPS overlay's resolve pipe (anti-aliased 3D text). 1× fallback:
     * draw the glyphs directly (depth-isolated), the original crisp-but-aliased
     * path. Either way the glyphs sit on top of the panel. */
    if (menu_ss_ready(c) && s_menu_glyph_n >= 3) {
        rhi_reset_scissor(s_nr.dev);
        nr_bind_plain_pipe(c->resolve);
        rhi_bind_vram(s_nr.dev, s_ovl.menu.tex);
        push_overlay_resolve(MENU_SS_FACTOR, MENU_OUTLINE_PX);
        rhi_bind_vertex_buffer(s_nr.dev, s_ovl.menu.quad);
        rhi_draw(s_nr.dev, 6, 0);
    } else {
        draw_menu_glyphs_3d(c, 2.0f * (float)c->win_h / (float)c->win_w, 2.0f);
    }
    return s_menu_glyph_n >= 3 ? s_menu_glyph_n : 0;
}

/* --- OSD toast overlay ---------------------------------------------------
 * Same machinery as the settings menu - 3D gold glyphs and a lit gold frame
 * supersampled into an offscreen RGBA layer, then box-downsampled and
 * alpha-composited over the frame - but with N independently-faded boxes
 * instead of one panel. The differences are the fixed slot grid (so nothing
 * reallocates while toasts come and go) and the per-toast alpha, which rides
 * the composite quad's VERTEX COLOUR rather than a push constant: the resolve
 * shader already had the input declared and unused, and the quads are rebuilt
 * every present anyway, so per-toast fade costs literally nothing extra. */

/* Toasts composited, cumulative; logged at shutdown. */
static unsigned s_osd_composited = 0;
unsigned openpete_native_osd_composited(void) { return s_osd_composited; }
void openpete_native_osd_count_dropped(int verts) {
    if (verts <= 0) return;
    if (s_osd_glyph_clamped == 0)
        OPL_WARN_F("native", "OSD glyph builder refused %d vert(s) for want of budget", verts);
    s_osd_glyph_clamped += (unsigned long long)verts;
}
unsigned long long openpete_native_osd_clamped(void) { return s_osd_glyph_clamped; }

/** @brief Return whether every resource the OSD toast composite needs exists.
 *
 * Requires the overlay resolve pipe, the quad and panel vertex buffers and
 * the s_ovl.osd.tex slot grid.
 * @param c The pipelines, extent and stats level of this picture.
 * @return true when all four are present. */
static bool osd_ss_ready(const nr_overlay_ctx *c) {
    return c->resolve && s_ovl.osd.quad && s_ovl.osd_panel_vb &&
           s_ovl.osd.tex;
}

/** @brief Return whether OSD toasts draw on this present.
 *
 * Toasts draw when the OSD is enabled, except while --record is active: the
 * video serves as ground truth for mod-shader A/Bs and carries no chrome
 * unless fps_in_record_resolved allows it, the rule and override the stats
 * overlay uses.
 * @return true when toasts draw. */
static bool osd_should_draw(void) {
    if (!openpete_osd_enabled()) return false;
    if (openpete_record_active() && !fps_in_record_resolved()) return false;
    return true;
}

/** @brief Create or resize s_ovl.osd.tex, the OSD toast slot grid, on a window resize.
 *
 * The grid is OSD_SLOT_W by OSD_GRID_H window-height units at
 * OSD_SS_FACTOR; the builder packs the toasts into it top to bottom, each
 * at a whole 1x pixel row. It is sized from the maxima, never from the live
 * toasts: sizing to content would rebuild the target, and wait the device
 * idle, on every arrival, expiry and coalescing repaint, which is once per
 * keypress while a value is held down. Each dimension is clamped to the
 * device's largest image. The grid size in 1x pixels is stored in
 * osd_slot_px. The grid is
 * first allocated when a toast is live and is kept afterwards. No-op when
 * the OSD is disabled, the resolve pipe failed at init, or the window size
 * is unknown. Runs outside a frame.
 * @param c The pipelines, extent and stats level of this picture. */
static void ensure_osd_ss(const nr_overlay_ctx *c) {
    if (!c->resolve || c->win_w <= 0 || c->win_h <= 0) return;
    if (!openpete_osd_enabled()) return;
    /* Lazy like s_ovl.menu.tex: the grid is large, and a session that never raises a
     * toast should never pay for it. */
    if (!s_ovl.osd.tex && !openpete_osd_any_live()) return;

    int sw = (int)(OSD_SLOT_W * (float)c->win_h + 0.5f);
    int sh = (int)(OSD_GRID_H * (float)c->win_h + 0.5f);
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;
    int want_w = sw * OSD_SS_FACTOR;
    int want_h = sh * OSD_SS_FACTOR;
    uint32_t maxdim = rhi_max_image_dimension(s_nr.dev);
    if ((uint32_t)want_w > maxdim) { want_w = (int)maxdim; sw = want_w / OSD_SS_FACTOR; }
    if ((uint32_t)want_h > maxdim) { want_h = (int)maxdim; sh = want_h / OSD_SS_FACTOR; }
    if (s_ovl.osd.tex && s_ovl.osd.w == want_w && s_ovl.osd.h == want_h) return;
    rhi_wait_idle(s_nr.dev);
    if (s_ovl.osd.tex) { rhi_destroy_texture(s_nr.dev, s_ovl.osd.tex); s_ovl.osd.tex = NULL; }
    s_ovl.osd.tex = rhi_create_render_target(s_nr.dev, (uint32_t)want_w, (uint32_t)want_h);
    s_ovl.osd.w = want_w; s_ovl.osd.h = want_h;
    atomic_store_explicit(&s_ovl.osd_slot_px, (uint64_t)(uint32_t)sw | ((uint64_t)(uint32_t)sh << 32),
                          memory_order_relaxed);
    if (s_ovl.osd.tex)
        OPL_INFO_F("native", "OSD SS grid %dx%d (%dx%d px of toast rows, %d×)",
                   want_w, want_h, sw, sh, OSD_SS_FACTOR);
}

/** @brief Render every live toast's border and text into the s_ovl.osd.tex grid at OSD_SS_FACTOR.
 *
 * The pass is its own render-target pass, so it runs before the offscreen
 * pass opens. The glyphs arrive in target-local overlay space (a toast at
 * row r at y = r / window height), so one linear map covers the whole grid. The published
 * glyph list is read under the OSD publish mutex for the whole draw. No-op
 * unless the grid is ready, toasts draw on this present, at least one glyph
 * triangle is published and the slot extent is known.
 * @param c The pipelines, extent and stats level of this picture. */
static void prepare_osd_ss(const nr_overlay_ctx *c) {
    if (!osd_ss_ready(c) || !osd_should_draw()) return;
    int n;
    SDL_LockMutex(osd_pub_mx());
    n = s_osd_glyph_n;
    SDL_UnlockMutex(osd_pub_mx());
    if (n < 3) return;
    float sw, px;
    int rows;
    openpete_native_osd_slot_extent(&sw, &px, &rows);
    if (sw <= 0.0f || rows <= 0) return;
    const float sh = px * (float)rows;
    rhi_begin_render_target(s_nr.dev, s_ovl.osd.tex, 0.0f, 0.0f, 0.0f, 0.0f);  /* transparent */
    /* The lock spans the draw rather than a copy-out: what it protects is a
     * ~400 KB vertex array, and copying it a second time every present to
     * shorten the hold is the more expensive trade. Inside is a buffer update
     * and a draw call - command-buffer recording, microseconds - and the
     * publish it can block happens once per sim tick. Nothing else is taken
     * under it, so there is no lock order to get wrong. */
    SDL_LockMutex(osd_pub_mx());
    draw_glyph_list_3d(c, s_osd_glyph_verts, s_osd_glyph_n,
                       s_ovl.osd_glyph_vb, OSD_GLYPH_MAX,
                       2.0f / sw, 2.0f / sh, 0.0f, 0.0f,
                       NULL, -1);
    SDL_UnlockMutex(osd_pub_mx());
    rhi_end_render_target(s_nr.dev, s_ovl.osd.tex);
}

/** @brief Composite the OSD toasts into the currently open offscreen pass.
 *
 * Per toast a 1x subtractive panel draws, then the slot's supersampled
 * sub-rect at the toast's alpha. Placement goes through the anchor ledger,
 * so the stats block, which claims first, is never overprinted. The toast
 * state machine (openpete_osd_present_update) advances on the present clock
 * before the draw gates, so toasts expire on schedule while a --record
 * capture or a missing supersample grid suppresses their pixels.
 * @param c The pipelines, extent and stats level of this picture. */
static void draw_osd_overlay(const nr_overlay_ctx *c) {
    if (c->win_w <= 0 || c->win_h <= 0) return;

    /* Take the published table first: it is what says which toasts have
     * geometry at all, and the state machine must not start a toast's timer
     * before it can be seen. */
    openpete_osd_slot_t slots[OPENPETE_OSD_MAX];
    int nslots;
    SDL_LockMutex(osd_pub_mx());
    nslots = s_osd_slot_n;
    memcpy(slots, s_osd_slots, sizeof slots);
    SDL_UnlockMutex(osd_pub_mx());
    if (nslots <= 0) return;

    openpete_osd_ready_t ready[OPENPETE_OSD_MAX];
    for (int i = 0; i < nslots; i++) {
        ready[i].id    = slots[i].id;
        ready[i].box_h = slots[i].box_h;
    }
    openpete_osd_view_t view[OPENPETE_OSD_MAX];
    const int nv = openpete_osd_present_update(openpete_interp_present_now(),
                                               ready, nslots,
                                               view, OPENPETE_OSD_MAX);
    /* The state machine is advanced ABOVE the draw gates, deliberately.
     * Returning early when the toasts are merely not being DRAWN - during a
     * --record capture, or before the supersample grid comes up - would stop
     * time for them: nothing would expire, the ring would fill with toasts
     * frozen mid-life, and the whole stale pile would appear at once when
     * drawing resumed. They now live and die on schedule; only the pixels are
     * suppressed. */
    if (nv <= 0 || !osd_ss_ready(c) || !osd_should_draw()) return;

    int slot_px_w, slot_px_h;   /* the grid, 1x pixels */
    osd_slot_px(&slot_px_w, &slot_px_h);
    if (slot_px_w <= 0 || slot_px_h <= 0) return;
    const int   anchor = openpete_osd_anchor();
    const float ax   = 2.0f * (float)c->win_h / (float)c->win_w;
    const float ay   = 2.0f;
    const float ph   = (float)c->win_h;
    const float M    = OPENPETE_ANCHOR_MARGIN;
    const float base = s_anchor_ledger.used[anchor];   /* what the stats block took */
    const float lo   = s_anchor_ledger.x_min + M, hi = s_anchor_ledger.x_max - M;

    static rhi_vertex panels[OPENPETE_OSD_MAX * 6];
    int pn = 0;
    struct { float cx, cy, hx, hy, u0, v0, u1, v1; uint32_t rgba; } comp[OPENPETE_OSD_MAX];
    int cn = 0;
    int drawn = 0;

    for (int i = 0; i < nv; i++) {
        const openpete_osd_slot_t *sl = NULL;
        for (int j = 0; j < nslots; j++)
            if (slots[j].id == view[i].id) { sl = &slots[j]; break; }
        if (!sl) continue;   /* retired between the table read and now */

        /* Snap the box to whole output pixels, so the resolve's N×N blocks map
         * 1:1 onto output pixels. A quad landing on subpixel offsets changes
         * which fragment centres fall in which block and shimmers along the
         * glyph edges - the fade carries the easing instead. */
        int bw = (int)(sl->box_w * ph + 0.5f);
        int bh = (int)(sl->box_h * ph + 0.5f);
        if (bw < 1 || bh < 1 || sl->row_px < 0 || sl->row_px >= slot_px_h) continue;
        if (bw > slot_px_w) bw = slot_px_w;
        if (bh > slot_px_h - sl->row_px) bh = slot_px_h - sl->row_px;
        const float w = (float)bw / ph, h = (float)bh / ph;

        /* Where it sits. x hugs the anchor's edge; y stacks from whatever the
         * persistent chrome already claimed at this anchor. The slide-in runs
         * along x for the side anchors and along y for the centred ones - a
         * centred toast has no near edge to come from. */
        float x = openpete_anchor_is_right(anchor)  ? hi - w
                : openpete_anchor_is_center(anchor) ? 0.5f * (lo + hi - w)
                                                    : lo;
        if (x < lo) x = lo;
        const int bottom = openpete_anchor_is_bottom(anchor);
        float y = bottom ? (1.0f - M - base - view[i].y - h)
                         : (M + base + view[i].y);

        const float travel = 1.0f - view[i].slide;
        if (openpete_anchor_is_center(anchor)) y += bottom ? travel * h : -travel * h;
        else if (openpete_anchor_is_right(anchor)) x += travel * (w + M);
        else                                       x -= travel * (w + M);

        /* Snap the placed rect to the pixel grid too - the same reason. */
        x = (float)(int)(x * ph + (x >= 0.0f ? 0.5f : -0.5f)) / ph;
        y = (float)(int)(y * ph + 0.5f) / ph;

        int a8 = (int)(view[i].alpha * 255.0f + 0.5f);
        if (a8 <= 0) continue;
        if (a8 > 255) a8 = 255;

        /* Panel - the game's own dialog-box subtractive grey. The sub pipe
         * ignores alpha, so the fade scales the SUBTRACTED RGB toward black:
         * at alpha 0 it subtracts nothing, which is the same thing as being
         * absent. */
        const int g = (112 * a8) / 255;
        const uint32_t sub = 0xFF000000u | (uint32_t)g | ((uint32_t)g << 8) | ((uint32_t)g << 16);
        pn = menu_push_quad(panels, pn, ax, ay, x, y, x + w, y + h, sub);

        /* Composite quad - the slot's used sub-rect, tinted by the fade. */
        const float u1 = (float)bw / (float)slot_px_w;
        const float v0 = (float)sl->row_px / (float)slot_px_h;
        const float v1 = (float)(sl->row_px + bh) / (float)slot_px_h;
        const float rw_ndc = w * ax, rh_ndc = h * ay;
        comp[cn].cx = x * ax - 1.0f + rw_ndc * 0.5f;
        comp[cn].cy = 1.0f - y * ay - rh_ndc * 0.5f;
        comp[cn].hx = rw_ndc * 0.5f; comp[cn].hy = rh_ndc * 0.5f;
        comp[cn].u0 = 0.0f; comp[cn].v0 = v0; comp[cn].u1 = u1; comp[cn].v1 = v1;
        comp[cn].rgba = 0x00FFFFFFu | ((uint32_t)a8 << 24);
        cn++;
        drawn++;
    }
    if (drawn <= 0) return;
    s_osd_composited += (unsigned)drawn;   /* engagement counter: a green must prove it engaged */

    if (pn > 0 && c->hud_sub) {
        rhi_update_buffer(s_ovl.osd_panel_vb, panels, (size_t)pn * sizeof(rhi_vertex));
        rhi_reset_scissor(s_nr.dev);
        nr_bind_plain_pipe(c->hud_sub);
        rhi_bind_vertex_buffer(s_nr.dev, s_ovl.osd_panel_vb);
        rhi_draw(s_nr.dev, (uint32_t)pn, 0);
    }

    /* One quad per toast, all in one upload of the per-present ring slot, then
     * one draw each (they differ only in their vertex data, so a single bind
     * serves them all). */
    static rhi_vertex quads[OPENPETE_OSD_MAX * 6];
    int qn = 0;
    for (int i = 0; i < cn; i++) {
        nr_build_panel_tinted(&quads[qn], comp[i].cx, comp[i].cy, comp[i].hx, comp[i].hy,
                           comp[i].u0, comp[i].v0, comp[i].u1, comp[i].v1, comp[i].rgba);
        qn += 6;
    }
    if (qn <= 0 || !s_ovl.osd.quad) return;
    rhi_update_buffer(s_ovl.osd.quad, quads, (size_t)qn * sizeof(rhi_vertex));
    rhi_reset_scissor(s_nr.dev);
    nr_bind_plain_pipe(c->resolve);
    rhi_bind_vram(s_nr.dev, s_ovl.osd.tex);
    push_overlay_resolve(OSD_SS_FACTOR, OSD_OUTLINE_PX);
    rhi_bind_vertex_buffer(s_nr.dev, s_ovl.osd.quad);
    for (int i = 0; i < cn; i++)
        rhi_draw(s_nr.dev, 6, (uint32_t)(i * 6));
}

void nr_overlays_size(const nr_overlay_ctx *c)
{
    overlay_layout_update(c);
    ensure_ovl_ss(c);
    ensure_menu_ss(c);
    ensure_osd_ss(c);
    ensure_version_ss(c);
}

void nr_overlays_prepare(const nr_overlay_ctx *c, bool zones)
{
    static const struct { const char *zone; void (*prepare)(const nr_overlay_ctx *); } k_layers[] = {
        { "ovl_ss", prepare_perf_overlay_ss },
        { "menu_ss", prepare_menu_ss },
        { "osd_ss", prepare_osd_ss },
        { "ver_ss", prepare_version_ss },
    };
    for (size_t i = 0; i < sizeof k_layers / sizeof k_layers[0]; i++) {
        if (zones) rhi_gpu_zone_begin(s_nr.dev, k_layers[i].zone);
        k_layers[i].prepare(c);
        if (zones) rhi_gpu_zone_end(s_nr.dev);
    }
}

int nr_overlays_draw(const nr_overlay_ctx *c)
{
    draw_perf_overlay(c);
    draw_version_overlay(c);
    draw_osd_overlay(c);
    return draw_menu_overlay(c);
}

unsigned long long nr_overlays_perf_rasters(unsigned long long *reused)
{
    *reused = s_ovl.perf_reused;
    return s_ovl.perf_rasters;
}
