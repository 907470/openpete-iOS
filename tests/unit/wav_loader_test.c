/* tests/unit/wav_loader_test.c - the WAV header walk: the step from one
 * chunk to the next, and op_wav_read_info over whole, padded, damaged and
 * cut files.
 *
 * op_riff_next takes the largest position a seek can reach as an argument,
 * so the 32-bit long of Windows is tested on every host: over chunk sizes
 * near 2^31 and 2^32 the step goes forward or is refused, never back. */
#include "riff_walk.h"
#include "wav_loader.h"

#include <stdlib.h>
#include <string.h>

static int s_fail;

/** @brief Count and print a failed check. */
#define CHECK(ok, ...) \
    do { if (!(ok)) { fprintf(stderr, "FAIL "); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); s_fail++; } } while (0)

/** @brief Store a little-endian value of n bytes. */
static void le(uint8_t* p, uint32_t v, int n) { for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/** @brief Check the step for one size against a file and seek bound.
 * @param at The chunk header's position.
 * @param size The size the header names.
 * @param file_size The file's size.
 * @param seek_max The largest position a seek takes. */
static void check_step(uint64_t at, uint32_t size, uint64_t file_size, uint64_t seek_max)
{
    uint64_t next = at;
    const uint64_t want = at + 8u + size + (size & 1u);
    const int fits = want <= file_size && want <= seek_max;
    const int rc = op_riff_next(at, size, file_size, seek_max, &next);
    CHECK(rc == fits && next == (fits ? want : at), "step over %u bytes at %llu: rc %d, to %llu", (unsigned)size,
          (unsigned long long)at, rc, (unsigned long long)next);
}

/** @brief The step over sizes at both ends of 31 and 32 bits, under a 32-bit and a 64-bit seek. */
static void case_step(void)
{
    static const uint32_t around[] = { 0u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu };
    static const uint64_t files[] = { 64u, 0x7FFFFFFFu, 0x1000u + 0xFFFFFFFFull, 0x300000000ull };
    for (size_t a = 0; a < sizeof around / sizeof *around; a++)
        for (int d = -40; d <= 40; d++)
            for (size_t k = 0; k < sizeof files / sizeof *files; k++) {
                check_step(12u, around[a] + (uint32_t)d, files[k], 0x7FFFFFFFu);
                check_step(12u, around[a] + (uint32_t)d, files[k], INT64_MAX);
            }
}

static char s_path[512];

/** @brief Write bytes to the test file and read its WAV layout.
 * @param b The bytes.
 * @param n Their count.
 * @param out Receives the layout.
 * @return op_wav_read_info's result. */
static int info_of(const uint8_t* b, size_t n, op_wav_info* out)
{
    FILE* f = fopen(s_path, "wb");
    if (!f || fwrite(b, 1, n, f) != n || fclose(f) != 0) { CHECK(0, "cannot write %s", s_path); return -2; }
    f = fopen(s_path, "rb");
    if (!f) { CHECK(0, "cannot read %s", s_path); return -2; }
    const int rc = op_wav_read_info(f, s_path, out);
    if (rc == 0) CHECK(ftell(f) == out->data_offset, "the stream is not at the first sample");
    fclose(f);
    return rc;
}

#define FILLER 8u        /* bytes of the chunk before fmt */
#define DATA   40u       /* bytes of samples: 10 stereo frames */
#define WAV_N  (12u + 8u + FILLER + 8u + 16u + 8u + DATA)
#define DATA_AT (WAV_N - DATA)

/** @brief Make a 44.1 kHz stereo WAV with a filler chunk before fmt whose header names a given size.
 * @param b Receives WAV_N bytes.
 * @param filler_size The filler's declared size; its body is FILLER bytes. */
static void make_wav(uint8_t b[WAV_N], uint32_t filler_size)
{
    memset(b, 0, WAV_N);
    memcpy(b, "RIFF", 4); le(b + 4, WAV_N - 8u, 4); memcpy(b + 8, "WAVE", 4);
    memcpy(b + 12, "LIST", 4); le(b + 16, filler_size, 4);
    uint8_t* fmt = b + 20 + FILLER;
    memcpy(fmt, "fmt ", 4); le(fmt + 4, 16, 4);
    le(fmt + 8, 1, 2); le(fmt + 10, 2, 2); le(fmt + 12, 44100, 4); le(fmt + 16, 176400, 4);
    le(fmt + 20, 4, 2); le(fmt + 22, 16, 2);
    memcpy(fmt + 24, "data", 4); le(fmt + 28, DATA, 4);
}

/** @brief Whole files, and files whose first chunk names a size that is not its own. */
static void case_files(void)
{
    uint8_t b[WAV_N];
    op_wav_info w = { 0, 0, 0, 0 };
    make_wav(b, FILLER);
    CHECK(info_of(b, WAV_N, &w) == 0 && w.frame_count == DATA / 4u && w.channels == 2 && w.sample_rate == 44100 &&
          w.data_offset == (long)DATA_AT, "a whole file: %u frames at %ld", w.frame_count, w.data_offset);
    make_wav(b, FILLER - 1u);
    CHECK(info_of(b, WAV_N, &w) == 0 && w.frame_count == DATA / 4u, "an odd chunk's pad byte");
    /* -8 leads back to the chunk's own header, -20 to the start of the file. */
    static const uint32_t bad[] = { 0xFFFFFFF8u, 0xFFFFFFF7u, 0xFFFFFFECu, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        make_wav(b, bad[i]);
        CHECK(info_of(b, WAV_N, &w) == -1, "a chunk of 0x%08X bytes was walked past", (unsigned)bad[i]);
    }
}

/** @brief A file cut at every length: refused before its samples, and its whole frames counted after. */
static void case_cut(void)
{
    uint8_t b[WAV_N];
    make_wav(b, FILLER);
    for (size_t n = 0; n < WAV_N; n++) {
        op_wav_info w = { 0, 0, 0, 0 };
        const int rc = info_of(b, n, &w);
        if (n < DATA_AT) CHECK(rc == -1, "a file cut at %zu was accepted", n);
        else CHECK(rc == 0 && w.frame_count == (n - DATA_AT) / 4u, "cut at %zu: rc %d, %u frames", n, rc, w.frame_count);
    }
}

/** @brief Runs every case.
 * @return 0 when all pass. */
int main(void)
{
    const char* tmp = getenv("TMPDIR");
    snprintf(s_path, sizeof s_path, "%s/wav_loader_test.wav", tmp && *tmp ? tmp : "/tmp");
    case_step();
    case_files();
    case_cut();
    remove(s_path);
    if (s_fail) { fprintf(stderr, "wav_loader_test: %d failed\n", s_fail); return 1; }
    printf("wav_loader_test: OK\n");
    return 0;
}
