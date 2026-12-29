#ifndef PSX_RUNTIME_HOST_H
#define PSX_RUNTIME_HOST_H

/**
 * @file psx_runtime_host.h
 * @brief Engine functions and data around the recompiled code that the recompiled code itself never uses.
 *
 * Not part of the first-boot module source kit: a change here recompiles no
 * game.
 */
#include "psx_runtime_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Install the per-game arm psx_override_dispatch runs after the engine's own hooks.
 *
 * openpete_game_runtime_register installs the registered descriptor's
 * override_dispatch; NULL runs no game arm.
 * @param fn Returns nonzero when the recompiled body must not run. */
void psx_set_override_dispatch_game(int (*fn)(CPUState* cpu, uint32_t addr));

/** @brief Return the registered game's override dispatch.
 *
 * @return The function psx_set_override_dispatch_game installed, or NULL. */
int (*psx_override_dispatch_game(void))(CPUState* cpu, uint32_t addr);

/**
 * @name Canonical screen X
 * The screen X of the last three vertices RTPS and RTPT projected, as the
 * GTE computes it at 4:3, in 16.16 fixed point. sx2 is the latest and sx0
 * the oldest, in the order of the GTE's SXY FIFO. Written by the GTE on
 * every projected vertex; the sparkle cull hook reads them. A value is
 * inside the 4:3 screen when it lies in (0, 0x02000000).
 * @{ */
extern int64_t openpete_canonical_sx0_q16;
extern int64_t openpete_canonical_sx1_q16;
extern int64_t openpete_canonical_sx2_q16;
/** @} */

/**
 * @name Registered guest memory regions
 * A region maps a guest address range above the 2 MB of main RAM onto a
 * host buffer. The CPUState memory callbacks, the guest-pointer resolvers
 * and the savestate scans consult the table; a load or store the
 * generated code performs inline on main RAM does not. Gameplay code never
 * addresses a region; a build defining `OPENPETE_DEBUG_REGION_GUARD`
 * aborts when a canonical-RAM path receives a region address.
 * @{ */

/**
 * @brief Map a guest address range onto a host buffer.
 * @param psx_base Guest base address in kuseg, kseg0 or kseg1, with a physical address (`& 0x1FFFFFFF`) of at least 0x200000.
 * @param size Length in bytes.
 * @param host_buffer The host memory; the caller keeps ownership.
 * @return 0 on success; nonzero when @p size is 0, @p host_buffer is NULL,
 *         the range overlaps main RAM, the scratchpad or a registered
 *         region, or all 16 table slots are in use.
 */
int      psx_runtime_register_region(uint32_t psx_base,
                                     uint32_t size,
                                     void*    host_buffer);

/** @brief Extend a registered region in place to a larger size over the same host buffer.
 *
 * The caller has already backed the new bytes. The size is published with
 * a release store, so a lookup on another thread sees either extent and
 * never reads past backed memory.
 * @param psx_base The base the region was registered at, in any segment.
 * @param new_size The new length in bytes, at least the current one.
 * @return 0 on success; 3, 4 or 5 when the grown range would overlap main
 *         RAM, the scratchpad or another region; 6 for a smaller size; 7
 *         when no region is registered at @p psx_base. */
int      psx_runtime_grow_region(uint32_t psx_base, uint32_t new_size);

/** @brief Remove the region registered at a base address; does nothing when none is.
 *
 * Bases are compared by physical address, so any segment's spelling of
 * the base matches.
 * @param psx_base The base the region was registered at. */
void     psx_runtime_unregister_region(uint32_t psx_base);

/**
 * @brief Find the host pointer for a guest address inside a registered region.
 *
 * Only a KUSEG address below 0x20000000, a KSEG0 or a KSEG1 address
 * resolves; a KSEG2 address never does.
 * @param psx_addr The guest address.
 * @param out_host Receives the host pointer when not NULL.
 * @param out_remaining Receives the byte count to the region's end when not NULL.
 * @return 1 when @p psx_addr lies in a registered region, else 0.
 */
int      psx_runtime_resolve_region(uint32_t psx_addr,
                                    void**   out_host,
                                    uint32_t* out_remaining);

/**
 * @brief Find the guest address of a host pointer inside a registered region's buffer.
 * @param host The host pointer.
 * @param out_vaddr Receives the kseg0 guest address when not NULL.
 * @return 1 when @p host lies in a registered region's buffer, else 0.
 */
int      psx_runtime_region_host_to_vaddr(const void* host,
                                          uint32_t* out_vaddr);

/**
 * @brief Return the main-RAM offset of a guest address, `addr & 0x1FFFFF`.
 *
 * A build defining `OPENPETE_DEBUG_REGION_GUARD` prints the address and
 * aborts when it lies in a registered region; the call marks a site that
 * only handles main RAM.
 * @param addr The guest address.
 * @return The offset into main RAM.
 */
uint32_t psx_runtime_canonicalize(uint32_t addr);

/** @brief Return the number of registered regions, so a resolver can skip the table lookup when it is 0.
 *
 * @return The registered region count. */
uint32_t psx_runtime_region_count(void);
/** @} */

#ifdef __cplusplus
}
#endif

#endif /* PSX_RUNTIME_HOST_H */
