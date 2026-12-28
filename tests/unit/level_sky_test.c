/* tests/unit/level_sky_test.c - finding the sky in a custom level's data
 * file (games/spyro-1/mods/level_sky.h) when a size in the file is damaged:
 * the sky's own size at every value around its smallest, component sizes
 * whose sum leaves 32 bits, a file cut at every length, and a sector count
 * the payload does not hold. Payloads end at the end of their allocation, so
 * a sanitizer build sees a write past one. */
#include "level_sky.h"

#include <stdlib.h>
#include <string.h>

enum { FIRST = 16, SMALL = 8, SECTORS = 3, SKY_AT = FIRST + 5 * SMALL, SKY = 4 + 8 + 4 * SECTORS, FILE_N = SKY_AT + SKY };

static int  s_fail;
static char s_path[512];

/** @brief Count and print a failed check. */
static void check(int ok, const char* what, uint32_t v)
{
    if (ok) return;
    fprintf(stderr, "FAIL %s (0x%08X)\n", what, (unsigned)v);
    s_fail++;
}

/** @brief Make a level file: a header, five small components, a sky of SECTORS sectors. */
static void make(uint32_t w[FILE_N / 4])
{
    memset(w, 0, FILE_N);
    w[2] = FIRST;
    for (int c = 0; c < 5; c++) w[(FIRST + c * SMALL) / 4] = SMALL;
    uint32_t* sky = w + SKY_AT / 4;
    sky[0] = SKY; sky[1] = 0x00102030u; sky[2] = SECTORS;
    for (uint32_t i = 0; i < SECTORS; i++) sky[3 + i] = 0x100u + i;
}

/** @brief Write a file and find its sky.
 * @param w The bytes.
 * @param n Their count.
 * @param pay Receives a malloc'd copy of the payload, or NULL.
 * @return The payload's length. */
static uint32_t find(const uint32_t* w, size_t n, uint32_t** pay)
{
    *pay = NULL;
    FILE* f = fopen(s_path, "w+b");
    if (!f || fwrite(w, 1, n, f) != n || fflush(f) != 0) { check(0, "cannot write the fixture", 0); if (f) fclose(f); return 0; }
    const uint32_t len = level_sky_find(f);
    if (len) {
        *pay = (uint32_t*)malloc(len);
        check(*pay && fread(*pay, 1, len, f) == len, "the payload does not lie in the file", len);
    }
    fclose(f);
    return len;
}

/** @brief Runs the cases.
 * @return 0 when all pass. */
int main(void)
{
    const char* tmp = getenv("TMPDIR");
    snprintf(s_path, sizeof s_path, "%s/level_sky_test.bin", tmp && *tmp ? tmp : "/tmp");
    uint32_t w[FILE_N / 4], *pay = NULL;

    make(w);
    check(find(w, FILE_N, &pay) == SKY - 4 && level_sky_relocate(pay, SKY - 4, 0x80600000u) && pay[1] == SECTORS &&
          pay[2] == 0x80600100u && pay[4] == 0x80600102u, "a whole file", 0);
    free(pay);

    make(w);   /* an empty component is its size word alone */
    memmove(w + FIRST / 4 + 1, w + FIRST / 4 + 2, FILE_N - FIRST - 8);
    w[FIRST / 4] = 4;
    check(find(w, FILE_N - 4, &pay) == SKY - 4, "an empty component", 4);
    free(pay);

    for (uint32_t size = 0; size <= SKY + 4; size++) {   /* the sky names its own size */
        make(w);
        w[SKY_AT / 4] = size;
        const uint32_t len = find(w, FILE_N, &pay);
        check(len == (size >= 12 && size <= SKY ? size - 4 : 0), "a sky of this size", size);
        if (len) check(level_sky_relocate(pay, len, 0x80600000u) == (len >= SKY - 4), "sectors past this payload", len);
        free(pay);
    }
    static const uint32_t big[] = { 0xFFFFFFF0u, 0xFFFFFFFFu, 0x80000000u, 0u - FIRST, 0u - (uint32_t)SKY_AT };
    for (size_t i = 0; i < sizeof big / sizeof *big; i++)
        for (int c = 0; c <= 5; c++) {
            make(w);
            w[(FIRST + c * SMALL) / 4] = big[i];
            check(find(w, FILE_N, &pay) == 0 && !pay, "a component of this size was walked past", big[i]);
            make(w);
            w[2] = big[i];
            check(find(w, FILE_N, &pay) == 0 && !pay, "a data segment at this offset", big[i]);
        }
    for (size_t n = 0; n < FILE_N; n++) {
        make(w);
        check(find(w, n, &pay) == 0 && !pay, "a file cut at this length", (uint32_t)n);
    }
    remove(s_path);
    if (s_fail) return 1;
    printf("level_sky_test: OK\n");
    return 0;
}
