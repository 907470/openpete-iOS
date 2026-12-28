/* The world ordering table as the game's linker reads it: which packets the
 * GPU will be handed, whatever else stands in the packet buffer between them.
 *
 * Every draw routine appends its packets to one buffer and links each into
 * the bucket array at `*cal_world_ot`, two words a bucket: the last packet
 * (+0) and the first (+4). A packet's tag holds its payload's word count in
 * the top byte and the next packet's address in the low 24 bits. The buffer
 * is not a gapless run of packets: the near-plane clip of an untextured
 * triangle writes a seven-word packet and moves the cursor by ten words
 * (Spyro 2 mobydraw.s 0x80046F90, Spyro 3 mobydraw.s 0x80033C14), so three
 * stale words follow it, and a reader that steps from tag to tag takes them
 * for the next packet.
 *
 * Instruments only: it reads guest OT output, so no present path calls it. */
#ifndef OPENPETE_MOBY_OT_H
#define OPENPETE_MOBY_OT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Receives one linked packet of a walk.
 *
 * @param ctx The caller's context.
 * @param addr The packet's guest address.
 * @param host Its host address, the tag first.
 * @param payload The bytes behind the tag, all readable at `host`; 0 when the tag states none or more than are mapped.
 * @param bucket The bucket the packet sits in. */
typedef void (*moby_ot_packet_fn)(void* ctx, uint32_t addr, const uint8_t* host,
                                  uint32_t payload, int bucket);

/** @brief Visits every packet linked into the world ordering table, in paint order.
 *
 * Follows the game's linker: buckets from the top index down, each from its
 * first packet over the next addresses to its last, whose own next address is
 * not patched yet. Ends at the first bucket whose chain leaves mapped memory
 * or exceeds the walk's packet bound.
 * @param fn Called per packet.
 * @param ctx Handed to `fn`.
 * @return 1 when the table is located and mapped (it may be empty: the linker
 *         clears it), 0 otherwise. */
int moby_ot_walk(moby_ot_packet_fn fn, void* ctx);

/** @brief Lists the linked packets that lie in one interval of the packet buffer, by ascending address.
 *
 * @param start The interval's first address.
 * @param end One past its last.
 * @param out Receives the packets' addresses.
 * @param cap The entries `out` holds; packets past it are left out.
 * @return The count written. */
int moby_ot_collect(uint32_t start, uint32_t end, uint32_t* out, int cap);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOBY_OT_H */
