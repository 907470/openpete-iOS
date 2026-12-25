/* tests/unit/spual_keyon_test.cpp - the SPU's key-on timeline against values
 * measured on consoles.
 *
 * The expectations are those of spu-konlatch.c in PCSX-Redux's hardware
 * tests (src/mips/tests/spu/konlatch), whose header gives them as identical
 * on SCPH-1001, SCPH-5501 and SCPH-7001:
 *   - a key-on is serviced on every other output sample, 1.9 to 3.0 samples
 *     after the write; ENDX clears when it is;
 *   - the envelope's first step is four samples after that;
 *   - the first block's header is read on three consecutive samples from the
 *     service on, its loop-start flag loading the repeat address each time,
 *     so a write to the repeat address holds only after the third.
 * and those of the console captures beside it (spu/sine_pitch_*.test.pcm,
 * sine7_pitch_1300.test.pcm), whose first audible samples, at six pitches,
 * are the interpolated sample at source position 3 + 2 * pitch, 3 + 3 * pitch
 * and on, times the envelope from its first step on.
 * The phase of the two-sample grid is not known, so the cases hold for both.
 * The rest pins what the delay must not break: a key-off after a key-on still
 * reaches the new voice, a key-off before one does not, a voice sounds until
 * its replacement is serviced, and a looping voice keeps its loop.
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

/* A sound of BLOCKS blocks at START: loop-start on the first block and on
 * LOOP_BLOCK, end on the last. ELSEWHERE is a repeat address no block holds;
 * HELD the level the case envelope settles at. */
enum { VOICE = 6, START = 0x4A00, BLOCKS = 11, LOOP_BLOCK = 7, ELSEWHERE = 0x7300, HELD = 0x3FFF };

static int g_fail;

/** @brief Print a failed check and count it.
 * @param ok The check's result.
 * @param what What was checked.
 * @param got The value seen. */
static void check(bool ok, const char* what, int got)
{
	if (ok) return;
	printf("FAIL: %s (got %d)\n", what, got);
	g_fail++;
}

/** @brief Put the SPU in its power-on state with the case sound in RAM.
 * @param repeat Whether the last block repeats.
 * @param phase Output samples run before the case, which picks the grid's phase. */
static void setup(bool repeat, int phase)
{
	memset(g_SpuVoices, 0, sizeof(g_SpuVoices));
	SPUAL_Common_Reset();
	memset(s_SpuMemory.samplemem, 0, 0x8000);
	for (int b = 0; b < BLOCKS; b++)
	{
		u_char* p = s_SpuMemory.samplemem + START + b * 16;
		p[0] = 0x00;
		p[1] = (u_char)((b == 0 || b == LOOP_BLOCK ? 0x04 : 0) | (b == BLOCKS - 1 ? (repeat ? 0x03 : 0x01) : 0));
		memset(p + 2, 0x11, 14);
	}
	SPUALVoice* v = &g_SpuVoices[VOICE];
	v->attr.addr = START;
	v->attr.pitch = 0x1000;
	PsyX_SPUEnv_SetADSR(&v->env, 0x000F, 0x1FC0); /* fastest attack, a held sustain, fastest release */
	g_spuInit = 1;
	int16_t out[2];
	for (int i = 0; i < phase; i++) SPUAL_RenderSample(out);
}

/** @brief Run output samples.
 * @param n Their count. */
static void run(int n)
{
	int16_t out[2];
	while (n-- > 0) SPUAL_RenderSample(out);
}

/** @brief Count the samples until a condition on the voice holds.
 * @param done The condition.
 * @return The count, or -1 after 64. */
static int until(bool (*done)(const SPUALVoice*))
{
	for (int n = 1; n <= 64; n++)
	{
		run(1);
		if (done(&g_SpuVoices[VOICE])) return n;
	}
	return -1;
}

/** @brief Service time, first envelope step and grid, over both phases.
 *
 * A write falls inside the sample interval that the next render closes, so a
 * service 1.9 to 3.0 samples after the write closes the second or third. */
static void test_service(void)
{
	int at[2];
	for (int phase = 0; phase < 2; phase++)
	{
		setup(true, phase);
		g_SpuVoices[VOICE].endx = 1;
		PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
		const int service = until([](const SPUALVoice* v) { return !v->endx; });
		const int step = until([](const SPUALVoice* v) { return PsyX_SPUEnv_Level(&v->env) != 0; });
		check(service == 2 || service == 3, "key-on serviced two or three samples after the write", service);
		check(step == 4, "first envelope step four samples after the service", step);
		at[phase] = phase + service;
	}
	check(at[0] == at[1] || at[1] - at[0] == 2 || at[0] - at[1] == 2, "service on a two-sample grid", at[1] - at[0]);
	check(((at[0] ^ at[1]) & 1) == 0, "one grid for every write", at[1] - at[0]);
}

/** @brief The head's position under the first envelope step: 3 source samples and two pitch steps, at any pitch. */
static void test_head(void)
{
	static const int pitches[] = { 0x0200, 0x0400, 0x0800, 0x1000, 0x1300, 0x1500, 0x2000, 0x3000, 0x4000 };
	for (int pitch : pitches)
	{
		setup(true, 0);
		g_SpuVoices[VOICE].attr.pitch = (u_short)pitch;
		PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
		until([](const SPUALVoice* v) { return PsyX_SPUEnv_Level(&v->env) != 0; });
		check(g_SpuVoices[VOICE].counter == 0x3000u + 2u * (uint32_t)pitch, "the head under the first envelope step, pitch", pitch);
		check(g_SpuVoices[VOICE].consumed_dec_fp == 0x3000 + 2 * pitch, "the instrument's count of it, pitch", pitch);
	}
}

/** @brief The three header reads: a repeat address written before the third is replaced, one written after it holds. */
static void test_header_reads(void)
{
	for (int phase = 0; phase < 2; phase++)
		for (int after = 0; after < 5; after++)
		{
			setup(true, phase);
			g_SpuVoices[VOICE].endx = 1;
			PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
			until([](const SPUALVoice* v) { return !v->endx; });
			run(after);
			g_SpuVoices[VOICE].attr.loop_addr = ELSEWHERE;
			run(4);
			const int held = g_SpuVoices[VOICE].attr.loop_addr == ELSEWHERE;
			check(held == (after >= 2), "repeat address against the header reads, samples after the service", after);
		}
}

/** @brief Key-off beside key-on: written after it, it reaches the new voice at any distance; written before it, it does not. */
static void test_key_off(void)
{
	const auto off = [](const SPUALVoice* v) {
		return PsyX_SPUEnv_Phase(&v->env) == PSYX_SPU_ENV_RELEASE && PsyX_SPUEnv_Level(&v->env) == 0 && !v->key_on_pending;
	};
	for (int phase = 0; phase < 2; phase++)
		for (int gap = 1; gap < 10; gap++)
		{
			setup(true, phase);
			PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
			run(gap);
			PsyX_SPUAL_SetKey(SPU_OFF, SPU_VOICECH(VOICE));
			check(until(off) > 0, "a key-off after a key-on ends the voice, samples between", gap);

			setup(true, phase);
			PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
			run(40);
			PsyX_SPUAL_SetKey(SPU_OFF, SPU_VOICECH(VOICE));
			if (gap > 1) run(gap - 1);
			PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
			run(40);
			check(PsyX_SPUEnv_Level(&g_SpuVoices[VOICE].env) == HELD, "a key-off before a key-on leaves the new voice on, samples between", gap - 1);
		}
}

/** @brief A key-on of a sounding voice: the old sound runs until the service, then four silent samples, then the start of the new one. */
static void test_restart(void)
{
	for (int phase = 0; phase < 2; phase++)
	{
		setup(true, phase);
		PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
		run(100);
		PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
		run(1);
		check(PsyX_SPUEnv_Level(&g_SpuVoices[VOICE].env) == HELD, "the old sound runs on after the write", phase);
		const int silent = until([](const SPUALVoice* v) { return PsyX_SPUEnv_Level(&v->env) == 0; });
		const int step = until([](const SPUALVoice* v) { return PsyX_SPUEnv_Level(&v->env) != 0; });
		check(silent == 1 || silent == 2, "it stops at the service", silent);
		check(step == 4, "the new one starts four samples later", step);
		check(g_SpuVoices[VOICE].cur_addr == START, "from its start address", (int)g_SpuVoices[VOICE].cur_addr);
	}
}

/** @brief A looping voice repeats from its loop block without a new start delay; one without repeat ends once and stays ended. */
static void test_loop_and_end(void)
{
	setup(true, 0);
	PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
	run(28 * BLOCKS * 3);
	const SPUALVoice* v = &g_SpuVoices[VOICE];
	check(v->attr.loop_addr == START + LOOP_BLOCK * 16, "the loop block is the last with loop-start", (int)v->attr.loop_addr);
	check(PsyX_SPUEnv_Level(&v->env) == HELD && v->cur_addr >= START + LOOP_BLOCK * 16, "a looping voice sounds inside its loop", (int)v->cur_addr);

	setup(false, 0);
	PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(VOICE));
	run(28 * BLOCKS + 16);
	check(PsyX_SPUEnv_Phase(&v->env) == PSYX_SPU_ENV_OFF && v->endx, "a voice without repeat ends", PsyX_SPUEnv_Phase(&v->env));
	check(PsyX_SPUAL_GetKeyStatus(SPU_VOICECH(VOICE)) == SPU_ON_ENV_OFF, "and reads as finished", PsyX_SPUAL_GetKeyStatus(SPU_VOICECH(VOICE)));
}

/** @brief Run every case.
 * @return 0 when all passed. */
int main(void)
{
	g_SpuMutex = SDL_CreateMutex();
	test_service();
	test_head();
	test_header_reads();
	test_key_off();
	test_restart();
	test_loop_and_end();
	printf("spual_keyon_test: %s\n", g_fail ? "FAIL" : "PASS");
	return g_fail != 0;
}
