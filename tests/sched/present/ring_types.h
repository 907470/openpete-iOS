/* ring_types.h - the scene ring's slot the copied ring functions read,
 * shared by the generated ring translation unit and the harness. The native
 * renderer's state is the renderer's own type (nr_device.h).
 *
 * scene_slot_t holds every field the copied functions read; each payload
 * field has the smallest type the copies compile against (a triangle run
 * with a data pointer, single-member cover and snap tables). The scheduling
 * fields carry native_render.c's types. */
#ifndef PT_RING_TYPES_H
#define PT_RING_TYPES_H

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "openpete_thread_roles.h"   /* OP_ROLE_ATOMIC */
#include "openpete_time.h"
#include "mod_vec.h"
#include "rhi.h"
#include "nr/nr_device.h"
#include "pt_state.h"

#ifndef PT_SCENE_RING
#error "PT_SCENE_RING (the harness's scene ring size) is not defined"
#endif
#define SCENE_RING PT_SCENE_RING

/** A triangle of a scene: the tag the census reads. */
typedef struct { uint32_t tag; } scene_tri_t;
/** The portal planes a scene carries. */
typedef struct { int n; } nr_cover_block;
/** The contact planes a scene carries. */
typedef struct { int ne; } nr_snap_table;
typedef struct { int n; } nr_shadow_fans;
/** The interned material slots a scene carries. */
typedef struct { int n; } openpete_mods_material_view_t;

/** One ring slot. */
typedef struct {
    scene_tri_t *tri; int n;
    mod_fvec  tri_v;
    uint32_t bg, fade, freeze; int hud_under, actor_front;
    int replay;
    unsigned  frame;
    uint32_t  stamp;
    nr_cover_block cover;
    nr_snap_table  snap;
    nr_shadow_fans shadow_fans;
    openpete_mods_material_view_t matview;
    uint32_t  scene_id;
    op_time_t target_ns;
    double    alpha; int paired; int kind;
    int       state;
    uint64_t  presented_serial;
} scene_slot_t;

extern scene_slot_t s_ring[SCENE_RING];
extern int s_ring_head;
extern void *s_ring_mx;
extern struct pt_ring_census { unsigned published, refused_full, superseded, presented; } s_ring_census;
extern const scene_slot_t *s_ps_slot;
extern int s_stage_target;
extern nr_resize s_resize;

/** @brief Compose the open scene inline on the calling thread, as openpete_native_render_frame does, through the compose stand-in.
 * @param tag The content id the fake device records for the images this compose writes. */
void pt_inline_compose(uint32_t tag);

#endif
