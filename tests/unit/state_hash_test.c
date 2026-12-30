/* tests/unit/state_hash_test.c - the gameplay-state region hashes
 * (core/runtime/state_hash.c).
 *
 * A table of every region kind and both mask forms over a fixed RAM pattern
 * pins the values of both algorithms, which goldens, hash logs and bug
 * bundles store. Then every shipped game's table: a flipped byte of a
 * region's live range changes that region's hash and the total under both
 * algorithms unless the region masks it, and a flipped byte past the live
 * range of a pool changes neither. */
#include "openpete_state_hash.h"

#include "openpete_psx.h"

#include <SDL3/SDL_thread.h>
#include <stdlib.h>
#include <string.h>

#define openpete_state_regions_table s1_table
#include "spyro-1/gameplay_state_regions.gen.h"
#undef openpete_state_regions_table
enum { S1_COUNT = OPENPETE_STATE_REGION_COUNT };
#undef OPENPETE_STATE_REGION_COUNT
#undef OPENPETE_STATE_REGIONS_TABLE_HASH
#define openpete_state_regions_table s2_table
#include "spyro-2/gameplay_state_regions.gen.h"
#undef openpete_state_regions_table
enum { S2_COUNT = OPENPETE_STATE_REGION_COUNT };
#undef OPENPETE_STATE_REGION_COUNT
#undef OPENPETE_STATE_REGIONS_TABLE_HASH
#define openpete_state_regions_table s3_table
#include "spyro-3/gameplay_state_regions.gen.h"
#undef openpete_state_regions_table
enum { S3_COUNT = OPENPETE_STATE_REGION_COUNT };

#define RAM 0x200000u
#define KSEG0 0x80000000u
#define MAXR 128
#define POOLS 0x100000u /* above every direct region of the tables */

static uint8_t s_ram[RAM];
static int s_fail;

/* The region table's storage, which core/runtime/run.c holds in the port. */
const OpenpeteStateRegion* openpete_state_regions;
size_t openpete_state_region_count;

/** @brief Install a region table. */
static void table_use(const OpenpeteStateRegion* t, size_t n) {
    openpete_state_regions = t;
    openpete_state_region_count = n;
}

/** @brief Stand-in for the core's RAM accessor. */
uint8_t* openpete_psx_get_ram(void) { return s_ram; }

/** @brief Stand-in for the core's address reduction. */
uint32_t psx_runtime_canonicalize(uint32_t addr) { return addr & (RAM - 1u); }

#define CHECK(c, ...)                                                    \
    do {                                                                 \
        if (!(c)) {                                                      \
            s_fail++;                                                    \
            fprintf(stderr, "FAIL %s:%d ", __FILE__, __LINE__);          \
            fprintf(stderr, __VA_ARGS__);                                \
            fputc('\n', stderr);                                         \
        }                                                                \
    } while (0)

/** @brief Fill RAM with a fixed xorshift pattern. */
static void ram_fill(void) {
    uint32_t x = 0x2545F491u;
    for (uint32_t i = 0; i < RAM; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s_ram[i] = (uint8_t)(x >> 24);
    }
}

/** @brief Store a little-endian guest word. */
static void put32(uint32_t vaddr, uint32_t v) {
    for (int i = 0; i < 4; i++) s_ram[(vaddr & (RAM - 1u)) + (uint32_t)i] = (uint8_t)(v >> (8 * i));
}

/** @brief Place a table's pools behind their pointers, each half live when its kind can say so.
 *
 * @param t The table.
 * @param n Its rows.
 * @param base Receives each region's main-RAM offset.
 * @param live Receives each region's live bytes. */
static void pools_place(const OpenpeteStateRegion* t, size_t n, uint32_t* base, uint32_t* live) {
    uint32_t at = POOLS;
    for (size_t r = 0; r < n; r++) {
        base[r] = t[r].start & (RAM - 1u);
        live[r] = t[r].length;
        if (t[r].kind == OPENPETE_REGION_DIRECT) {
            CHECK(base[r] + live[r] <= POOLS, "%s reaches the pools", t[r].name);
            continue;
        }
        const uint32_t es = t[r].elem_size ? t[r].elem_size : 4u;
        const uint32_t half = t[r].length / es / 2u * es;
        base[r] = at;
        at += (t[r].length + 0x1003u) & ~3u;
        CHECK(at <= RAM, "%s: no room", t[r].name);
        put32(t[r].start, KSEG0 + base[r]);
        if (t[r].kind == OPENPETE_REGION_INDIRECT_ARRAY) continue;
        live[r] = half;
        if (t[r].kind == OPENPETE_REGION_INDIRECT_ARRAY_END_PTR) put32(t[r].aux, KSEG0 + base[r] + half);
        if (t[r].kind == OPENPETE_REGION_INDIRECT_ARRAY_COUNT) put32(t[r].aux, half / es);
        if (t[r].kind == OPENPETE_REGION_INDIRECT_ARRAY_SENTINEL) {
            const uint8_t stop = (uint8_t)(t[r].aux >> 8);
            for (uint32_t i = base[r] + (t[r].aux & 0xFFu); i < base[r] + half; i += es)
                if (s_ram[i] == stop) s_ram[i] ^= 0x55u;
            s_ram[base[r] + half + (t[r].aux & 0xFFu)] = stop;
        }
    }
}

/** @brief Report whether a row masks a byte, from the row's documented meaning. */
static int masked(const OpenpeteStateRegion* g, uint32_t off) {
    const uint32_t k = g->mask_per_element ? off % g->elem_size : off;
    for (int m = 0; m < g->mask_count; m++)
        if (g->mask_offsets[m] == k) return 1;
    return 0;
}

static uint64_t s_xxh0[MAXR], s_fnv0[MAXR], s_xxh0_total, s_fnv0_total;

/** @brief Flip one byte and check what each algorithm says about it.
 *
 * @param g The region's row.
 * @param r Its index.
 * @param base Its main-RAM offset.
 * @param off The byte in it.
 * @param want 1 when the region's hash and the total must change, 0 when neither may.
 * @param fnv 1 to check gameplay_hash_compute_ex as well. */
static void flip(const OpenpeteStateRegion* g, size_t r, uint32_t base, uint32_t off, int want, int fnv)
    OP_REQUIRES(sim) {
    uint64_t per[MAXR];
    s_ram[base + off] ^= 1u << (off & 7u);
    uint64_t total = gameplay_digest_compute(per);
    CHECK((per[r] != s_xxh0[r]) == want && (total != s_xxh0_total) == want,
          "xxh3 %s+0x%X: want changed=%d", g->name, off, want);
    if (fnv) {
        total = gameplay_hash_compute_ex(per);
        CHECK((per[r] != s_fnv0[r]) == want && (total != s_fnv0_total) == want,
              "fnv %s+0x%X: want changed=%d", g->name, off, want);
    }
    s_ram[base + off] ^= 1u << (off & 7u);
}

/** @brief Check every region of one game's table.
 *
 * @param game The game, for the summary line.
 * @param t The table.
 * @param n Its rows. */
static void table_check(const char* game, const OpenpeteStateRegion* t, size_t n) OP_REQUIRES(sim) {
    static uint32_t base[MAXR], live[MAXR];
    unsigned flips = 0, masks = 0, past = 0;
    CHECK(n > 0 && n <= MAXR, "%s: %zu rows", game, n);
    ram_fill();
    pools_place(t, n, base, live);
    table_use(t, n);
    s_xxh0_total = gameplay_digest_compute(s_xxh0);
    s_fnv0_total = gameplay_hash_compute_ex(s_fnv0);
    for (size_t r = 0; r < n; r++) {
        CHECK(live[r] > 0 && s_xxh0[r] != 0 && s_fnv0[r] != 0, "%s: %s not hashed", game, t[r].name);
        const uint32_t step = live[r] > 256u ? live[r] / 256u | 1u : 1u;
        for (uint32_t off = 0; off < live[r]; off += step, flips++) {
            /* A pool's sentinel byte moves the pool's end: the hash still changes. */
            const int m = masked(&t[r], off);
            masks += (unsigned)m;
            flip(&t[r], r, base[r], off, !m, off / step % 64u == 0u);
        }
        flip(&t[r], r, base[r], live[r] - 1u, !masked(&t[r], live[r] - 1u), 1);
        for (int m = 0; m < t[r].mask_count; m++, masks++)
            if (t[r].mask_offsets[m] < live[r]) flip(&t[r], r, base[r], t[r].mask_offsets[m], 0, 1);
        if (live[r] < t[r].length) {
            const uint32_t es = t[r].elem_size ? t[r].elem_size : 4u;
            flip(&t[r], r, base[r], live[r] + es, 0, 1);
            flip(&t[r], r, base[r], t[r].length - 1u, 0, 1);
            past++;
        }
    }
    printf("%s: %zu regions, %u flips, %u masked, %u pools with a dead tail\n", game, n, flips, masks, past);
}

/** @brief Pin both algorithms' values on a table of every region kind. */
static void pinned_check(void) OP_REQUIRES(sim) {
    static const uint16_t abs_mask[] = {3, 9};
    static const uint16_t el_mask[] = {1, 0x17};
    static const OpenpeteStateRegion t[] = {
        {.kind = OPENPETE_REGION_DIRECT, .start = 0x80010001u, .length = 0x123u, .name = "direct"},
        {.kind = OPENPETE_REGION_DIRECT, .start = 0x80011000u, .length = 0x40u, .name = "masked", .mask_offsets = abs_mask, .mask_count = 2},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY, .start = 0x80012000u, .length = 0x300u, .elem_size = 0x18u, .name = "array", .mask_offsets = el_mask, .mask_count = 2, .mask_per_element = 1},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY_END_PTR, .start = 0x80012004u, .length = 0x300u, .aux = 0x80012008u, .elem_size = 0x18u, .name = "end"},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY_COUNT, .start = 0x8001200Cu, .length = 0x300u, .aux = 0x80012010u, .elem_size = 0x18u, .name = "count"},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY_SENTINEL, .start = 0x80012014u, .length = 0x300u, .aux = 0xFF05u, .elem_size = 0x18u, .name = "sentinel"},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY, .start = 0x80012018u, .length = 0x300u, .name = "null"},
    };
    enum { N = sizeof t / sizeof t[0] };
    static const uint64_t want_fnv[N + 1] = {
        0x35b174a85da9aac8ull, 0xb4300c12b1699c0full, 0xdea152dca7702bb7ull, 0x6e40f8854d21ee72ull,
        0xfcdfb3600ae2bd7dull, 0xbf5fe7199bc40112ull, 0u, 0x5ba2ba7d3cf14878ull,
    };
    static const uint64_t want_xxh[N + 1] = {
        0x7053b3843ee7bd6eull, 0x1d0777e670f938a6ull, 0xf7501dc9317facd9ull, 0x4258d98ac4981b18ull,
        0x784c2482762c3747ull, 0x0f39116975b74bc8ull, 0u, 0x257d3d522ee1e81eull,
    };
    uint32_t base[N], live[N];
    uint64_t got[N + 1];
    ram_fill();
    pools_place(t, N, base, live);
    put32(t[N - 1].start, 0u);
    table_use(t, N);
    got[N] = gameplay_hash_compute_ex(got);
    for (int i = 0; i <= N; i++)
        CHECK(got[i] == want_fnv[i], "pinned fnv %d: 0x%016llxull", i, (unsigned long long)got[i]);
    got[N] = gameplay_digest_compute(got);
    for (int i = 0; i <= N; i++)
        CHECK(got[i] == want_xxh[i], "pinned xxh3 %d: 0x%016llxull", i, (unsigned long long)got[i]);
}

/** @brief Check a pool at its two ends: one full to its last element, which no sentinel closes, and one whose end pointer lies below its base. */
static void pool_ends_check(void) OP_REQUIRES(sim) {
    static const OpenpeteStateRegion t[] = {
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY_SENTINEL, .start = 0x80012000u, .length = 0x300u, .aux = 0xFF05u, .elem_size = 0x18u, .name = "full"},
        {.kind = OPENPETE_REGION_INDIRECT_ARRAY_END_PTR, .start = 0x80012004u, .length = 0x300u, .aux = 0x80012008u, .elem_size = 0x18u, .name = "reset"},
    };
    uint32_t base[2], live[2];
    ram_fill();
    pools_place(t, 2, base, live);
    for (uint32_t i = base[0] + 5u; i < base[0] + t[0].length; i += t[0].elem_size) s_ram[i] = 0u;
    put32(t[1].aux, KSEG0 + base[1] - t[1].elem_size);
    table_use(t, 2);
    s_xxh0_total = gameplay_digest_compute(s_xxh0);
    s_fnv0_total = gameplay_hash_compute_ex(s_fnv0);
    CHECK(s_xxh0[0] != 0 && s_fnv0[0] != 0, "a full pool is not hashed");
    CHECK(s_xxh0[1] == 0 && s_fnv0[1] == 0, "a pool whose end lies below its base is hashed");
    for (uint32_t off = t[0].length - t[0].elem_size; off < t[0].length; off++)
        if (off % t[0].elem_size != 5u) flip(&t[0], 0, base[0], off, 1, 1);
}

/** @brief Run the pinned table, then each game's, on a thread that holds the sim role. */
static int cases_main(void* arg) {
    (void)arg;
    OP_ROLE_BIND(sim);
    pinned_check();
    pool_ends_check();
    table_check("spyro-1", s1_table, S1_COUNT);
    table_check("spyro-2", s2_table, S2_COUNT);
    table_check("spyro-3", s3_table, S3_COUNT);
    return 0;
}

/** @brief Run the cases and report. */
int main(void) {
    SDL_Thread* t = SDL_CreateThread(cases_main, "sim", NULL);
    CHECK(t != NULL, "no thread for the cases");
    SDL_WaitThread(t, NULL);
    if (s_fail) { fprintf(stderr, "%d failure(s)\n", s_fail); return 1; }
    printf("PASS state_hash_test\n");
    return 0;
}
