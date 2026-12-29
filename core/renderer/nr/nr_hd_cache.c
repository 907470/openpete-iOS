/* core/renderer/nr/nr_hd_cache.c - the GPU textures of the images that
 * replace VRAM textures (nr_hd_cache.h). */

#include "nr_hd_cache.h"
#include "openpete_env_rows.h"
#include "openpete_fb_snapshot.h"
#include "openpete_log.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- HD replacement GPU-texture cache ------------------------------------
 * identity hashkey -> uploaded rhi texture, open addressing with a 16-slot
 * linear probe. Pack files and mod textures key on their pixel pointer,
 * which their owners keep for the session, so those entries stay resident.
 * Framebuffer-snapshot entries key on the snapshot store's per-image key
 * and are evicted once the store no longer holds that image
 * (hd_evict_fb_snapshots); an evicted slot becomes a tombstone so probe
 * chains through it stay intact, and its texture is retired on the frame
 * fence schedule (rhi_destroy_texture_deferred). A full neighbourhood keeps
 * the incumbents and the newcomer draws stock. */
#define HD_CACHE_SLOTS 8192   /* pack sizes reach thousands game-wide; probe-16 needs headroom */
#define HD_KEY_TOMB UINT64_MAX   /* evicted slot: probing continues past it */
static struct { uint64_t key; rhi_texture *tex; } s_hd_cache[HD_CACHE_SLOTS];
/* Cache slots holding framebuffer-snapshot textures. The store holds at
 * most 8 images at once, so live entries stay far below the bound; an
 * insert past it is dropped and that run draws stock. */
#define HD_FB_MAX 32
static int s_hd_fb_slot[HD_FB_MAX];
static int s_hd_fb_n;

/* GPU uploads cannot record inside the offscreen render pass, so a first
 * sighting at draw time only QUEUES the image; nr_hd_flush_pending() uploads at
 * the next frame start (one SD frame on first appearance). */
/* box_w/box_h: the texel box this image replaces. An image that is an exact
 * integer multiple of it samples NEAREST - block edges then coincide with
 * texel edges, so a dump fed straight back in renders bit-identically.
 * Anything else (arbitrary-resolution HD art) keeps LINEAR smoothing. */
/* own: a copy the queue owns and frees (framebuffer snapshots, whose
 * source image the guest thread may free before the upload; the copy is
 * the packed mip chain, uploaded through rhi_create_rgba8_mipped); NULL for
 * pack and mod pixels, which their owners keep for the session. */
static struct {
    uint64_t key; const unsigned char *px; unsigned char *own;
    int w, h, box_w, box_h;
} s_hd_pending[512];
static int s_hd_pending_n = 0;

rhi_texture *nr_hd_cache_lookup(uint64_t key)
{
    uint64_t base = key * 0x9E3779B97F4A7C15ull >> 32;
    for (int p = 0; p < 16; p++) {             /* linear probe */
        int idx = (int)((base + (uint64_t)p) & (HD_CACHE_SLOTS - 1));
        if (s_hd_cache[idx].key == key) return s_hd_cache[idx].tex;
        if (s_hd_cache[idx].key == 0) return NULL;
    }
    return NULL;
}

/** @brief Return whether a key's image was refused for its size (hd_refuse_oversize): cached with no texture. */
static int hd_cache_refused(uint64_t key)
{
    const uint64_t base = key * 0x9E3779B97F4A7C15ull >> 32;
    for (int p = 0; p < 16; p++) {
        const int idx = (int)((base + (uint64_t)p) & (HD_CACHE_SLOTS - 1));
        if (s_hd_cache[idx].key == key) return s_hd_cache[idx].tex == NULL;
        if (s_hd_cache[idx].key == 0) return 0;
    }
    return 0;
}

int nr_hd_pending_has(uint64_t key)
{
    for (int i = 0; i < s_hd_pending_n; i++)
        if (s_hd_pending[i].key == key) return 1;
    return 0;
}

void nr_hd_pending_add(uint64_t key, const unsigned char *px, unsigned char *own,
                       int w, int h, int box_w, int box_h)
{
    if (s_hd_pending_n >= 512 || nr_hd_pending_has(key) || hd_cache_refused(key)) { free(own); return; }
    s_hd_pending[s_hd_pending_n++] =
        (__typeof__(s_hd_pending[0])){ key, own ? own : px, own, w, h, box_w, box_h };
}

int nr_hd_pending_count(void)
{
    return s_hd_pending_n;
}

/** @brief Return the slot a key would take in the HD cache.
 *
 * @param key Identity key.
 * @return The first empty or tombstone slot of the key's probe window, or
 *         -1 when the key is already cached or the window is full. */
static int hd_cache_insert_slot(uint64_t key)
{
    const uint64_t base = key * 0x9E3779B97F4A7C15ull >> 32;
    int free_slot = -1;
    for (int p = 0; p < 16; p++) {
        const int c = (int)((base + (uint64_t)p) & (HD_CACHE_SLOTS - 1));
        if (s_hd_cache[c].key == key) return -1;
        if (s_hd_cache[c].key == HD_KEY_TOMB) { if (free_slot < 0) free_slot = c; continue; }
        if (s_hd_cache[c].key == 0) return free_slot >= 0 ? free_slot : c;
    }
    return free_slot;
}

/** @brief Retire the cached textures of framebuffer-snapshot images the store no longer holds, and drop their queued uploads.
 *
 * Runs on the presenting thread at flush time; the texture of an evicted
 * entry is destroyed once the frames that may still sample it retire.
 * @param dev Device that owns the textures. */
static void hd_evict_fb_snapshots(rhi_device *dev)
{
    for (int i = 0; i < s_hd_fb_n; ) {
        const int c = s_hd_fb_slot[i];
        if (openpete_fb_snapshot_key_live(s_hd_cache[c].key)) { i++; continue; }
        rhi_texture *t = s_hd_cache[c].tex;
        rhi_destroy_texture_deferred(dev, t);
        s_hd_cache[c].tex = NULL;
        s_hd_cache[c].key = HD_KEY_TOMB;
        s_hd_fb_slot[i] = s_hd_fb_slot[--s_hd_fb_n];
    }
    int n = 0;
    for (int i = 0; i < s_hd_pending_n; i++) {
        if (s_hd_pending[i].own && !openpete_fb_snapshot_key_live(s_hd_pending[i].key)) {
            free(s_hd_pending[i].own);
            continue;
        }
        s_hd_pending[n++] = s_hd_pending[i];
    }
    s_hd_pending_n = n;
}

/* HD replacement textures created per frame. Each entry is its own image:
 * vkCreateImage plus a device allocation and a view, which is driver-side
 * work that shows up in neither a GPU zone nor the create call's own return.
 * A pack-covered level entered with the pack resident queues its whole
 * visible set at once - ~310 images, ~85 ms in one frame, past the pacer's
 * slip clamp and so a real loss of wall-clock from the game clock. Creating
 * a bounded number per frame spreads that over a handful of frames; entries
 * still pending resolve to stock for that frame, which is the same outcome
 * the cache-full path already produces.
 *
 * 12 is measured, not guessed: the burst's worst frame falls 85.8 -> 10.4 ms
 * at this cap (24 -> 15.1, 8 -> 9.1, 4 -> 7.4), and every value tested clears
 * the slip clamp. Returns flatten below 12 because ~7 ms of the burst is a
 * fixed cost no cap divides, while a lower cap only lengthens the run of
 * frames drawing stock. */
#define HD_CREATE_PER_FRAME 12

/** @brief Refuse a queued pack or mod image over the GPU's largest texture: name it once and keep its key in the cache without a texture, so its draws stay stock and it is not queued again.
 * @param dev Device whose limit holds.
 * @param i Index into s_hd_pending.
 * @param slot The free cache slot of its key.
 * @return 1 when refused, else 0. */
static int hd_refuse_oversize(rhi_device *dev, int i, int slot)
{
    const uint32_t max = rhi_max_image_dimension(dev);
    const int w = s_hd_pending[i].w, h = s_hd_pending[i].h;
    if (s_hd_pending[i].own || ((uint32_t)w <= max && (uint32_t)h <= max)) return 0;
    fprintf(stderr, "[texpack] replacement image of %dx%d is over this GPU's limit of %u - the game's own "
            "texture is drawn\n", w, h, max);
    s_hd_cache[slot].key = s_hd_pending[i].key;
    s_hd_cache[slot].tex = NULL;
    return 1;
}

/** @brief Create, upload and choose the sampler of the GPU texture for one queued upload, freeing the entry's owned copy.
 *
 * A framebuffer snapshot (an owned copy) arrives as its packed mip chain
 * (fbsnap_chain_copy) and gets an rhi_create_rgba8_mipped texture, so a
 * window drawn minified (a pause shrink) reads the level matching its
 * footprint; its trilinear sampler equals the linear one at or above 1:1.
 * Pack and mod pixels get a single-level texture.
 * @param dev Device that owns the texture.
 * @param i Index into s_hd_pending.
 * @param slot The free cache slot of its key.
 * @return The texture, or NULL when creation failed or the image is over the
 *         GPU's size limit (hd_refuse_oversize). */
static rhi_texture *hd_make_texture(rhi_device *dev, int i, int slot)
{
    if (hd_refuse_oversize(dev, i, slot)) return NULL;
    unsigned char *own = s_hd_pending[i].own;
    const bool snapshot = own != NULL;
    const int bw = s_hd_pending[i].box_w, bh = s_hd_pending[i].box_h;
    const int w  = s_hd_pending[i].w,     h  = s_hd_pending[i].h;
    rhi_texture *t = snapshot ? rhi_create_rgba8_mipped(dev, (uint32_t)w, (uint32_t)h)
                              : rhi_create_rgba8(dev, (uint32_t)w, (uint32_t)h);
    if (t) rhi_update_rgba8(dev, t, s_hd_pending[i].px);
    free(own);                                  /* staged: the upload copied it */
    if (!t || snapshot) return t;
    /* Filter choice. An image that is an exact integer multiple of the
     * texel box it replaces samples NEAREST: its blocks align with texel
     * boundaries, so every screen pixel resolves to the texel the stock
     * VRAM sampler would have fetched and a dump dropped straight back in
     * renders bit-identically (measured: 0 differing pixels at 1x and at
     * 7x/12x). Everything else - arbitrary-resolution HD art, mod-
     * registered textures - keeps LINEAR, which is what it has always had.
     * Linear cannot reproduce stock at ANY scale: its error comes from
     * sample points straddling block edges, and that fraction is scale-
     * invariant (7x/12x and 14x/24x measured pixel-for-pixel identical). */
    const int exact = bw > 0 && bh > 0 &&
                      w % bw == 0 && h % bh == 0 && w / bw > 0 && h / bh > 0;
    if (!exact) rhi_texture_set_filter_linear(dev, t);
    return t;
}

void nr_hd_flush_pending(rhi_device *dev)
{
    static int cap = -1;
    if (cap < 0) {
        cap = HD_CREATE_PER_FRAME;
        const char *e = op_envrow_get("OPENPETE_HD_CREATE_CAP");
        if (e && *e) { int v = atoi(e); if (v > 0) cap = v; }
    }
    hd_evict_fb_snapshots(dev);
    int made = 0;
    int i = 0;
    for (; i < s_hd_pending_n; i++) {
        if (made >= cap) break;
        uint64_t key = s_hd_pending[i].key;
        unsigned char *own = s_hd_pending[i].own;
        int idx = hd_cache_insert_slot(key);
        if (idx >= 0 && own && s_hd_fb_n >= HD_FB_MAX) idx = -1;
        if (idx < 0) {                          /* already uploaded, or no room */
            static int drops = 0;
            if (drops < 8 && nr_hd_cache_lookup(key) == NULL)
                OPL_WARN_F("texpack", "GPU cache insert dropped (key=%016llx, %d)",
                           (unsigned long long)key, ++drops);
            free(own);
            continue;
        }
        rhi_texture *t = hd_make_texture(dev, i, idx);
        if (!t) continue;
        s_hd_cache[idx].key = key;
        s_hd_cache[idx].tex = t;
        if (own) s_hd_fb_slot[s_hd_fb_n++] = idx;
        made++;
    }
    /* Keep whatever the budget did not reach for the next frame. */
    if (i < s_hd_pending_n) {
        s_hd_pending_n -= i;
        memmove(s_hd_pending, s_hd_pending + i,
                (size_t)s_hd_pending_n * sizeof(s_hd_pending[0]));
    } else {
        s_hd_pending_n = 0;
    }
}

void nr_hd_cache_shutdown(rhi_device *dev)
{
    for (int i = 0; i < HD_CACHE_SLOTS; i++) {
        if (s_hd_cache[i].tex) rhi_destroy_texture(dev, s_hd_cache[i].tex);
        s_hd_cache[i].tex = NULL; s_hd_cache[i].key = 0;
    }
    s_hd_fb_n = 0;
    for (int i = 0; i < s_hd_pending_n; i++) free(s_hd_pending[i].own);
    s_hd_pending_n = 0;
}
