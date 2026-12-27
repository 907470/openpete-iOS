/* core/renderer/nr/nr_hd_cache.h - the GPU textures of the images that
 * replace VRAM textures: pack files, mod textures, framebuffer snapshots.
 *
 * A draw looks its image up and queues it when it is absent; a flush outside
 * any render pass uploads the queue. One thread at a time, the one that holds
 * the device. */
#ifndef OPENPETE_NR_HD_CACHE_H
#define OPENPETE_NR_HD_CACHE_H

#include "rhi.h"
#include <stdint.h>

/** @brief Return the uploaded texture cached under an identity key, or NULL.
 *
 * The probe starts at the multiplicative hash of the key and visits at most
 * 16 consecutive slots. It stops at the first empty slot (key 0) and passes
 * tombstones.
 * @param key Identity key; 0 marks an empty slot and is never stored.
 * @return The texture, or NULL when the key is absent or its probe window
 *         is full. */
rhi_texture *nr_hd_cache_lookup(uint64_t key);

/** @brief Return whether a key is queued for upload.
 *
 * @param key Identity key.
 * @return 1 when queued, else 0. */
int nr_hd_pending_has(uint64_t key);

/** @brief Queue an image for upload at the next flush, unless its key is already queued or refused or the queue is full.
 *
 * @param key Identity key.
 * @param px Pixels the owner keeps alive until the upload (pack, mod), or NULL with @p own.
 * @param own Pixels the queue takes ownership of, or NULL; freed when not queued.
 * @param w Width.
 * @param h Height.
 * @param box_w Width of the texel box the image replaces, 0 for none.
 * @param box_h Height of that box. */
void nr_hd_pending_add(uint64_t key, const unsigned char *px, unsigned char *own,
                       int w, int h, int box_w, int box_h);

/** @brief Return how many images are queued for upload.
 *
 * @return The count. */
int nr_hd_pending_count(void);

/** @brief Create and upload queued HD replacement textures, at most the per-present cap, after evicting dead snapshot textures.
 *
 * Call outside any render pass. Entries past the cap stay queued for the
 * next present; an owned copy is freed once staged or dropped.
 * @param dev Device that owns the textures. */
void nr_hd_flush_pending(rhi_device *dev);

/** @brief Destroy every HD replacement texture and every queued upload's owned copy.
 *
 * Runs at renderer shutdown with the device idle, before the device is
 * destroyed.
 * @param dev Device that owns the textures. */
void nr_hd_cache_shutdown(rhi_device *dev);

#endif /* OPENPETE_NR_HD_CACHE_H */
