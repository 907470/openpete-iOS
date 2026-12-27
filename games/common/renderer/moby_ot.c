/* The world ordering table's linked packets - see moby_ot.h. */

#include "renderer/moby_ot.h"
#include "game_layout.h"
#include "openpete_subtick_view.h"   /* openpete_subtick_host_span */

#include <stdlib.h>
#include <string.h>

#define OT_PACKETS_MAX 24576

/** @brief Visits one bucket's chain from its first packet to its last.
 *
 * @param first The bucket's first packet.
 * @param last The bucket's last packet.
 * @param visited The packets visited in the whole walk, advanced per packet against OT_PACKETS_MAX.
 * @param bucket The bucket's index.
 * @param fn Called per packet.
 * @param ctx Handed to `fn`.
 * @return 1 when the last packet was reached, 0 on an unmapped address or the bound. */
static int ot_walk_bucket(uint32_t first, uint32_t last, int* visited, int bucket,
                          moby_ot_packet_fn fn, void* ctx)
{
    for (uint32_t addr = first; addr && (*visited)++ < OT_PACKETS_MAX; ) {
        const uint8_t* host = (const uint8_t*)openpete_subtick_host_span(addr, 8u);
        if (!host) return 0;
        uint32_t tag;
        memcpy(&tag, host, 4);
        uint32_t payload = (tag >> 24) * 4u;
        if (!openpete_subtick_host_span(addr, 4u + payload)) payload = 0u;
        fn(ctx, addr, host, payload, bucket);
        if (addr == last) return 1;
        addr = (tag & 0x00FFFFFFu) | 0x80000000u;
    }
    return *visited < OT_PACKETS_MAX;
}

int moby_ot_walk(moby_ot_packet_fn fn, void* ctx)
{
    const uint32_t root = game_layout.moby.cal_world_ot;
    const int buckets = (int)game_layout.moby.cal_ot_buckets;
    const uint8_t* pot = root ? (const uint8_t*)openpete_subtick_host_span(root, 4u) : NULL;
    uint32_t base = 0u;
    if (pot) memcpy(&base, pot, 4);
    if (!base || (base & 3u) || buckets <= 0) return 0;
    const uint8_t* entries = (const uint8_t*)openpete_subtick_host_span(base, (uint32_t)buckets * 8u);
    if (!entries) return 0;
    int visited = 0;
    for (int i = buckets - 1; i >= 0; i--) {
        uint32_t last, first;
        memcpy(&last,  entries + (size_t)i * 8u,      4);
        memcpy(&first, entries + (size_t)i * 8u + 4u, 4);
        if (last && first && !ot_walk_bucket(first, last, &visited, i, fn, ctx)) break;
    }
    return 1;
}

/* A collect's interval and output. */
typedef struct { uint32_t start, end; uint32_t* out; int n, cap; } ot_collect_t;

/** @brief Keeps one packet's address when it lies in the collect's interval (a moby_ot_packet_fn).
 *
 * @param ctx The collect, an ot_collect_t.
 * @param addr The packet's address.
 * @param host Unused.
 * @param payload Unused.
 * @param bucket Unused. */
static void ot_collect_packet(void* ctx, uint32_t addr, const uint8_t* host, uint32_t payload, int bucket)
{
    ot_collect_t* c = (ot_collect_t*)ctx;
    (void)host; (void)payload; (void)bucket;
    if (addr >= c->start && addr < c->end && c->n < c->cap) c->out[c->n++] = addr;
}

/** @brief Orders two addresses ascending (a qsort comparison).
 *
 * @param a The first address.
 * @param b The second address.
 * @return Negative, 0 or positive. */
static int ot_addr_cmp(const void* a, const void* b)
{
    const uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}

int moby_ot_collect(uint32_t start, uint32_t end, uint32_t* out, int cap)
{
    ot_collect_t c = { start, end, out, 0, cap };
    moby_ot_walk(ot_collect_packet, &c);
    qsort(out, (size_t)c.n, sizeof out[0], ot_addr_cmp);
    return c.n;
}
