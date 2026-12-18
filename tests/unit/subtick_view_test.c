/* subtick_view_test - reads through the sub-tick view
 * (core/renderer/subtick_view.c) against a model that scans every staged span.
 *
 * Each present stages random spans (short, overlapping, sharing blocks, in
 * main RAM, its first kilobyte, the KSEG1 alias and the scratchpad, whose
 * blocks share presence bits with RAM's) and reads through every resolver.
 * A presence bit that is clear under a staged span reads canonical bytes with
 * no report, so the control clears one such bit and the reads must differ
 * from the model. The source is included for that access. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../core/renderer/subtick_view.c"

/* Not <assert.h>: the release presets define NDEBUG. */
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "subtick_view_test: FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static uint8_t s_ram[OPENPETE_PSX_RAM_SIZE], s_scr[0x400];

/** @brief The log stub: drops the line.
 * @param level Unused.
 * @param subsystem Unused.
 * @param fmt Unused. */
void openpete_logf(openpete_log_level_t level, const char* subsystem, const char* fmt, ...) {
    (void)level; (void)subsystem; (void)fmt;
}
/** @brief The test's main RAM.
 * @return Its first byte. */
uint8_t* openpete_psx_get_ram(void) { return s_ram; }
/** @brief Resolve an address inside the test's RAM (any segment) or scratchpad.
 * @param addr Guest address.
 * @param len Bytes wanted.
 * @return Host pointer, or NULL past a region's end. */
void* openpete_psx_to_host_span(uint32_t addr, uint32_t len) {
    const uint32_t p = addr & 0x1FFFFFFFu;
    if (p < sizeof s_ram) return len <= sizeof s_ram - p ? s_ram + p : NULL;
    if (p >= 0x1F800000u && p - 0x1F800000u < sizeof s_scr)
        return len <= sizeof s_scr - (p - 0x1F800000u) ? s_scr + (p - 0x1F800000u) : NULL;
    return NULL;
}

/** @brief The displaced word load: guest memory, 0 where nothing maps.
 * @param a Guest address.
 * @return The word. */
static uint32_t mem_word(uint32_t a) {
    uint32_t v = 0;
    const void* p = openpete_psx_to_host_span(a, 4);
    if (p) memcpy(&v, p, 4);
    return v;
}
/** @brief The displaced byte load: guest memory, 0 where nothing maps.
 * @param a Guest address.
 * @return The byte. */
static uint8_t mem_byte(uint32_t a) {
    const uint8_t* p = (const uint8_t*)openpete_psx_to_host_span(a, 1);
    return p ? *p : 0;
}

static uint64_t s_seed = 88172645463325252ull;
/** @brief Draw from a xorshift generator.
 * @param n The range.
 * @return A value below n. */
static uint32_t draw(uint32_t n) {
    s_seed ^= s_seed << 13; s_seed ^= s_seed >> 7; s_seed ^= s_seed << 17;
    return (uint32_t)(s_seed >> 16) % n;
}
/** @brief Draw an address near one of the present's clusters, or in a region whose presence bits alias.
 * @param base The clusters' RAM offsets.
 * @return The address. */
static uint32_t draw_addr(const uint32_t base[8]) {
    const uint32_t near_one = base[draw(8)] + draw(9000);
    switch (draw(12)) {
    case 0:  return 0x1F800000u + draw(0x3FC);
    case 1:  return 0x80000000u + draw(0x400);
    case 2:  return 0xA0000000u + near_one;
    case 3:  return 0x80200000u - 4u - draw(64);
    default: return 0x80000000u + near_one;
    }
}

/* The model: the spans staged this present, oldest first. */
typedef struct { uint32_t addr, len; const uint8_t* copy; } model_span_t;
static model_span_t s_model[SV_MAX_SPANS];
static int s_model_n;

/** @brief The newest staged span over an address, by a scan of all of them.
 * @param a Guest address.
 * @return The span, or NULL. */
static const model_span_t* model_find(uint32_t a) {
    for (int i = s_model_n - 1; i >= 0; i--)
        if (a >= s_model[i].addr && a - s_model[i].addr < s_model[i].len) return &s_model[i];
    return NULL;
}
/** @brief The word a read through the view must return.
 * @param a Guest address.
 * @return The staged word when one span holds all four bytes, else guest memory's. */
static uint32_t model_word(uint32_t a) {
    const model_span_t* s = model_find(a);
    if (!s || s->len - (a - s->addr) < 4u) return mem_word(a);
    uint32_t v;
    memcpy(&v, s->copy + (a - s->addr), 4);
    return v;
}

/** @brief Stage random spans into the open view and the model.
 * @param base The clusters.
 * @param n Stage requests to make. */
static void stage_some(const uint32_t base[8], int n) {
    for (int i = 0; i < n; i++) {
        const uint32_t a = draw_addr(base), len = 1u + draw(draw(8) ? 100u : 700u);
        const uint32_t before = s_span_count;
        uint8_t* p = (uint8_t*)openpete_subtick_view_stage(a, len);
        if (!p) continue;
        for (uint32_t k = 0; k < len; k += 3) p[k] = (uint8_t)draw(256);
        if (s_span_count != before) s_model[s_model_n++] = (model_span_t){ a, len, p };
    }
}

/** @brief Compare reads at random addresses with the model.
 * @param cpu The CPU whose callbacks the view holds.
 * @param base The clusters.
 * @param n Addresses to read.
 * @param staged Incremented per read a staged span serves with other bytes than guest memory.
 * @return Reads that differ from the model. */
static int read_some(CPUState* cpu, const uint32_t base[8], int n, long* staged) {
    int bad = 0;
    for (int i = 0; i < n; i++) {
        const uint32_t a = draw_addr(base), want = model_word(a), len = 1u + draw(200);
        bad += cpu->read_word(a) != want;
        *staged += want != mem_word(a);
        const uint8_t* plain = (const uint8_t*)openpete_subtick_plain_span(a, len);
        if (plain)
            for (uint32_t k = 0; k < len; k++) bad += cpu->read_byte(a + k) != plain[k];
    }
    return bad;
}

/** @brief Run presents of random spans and reads, then the control: with one staged span's presence bit cleared, reads differ.
 * @return 0; a failed check exits 1. */
int main(void) {
    for (size_t i = 0; i < sizeof s_ram; i++) s_ram[i] = (uint8_t)draw(256);
    long staged = 0;
    int dropped_seen = 0;
    for (int f = 0; f < 400; f++) {
        uint32_t base[8];
        for (int i = 0; i < 8; i++) base[i] = draw(0x1F0000);
        CPUState cpu;
        memset(&cpu, 0, sizeof cpu);
        cpu.read_word = mem_word;
        cpu.read_byte = mem_byte;
        s_model_n = 0;
        openpete_subtick_view_begin(&cpu);
        /* A view just opened holds nothing the last one staged. */
        CHECK(read_some(&cpu, base, 50, &staged) == 0);
        stage_some(base, f % 3 ? (int)draw(600) : (int)draw(8));
        CHECK(read_some(&cpu, base, 1500, &staged) == 0);
        if (s_model_n) {
            const model_span_t* s = &s_model[s_model_n - 1];
            const uint32_t b = s->addr >> SV_BLOCK_SHIFT;
            CHECK(sv_present(b));
            atomic_fetch_and(&s_pres[(b % SV_PRES_BLOCKS) / 64u], ~((uint64_t)1 << (b % 64u)));
            if (model_word(s->addr) != mem_word(s->addr)) {
                CHECK(cpu.read_word(s->addr) != model_word(s->addr));
                dropped_seen++;
            }
        }
        openpete_subtick_view_end(&cpu);
        CHECK(cpu.read_word == mem_word);
    }
    CHECK(staged > 10000 && dropped_seen > 100);
    printf("subtick_view_test: PASS (%ld staged reads, %d dropped bits seen)\n", staged, dropped_seen);
    return 0;
}
