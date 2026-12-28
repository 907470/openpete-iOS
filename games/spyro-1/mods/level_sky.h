/* level_sky.h - finding a level's sky in its data file and placing a copy of
 * it at a guest address (mod_level_ops.c).
 *
 * The data segment starts at the file offset the header holds at +8. Its
 * components each start with their own size, that word included: textures,
 * sectors, occlusion, surfaces, collision, then the sky. The sky's payload
 * after the size word is the background colour, the sector count and one
 * payload-relative pointer per sector. Every size comes from the file, so
 * sums are formed in 64 bits and held against the file's length. */
#ifndef SPYRO1_LEVEL_SKY_H
#define SPYRO1_LEVEL_SKY_H

#include <stdint.h>
#include <stdio.h>

#define LEVEL_SKY_COMPONENT 5u   /* components before the sky */
#define LEVEL_SKY_HEAD      8u   /* payload bytes before the sector pointers */

/** @brief Read the size word of the component at a file offset.
 * @param f The level data file.
 * @param at The offset.
 * @param end The file's length.
 * @param size Receives the size.
 * @return 1 with the stream after the word when the component lies in the file and holds its size word, else 0. */
static inline int level_component_size(FILE* f, uint64_t at, uint64_t end, uint32_t* size)
{
    return at + 4u <= end && fseek(f, (long)at, SEEK_SET) == 0 && fread(size, 4, 1, f) == 1 &&
           *size >= 4u && at + *size <= end;
}

/** @brief Find the sky of a level data file and leave the stream at its payload.
 * @param f The file, open for reading in binary mode.
 * @return The payload's length, at least LEVEL_SKY_HEAD, or 0 when the file does not hold the components its sizes name. */
static inline uint32_t level_sky_find(FILE* f)
{
    uint32_t at32 = 0, size = 0;
    const long len = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (len < 0 || fseek(f, 8, SEEK_SET) != 0 || fread(&at32, 4, 1, f) != 1) return 0;
    uint64_t at = at32;
    for (uint32_t c = 0; c < LEVEL_SKY_COMPONENT; c++) {
        if (!level_component_size(f, at, (uint64_t)len, &size)) return 0;
        at += size;
    }
    if (!level_component_size(f, at, (uint64_t)len, &size)) return 0;
    return size >= 4u + LEVEL_SKY_HEAD ? size - 4u : 0u;
}

/** @brief Turn a payload's sector pointers from payload-relative into guest addresses.
 * @param w The payload.
 * @param bytes Its length, at least LEVEL_SKY_HEAD.
 * @param gaddr The payload's guest address.
 * @return 1, or 0 with nothing changed when the sector count names more pointers than the payload holds. */
static inline int level_sky_relocate(uint32_t* w, uint32_t bytes, uint32_t gaddr)
{
    const uint32_t count = w[1];
    if (count > (bytes - LEVEL_SKY_HEAD) / 4u) return 0;
    for (uint32_t i = 0; i < count; i++) w[2 + i] += gaddr;
    return 1;
}

#endif /* SPYRO1_LEVEL_SKY_H */
