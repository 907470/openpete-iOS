/* core/renderer/nr/nr_hdfold.c - the fold of replacement images onto the
 * retained terrain: one table entry per file and material, one shared atlas.
 *
 * The entry points are declared in openpete_terrain_cache.h. The simulation
 * thread interns, the thread that holds the device uploads. */

#include "nr_pack_fog.h"
#include "openpete_env_rows.h"
#include "openpete_log.h"
#include "openpete_mods.h"
#include "openpete_profile.h"
#include "openpete_terrain_cache.h"
#include "openpete_thread_roles.h"
#include "rhi.h"
#include "texture_pack.h"

#include <SDL3/SDL.h>

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- HD texture-replacement fold: pack art in the RETAINED terrain path.
 * The textured draw resolves per tri at draw time and rebinds per
 * file; the retained sector-mesh cache instead interns one ENTRY per
 * (file, material) at bake time - file pixels packed into one shared
 * atlas, the fog transform tp_pack_fog computes per sub-run baked per
 * entry - and the terrain fragment stage samples the atlas by the entry
 * id carried in the vertex stream. Entries ride the terrain cache's fold
 * table storage at set 4 beside the atlas (4 vec4 each: page rect / atlas
 * rect / fogA / fogB).
 *
 * Capacity grows on demand: the table in chunks of HDFOLD_CHUNK entries up
 * to OPENPETE_HDFOLD_MAX, the atlas in height (HDFOLD_ATLAS_W wide) up to
 * the smaller of HDFOLD_ATLAS_H_CAP and the device's 2D image limit, and
 * the upload queue without bound. A pack that does not fit the live atlas
 * requests the next height and fails (the sector claims back to the CPU
 * walk) until the grown atlas holds every placement and goes live, which
 * steps the epoch so claimed sectors rebake. */
#define HDFOLD_ATLAS_W 2048
#define HDFOLD_ATLAS_H0 2048
/* The atlas height bound: 2048 x 16384 RGBA8 is 128 MiB. */
#define HDFOLD_ATLAS_H_CAP 16384
/* Replacement rects uploaded into an atlas per flush. */
#define HDFOLD_UPLOAD_PER_FRAME 96
/* Entries per table chunk; chunks are allocated on first use and kept. */
#define HDFOLD_CHUNK 256
#define HDFOLD_CHUNKS ((OPENPETE_HDFOLD_MAX + HDFOLD_CHUNK - 1) / HDFOLD_CHUNK)

/* One fold entry. The dedup identity and the placement index belong to the
 * interning thread; the payload is read on the presenting thread
 * (openpete_native_hdfold_read) through the seqlock `seq`, odd while a
 * write is in progress. */
typedef struct {
    const unsigned char *pixels;             /* dedup identity (file) */
    int tpx, tpy, clx, cly, bpp;             /* dedup identity (material) */
    int place;                               /* its s_hdf_place index, or -1 */
    OP_ROLE_ATOMIC(uint32_t) seq;
    OP_ROLE_ATOMIC(uint32_t) pay[16];        /* the 4 vec4, as float bits */
} hdfold_entry;
/* The fold's lock object: the dedup index, the peak, the atlas and the
 * packer state below are touched only under s_hdf_mx (hdf_lock). */
static const op_lock_cap_t s_hdf_lock;
/* Two generations of chunk directories: openpete_native_hdfold_reset
 * moves to the other, so a state built before a level change still reads
 * its own entries while the new level's fill the other directory. */
static OP_ROLE_ATOMIC(hdfold_entry *) s_hdf_dir[2][HDFOLD_CHUNKS];
static OP_ROLE_ATOMIC(uint32_t) s_hdf_gen;
static OP_ROLE_ATOMIC(int)      s_hdf_n;
static int s_hdf_peak OP_GUARDED_BY_CAP(s_hdf_lock);        /* the most entries any level held */
/* Open-addressing dedup index over the current generation: entry index + 1,
 * 0 empty. */
static int32_t *s_hdf_hash OP_GUARDED_BY_CAP(s_hdf_lock);
static int      s_hdf_hash_cap OP_GUARDED_BY_CAP(s_hdf_lock);
/* Atlas and packer state. */
static rhi_texture *s_hdf_atlas OP_GUARDED_BY_CAP(s_hdf_lock) = NULL;
static int   s_hdf_atlas_h OP_GUARDED_BY_CAP(s_hdf_lock) = HDFOLD_ATLAS_H0;  /* the height packs may use */
static int   s_hdf_want_h OP_GUARDED_BY_CAP(s_hdf_lock);                     /* a requested height, 0 none */
static int   s_hdf_max_h OP_GUARDED_BY_CAP(s_hdf_lock) = HDFOLD_ATLAS_H0;    /* the bound, once a device is known */
static int   s_hdf_max_latched OP_GUARDED_BY_CAP(s_hdf_lock);                /* s_hdf_max_h read the device */
static int   s_hdf_shelf_x OP_GUARDED_BY_CAP(s_hdf_lock);                    /* shelf packer: next X, */
static int   s_hdf_shelf_y OP_GUARDED_BY_CAP(s_hdf_lock);                    /* the shelf's Y */
static int   s_hdf_shelf_h OP_GUARDED_BY_CAP(s_hdf_lock);                    /* and its height */
static rhi_tex_rect_src *s_hdf_place OP_GUARDED_BY_CAP(s_hdf_lock);          /* every placement of this generation */
static int   s_hdf_place_n OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_place_cap OP_GUARDED_BY_CAP(s_hdf_lock);
static rhi_tex_rect_src *s_hdf_pending OP_GUARDED_BY_CAP(s_hdf_lock);        /* placements not yet uploaded */
static int   s_hdf_pending_n OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_pending_cap OP_GUARDED_BY_CAP(s_hdf_lock);
/* A growth in progress: the taller atlas, its upload queue (a copy of the
 * placements when it began) and how much of the queue is uploaded. */
static rhi_texture      *s_hdf_grow OP_GUARDED_BY_CAP(s_hdf_lock);
static rhi_tex_rect_src *s_hdf_grow_q OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_grow_n OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_grow_i OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_grow_cap OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_grow_stale OP_GUARDED_BY_CAP(s_hdf_lock);
static int   s_hdf_grows OP_GUARDED_BY_CAP(s_hdf_lock);
/* The fold census: -1 unread, then whether OPENPETE_MODTEX_CENSUS is set. */
static int   s_hdf_census OP_GUARDED_BY_CAP(s_hdf_lock) = -1;
/* Interns that failed: the table at OPENPETE_HDFOLD_MAX, the atlas (or a
 * growth in progress). Census only. */
static OP_ROLE_ATOMIC(unsigned long long) s_hdf_fail_table, s_hdf_fail_atlas;
/* Bumped on every intern, every flush that drains the queue and every
 * growth that goes live: sectors claimed for fold overflow re-bake when it
 * moves (tgpu_ensure). */
static SDL_AtomicInt s_hdf_epoch = { 1 };

int openpete_native_hdfold_on(void)
{
    static int env = -1;
    if (env < 0) {
        const char *e = op_envrow_get("OPENPETE_TERRAIN_HDFOLD");
        int on = !(e && *e == '0');           /* default ON; =0 kill switch */
        /* The fold bakes the shipped pack-fog models; the A/B levers that
         * change the draw-time math disable it (tier-1 claims instead). */
        if (on) {
            const char *c = op_envrow_get("OPENPETE_TEXPACK_FOG_CONT");
            const char *f = op_envrow_get("OPENPETE_TEXPACK_FOG_FIT");
            if ((c && *c == '0') || (f && *f == '0')) on = 0;
        }
        env = on;
    }
    return env && (texture_pack_replacements_active() || openpete_mods_texture_generation() != 0u);
}

static SDL_Mutex *s_hdf_mx;
/** @brief Return the mutex guarding the fold's upload queues and shelf packer, creating it on first use.
 *
 * The guest thread (intern, reset) and the presenting thread (flush) both
 * reach it first; a compare-and-swap publishes exactly one mutex and the
 * loser destroys its own.
 * @return The mutex. */
static SDL_Mutex *hdf_mx(void)
{
    SDL_Mutex *m = (SDL_Mutex *)SDL_GetAtomicPointer((void **)&s_hdf_mx);
    if (m) return m;
    SDL_Mutex *n = SDL_CreateMutex();
    if (!SDL_CompareAndSwapAtomicPointer((void **)&s_hdf_mx, NULL, n)) SDL_DestroyMutex(n);
    return (SDL_Mutex *)SDL_GetAtomicPointer((void **)&s_hdf_mx);
}

/** @brief Acquire the fold lock (s_hdf_lock, held through s_hdf_mx). */
static void hdf_lock(void) OP_ACQUIRE_CAP(s_hdf_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    SDL_LockMutex(hdf_mx());
}

/** @brief Release the fold lock. */
static void hdf_unlock(void) OP_RELEASE_CAP(s_hdf_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    SDL_UnlockMutex(s_hdf_mx);
}

/** @brief Grow an array to hold at least `need` elements, doubling from 64.
 * @param arr The array pointer, replaced on growth.
 * @param cap The capacity, updated on growth.
 * @param need The element count required.
 * @param elem The element size.
 * @return 0, or -1 when the allocation fails (the array is unchanged). */
static int hdf_reserve(void **arr, int *cap, int need, size_t elem)
{
    if (need <= *cap) return 0;
    int c = *cap > 0 ? *cap : 64;
    while (c < need) c *= 2;
    void *p = realloc(*arr, (size_t)c * elem);
    if (!p) return -1;
    *arr = p;
    *cap = c;
    return 0;
}

/** @brief Return entry i of generation gen; its chunk must exist.
 * @param gen The generation.
 * @param i The entry index.
 * @return The entry. */
static hdfold_entry *hdf_at(uint32_t gen, int i)
{
    hdfold_entry *c = atomic_load_explicit(&s_hdf_dir[gen & 1u][i / HDFOLD_CHUNK],
                                           memory_order_acquire);
    return &c[i % HDFOLD_CHUNK];
}

/** @brief Return the slot for the next entry of the current generation, allocating its chunk on first use.
 * @param i The entry index, below OPENPETE_HDFOLD_MAX.
 * @return The slot, or NULL when the chunk cannot be allocated. */
static hdfold_entry *hdf_slot(int i)
{
    const uint32_t g = atomic_load_explicit(&s_hdf_gen, memory_order_relaxed) & 1u;
    hdfold_entry *c = atomic_load_explicit(&s_hdf_dir[g][i / HDFOLD_CHUNK], memory_order_relaxed);
    if (!c) {
        c = (hdfold_entry *)calloc(HDFOLD_CHUNK, sizeof *c);
        if (!c) return NULL;
        atomic_store_explicit(&s_hdf_dir[g][i / HDFOLD_CHUNK], c, memory_order_release);
    }
    return &c[i % HDFOLD_CHUNK];
}

/** @brief Publish an entry's payload under its seqlock.
 * @param e The entry.
 * @param p The 16 payload floats. */
static void hdf_pay_store(hdfold_entry *e, const float p[16])
{
    const uint32_t s = atomic_load_explicit(&e->seq, memory_order_relaxed);
    atomic_store_explicit(&e->seq, s + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    for (int k = 0; k < 16; k++) {
        uint32_t w;
        memcpy(&w, &p[k], sizeof w);
        atomic_store_explicit(&e->pay[k], w, memory_order_relaxed);
    }
    atomic_store_explicit(&e->seq, s + 2u, memory_order_release);
}

/** @brief Read an entry's payload under its seqlock, retrying across a concurrent write.
 * @param e The entry.
 * @param p Receives the 16 payload floats. */
static void hdf_pay_load(hdfold_entry *e, float p[16])
{
    for (;;) {
        const uint32_t s = atomic_load_explicit(&e->seq, memory_order_acquire);
        if (s & 1u) continue;
        for (int k = 0; k < 16; k++) {
            const uint32_t w = atomic_load_explicit(&e->pay[k], memory_order_relaxed);
            memcpy(&p[k], &w, sizeof w);
        }
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&e->seq, memory_order_relaxed) == s) return;
    }
}

/** @brief Hash a dedup identity: a mod texture by its id alone, a pack entry by file and material.
 * @param px The file's pixels (ignored at bpp 32).
 * @param tpx Texture page X, or the mod texture id at bpp 32.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth, 32 for a mod texture.
 * @return The hash. */
static uint32_t hdf_key_hash(const unsigned char *px, int tpx, int tpy, int clx, int cly, int bpp)
{
    uint64_t h = 1469598103934665603ull;
    const uint64_t w[6] = { bpp == 32 ? 0u : (uint64_t)(uintptr_t)px, (uint64_t)(uint32_t)tpx,
                            (uint64_t)(uint32_t)tpy, (uint64_t)(uint32_t)clx,
                            (uint64_t)(uint32_t)cly, (uint64_t)(uint32_t)bpp };
    for (int k = 0; k < 6; k++) { h ^= w[k]; h *= 1099511628211ull; }
    return (uint32_t)(h ^ (h >> 32));
}

/** @brief Return whether entry e has the given dedup identity.
 * @param e The entry.
 * @param px The file's pixels (ignored at bpp 32).
 * @param tpx Texture page X, or the mod texture id at bpp 32.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth.
 * @return 1 on a match, else 0. */
static int hdf_key_eq(const hdfold_entry *e, const unsigned char *px, int tpx, int tpy,
                      int clx, int cly, int bpp)
{
    if (e->bpp != bpp || e->tpx != tpx) return 0;
    if (bpp == 32) return 1;
    return e->pixels == px && e->tpy == tpy && e->clx == clx && e->cly == cly;
}

/** @brief Return the 1-based id of the current generation's entry with this identity, or 0.
 * @param px The file's pixels (ignored at bpp 32).
 * @param tpx Texture page X, or the mod texture id at bpp 32.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth.
 * @return The entry id, or 0. */
static int hdf_find(const unsigned char *px, int tpx, int tpy, int clx, int cly, int bpp)
    OP_REQUIRES_CAP(s_hdf_lock)
{
    if (!s_hdf_hash_cap) return 0;
    const uint32_t gen = atomic_load_explicit(&s_hdf_gen, memory_order_relaxed);
    const uint32_t m = (uint32_t)s_hdf_hash_cap - 1u;
    for (uint32_t h = hdf_key_hash(px, tpx, tpy, clx, cly, bpp) & m;; h = (h + 1u) & m) {
        const int32_t v = s_hdf_hash[h];
        if (!v) return 0;
        if (hdf_key_eq(hdf_at(gen, v - 1), px, tpx, tpy, clx, cly, bpp)) return v;
    }
}

/** @brief Insert entry index i into the dedup index, rebuilding it at twice the size when half full.
 * @param i The entry index; its identity fields are set.
 * @return 0, or -1 when the index cannot grow. */
static int hdf_index_add(int i) OP_REQUIRES_CAP(s_hdf_lock)
{
    const uint32_t gen = atomic_load_explicit(&s_hdf_gen, memory_order_relaxed);
    if (2 * (i + 1) > s_hdf_hash_cap) {
        const int cap = s_hdf_hash_cap ? 2 * s_hdf_hash_cap : 1024;
        int32_t *t = (int32_t *)calloc((size_t)cap, sizeof *t);
        if (!t) return -1;
        free(s_hdf_hash);
        s_hdf_hash = t;
        s_hdf_hash_cap = cap;
        for (int k = 0; k < i; k++) hdf_index_add(k);
    }
    const hdfold_entry *e = hdf_at(gen, i);
    const uint32_t m = (uint32_t)s_hdf_hash_cap - 1u;
    uint32_t h = hdf_key_hash(e->pixels, e->tpx, e->tpy, e->clx, e->cly, e->bpp) & m;
    while (s_hdf_hash[h]) h = (h + 1u) & m;
    s_hdf_hash[h] = i + 1;
    return 0;
}

void openpete_native_hdfold_reset(void)
{
    /* The presenting thread's flush reads the pending count, uploads, then
     * subtracts what it uploaded; clearing the queue between those steps
     * without the lock drives the count negative. */
    hdf_lock();
    atomic_store_explicit(&s_hdf_n, 0, memory_order_release);
    atomic_fetch_add_explicit(&s_hdf_gen, 1u, memory_order_release);
    s_hdf_pending_n = 0;
    s_hdf_place_n = 0;
    s_hdf_grow_stale = 1;                 /* a growth in progress re-reads the placements */
    s_hdf_shelf_x = s_hdf_shelf_y = s_hdf_shelf_h = 0;
    if (s_hdf_hash) memset(s_hdf_hash, 0, (size_t)s_hdf_hash_cap * sizeof *s_hdf_hash);
    hdf_unlock();
}

/** @brief Shelf-pack one image into the fold atlas and queue its upload.
 *
 * A 1-texel gutter separates images: entry sampling clamps half a texel
 * inside its own rect, so a spacer row and column keep the manual-bilinear
 * taps off a neighbour. An image that does not fit the live atlas height
 * requests the next height (twice the live one, up to s_hdf_max_h) and
 * fails until the grown atlas goes live. The caller holds the fold lock.
 * @param px The RGBA8 pixels; read at the next flush and again by a
 *        growth, so they must live while the placement does.
 * @param w The width.
 * @param h The height.
 * @param kill A placement index this one replaces (marked dead), or -1.
 * @param ax Receives the atlas X.
 * @param ay Receives the atlas Y.
 * @param place Receives the placement index.
 * @return 0, or -1 when the image does not fit or a queue cannot grow. */
static int hdfold_pack(const unsigned char *px, int w, int h, int kill,
                       int *ax, int *ay, int *place) OP_REQUIRES_CAP(s_hdf_lock)
{
    if (w > HDFOLD_ATLAS_W) return -1;
    int x = s_hdf_shelf_x, y = s_hdf_shelf_y, sh = s_hdf_shelf_h;
    if (x + w > HDFOLD_ATLAS_W) { y += sh; x = sh = 0; }
    const int fits = !s_hdf_want_h && y + h <= s_hdf_atlas_h;
    if (!fits) {
        if (!s_hdf_want_h && s_hdf_atlas_h < s_hdf_max_h) {
            int nh = s_hdf_atlas_h * 2;
            while (nh < y + h && nh < s_hdf_max_h) nh *= 2;
            s_hdf_want_h = nh < s_hdf_max_h ? nh : s_hdf_max_h;
        }
        return -1;
    }
    if (hdf_reserve((void **)&s_hdf_place, &s_hdf_place_cap, s_hdf_place_n + 1,
                    sizeof *s_hdf_place) != 0 ||
        hdf_reserve((void **)&s_hdf_pending, &s_hdf_pending_cap, s_hdf_pending_n + 1,
                    sizeof *s_hdf_pending) != 0)
        return -1;
    if (kill >= 0 && kill < s_hdf_place_n) s_hdf_place[kill].pixels = NULL;
    *ax = x; *ay = y;
    s_hdf_shelf_x = x + w + 1;
    s_hdf_shelf_y = y;
    s_hdf_shelf_h = h + 1 > sh ? h + 1 : sh;
    const rhi_tex_rect_src r = { px, x, y, w, h };
    *place = s_hdf_place_n;
    s_hdf_place[s_hdf_place_n++] = r;
    s_hdf_pending[s_hdf_pending_n++] = r;
    return 0;
}

/* A mod-texture fold entry's payload w (p[15]): the entry samples a
 * registered image with the texel alpha rule of terrain_shade.glsl's
 * mod-texture branch, or draws nothing while its id has no registration. */
#define HDFOLD_MODTEX        1.0f
#define HDFOLD_MODTEX_ABSENT 2.0f

/** @brief Fill a mod-texture fold entry from the id's current registration.
 *
 * The page rect is the 64-unit extent every mod-textured terrain face's
 * UVs span (terrain.c TN_MODTEX_HQ); the atlas rect holds the image,
 * packed on this call, filtered linearly like the model path's mod
 * textures; the fog affine fades the texel to the modulation-neutral
 * 128/255 at the ramp's end. An id with no registration takes the absent
 * mark and no atlas space. The caller holds the fold lock.
 * @param e The entry; its tpx holds the id.
 * @return 0, or -1 when the atlas cannot take the image yet. */
static int hdfold_modtex_fill(hdfold_entry *e) OP_REQUIRES_CAP(s_hdf_lock)
{
    int w = 0, h = 0, ax = 0, ay = 0, place = -1;
    const unsigned char *px = openpete_mods_texture_get((uint16_t)e->tpx, &w, &h);
    if (px && hdfold_pack(px, w, h, e->place, &ax, &ay, &place) != 0) return -1;
    if (!px && e->place >= 0 && e->place < s_hdf_place_n)
        s_hdf_place[e->place].pixels = NULL;  /* unregistered: its old pixels leave the atlas */
    float p[16];
    memset(p, 0, sizeof p);
    p[2] = 64.0f; p[3] = 64.0f;
    p[4] = (float)ax; p[5] = (float)ay;
    p[6] = (float)(px ? w : 1); p[7] = (float)(px ? h : 1);
    p[11] = 1.0f;                             /* linear */
    p[12] = p[13] = p[14] = 0.5f;
    p[15] = px ? HDFOLD_MODTEX : HDFOLD_MODTEX_ABSENT;
    e->pixels = px;
    e->place = place;
    hdf_pay_store(e, p);
    return 0;
}

/* openpete_mods_texture_generation as of the last mod-entry refresh. */
static OP_ROLE_ATOMIC(unsigned) s_hdf_modgen;

void openpete_native_hdfold_modtex_refresh(void)
{
    const unsigned gen = openpete_mods_texture_generation();
    if (gen == atomic_load_explicit(&s_hdf_modgen, memory_order_relaxed)) return;
    atomic_store_explicit(&s_hdf_modgen, gen, memory_order_relaxed);
    const uint32_t fg = atomic_load_explicit(&s_hdf_gen, memory_order_relaxed);
    const int n = atomic_load_explicit(&s_hdf_n, memory_order_relaxed);
    int moved = 0;
    hdf_lock();
    for (int i = 0; i < n; i++) {
        hdfold_entry *e = hdf_at(fg, i);
        if (e->bpp != 32) continue;
        if (openpete_mods_texture_get((uint16_t)e->tpx, NULL, NULL) == e->pixels) continue;
        if (hdfold_modtex_fill(e) != 0) {   /* atlas full or growing: retry next walk */
            atomic_store_explicit(&s_hdf_modgen, gen - 1u, memory_order_relaxed);
            break;
        }
        moved = 1;
    }
    hdf_unlock();
    if (moved) SDL_AddAtomicInt(&s_hdf_epoch, 1);
}

/** @brief Open the next entry of the current generation with a dedup identity.
 * @param px The file's pixels, or NULL for a mod texture.
 * @param tpx Texture page X, or the mod texture id at bpp 32.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth.
 * @return The entry, or NULL when the table is full. */
static hdfold_entry *hdf_open(const unsigned char *px, int tpx, int tpy, int clx, int cly, int bpp)
{
    const int n = atomic_load_explicit(&s_hdf_n, memory_order_relaxed);
    hdfold_entry *e = n < OPENPETE_HDFOLD_MAX ? hdf_slot(n) : NULL;
    if (!e) {
        atomic_fetch_add_explicit(&s_hdf_fail_table, 1u, memory_order_relaxed);
        return NULL;
    }
    e->pixels = px;
    e->tpx = tpx; e->tpy = tpy; e->clx = clx; e->cly = cly; e->bpp = bpp;
    e->place = -1;
    return e;
}

/** @brief Publish the entry hdf_open returned and index it.
 * @return Its 1-based id, or -1 when the dedup index cannot grow. */
static int hdf_commit(void) OP_REQUIRES_CAP(s_hdf_lock)
{
    const int n = atomic_load_explicit(&s_hdf_n, memory_order_relaxed);
    if (hdf_index_add(n) != 0) return -1;
    atomic_store_explicit(&s_hdf_n, n + 1, memory_order_release);
    if (n + 1 > s_hdf_peak) s_hdf_peak = n + 1;
    SDL_AddAtomicInt(&s_hdf_epoch, 1);
    return n + 1;
}

/** @brief Prints the fold census at exit (OPENPETE_MODTEX_CENSUS). */
static void hdfold_census_print(void)
{
    hdf_lock();
    const int peak = s_hdf_peak, h = s_hdf_atlas_h, grows = s_hdf_grows;
    hdf_unlock();
    fprintf(stderr, "[modtex] fold: entries_peak=%d atlas_h=%d grows=%d table_full=%llu atlas_full=%llu\n",
            peak, h, grows, atomic_load(&s_hdf_fail_table), atomic_load(&s_hdf_fail_atlas));
}

/** @brief Arm the fold census once when OPENPETE_MODTEX_CENSUS is set; the caller holds the fold lock. */
static void hdfold_census_arm(void) OP_REQUIRES_CAP(s_hdf_lock)
{
    if (s_hdf_census >= 0) return;
    s_hdf_census = op_envrow_get("OPENPETE_MODTEX_CENSUS") ? 1 : 0;
    if (s_hdf_census) atexit(hdfold_census_print);
}

/** @brief Intern the fold entry of a mod-textured face: one entry per texture id.
 * @param id The texture id.
 * @return The 1-based entry id, or -1 when the table is full or the atlas
 *         cannot take the image yet. */
static int hdfold_intern_modtex(int id) OP_REQUIRES_CAP(s_hdf_lock)
{
    const int f = hdf_find(NULL, id, 0, 0, 0, 32);
    if (f) return f;
    hdfold_entry *e = hdf_open(NULL, id, 0, 0, 0, 32);
    if (!e) return -1;
    if (hdfold_modtex_fill(e) != 0) {
        atomic_fetch_add_explicit(&s_hdf_fail_atlas, 1u, memory_order_relaxed);
        return -1;
    }
    return hdf_commit();
}

/** @brief Look up the replacement a face's texel box is served, by the box rule every fold path shares.
 *
 * The query box spans the minimum and maximum of the three corner
 * coordinates, each truncated to a whole texel, with no dropped axis.
 * @param tpx Texture page X.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth.
 * @param us The face's three U coordinates.
 * @param vs The face's three V coordinates.
 * @param id Receives the resolved identity.
 * @param repl Receives the served replacement.
 * @param u0 Receives the minimum U.
 * @param v0 Receives the minimum V.
 * @return 1 when a file is served, else 0. */
static int hdfold_lookup(int tpx, int tpy, int clx, int cly, int bpp, const float us[3],
                         const float vs[3], texture_pack_id *id, texture_pack_repl *repl,
                         float *u0, float *v0)
{
    float lo_u = us[0], hi_u = us[0], lo_v = vs[0], hi_v = vs[0];
    for (int k = 1; k < 3; k++) {
        if (us[k] < lo_u) lo_u = us[k];
        if (us[k] > hi_u) hi_u = us[k];
        if (vs[k] < lo_v) lo_v = vs[k];
        if (vs[k] > hi_v) hi_v = vs[k];
    }
    *u0 = lo_u; *v0 = lo_v;
    const texture_pack_query q = { tpx, tpy, clx, cly, bpp, (int)lo_u, (int)lo_v, (int)hi_u, (int)hi_v, 0 };
    return texture_pack_lookup(&q, id, repl) == TEXTURE_PACK_SERVED;
}

const void *openpete_native_hdfold_file(int tpx, int tpy, int clx, int cly, int bpp,
                                        const float us[3], const float vs[3])
{
    texture_pack_id id;
    texture_pack_repl repl;
    float u0, v0;
    return hdfold_lookup(tpx, tpy, clx, cly, bpp, us, vs, &id, &repl, &u0, &v0) ? repl.pixels : NULL;
}

/** @brief Intern the fold entry of a texture-pack face; the caller holds the fold lock.
 *
 * openpete_native_hdfold_intern's body for a page texture: resolves the
 * face's replacement and returns the entry of its (file, material) pair,
 * creating, packing and publishing it on first use.
 * @param tpx Texture page X.
 * @param tpy Texture page Y.
 * @param clx CLUT X.
 * @param cly CLUT Y.
 * @param bpp Texel depth.
 * @param us The face's three U coordinates.
 * @param vs The face's three V coordinates.
 * @return The 1-based entry id, 0 when no replacement applies, or -1 when
 *         the table is full or the atlas cannot take the image yet. */
static int hdfold_intern_pack(int tpx, int tpy, int clx, int cly, int bpp,
                              const float us[3], const float vs[3]) OP_REQUIRES_CAP(s_hdf_lock)
{
    texture_pack_id id;
    texture_pack_repl repl;
    float u0, v0;
    if (!hdfold_lookup(tpx, tpy, clx, cly, bpp, us, vs, &id, &repl, &u0, &v0)) return 0;   /* the draw misses too */
    const int f = hdf_find(repl.pixels, tpx, tpy, clx, cly, bpp);   /* per (file, material) */
    if (f) return f;

    OP_PROF_ACCUM_SCOPE("tex.hdfold_new");   /* first use of this replacement */
    hdfold_entry *e = hdf_open(repl.pixels, tpx, tpy, clx, cly, bpp);
    if (!e) return -1;
    int ax = 0, ay = 0;
    if (hdfold_pack(repl.pixels, repl.w, repl.h, -1, &ax, &ay, &e->place) != 0) {
        atomic_fetch_add_explicit(&s_hdf_fail_atlas, 1u, memory_order_relaxed);
        return -1;
    }

    /* The file's texel box anchored in page coords (the sub-run rect rule -
     * invariant across tris resolving the same identity+file). */
    float pu0 = u0 - (float)(id.box_x - repl.box_x);
    float pv0 = v0 - (float)(id.box_y - repl.box_y);

    /* Continuous-model fog affine at the deepest authored row, retargeted
     * per texture (fit) or by the global shift - tp_pack_fog's exact rule. */
    tp_fog_xform fN;
    nr_tp_fog_affine(clx, cly, TP_FOG_DELTA_MAX, bpp, &fN);
    float fp[3], fq[3];
    int fit = texture_pack_grade_fit(&id, &repl, tpx, tpy, clx, cly, bpp,
                                     (int)pu0, (int)pv0, fp, fq);
    float fs[3], fo[3];
    int shift = fit ? 0 : texture_pack_fog_shift_get(fs, fo);

    float p[16];
    p[0] = pu0;  p[1] = pv0;
    p[2] = (float)repl.box_w; p[3] = (float)repl.box_h;
    p[4] = (float)ax; p[5] = (float)ay;
    p[6] = (float)repl.w; p[7] = (float)repl.h;
    for (int c = 0; c < 3; c++) {
        p[8 + c]  = fN.a[c];
        p[12 + c] = fit   ? fp[c] * fN.b[c] + (1.0f - fN.a[c]) * fq[c]
                  : shift ? fs[c] * fN.b[c] + (1.0f - fN.a[c]) * (fo[c] / 255.0f)
                  :         fN.b[c];
    }
    /* Filter class (the per-file rule hd_make_texture applies): an exact
     * integer multiple of its texel box samples NEAREST (bit-identical to
     * the stock fetch); everything else is LINEAR - the atlas sampler is
     * NEAREST, so linear entries bilinear-filter manually in the shader. */
    {
        int exact = repl.box_w > 0 && repl.box_h > 0 &&
                    repl.w % repl.box_w == 0 && repl.h % repl.box_h == 0 &&
                    repl.w / repl.box_w > 0 && repl.h / repl.box_h > 0;
        p[11] = exact ? 0.0f : 1.0f;
    }
    p[15] = 0.0f;
    hdf_pay_store(e, p);
    return hdf_commit();
}

int openpete_native_hdfold_intern(int tpx, int tpy, int clx, int cly, int bpp,
                                  const float us[3], const float vs[3])
{
    if (!openpete_native_hdfold_on()) return 0;
    hdf_lock();
    hdfold_census_arm();
    const int r = bpp == 32 ? hdfold_intern_modtex(tpx)
                            : hdfold_intern_pack(tpx, tpy, clx, cly, bpp, us, vs);
    hdf_unlock();
    return r;
}

int openpete_native_hdfold_count(uint32_t *gen, float lad[2])
{
    if (lad) {
        float ts, tb;
        if (texture_pack_fog_ladder_get(&ts, &tb)) { lad[0] = ts; lad[1] = tb; }
        else { lad[0] = 0.0f; lad[1] = 0.0f; }
    }
    /* The count first: a reset between the two loads pairs the new
     * generation with a count of the old one, which openpete_native_hdfold_read
     * clamps to what the generation holds. */
    const int n = atomic_load_explicit(&s_hdf_n, memory_order_acquire);
    if (gen) *gen = atomic_load_explicit(&s_hdf_gen, memory_order_acquire);
    return n;
}

int openpete_native_hdfold_read(uint32_t gen, int n, float (*dst)[16])
{
    const uint32_t cur = atomic_load_explicit(&s_hdf_gen, memory_order_acquire);
    if (gen != cur && gen + 1u != cur) return 0;   /* its directory was reused */
    if (gen == cur) {
        const int live = atomic_load_explicit(&s_hdf_n, memory_order_acquire);
        if (n > live) n = live;
    }
    int i = 0;
    for (; i < n; i++) {
        hdfold_entry *c = atomic_load_explicit(&s_hdf_dir[gen & 1u][i / HDFOLD_CHUNK],
                                               memory_order_acquire);
        if (!c) break;
        hdf_pay_load(&c[i % HDFOLD_CHUNK], dst[i]);
    }
    return i;
}

struct rhi_texture *openpete_native_hdfold_atlas(void)
{
    hdf_lock();
    rhi_texture *a = s_hdf_atlas;
    hdf_unlock();
    return a;
}

int openpete_native_hdfold_pending(void)
{
    hdf_lock();
    const int n = s_hdf_pending_n + (s_hdf_grow ? s_hdf_grow_n - s_hdf_grow_i : 0);
    hdf_unlock();
    return n;
}

uint32_t openpete_native_hdfold_epoch(void)
{
    return (uint32_t)SDL_GetAtomicInt(&s_hdf_epoch);
}

/** @brief Latch the atlas height bound from the device: its 2D image limit, at most HDFOLD_ATLAS_H_CAP; the caller holds the fold lock.
 * @param dev The device. */
static void hdfold_max_latch(rhi_device *dev) OP_REQUIRES_CAP(s_hdf_lock)
{
    if (s_hdf_max_latched || !dev) return;
    s_hdf_max_latched = 1;
    const uint32_t m = rhi_max_image_dimension(dev);
    s_hdf_max_h = m >= (uint32_t)HDFOLD_ATLAS_H_CAP ? HDFOLD_ATLAS_H_CAP
                : m >= (uint32_t)HDFOLD_ATLAS_H0    ? (int)m : HDFOLD_ATLAS_H0;
}

/* Safe before any replacement exists: the content is unread until an entry folds in. */
void openpete_native_hdfold_prime(rhi_device *dev)
{
    if (!dev) return;
    hdf_lock();
    if (!s_hdf_atlas) {
        hdfold_max_latch(dev);
        s_hdf_atlas = rhi_create_rgba8(dev, HDFOLD_ATLAS_W, (uint32_t)s_hdf_atlas_h);
        if (s_hdf_atlas) {
            /* One 1x1 write: the upload path is what makes the image
             * resident and transitions it, and doing that here is the
             * whole point of priming. */
            static const unsigned char px[4] = { 0, 0, 0, 0 };
            rhi_tex_rect_src seed = { px, 0, 0, 1, 1 };
            rhi_update_rgba8_rects(dev, s_hdf_atlas, &seed, 1);
            OPL_INFO_F("native", "hdfold atlas primed (%dx%d)", HDFOLD_ATLAS_W, s_hdf_atlas_h);
        }
    }
    hdf_unlock();
}

/** @brief Advance a requested atlas growth by one flush; the caller holds the fold lock.
 *
 * The first step creates the taller atlas and copies the placements into
 * its queue (again after a reset changed them); each step uploads up to
 * HDFOLD_UPLOAD_PER_FRAME of them. When the queue is done the taller atlas
 * replaces the live one (destroyed once its frames retire), already holding
 * every queued placement, and the epoch steps. A creation failure drops the
 * request, so packs past the live height keep failing.
 * @param dev Device that owns the atlas. */
static void hdfold_grow_step(rhi_device *dev) OP_REQUIRES_CAP(s_hdf_lock)
{
    if (!s_hdf_grow) {
        s_hdf_grow = rhi_create_rgba8(dev, HDFOLD_ATLAS_W, (uint32_t)s_hdf_want_h);
        if (!s_hdf_grow) {
            OPL_WARN_F("native", "hdfold atlas growth to %dx%d failed", HDFOLD_ATLAS_W, s_hdf_want_h);
            s_hdf_max_h = s_hdf_atlas_h;
            s_hdf_want_h = 0;
            return;
        }
        s_hdf_grow_stale = 1;
    }
    if (s_hdf_grow_stale) {
        s_hdf_grow_stale = 0;
        s_hdf_grow_n = s_hdf_grow_i = 0;
        if (hdf_reserve((void **)&s_hdf_grow_q, &s_hdf_grow_cap, s_hdf_place_n,
                        sizeof *s_hdf_grow_q) != 0) {
            s_hdf_grow_stale = 1;             /* retry next flush */
            return;
        }
        for (int i = 0; i < s_hdf_place_n; i++)
            if (s_hdf_place[i].pixels) s_hdf_grow_q[s_hdf_grow_n++] = s_hdf_place[i];
    }
    const int left = s_hdf_grow_n - s_hdf_grow_i;
    const int n = left > HDFOLD_UPLOAD_PER_FRAME ? HDFOLD_UPLOAD_PER_FRAME : left;
    if (n > 0) {
        OP_PROF_ACCUM_SCOPE("tex.atlas_grow_upload");
        rhi_update_rgba8_rects(dev, s_hdf_grow, s_hdf_grow_q + s_hdf_grow_i, n);
        s_hdf_grow_i += n;
    }
    if (s_hdf_grow_i < s_hdf_grow_n) return;
    if (s_hdf_atlas) rhi_destroy_texture_deferred(dev, s_hdf_atlas);
    s_hdf_atlas = s_hdf_grow;
    s_hdf_grow = NULL;
    s_hdf_atlas_h = s_hdf_want_h;
    s_hdf_want_h = 0;
    s_hdf_pending_n = 0;                      /* every placement is in the new atlas */
    s_hdf_grows++;
    OPL_INFO_F("native", "hdfold atlas grown to %dx%d (%d placements)",
               HDFOLD_ATLAS_W, s_hdf_atlas_h, s_hdf_grow_n);
    SDL_AddAtomicInt(&s_hdf_epoch, 1);        /* claimed sectors retry */
}

void openpete_native_hdfold_shutdown(rhi_device *dev)
{
    hdf_lock();
    rhi_destroy_texture(dev, s_hdf_atlas);
    s_hdf_atlas = NULL;
    if (s_hdf_grow) rhi_destroy_texture(dev, s_hdf_grow);
    s_hdf_grow = NULL;
    s_hdf_want_h = 0;
    hdf_unlock();
}

static void hdfold_flush_locked(rhi_device *dev) OP_REQUIRES_CAP(s_hdf_lock);
void openpete_native_hdfold_flush(rhi_device *dev)
{
    if (!dev) return;
    hdf_lock();
    hdfold_flush_locked(dev);
    hdf_unlock();
}
/** @brief Advance an atlas growth and upload up to HDFOLD_UPLOAD_PER_FRAME pending rects into the fold atlas; the caller holds the fold lock.
 *
 * Creates the atlas on first use. Returns at once with nothing pending and
 * no growth requested, so the epoch moves only when a flush drains a
 * non-empty queue or a growth goes live, which makes fold-claimed sectors
 * retry.
 * @param dev Device that owns the atlas. */
static void hdfold_flush_locked(rhi_device *dev) OP_REQUIRES_CAP(s_hdf_lock)
{
    hdfold_max_latch(dev);
    if (s_hdf_want_h > s_hdf_atlas_h) hdfold_grow_step(dev);
    if (!s_hdf_pending_n) return;
    if (!s_hdf_atlas) {
        /* NEAREST sampler (the default): exact-multiple files fetch stock-
         * identical texels; linear-class entries filter in-shader. */
        { OP_PROF_ACCUM_SCOPE("tex.atlas_create");
          s_hdf_atlas = rhi_create_rgba8(dev, HDFOLD_ATLAS_W, (uint32_t)s_hdf_atlas_h); }
        if (!s_hdf_atlas) { s_hdf_pending_n = 0; return; }
    }
    /* One staging-slot batch per frame (96-rect upload cap); the rest waits
     * for the next flush. The screenshot compose retries its frame until
     * this queue drains, so captures never sample a half-filled atlas.
     *
     * The cap is a staging-slot bound, not a pacing lever: sweeping it 96 -> 4
     * moves the pack's first-render stall by a few ms and no more, because
     * that stall is not the rect copies. */
    const int cap = HDFOLD_UPLOAD_PER_FRAME;
    int n = s_hdf_pending_n > cap ? cap : s_hdf_pending_n;
    { OP_PROF_ACCUM_SCOPE("tex.atlas_upload");
      rhi_update_rgba8_rects(dev, s_hdf_atlas, s_hdf_pending, n); }
    s_hdf_pending_n -= n;
    if (s_hdf_pending_n > 0)
        memmove(s_hdf_pending, s_hdf_pending + n,
                (size_t)s_hdf_pending_n * sizeof(s_hdf_pending[0]));
    else
        SDL_AddAtomicInt(&s_hdf_epoch, 1);   /* drained: fold-claimed sectors retry */
}
