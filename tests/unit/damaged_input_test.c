/* tests/unit/damaged_input_test.c - the readers of other people's files that
 * are functions of their bytes alone, over damaged input: a small whole
 * sample of each format cut at every length, with every byte replaced in
 * turn by every other value, and with every four bytes replaced by the
 * numbers a size or offset sum goes wrong at.
 *
 * Each input lies so that its end abuts an inaccessible page, so one byte read
 * or written past it ends the test with the reader's name; an alarm ends a
 * walk that does not stop. What a reader must answer for a given damage is
 * its own test's matter; here the whole sample must be taken, and some damage
 * refused, or the sweep reached nothing. POSIX only: mmap, fork, fmemopen.
 *
 * To add a reader, add a sample and a row to k_readers. */
#define _GNU_SOURCE 1   /* fmemopen */
#include "bk2_movie.h"
#include "guard_buf.h"
#include "level_sky.h"
#include "mod_spv_reflect.h"
#include "riff_walk.h"
#include "wav_loader.h"
#include "../../third_party/tomlc99/toml.h"

#include <stdlib.h>

/** @brief Take an input.
 * @param p The bytes; a text reader finds a NUL after them.
 * @param n Their count.
 * @return 1 when the reader accepted it, 0 when it refused. */
typedef int (*reader_fn)(uint8_t* p, size_t n);

/** @brief TOML text, every value read back. */
static int read_toml(uint8_t* p, size_t n)
{
    char err[200];
    (void)n;
    toml_table_t* t = toml_parse((char*)p, err, sizeof err);
    if (!t) return 0;
    toml_table_t* x = toml_table_in(t, "x");
    for (int i = 0; x && toml_key_in(x, i); i++) {
        const char* k = toml_key_in(x, i);
        (void)toml_bool_in(x, k);
        (void)toml_int_in(x, k);
        (void)toml_double_in(x, k);
        toml_datum_t s = toml_string_in(x, k);
        if (s.ok) free(s.u.s);
    }
    toml_free(t);
    return 1;
}
static const char k_toml[] =
    "portable = true # note\n[x]\ns = \"a\\u00E9\\n\\\"\"\nl = 'raw'\nm = \"\"\"\nab\\\n  c\"\"\"\nn = 0x1F\nf = -1.5e3\n"
    "d = 1979-05-27T07:32:00Z\na = [ 1, [2, 3], ]\nt = { p.q = 1, r = [ {s = 2} ] }\n[x.y.\"z w\"]\nk = 1\n[[r]]\nv = 1\n[[r]]\nv = 2\n";

/** @brief A movie's input log. */
static int read_bk2(uint8_t* p, size_t n)
{
    bk2_movie_t m;
    if (bk2_movie_parse_log((const char*)p, n, &m) != 0) return 0;
    volatile unsigned sum = 0;
    for (int i = 0; i < m.frame_count; i++) sum += m.frames[i].buttons;
    const int any = m.frame_count > 0;
    bk2_movie_free(&m);
    return any;
}
static const char k_bk2[] = "[Input]\nLogKey:#Reset|#P1 Up|\n"
    "|    1,...|  128,  128,  128,  128,.....S...X.......|\n|    1,...|  128,    0,  255,  128,U....S...X.......|\n[/Input]\n";

/** @brief A compiled shader: the whole check, then every query a registration makes. */
static int read_spv(uint8_t* p, size_t n)
{
    const uint32_t* w = (const uint32_t*)p;
    uint32_t offs[4], size, stride;
    n /= 4;
    (void)openpete_mod_spv_has_capability(w, n, 10u);
    (void)openpete_mod_spv_has_name(w, n, "S", 2);
    (void)openpete_mod_spv_struct_layout(w, n, "S", offs, 4, &size);
    (void)openpete_mod_spv_block_layout(w, n, 0, 1, offs, 4, &size);
    (void)openpete_mod_spv_member_array(w, n, "S", 0, &size, &stride);
    (void)openpete_mod_spv_fn_kills(w, n, "f(");
    (void)openpete_mod_spv_fn_identity(w, n, "f(");
    return openpete_mod_spv_whole(w, n);
}
#define OPW(wc, op) (((uint32_t)(wc) << 16) | (uint32_t)(op))
static const uint32_t k_spv[] = {
    0x07230203u, 0x00010000u, 0u, 100u, 0u, OPW(2, 17), 1u, OPW(5, 15), 4u, 1u, 0x6E69616Du, 0u,
    OPW(3, 5), 10u, 0x53u, OPW(3, 5), 2u, 0x2866u,                                   /* OpName S, f( */
    OPW(5, 72), 10u, 0u, 35u, 16u, OPW(4, 71), 11u, 6u, 16u, OPW(4, 71), 13u, 34u, 0u, OPW(4, 71), 13u, 33u, 1u,
    OPW(2, 19), 3u, OPW(3, 33), 4u, 3u, OPW(3, 22), 6u, 32u, OPW(4, 23), 7u, 6u, 4u, OPW(4, 21), 8u, 32u, 0u,
    OPW(4, 43), 8u, 9u, 3u, OPW(4, 28), 11u, 7u, 9u, OPW(3, 30), 10u, 11u, OPW(4, 32), 12u, 2u, 10u,
    OPW(4, 59), 12u, 13u, 2u,
    OPW(5, 54), 3u, 1u, 0u, 4u, OPW(2, 248), 20u, OPW(4, 57), 3u, 21u, 2u, OPW(1, 253), OPW(1, 56),
    OPW(5, 54), 3u, 2u, 0u, 4u, OPW(2, 248), 22u, OPW(1, 252), OPW(1, 56) };

/** @brief A WAV header, and the samples the reported layout names. */
static int read_wav(uint8_t* p, size_t n)
{
    FILE* f = n ? fmemopen(p, n, "rb") : NULL;
    op_wav_info w;
    if (!f) return 0;
    const int rc = op_wav_read_info(f, "sample", &w);
    fclose(f);
    if (rc != 0) return 0;
    const uint64_t end = (uint64_t)w.data_offset + (uint64_t)w.frame_count * (uint64_t)w.channels * 2u;
    if (end > n) { printf("FAIL wav: samples end at %llu of %zu bytes\n", (unsigned long long)end, n); _exit(1); }
    return 1;
}
static const uint8_t k_wav[] = {
    'R', 'I', 'F', 'F', 56, 0, 0, 0, 'W', 'A', 'V', 'E', 'L', 'I', 'S', 'T', 3, 0, 0, 0, 1, 2, 3, 0,
    'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0, 0x44, 0xAC, 0, 0, 0x10, 0xB1, 2, 0, 4, 0, 16, 0,
    'd', 'a', 't', 'a', 8, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 };

/** @brief A custom level's sky, its payload placed at a guard page and relocated. */
static int read_sky(uint8_t* p, size_t n)
{
    FILE* f = n ? fmemopen(p, n, "rb") : NULL;
    if (!f) return 0;
    const uint32_t len = level_sky_find(f);
    int ok = 0;
    if (len) {
        /* The sample is small, so a length over it is a wrong answer. */
        uint8_t body[256];
        const int fits = len <= n && len <= sizeof body && fread(body, 1, len, f) == len;
        if (!fits) { printf("FAIL sky: a payload of %u in %zu bytes\n", (unsigned)len, n); _exit(1); }
        memmove(p + n - len, body, len);
        ok = level_sky_relocate((uint32_t*)(void*)(p + n - len), len, 0x80600000u);
    }
    fclose(f);
    return ok;
}
static const uint32_t k_sky[] = { 0, 0, 16, 0, 8, 0, 8, 0, 4, 8, 0, 8, 0, 20, 0x102030, 2, 16, 16 };

/* The readers: name, whole sample, its byte count, the unit a cut keeps. */
static const struct { const char* name; const void* sample; size_t n, unit; reader_fn read; } k_readers[] = {
    { "toml", k_toml, sizeof k_toml - 1, 1, read_toml }, { "bk2 log", k_bk2, sizeof k_bk2 - 1, 1, read_bk2 },
    { "spir-v", k_spv, sizeof k_spv, 4, read_spv },      { "wav header", k_wav, sizeof k_wav, 1, read_wav },
    { "level sky", k_sky, sizeof k_sky, 4, read_sky },
};
enum { READERS = sizeof k_readers / sizeof *k_readers, ROOM = 4096 };

static int s_reader;       /* the row the child sweeps */
static uint8_t* s_end;     /* the first inaccessible byte */

/** @brief Hand a damaged copy of the sample to the reader.
 * @param n Bytes kept.
 * @param at Where @p k bytes are replaced.
 * @param v Their values.
 * @param k Their count, 0 for a plain cut.
 * @return The reader's answer. */
static int feed(size_t n, size_t at, const void* v, size_t k)
{
    const int text = k_readers[s_reader].read == read_toml;
    uint8_t* p = s_end - n - (text ? 1 : 0);
    memcpy(p, k_readers[s_reader].sample, n);
    if (text) p[n] = '\0';
    if (k) memcpy(p + at, v, k);
    return k_readers[s_reader].read(p, n);
}

/** @brief Sweep one reader. @return 0 when the whole sample is taken and some damage refused. */
static int sweep(void)
{
    const size_t n = k_readers[s_reader].n;
    const uint8_t* b = (const uint8_t*)k_readers[s_reader].sample;
    size_t took[2] = { 0, 0 };
    static uint8_t zero[ROOM];
    s_end = (uint8_t*)guard_buf(zero, sizeof zero) + sizeof zero;
    alarm(60);
    if (!feed(n, 0, NULL, 0)) { printf("FAIL %s: the whole sample is refused\n", k_readers[s_reader].name); return 1; }
    for (size_t k = 0; k < n; k += k_readers[s_reader].unit) took[feed(k, 0, NULL, 0)]++;
    for (size_t i = 0; i < n; i++)
        for (unsigned d = 1; d < 256; d++) {
            const uint8_t v = (uint8_t)(b[i] + d);
            took[feed(n, i, &v, 1)]++;
        }
    static const uint32_t words[] = { 0xFFFFFFFFu, 0xFFFFFFF8u, 0xFFFFFFECu, 0x80000000u, 0x7FFFFFFFu, 0x40000001u };
    for (size_t i = 0; i + 4 <= n; i++)
        for (size_t k = 0; k < sizeof words / sizeof *words; k++) took[feed(n, i, &words[k], 4)]++;
    printf("%-10s %5zu damaged inputs refused, %5zu taken\n", k_readers[s_reader].name, took[0], took[1]);
    return took[0] == 0;
}

/** @brief Runs the sweeps, each in a child.
 * @return 0 when all pass. */
int main(void)
{
    int fail = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);   /* a child leaves by _exit */
    if (!freopen("/dev/null", "w", stderr)) return 1;   /* the readers log each refusal */
    for (s_reader = 0; s_reader < READERS; s_reader++) {
        const int bad = guard_run(k_readers[s_reader].name, sweep);
        if (bad) printf("FAIL %s\n", k_readers[s_reader].name);
        fail |= bad;
    }
    printf(fail ? "damaged_input_test: FAIL\n" : "damaged_input_test: OK\n");
    return fail;
}
