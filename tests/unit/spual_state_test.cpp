/* tests/unit/spual_state_test.cpp - the SPU's exported state: the check a
 * state file passes before it is restored, the volumes read back from it,
 * and the serials that name replacement PCM across processes.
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

static int g_fail;
/** @brief Count and print a check that did not hold. */
static void check(bool ok, const char* what)
{
	if (ok) return;
	g_fail++;
	printf("FAIL %s\n", what);
}

/** @brief The check's answer for the running SPU's state after `edit` changed the exported copy. */
template <typename F> static const char* checked(F edit)
{
	static SPUALState st;
	PsyX_SPUAL_SnapshotState(&st, sizeof st);
	edit(st);
	return PsyX_SPUAL_CheckState(&st, sizeof st);
}
/** @brief Whether the check names a field containing `want`. */
template <typename F> static void refused(const char* want, F edit)
{
	const char* got = checked(edit);
	check(got && strstr(got, want), want);
}

/** @brief A state the SPU can be in passes; each value that would index outside its memory is named. */
static void test_check(void)
{
	check(!checked([](SPUALState&) {}), "the running state passes");
	check(!checked([](SPUALState& s) {
		s.writeptr_off = SPU_MEMSIZE;                      // the last address the setter takes
		s.voices[23].counter = (28u << 12) - 1;
		s.voices[0].attr.addr = SPU_REALMEMSIZE + 8;       // a game may write one; the key-on masks it
		s.voices[0].attr.loop_addr = 0xFFFFFFFFu;
		s.common.rev_esa = SPU_REALMEMSIZE - 2;
		s.common.noise_shift = 15;
	}), "the last legal values pass");
	check(PsyX_SPUAL_CheckState(NULL, 0) != NULL, "a state of another size");
	refused("transfer address", [](SPUALState& s) { s.writeptr_off = SPU_MEMSIZE + 1; });
	refused("voice counter", [](SPUALState& s) { s.voices[23].counter = 28u << 12; });
	refused("voice start address", [](SPUALState& s) { s.voices[3].attr.addr = 0x80000000u; });
	refused("reverb work area", [](SPUALState& s) { s.common.rev_esa = 0x40000000u; });
	refused("noise shift", [](SPUALState& s) { s.common.noise_shift = 40; });
}

/** @brief Every transfer address the setter takes, from the lowest to the end of the block, is in a state that passes and comes back. */
static void test_transfer(void)
{
	static SPUALState st;
	static u_char b[32];
	const u_int k[] = { 0x1010, SPU_REALMEMSIZE, SPU_REALMEMSIZE + 8, SPU_MEMSIZE };
	for (u_int addr : k)
	{
		check(PsyX_SPUAL_SetTransferStartAddr(addr) == 1, "the setter takes the address");
		check(!checked([](SPUALState&) {}), "a state with that address passes");
	}
	check(!checked([](SPUALState& s) { s.writeptr_off = 0; }), "a state from before any transfer passes");
	PsyX_SPUAL_SnapshotState(&st, sizeof st);
	check(PsyX_SPUAL_RestoreState(&st, sizeof st) == 0 && s_SpuMemory.writeptr == s_SpuMemory.samplemem + SPU_MEMSIZE,
	      "the address comes back");
	check(PsyX_SPUAL_Write(b, sizeof b) == 0 && PsyX_SPUAL_Read(b, sizeof b) == 0, "no transfer passes the end of the block");
	PsyX_SPUAL_SetTransferStartAddr(SPU_MEMSIZE - sizeof b);
	check(PsyX_SPUAL_Write(b, sizeof b) == sizeof b, "a transfer up to the end is made");
	PsyX_SPUAL_SetTransferStartAddr(0x1010);
}

/** @brief The linear gains follow the registers of a restored state. */
static void test_volumes(void)
{
	static SPUALState st;
	PsyX_SPUAL_SnapshotState(&st, sizeof st);
	st.common.cd_vol[0] = st.common.cd_vol[1] = 0x4000;
	check(PsyX_SPUAL_RestoreState(&st, sizeof st) == 0, "restore");
	check(PsyX_SPUAL_GetCDVolume() == 0.5f, "CD volume 4000h is half");
	st.common.cd_vol[0] = -0x4000;
	PsyX_SPUAL_RestoreState(&st, sizeof st);
	check(PsyX_SPUAL_GetCDVolume() == 0.25f, "a negative side counts as 0");
}

/** @brief Serials of this process lie above those of one that counted from 0, and rise. */
static void test_serials(void)
{
	short pcm[4] = {1, 2, 3, 4};
	PsyX_SPUAL_SampleOverride ov;
	memset(&ov, 0, sizeof ov);
	ov.pcm = pcm;
	ov.count = 4;
	ov.rate = 44100;
	const uint32_t a = SPUAL_Override_Store(&ov, 0), b = SPUAL_Override_Store(&ov, 0);
	check(a > 0x40000000u, "the first serial is this process's own");
	check(b == a + 1, "serials rise by one");
	check(!SPUAL_Override_Find(1) && !SPUAL_Override_Find(2), "an older process's serials find nothing");
	check(SPUAL_Override_Find(a) != NULL, "this process's serial finds its PCM");
	s_ovSerial = 0;    // as in the next process
	SDL_Delay(2);
	const uint32_t c = SPUAL_Override_Store(&ov, 0);
	check(c > 0x40000000u && c != a, "another process begins at another serial");
}

int main(void)
{
	g_SpuMutex = SDL_CreateMutex();
	g_spuInit = 1;
	SPUAL_Common_Reset();
	test_check();
	test_transfer();
	test_volumes();
	test_serials();
	printf("spual_state_test: %s\n", g_fail ? "FAIL" : "PASS");
	return g_fail != 0;
}
