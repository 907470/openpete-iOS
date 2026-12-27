/* nr_device.h - the native renderer's device, its window and what bring-up made
 * for every system; behind them, state of single systems that has no struct of
 * its own yet. Internal to core/renderer.
 *
 * Bring-up fills it and shutdown clears it. In between, win_w and win_h alone
 * of the first group change: with the window, and to a capture's size while its
 * chrome is laid out. */
#ifndef NR_DEVICE_H
#define NR_DEVICE_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mod_vec.h"
#include "openpete_workpool.h"   /* OPENPETE_CACHE_LINE */
#include "rhi.h"

/* A freeze backdrop render target and what it holds. A scene rendered into
 * it at a widen wf holds its 4:3 picture in the centre 1/wf of the width;
 * wf 0 marks a snapshot of a present at that present's own aspect, which a
 * compose samples whole. */
typedef struct {
    rhi_texture *tex;
    int          w, h;    /* extent */
    bool         valid;   /* holds a captured scene */
    float        wf;      /* the widen the scene was rendered at, 0 as above */
} freeze_target_t;

/* The key images whose pass is skipped while empty and clean (key_image_pass). */
enum { NR_KI_MOBY, NR_KI_ACTOR, NR_KI_PKEY, NR_KI_RANK, NR_KI_N };

/* What the stats overlay's supersample target holds: the stats glyph list it
 * was rasterized from (the stage's take count), the target's generation, the
 * region the glyphs were projected into and the pipe that drew them. The
 * raster reads nothing else: a glyph vertex is unranked with no key offset,
 * so the pipe's key contest keeps every fragment, and the colour is the
 * vertex colour. Equal keys therefore mean an identical image. */
typedef struct { unsigned list, gen; float rw, rh; const rhi_pipeline *pipe; } ovl_ss_key_t;

typedef struct {
    /* Shared: read by several systems, on both sides of the present thread. */
    SDL_Window   *window;
    rhi_device   *dev;
    rhi_texture  *vram_tex;           /* the PSX VRAM mirror (R16_UINT), read through the ported PSX sampler */
    rhi_buffer   *fs_quad_vb;         /* full-target (-1..1) quad, UV 0..1 (RT copies) */
    int           win_w, win_h; /* last-known pixel size, for resize detection */
    bool          enabled;
    bool          headless;     /* surfaceless capture (no window/present); screenshots only */
    /* Native scene extraction and interpolation are running: the feature
     * modules feed the scene ring, the sub-tick spine re-extracts, and compose
     * draws that scene. False in PsyCross display mode, where the native window
     * is up but the picture it shows is PsyCross's read-back frame and no
     * native scene exists to walk. */
    bool          scene_live;
    /* Fills the group's cache line. A member that joins the group takes its
     * bytes from here; one the display side rewrites during a present belongs
     * below, where the simulation side does not read. */
    unsigned char shared_full[21];

    /* State of single systems: a file under nr/ reads the shared group alone.
     * The display side rewrites the geometry at every compose. */
    /* Active PSX display region (DISPENV `disp` rect, VRAM px), from the
     * PutDispEnv thunk. The full disp is 512x240 double-buffered (origin flips
     * per frame). */
    _Alignas(OPENPETE_CACHE_LINE) int disp_x;   /* alone: the specifier would align every name of its line */
    int           disp_y, disp_w, disp_h;
    /* Height of the DRAWENV `clip` rect (VRAM px), from the PutDrawEnv thunk:
     * the visible viewport is clip_h tall (224) within the 240-tall disp; the
     * 8px bands top+bottom are garbage overscan. Used to crop the
     * native-display vertically to match the bars-free reference. */
    int           clip_h;
    bool          tercache_asked;   /* --terrain-cache, as bring-up read it */
    bool          shot_overlays; /* --screenshot-overlays: recomposed captures draw the chrome */
    /* Synchronous run: headless, or a deterministic capture (intermediate
     * screenshots). Pipelines compile on the display owner at first draw and
     * the precompile does not run by default. */
    bool          sync_run;
    /* A size seen but not yet adopted, and when it was first seen - a resize
     * is only taken once it has held still (see NR_RESIZE_SETTLE_NS). */
    int           pending_w, pending_h;
    Uint64        pending_since_ns;
    /* When the app itself last caused a size change (a fullscreen toggle).
     * Such a change arrives in a single step and so has nothing to settle;
     * waiting out the drag window there costs a third of a second of frozen
     * display for no benefit. Time-bounded rather than a plain flag so a
     * toggle that changes no size at all cannot leave the next genuine drag
     * unsettled. */
    Uint64        resize_immediate_at_ns;
    /* A --record capture holds the composed extent (win_w x win_h) and the
     * RHI offscreen extent fixed while it runs (record_extent_pin). */
    bool          rec_pinned;
    /* Reference panel: PsyCross's read-back frame (RGBA8). */
    rhi_texture  *ref_tex;
    int           ref_w, ref_h;
    unsigned char *readback;    /* CPU readback scratch, ref_w*ref_h*4 */
    size_t        readback_cap;
    rhi_texture  *drain_tex;   /* drain sub-cell key records (drain_records_build) */
    uint16_t     *vram_mirror;  /* NR_VRAM_W*NR_VRAM_H */
    rhi_texture  *mat_pack_dummy;     /* 1x1 opaque white bound at set 1 for material
                                       * draws with no pack replacement (op_pack_tex
                                       * needs a valid RGBA descriptor either way) */
    rhi_buffer   *scene_vb;     /* the composed scene's verts, rebuilt per frame; grows with it */
    rhi_buffer   *scene_words;  /* a pair of texel-bound words for each vertex of scene_vb, attached to it;
                                 * made, and written over the textured block, only while a texel filter
                                 * covers model faces (cz_words_upload) */
    mod_fvec      scene_wordv;  /* its host side */
    unsigned      words_presents, words_verts;   /* composes that uploaded words, and their vertices */
    unsigned      words_refused; /* uploads refused because the host side held fewer vertices (cz_words_upload) */
    int           words_filter; /* 1 once a requested variant's texel filter covered model faces */
    unsigned      variants_shown; /* rebuilds installed: moves when the drawn pipeline variant does (variant_shown) */
    float         p0_cx, p0_hx, p0_hy; /* panel-0 fitted rect (clip space, cy=0) - the 4:3 CONTENT sub-rect */
    /* Target display aspect (W/H), from --aspect. 0 = AUTO (the default):
     * the render aspect follows the window/fullscreen shape live, filling it
     * with no bars (update_layout re-derives on every size change). >0 =
     * FIXED: the scene renders at this aspect and is letterboxed/pillarboxed
     * into the window (like PsyCross), NOT stretched to fill it. Set at init
     * from opts->aspect_w_over_h; live via openpete_native_set_aspect. */
    float         aspect_wh;
    /* Widescreen (Hor+) widen factor = render_aspect / 4:3, i.e. how much MORE
     * horizontal world the render aspect reveals vs 4:3 (1.0 = plain 4:3) -
     * window-derived under AUTO, --aspect-derived when fixed. The panel-0
     * content mapping (scene_to_clip via p0_hx) is the centred 4:3 sub-rect;
     * the reveal extends to ±p0_hx*ws_factor (the render rect), which openpete_view_fit_cell
     * fits into the window with bars (none under AUTO - the rect IS the
     * window shape). Applies to the native scene only; the psycross-mode
     * reference blit stays 4:3. See update_layout. */
    float         ws_factor;

    /* Panel geometry: one VB of NR_PANELS*6 verts, rebuilt only when a panel's
     * content SIZE changes. The disp/clip origins flip every frame (double
     * buffer) but don't change geometry - they ride the per-frame material
     * (tpage), so layout keys on sizes only. */
    rhi_buffer   *panels_vb;
    int           layout_win_w, layout_win_h, layout_ref_w, layout_ref_h;
    int           layout_disp_w, layout_clip_h;

    /* native_rtt: the canonical native frame each present, a sampleable render
     * target at the reference resolution. */
    rhi_texture  *native_rtt;
    int           rtt_w, rtt_h;

    /* Dedicated WIDESCREEN screenshot target: the native-only capture path
     * renders the Hor+ view into this (ref_w*cap_wf × ref_h) instead of the
     * ref-sized native_rtt, so the committed golden shows the widened content
     * at true 16:9 with no horizontal squish. Kept separate from native_rtt
     * (which the live/diff path keys on ref_w) so repeated captures don't churn
     * the shared target's allocation. Only allocated when a widescreen capture
     * runs; 4:3 captures use native_rtt as before. */
    rhi_texture  *shot_rtt;
    int           shot_w, shot_h;

    /* Capture-time freeze backdrop: a headless capture renders the pinned
     * freeze-backdrop source (the hold store's newest source scene) into
     * shot_frozen at the capture's widen (freeze_src_settle), as the live
     * present renders it into frozen_tex; the freeze overlay prefers it. */
    freeze_target_t shot_frozen;

    /* SSAA (--ssaa N): the live vk scene renders into a supersampled render
     * target (ss_factor× the window per axis), then a fragment resolve pass
     * box-averages it in linear light into the 1× offscreen. ss_factor is the
     * EFFECTIVE factor - capped to the GPU's max image dimension (and reduced on
     * an allocation failure), so a large --ssaa degrades gracefully. ssaa==1 (or
     * ss_factor==1) disables it: the scene renders straight into the offscreen. */
    int           ssaa;             /* requested factor (opts->ssaa, >=1) */
    rhi_texture  *ss_rtt;           /* supersampled scene target (ss_w × ss_h) */
    int           ss_w, ss_h, ss_factor;

    /* Freeze-frame green overlay (pause / inventory / flight-results backdrop).
     * frozen_tex holds the render of the freeze-backdrop source, the scene
     * of the last world present displayed (or the newest canonical source
     * scene in its place), drawn at the first present that is not a source
     * (freeze_bd_edge). When the game's freeze backdrop is
     * active, the scene draws frozen_tex desaturated + green-tinted
     * (freeze_overlay_pipe) instead of the FT4 that samples PsyCross's VRAM
     * scratch - so the green overlay shows OUR render and survives the
     * end-state where PsyCross's VRAM is gone. */
    freeze_target_t frozen_tex;       /* .valid once a source is rendered; .wf the live widen */
    freeze_target_t frozen_prev;      /* the valid backdrop frozen_tex held before a size change */
    uint32_t      vj_applied;         /* scene id of the last VRAM journal entry uploaded */
    int           vj_applied_set;     /* vj_applied holds an upload */
    rhi_buffer   *overlay_vb;         /* FPS overlay glyph quads (NDC), rebuilt per present */
    rhi_buffer   *version_vb;         /* build-version line glyphs (NDC), into its SS target */
    /* Version-line supersample: same route as the stats block, its own region
     * and placement. The composite quad is dynamic, unlike the stats block's:
     * its tint carries the fade, so it is rebuilt every present rather than
     * only on a resize. */
    rhi_texture  *ver_ss;
    int           ver_ss_w, ver_ss_h;
    rhi_buffer   *ver_quad_vb;
    rhi_buffer   *mod_ovl_vb;         /* mod draw-service overlay (rects + text glyphs, NDC), rebuilt per present */
    rhi_buffer   *menu_vb;            /* in-game settings menu panel/border/selection quads (NDC) */
    rhi_buffer   *menu_glyph_vb;      /* in-game settings menu 3D glyph text (NDC, depth-tested) */

    /* FPS-overlay 4× supersample: the glyphs render into ovl_ss (RGBA,
     * OVL_SS_FACTOR× the overlay region), then ovl_resolve_pipe box-downsamples +
     * straight-alpha-blends them onto the offscreen via the ovl_quad rect - so the
     * corner counter is anti-aliased regardless of window/render res. See
     * draw_perf_overlay. */
    rhi_texture  *ovl_ss;
    int           ovl_ss_w, ovl_ss_h;
    unsigned      ovl_ss_gen;         /* bumped on each (re)creation of ovl_ss */
    ovl_ss_key_t  ovl_ss_held;        /* what ovl_ss holds (prepare_perf_overlay_ss); gen 0: nothing */
    unsigned long long ovl_ss_rasters, ovl_ss_reused;   /* rasters run, presents that reused one */
    rhi_buffer   *ovl_quad_vb;        /* composite quad at the overlay's screen rect */
    int           ovl_quad_win_w, ovl_quad_win_h;
    float         ovl_quad_ox, ovl_quad_oy; /* overlay-space top-left the quad was built at (the anchor ledger's placement for the perf block) */
    float         ovl_quad_rw, ovl_quad_rh; /* region the quad was built at (follows the pushed extent) */

    /* Settings-menu glyph/border supersample: same idea as ovl_ss but sized to the
     * menu PANEL rect (much larger). The glyph+border layer renders into menu_ss at
     * MENU_SS_FACTOR×, then reuses ovl_resolve_pipe to box-downsample + alpha-blend
     * it onto the offscreen via menu_quad - so the 3D menu text is anti-aliased. */
    rhi_texture  *menu_ss;
    int           menu_ss_w, menu_ss_h;
    rhi_buffer   *menu_quad_vb;       /* composite quad at the panel rect */
    int           menu_quad_win_w, menu_quad_win_h;

    /* OSD toast supersample: a FIXED grid of OPENPETE_OSD_MAX slots, one per
     * possible live toast, rebuilt only on resize. Each present the compositor
     * draws one quad per toast sampling that toast's slot sub-rect, tinted by
     * its fade alpha (the resolve shader modulates by the quad's vertex
     * colour). Quads ride the per-present menu_vb ring: a sliding toast moves
     * its quad EVERY present, so a single buffer rewritten under wait_idle -
     * fine for chrome that only moves on a resize - would idle the device on
     * every frame of every animation. */
    rhi_texture  *osd_ss;
    int           osd_ss_w, osd_ss_h;
    /* One slot's 1x pixel extent, packed into a single word: written here on
     * the present thread when the grid is (re)built, read on the sim thread by
     * the glyph builder that lays out against it. Two ints would tear on a
     * resize - one tick of boxes laid out to a width and a height that were
     * never a pair - which is the same class as the perf region rect above,
     * and cheaper to close than to reason about. */
    uint64_t      osd_slot_px;   /* grid w | grid h << 32, 1x pixels */
    rhi_buffer   *osd_glyph_vb;       /* toast glyphs + frames (NDC, depth-tested) */
    rhi_buffer   *osd_quad_vb;        /* one composite quad per visible toast */
    rhi_buffer   *osd_panel_vb;       /* the toasts' subtractive panels */
    /* Depth-aware decal infrastructure: the WORLD-opaque depth PRE-PASS.
     * Rendered ONCE per present in the FULL-EXTENT PSX mapping at
     * max(ref, window) resolution; every consumer pass (native_rtt / SSAA /
     * offscreen panel / screenshots) samples it by PSX screen coord through the
     * same affine - no per-target re-render and no per-target alignment
     * contract. opaque_depth allocates lazily on the first present whose scene
     * carries a Spyro shadow (blend-3 untextured tris); NULL means the decal
     * falls back to the plain depth-tested subtractive pipe. Reusable by future
     * depth-aware passes (glow auras, soft particles). */
    rhi_texture  *opaque_depth;       /* rhi_create_render_target_depth_sampled */
    int           od_w, od_h;         /* current opaque_depth allocation */
    int           od_off;             /* OPENPETE_DEPTH_PREPASS=0 in force (depth_prepass_enabled) */
    unsigned      od_off_epoch;       /* registry env epoch od_off was read at */
    int           od_off_logged;      /* the off state has been logged since it began */
    bool          od_refused;         /* the device refused opaque_depth; cleared by ss_rtt_release */
    /* The shadow decals' opaque depth while the pre-pass is off: the terrain
     * key image's owner view-Z as pre-pass-encoded depth, per scene target
     * (key_opaque_depth.frag). Made only while the pre-pass is off. */
    rhi_texture  *kod;                /* rhi_create_render_target_depth_sampled, key-image extent */
    int           kod_w, kod_h;       /* current kod allocation */
    rhi_pipeline *kod_pipe;           /* key_opaque_depth.frag, made on first need */
    int           kod_failed;         /* the pipe or target could not be made: fallback for the run */
    int           kod_ready;          /* kod holds the depth of the target whose key pass ran last */
    float         kod_vw, kod_vh;     /* the viewport key_opaque_depth_pass filled */
    unsigned      kod_passes;         /* key_opaque_depth_pass draws, for the engagement line */
    rhi_buffer   *prepass_vb;         /* WORLD-opaque clip geometry, one batched draw */
    rhi_buffer   *terrain_key_vb;     /* HP-opaque clip geometry, per-present ring */
    rhi_texture  *terrain_key_depth;  /* terrain og-key image (set 2) */
    rhi_texture  *moby_key_depth;     /* prop TRUE-depth image (set 3) - split so
                                       * the near-band embed rule sees curated
                                       * prop faces only */
    rhi_texture  *actor_key_depth;    /* moby og-key image (set 1): opaque ACTOR
                                       * keys, split from set 2 so fragments can
                                       * scope a moby's paint-over by their own
                                       * TRUE depth while terrain-vs-terrain
                                       * keeps contesting authored keys. Its
                                       * colour holds the moby identity owning
                                       * each key texel (op_akey_id) */
    rhi_texture  *actor_pkey_depth;   /* per-pixel actor key image (set 1
                                       * bindings 2 and 3): the same opaque
                                       * ACTOR faces at their per-pixel
                                       * moby-against-moby key (akc), and the
                                       * owning moby identity; read by the
                                       * moby-against-moby arm alone */
    rhi_texture  *moby_rank_rt;       /* moby og-RANK image (set 4): RGBA8
                                       * (rank lo, rank hi, moby ordinal) of the
                                       * LAST-painted ranked face per pixel -
                                       * the same-moby painter select input */
    uint8_t       key_order_packed; /* a key face packed since the last key pass began
                                     * carries a key-order owner mark; 1 from a key
                                     * image (re)allocation to the next pack */
    uint8_t       key_clean[NR_KI_N]; /* per NR_KI_* image: 1 while it holds exactly its
                                       * pass's clear, so an empty batch's pass would
                                       * rewrite the same bits; 0 after a drawn batch
                                       * and on every (re)allocation */
    int           tk_w, tk_h;         /* current key-image allocations (shared dims) */
    rhi_texture  *key_stand_in;       /* the one image in every key slot while the set is refused */
    int           ss_ask[3];          /* the window or base and factor ss_rtt was last asked for at */
    int           key_told_w, key_told_h; /* the last refused extent of the key set logged */
    bool          key_told_drawn;     /* and whether the one image stood in for it */
    rhi_texture  *moby_shell_rt;      /* moby front-shell image (set 5 of the
                                       * ACTOR _shell twins): depth = the
                                       * nearest blended face of a front-shell
                                       * record, colour = its owner
                                       * (moby_shell.glsl); NULL with the shell off */
    rhi_texture  *moby_shell_intr_rt; /* its intruder image (set 6): depth = the
                                       * nearest intruder candidate of anything
                                       * else behind the shell (moby_shell_intr.frag) */
    rhi_buffer   *moby_shell_vb;      /* the shell pre-pass vertices, one generation per scene target */
    rhi_texture  *occl_grid;          /* OCCL_GW×OCCL_GH grid RT (may be NULL -> no culling) */
    rhi_texture  *occl_rows;          /* OCCL_GW×od_h row-reduced pre-pass, the grid's source (NULL -> no culling) */
} nr_device;

_Static_assert(offsetof(nr_device, disp_x) == OPENPETE_CACHE_LINE &&
               offsetof(nr_device, clip_h) == OPENPETE_CACHE_LINE + 4 * sizeof(int),
               "the shared group fills one cache line, and the geometry stands together on the next");

/* Hidden: the Linux executable exports its names, and a module's variable of
 * the same name must not bind to it. */
#if defined(__ELF__)
__attribute__((visibility("hidden")))
#endif
extern nr_device s_nr;

#endif
