/* tests/unit/spual_loop_window_test.cpp - the loop window the sample decoder
 * reports against the block flags it is read from.
 *
 * A block decodes to 28 samples. The SPU loads its repeat address with the
 * block that carries the loop-start flag and jumps there after the block that
 * carries the end flag, so the window runs from the first sample of the one
 * to the last sample of the other.
 *
 * PsyX_SPUAL.cpp is compiled into this TU; its other PsyCross dependencies are
 * stubbed and the OpenAL device calls link but never run. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"     // warning-ratchet: PsyCross source compiled in unchanged; its stubs leave parameters unused
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"  // warning-ratchet: PsyCross source compiled in unchanged; ADPCM decode history GCC cannot prove set
#pragma GCC diagnostic ignored "-Wsign-compare"         // warning-ratchet: PsyCross source compiled in unchanged; its mingw-only u_int against long comparison
#include "../../third_party/PsyCross/src/audio/PsyX_SPUAL.cpp"
#pragma GCC diagnostic pop

#include <stdio.h>

/** @brief PsyCross stub. */
void PsyX_Log(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
void PsyX_Log_Info(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
void PsyX_Log_Error(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
int PsyX_SPUFeed_Open(void) { return 0; }
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Close(void) {}
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Prepare(void) {}
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Push(const short* frames, int n) { (void)frames; (void)n; }
/** @brief PsyCross stub. */
void PsyX_XA_Init(void) {}

static int s_fail;

/** @brief Decode a sample made of one block per flag byte and check the count and the loop window. */
static void check(const char* what, const u_char* flags, int blocks, int count, int start, int len)
{
    u_char adpcm[16 * 8] = {};
    short pcm[28 * 8];
    for (int b = 0; b < blocks; b++) adpcm[16 * b + 1] = flags[b];
    int ls = -1, ll = -1;
    const int n = PsyX_SPUAL_DecodeSample(adpcm, 16 * blocks, pcm, &ls, &ll);
    if (n == count && ls == start && ll == len) return;
    s_fail++;
    printf("FAIL %s: %d samples, loop %d+%d, want %d samples, loop %d+%d\n", what, n, ls, ll, count, start, len);
}

int main(void)
{
    const u_char from_second[] = { 0, 4, 0, 0, 3 };
    const u_char from_first[]  = { 4, 0, 3 };
    const u_char one_block[]   = { 0, 0, 7 };
    const u_char no_start[]    = { 0, 0, 3 };
    const u_char one_shot[]    = { 0, 0, 1, 0 };
    check("a loop from the second block", from_second, 5, 140, 28, 112);
    check("a loop from the first block", from_first, 3, 84, 0, 84);
    check("a loop of one block", one_block, 3, 84, 56, 28);
    check("a repeat without a start flag", no_start, 3, 84, 0, 84);
    check("a one-shot", one_shot, 4, 84, 0, 0);
    printf(s_fail ? "spual_loop_window_test: FAILED\n" : "spual_loop_window_test: ok\n");
    return s_fail != 0;
}
