/* tests/unit/moby_ot_test.c - the packets a moby pass linked into the world
 * ordering table (moby_ot.c), over a synthetic RAM.
 *
 * The buffer holds what Spyro 3's draw leaves: a gouraud quad, an untextured
 * triangle cut at the near plane (seven words written, the cursor moved by
 * ten), and a gouraud quad behind the three stale words. The stale words are
 * a captured sample whose first reads as the tag of an eight-word packet with
 * the command 0x00. */

#include "renderer/moby_ot.h"
#include "game_layout.h"
#include "openpete_subtick_view.h"

#include <stdio.h>
#include <string.h>

#define RAM_BASE 0x80100000u
#define RAM_SIZE 0x4000u
#define OT_PTR   (RAM_BASE + 0x10u)
#define OT_BASE  (RAM_BASE + 0x100u)
#define BUCKETS  8u
#define POLYBUF  (RAM_BASE + 0x1000u)

/* thread-roles: never written; the layout is the initialiser */
game_layout_t game_layout OP_SEALED(game_layout) = {
    .moby = { .cal_world_ot = OT_PTR, .cal_ot_buckets = BUCKETS },
};
static uint8_t s_ram[RAM_SIZE];
static int s_fail;

/** @brief The synthetic RAM's host address of a guest span.
 *
 * @param addr The span's guest address.
 * @param len Its length in bytes.
 * @return The host address, NULL outside the RAM. */
void* openpete_subtick_host_span(uint32_t addr, uint32_t len)
{
    if (addr < RAM_BASE || addr - RAM_BASE > RAM_SIZE || len > RAM_SIZE - (addr - RAM_BASE)) return NULL;
    return s_ram + (addr - RAM_BASE);
}

/** @brief Stores one word in the synthetic RAM.
 *
 * @param addr The guest address.
 * @param w The word. */
static void put(uint32_t addr, uint32_t w) { memcpy(s_ram + (addr - RAM_BASE), &w, 4); }

/** @brief Reads one word of the synthetic RAM.
 *
 * @param addr The guest address.
 * @return The word. */
static uint32_t get(uint32_t addr) { uint32_t w; memcpy(&w, s_ram + (addr - RAM_BASE), 4); return w; }

/** @brief Writes a packet's tag and first word and links it at its bucket's end, as the game's insert does.
 *
 * @param p The packet's address.
 * @param words The payload's word count.
 * @param code The command byte.
 * @param bucket The bucket. */
static void emit(uint32_t p, uint32_t words, uint32_t code, uint32_t bucket)
{
    const uint32_t e = OT_BASE + bucket * 8u, last = get(e);
    put(p, words << 24);
    put(p + 4u, (code << 24) | 0x404040u);
    if (last) put(last, (get(last) & 0xFF000000u) | (p & 0x00FFFFFFu));
    else      put(e + 4u, p);
    put(e, p);
}

/** @brief Counts a failed check and names it.
 *
 * @param ok The check's result.
 * @param what What was expected. */
static void check(int ok, const char* what)
{
    if (!ok) { s_fail++; printf("moby_ot_test: FAIL %s\n", what); }
}

/** @brief Collects over the synthetic buffer and checks the packets found.
 *
 * @return 0 when every check holds, 1 otherwise. */
int main(void)
{
    const uint32_t quad = POLYBUF, tri = quad + 0x24u, next = tri + 0x28u, end = next + 0x24u;
    uint32_t got[8];

    check(moby_ot_collect(quad, end, got, 8) == 0, "no packet without a table");

    put(OT_PTR, OT_BASE);
    put(tri + 0x1Cu, 0x081C0148u); put(tri + 0x20u, 0x008B00B6u); put(tri + 0x24u, 0x003C000Eu);
    emit(quad, 8u, 0x38u, 5u);
    emit(tri,  6u, 0x30u, 2u);
    emit(next, 8u, 0x38u, 5u);
    emit(end,  6u, 0x30u, 2u);            /* another pass's packet, past the interval */

    const uint32_t stepped = tri + ((get(tri) >> 24) + 1u) * 4u;
    check(stepped != next && get(stepped + 4u) >> 24 == 0x00u, "a step by tag length lands on the stale words");

    const int n = moby_ot_collect(quad, end, got, 8);
    check(n == 3, "three packets in the interval");
    check(n == 3 && got[0] == quad && got[1] == tri && got[2] == next, "the packets by ascending address");
    check(moby_ot_collect(quad, end, got, 2) == 2, "the capacity bounds the output");

    if (!s_fail) printf("moby_ot_test: ok\n");
    return s_fail != 0;
}
