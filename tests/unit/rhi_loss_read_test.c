/* rhi_loss_read_test.c - which recorded allocations a faulting address
 * belongs to, and which marks of a recording landed (core/rhi/rhi_loss_read.c). */
#include "rhi_loss_read.h"

#include <stdio.h>
#include <string.h>

static int s_bad, s_checks;
#define CHECK(c, ...) do { s_checks++; if (!(c)) { s_bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define GIB (1ull << 30)

/** @brief Add a buffer to a record.
 * @param r The record.
 * @param handle Its handle.
 * @param address Its start.
 * @param size Its size.
 * @param serial The recording it is made in. */
static void buffer(rhi_loss_ranges *r, uint64_t handle, uint64_t address, uint64_t size, uint32_t serial)
{
    const rhi_loss_range e = { .handle = handle, .address = address, .size = size, .what = "buffer" };
    rhi_loss_range_add(r, &e, serial);
}

/** @brief Check one hit against the range, relation and offset expected.
 * @param h The hit.
 * @param i Range index.
 * @param rel Relation.
 * @param off Offset.
 * @param line The caller's line. */
static void hit_is(rhi_loss_hit h, uint32_t i, rhi_loss_rel rel, int64_t off, int line)
{
    s_checks++;
    if (h.i == i && h.rel == rel && h.off == off) return;
    s_bad++;
    printf("FAIL line %d: range %u rel %d offset %lld, expected %u %d %lld\n", line, h.i, (int)h.rel, (long long)h.off,
           i, (int)rel, (long long)off);
}
#define HIT(h, i, rel, off) hit_is(h, i, rel, off, __LINE__)

/** @brief The nearest range on each side, their edges, and an empty record. */
static void nearest(void)
{
    rhi_loss_range e[8];
    rhi_loss_ranges r = { .e = e, .cap = 8 };
    rhi_loss_hit h[RHI_LOSS_HITS];
    CHECK(rhi_loss_ranges_find(&r, 0x1000, 1, h) == 0, "an empty record names a range");
    buffer(&r, 1, 0x10000, 0x1000, 1);
    buffer(&r, 2, 0x20000, 0x1000, 1);
    buffer(&r, 3, 0x30000, 0x1000, 1);
    buffer(&r, 4, 0x40000, 0x1000, 1);
    CHECK(rhi_loss_ranges_find(&r, 0x28000, 1, h) == 2, "above and below");
    HIT(h[0], 2, RHI_LOSS_ABOVE, -0x8000);
    HIT(h[1], 1, RHI_LOSS_BELOW, 0x8000);
    CHECK(rhi_loss_ranges_find(&r, 0x20fff, 1, h) == 3, "the last byte is inside");
    HIT(h[0], 1, RHI_LOSS_IN_LIVE, 0xfff);
    CHECK(rhi_loss_ranges_find(&r, 0x21000, 1, h) == 2, "the byte past the end is outside");
    HIT(h[1], 1, RHI_LOSS_BELOW, 0x1000);
    CHECK(rhi_loss_ranges_find(&r, 0x1fff0, 1, h) == 2, "16 bytes below a start is outside");
    CHECK(rhi_loss_ranges_find(&r, 0x21800, 0x4000, h) == 3, "a block that reaches into a range");
    HIT(h[0], 1, RHI_LOSS_IN_LIVE, 0x1800);
    CHECK(rhi_loss_ranges_find(&r, 0x1ffff, 0, h) == 2, "a precision of 0 reads as 1");
}

/** @brief An index that went below zero in 32 bits: the buffer is found past nearer ones, only within the window. */
static void wrapped(void)
{
    rhi_loss_range e[8];
    rhi_loss_ranges r = { .e = e, .cap = 8 };
    rhi_loss_hit h[RHI_LOSS_HITS];
    const uint64_t store = 16 * GIB;
    buffer(&r, 1, store, 64ull << 20, 1);
    buffer(&r, 2, store + 2 * GIB, 0x1000, 1);
    buffer(&r, 3, store + 4 * GIB - 0x200000, 0x1000, 1);
    buffer(&r, 4, store + 4 * GIB, 0x1000, 1);
    CHECK(rhi_loss_ranges_find(&r, store + 4 * GIB - 24, 1, h) == 3, "wrapped, above, below");
    HIT(h[0], 0, RHI_LOSS_WRAPPED, -24);
    HIT(h[1], 3, RHI_LOSS_ABOVE, -24);
    HIT(h[2], 2, RHI_LOSS_BELOW, 0x200000 - 24);
    rhi_loss_ranges_find(&r, (store + 4 * GIB - 24) & ~4095ull, 4096, h);
    HIT(h[0], 0, RHI_LOSS_WRAPPED, -4096);
    rhi_loss_ranges_find(&r, store + 4 * GIB - RHI_LOSS_WRAP_MAX, 1, h);
    HIT(h[0], 0, RHI_LOSS_WRAPPED, -(int64_t)RHI_LOSS_WRAP_MAX);
    rhi_loss_ranges_find(&r, store + 4 * GIB - RHI_LOSS_WRAP_MAX - 1, 1, h);
    CHECK(h[0].rel != RHI_LOSS_WRAPPED, "a larger offset than the window");
    rhi_loss_ranges_find(&r, store + 4 * GIB, 1, h);
    CHECK(h[0].rel == RHI_LOSS_IN_LIVE && h[1].rel != RHI_LOSS_WRAPPED, "offset 0 is not a negative one");
    rhi_loss_range_gone(&r, 1, false, 2);
    rhi_loss_ranges_find(&r, store + 4 * GIB - 24, 1, h);
    CHECK(h[0].rel == RHI_LOSS_ABOVE, "a freed buffer is not read through a wrapped index");

    rhi_loss_ranges m = { .e = e, .cap = 8 };
    for (uint32_t k = 0; k < 6; k++) buffer(&m, k + 1, store + (5 - k) * 0x10000, 0x1000, 1);
    CHECK(rhi_loss_ranges_find(&m, store + 4 * GIB - 24, 1, h) == 5, "four wrapped and the one below");
    HIT(h[0], 5, RHI_LOSS_WRAPPED, -24);
    HIT(h[1], 4, RHI_LOSS_WRAPPED, -24 - 0x10000);
    HIT(h[3], 2, RHI_LOSS_WRAPPED, -24 - 0x30000);
    HIT(h[4], 0, RHI_LOSS_BELOW, 4 * (int64_t)GIB - 24 - 0x50000);
}

/** @brief Freed ranges: named inside, latest first, never as neighbours; the same handle again; a buffer and an image of one handle. */
static void freed(void)
{
    rhi_loss_range e[4];
    rhi_loss_ranges r = { .e = e, .cap = 4 };
    rhi_loss_hit h[RHI_LOSS_HITS];
    buffer(&r, 7, 0x10000, 0x1000, 1);
    rhi_loss_range_gone(&r, 7, false, 2);
    buffer(&r, 7, 0x10000, 0x800, 3);
    rhi_loss_range_gone(&r, 7, false, 4);
    CHECK(e[0].freed == 2 && e[1].freed == 4, "freed %u and %u", e[0].freed, e[1].freed);
    CHECK(rhi_loss_ranges_find(&r, 0x10010, 1, h) == 2, "both freed ranges hold it");
    HIT(h[0], 1, RHI_LOSS_IN_FREED, 0x10);
    HIT(h[1], 0, RHI_LOSS_IN_FREED, 0x10);
    CHECK(rhi_loss_ranges_find(&r, 0x9000, 1, h) == 0, "a freed range is no neighbour");
    const rhi_loss_range image = { .handle = 9, .address = 0x50000, .size = 0x1000, .w = 4, .h = 4 };
    rhi_loss_range_add(&r, &image, 5);
    buffer(&r, 9, 0x60000, 0x1000, 5);
    rhi_loss_range_gone(&r, 9, true, 6);
    CHECK(e[2].freed == 6 && e[3].freed == 0, "the image of the handle is freed, not the buffer");
    rhi_loss_range_gone(&r, 1234, false, 6);
    rhi_loss_range_gone(&r, 9, false, 0);
    CHECK(e[3].freed == 1, "a serial of 0 still marks a range freed");

    buffer(&r, 10, 0x70000, 0x1000, 7);            /* full: the oldest freed (serial 1, index 3) goes */
    CHECK(r.n == 4 && e[3].handle == 10 && e[3].freed == 0 && e[3].made == 7, "the longest freed is replaced");
    buffer(&r, 11, 0, 1, 7); buffer(&r, 12, 0, 1, 7); buffer(&r, 13, 0, 1, 7);
    CHECK(r.refused == 0, "%u refused with freed ones left", r.refused);
    buffer(&r, 14, 0, 1, 8);
    CHECK(r.n == 4 && r.refused == 1, "a full record of live ranges refuses one");
}

/** @brief Marks: a word of another recording is not this one's; begun before completed; nested zones; one the caller never ended. */
static void marks(void)
{
    static const char *const name[] = { "a", "b", "c", "d" };
    const uint32_t w[8] = { 5, 5, 5, 4, 5, 4, 4, 4 };
    bool landed[8];
    rhi_loss_progress p;
    rhi_loss_landed_words(w, 5, 8, landed);
    rhi_loss_progress_read(landed, name, 4, &p);
    CHECK(p.begun == 3 && p.completed == 1 && p.next == 3 && !strcmp(p.open, " b c"), "%d %d %d \"%s\"", p.begun,
          p.completed, p.next, p.open);
    bool ended[4] = { true, false, false, false };
    CHECK(!rhi_loss_missing(landed, ended, 4), "zones never ended are not missing");
    ended[2] = true;
    CHECK(rhi_loss_missing(landed, ended, 4), "an ended zone without its mark is missing");
    memset(landed, true, sizeof landed);
    rhi_loss_progress_read(landed, name, 4, &p);
    CHECK(p.completed == 4 && p.next == -1 && !p.open[0], "all complete");
    rhi_loss_progress_read(landed, name, 0, &p);
    CHECK(p.begun == 0 && p.next == -1, "no zone");

    static const char *long_name[128];
    static bool half[256];
    for (int z = 0; z < 128; z++) { long_name[z] = "a-zone-with-a-long-name"; half[z * 2] = true; }
    rhi_loss_progress_read(half, long_name, 128, &p);
    CHECK(p.begun == 128 && strlen(p.open) == sizeof p.open - 1, "a long list is cut");
}

/** @brief Timestamps: an available value the recording before left is not this one's. */
static void stamps(void)
{
    const uint64_t prev[4] = { 10, 11, 12, 13 };
    const uint64_t q[6][2] = { { 20, 1 }, { 11, 1 }, { 0, 0 }, { 23, 1 }, { 24, 1 }, { 0, 0 } };
    static const bool want[6] = { true, false, false, true, true, false };
    bool landed[6];
    rhi_loss_landed_stamps(q, 6, prev, 4, landed);
    for (int i = 0; i < 6; i++) CHECK(landed[i] == want[i], "query %d", i);
    rhi_loss_landed_stamps(q, 2, prev, 0, landed);
    CHECK(landed[1], "without an earlier harvest an available value counts");
}

int main(void)
{
    nearest();
    wrapped();
    freed();
    marks();
    stamps();
    printf("rhi_loss_read_test: %d checks, %d failed\n", s_checks, s_bad);
    return s_bad != 0;
}
