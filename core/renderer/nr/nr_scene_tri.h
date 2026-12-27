/* core/renderer/nr/nr_scene_tri.h - the triangle the native scene stores.
 *
 * Private to the renderer's own files: a feeder writes openpete_scene_tri,
 * which is this type's prefix. */
#ifndef OPENPETE_NR_SCENE_TRI_H
#define OPENPETE_NR_SCENE_TRI_H

#include "openpete_native_render.h"
#include <stddef.h>
#include <stdint.h>

/* The INTERNAL stored tri: the feeder-facing openpete_scene_tri plus
 * the routing state that travels through the add_tri arguments. Private to
 * the renderer's own files - feeders can't write routing fields (no such field
 * exists on their type), and no API ever hands a stored tri back out. The feeder tri is a
 * strict LAYOUT PREFIX (asserted below), so the store is a prefix memcpy. */
typedef struct {
    openpete_scene_vert v[3];
    int textured;
    int tpage_x, tpage_y, clut_x, clut_y, bpp;
    int blend;
    float koff;     /* og OT key - see openpete_scene_tri */
    int prop;       /* authored embedded prop - see openpete_scene_tri */
    float rank;     /* og OT paint rank - see openpete_scene_tri */
    int mordinal;   /* present-local moby ordinal - see openpete_scene_tri */
    float pkey;     /* player ordering key - see openpete_scene_tri */
    uint32_t mid;   /* moby identity - see openpete_scene_tri */
    int shell;      /* front-shell record member - see openpete_scene_tri */
    int key_order;  /* draws by key order against terrain - see openpete_scene_tri */
    int ot_slot1;   /* 1 + ordering-table slot, 0 unknown - see openpete_scene_tri */
    uint32_t kattr; /* terrain override inputs - see openpete_scene_tri */
    float skey;     /* snap-only key of a blended actor face - see openpete_scene_tri */
    float akc;      /* moby-against-moby key offset - see openpete_scene_tri */
    int akpx;       /* per-pixel actor key raster - see openpete_scene_tri */
    uint32_t cbits; /* class bits - see openpete_scene_tri */
    uint32_t uv_max_unread; /* axes whose max texel is unread - see openpete_scene_tri */
    uint32_t tf[2]; /* a model triangle's texel bound - see openpete_scene_tri */
    uint32_t tf_id; /* its identity in the bound dump - see openpete_scene_tri */
    int category;   /* draw layer (OPENPETE_SCENE_*) - add_tri's explicit arg */
    int carry;      /* 2D-UI sub-tick carry: 0/1 from add_tri; 2 = re-applied marker
                     * stamped by apply_overlay so the next canonical capture skips it */
    int group;      /* per-portal grouping id (add_tri_grouped; plain add_tri: 0) */
    uint32_t tag;   /* provenance: sticky set_tag value; joins
                     * the material key ONLY when tag_split_on() (else inert) */
    int fog_delta;  /* sticky set_fog_delta value - the CLUT-ladder row this
                     * tri's palette was shifted to (0 = unfogged base row) */
    uint32_t hqfog_a, hqfog_b; /* sticky set_hq_fog words (psx_hq_fog.glsl);
                                * a run never spans two values */
    uint32_t fog_target; /* sticky set_fog_target word: the vertex fade's target
                          * (OPENPETE_FOG_TARGET_ON | 0x00BBGGRR), 0 = no fade;
                          * read by mod material runs only (material_fade_fill) */
    uint32_t prim;  /* PSX address of the primitive this tri was decoded from
                     * (sticky set_prim value; 0 for everything that is not 2D).
                     * The ordering-table walk ranks a tri by finding this
                     * address in the chain, so every 2D emitter can keep feeding
                     * where it does and still be ordered by the traversal. */
    int stp_sel;    /* texel STP selection (sticky set_stp_select value,
                     * OPENPETE_STP_*): which texels a textured tri draws.
                     * Non-zero only on the two halves of a split ABR 1-3 2D
                     * primitive. */
    uint32_t fb_cell; /* the element of a framebuffer copy a 2D tri draws
                       * (sticky set_fb_cell value; 0 = none): one key per
                       * texel-coordinate triple of a draw buffer the tri
                       * samples through the VRAM path, or per border the
                       * copy's emitter draws around it, the same from tick
                       * to tick while the tri's screen box scales. The 2D
                       * carry pairs a scaled framebuffer copy by it
                       * (carry_pair_snapshot). */
    int over_fade;  /* 1 = a 2D tri the game links after the frame's fade quad
                     * (openpete_native_scene_mark_over_fade): the compose draws
                     * it after the fade pass, over the fade, as the GPU does. */
    int under_player; /* 1 = a flat 2D tri the game draws before the player
                       * (openpete_native_scene_mark_under_player): the compose
                       * draws it before the PLAYER group. */
    uint32_t seq;   /* the ordering-table traversal rank for this frame
                     * (openpete_native_scene_rank_2d; 0 for everything that
                     * carries no primitive address). The 2D
                     * layer is screen-space with the depth test off, so the
                     * order tris are composed in IS the painter order, and the
                     * two 2D emitters reach the scene at different points of
                     * the frame, one at the primitive's link, one when a glyph
                     * chain is built, one of them deferred to a later release.
                     * Composing by this number reproduces the order the game
                     * emitted them in, whenever each was fed. */
    int host_added; /* 1 = geometry the host added beyond the game's own render
                     * (sticky set_host_added value). The scene's content and
                     * world-frame verdicts skip these tris. */
    int portal_rim; /* 1 + the accepting plane's cover slot on opaque terrain
                     * the feed accepted as a portal's inner rim, 0 otherwise
                     * (sticky set_portal_rim value): it draws through the
                     * inner-rim twins (nr_rim_twins), which discard it inside
                     * that plane's opening outline alone. */
    float kfl[3][2]; /* drain coordinate p per vertex and ...                 */
    uint32_t kc[8];  /* ... the face's drain sub-cell key table (sticky
                      * set_key_cells value; all zero = none): each fragment
                      * keys and contests at its own sub-cell's key, through
                      * the present's drain records (drain_records_build) */
    float kn[12];    /* the face's corners in the fold test's homogeneous screen
                      * space, TL TR BL BR (sticky set_key_fold value); read
                      * only when kfold */
    int kfold;       /* 1 = the triangle's quadrant folds (psx_key_contest.glsl
                      * op_drain_folded) and kn is set */
    int ter_after;  /* 1 = added at or after the start of this scene's terrain
                     * feed (sticky, set by openpete_native_scene_mark_terrain_feed,
                     * cleared with the scene). Places the feed in emission order
                     * when it emits no triangle of its own. */
} scene_tri_t;
/* C99 compile-time prefix check: if a field is added to openpete_scene_tri
 * without mirroring it here (or vice versa), this array gets a negative size. */
typedef char nr_assert_scene_tri_prefix[
    (offsetof(scene_tri_t, category) == sizeof(openpete_scene_tri)) ? 1 : -1];

#endif /* OPENPETE_NR_SCENE_TRI_H */
