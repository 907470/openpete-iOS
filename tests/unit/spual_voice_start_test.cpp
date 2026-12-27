/* tests/unit/spual_voice_start_test.cpp - how an SPU voice starts: the
 * two-sample grid key-ons are serviced on, the wait before it, the three
 * header reads, the silent samples, the head's start position, and what a
 * key-off, a second key-on, a sample override and a saved state do there.
 *
 * PsyX_SPUAL.cpp is compiled into this TU. The SPU runs one output sample at
 * a time through PsyX_SPUAL_TickEnvelope and is driven through the register
 * calls, so a write made with `now()` samples run falls inside sample
 * `now()`. Expected outputs are the psx-spx 4-point gaussian over the decoded
 * source sequence at a position computed from the key-on's sample, times the
 * level of an envelope generator the test steps itself. Each case prints one
 * line. The members the start sequence adds to the saved state are not named
 * here: the cases read what the SPU puts out and reports. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"     // warning-ratchet: PsyCross source compiled in unchanged; its stubs leave parameters unused
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"  // warning-ratchet: PsyCross source compiled in unchanged; ADPCM decode history GCC cannot prove set
#pragma GCC diagnostic ignored "-Wsign-compare"         // warning-ratchet: PsyCross source compiled in unchanged; its mingw-only u_int against long comparison
#include "../../third_party/PsyCross/src/audio/PsyX_SPUAL.cpp"
#pragma GCC diagnostic pop

#include <stdarg.h>
#include <stdio.h>
#include <vector>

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

namespace {

/* The samples in SPU RAM. kLoop repeats over itself with Loop Start on its
 * first block; kPlain repeats and carries no Loop Start; kLate carries Loop
 * Start on its second block only; kShot ends without Repeat. */
enum : uint32_t { kLoop = 0x2000, kPlain = 0x3000, kLate = 0x4000, kShot = 0x5000, kElsewhere = 0x3010 };
enum { kBlocks = 3, kBlockSamples = 28 };
enum : uint16_t { kFastAttack = 0x00FF, kHoldSustain = 0x1FC8 };   /* full level in 3 steps and held; release rate 8 */

int s_now = 0;          /* output samples run since power-on */
int s_case_fail = 0;    /* failed checks of the running case */

/** @brief Count a failed check of the running case and print the first few.
 * @param ok The check's result.
 * @param fmt printf format of the failure text. */
__attribute__((format(printf, 2, 3))) void check(bool ok, const char* fmt, ...)
{
	if (ok || ++s_case_fail > 3)
		return;
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "    ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
}

/** @brief One generator step of the test's deterministic random sequence.
 * @param seed Generator state, updated.
 * @return 16 random bits. */
uint32_t rnd(uint32_t* seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return *seed >> 16;
}

/** @brief Write a sample of kBlocks pseudo-random ADPCM blocks to SPU RAM.
 * @param addr Its byte address.
 * @param first Flags of the first block.
 * @param second Flags of the second.
 * @param last Flags of the last. */
void put_sample(uint32_t addr, uint8_t first, uint8_t second, uint8_t last)
{
	const uint8_t flags[kBlocks] = { first, second, last };
	uint32_t seed = addr;
	for (int b = 0; b < kBlocks; b++)
	{
		u_char* p = s_SpuMemory.samplemem + addr + 16 * b;
		p[0] = (u_char)(0x10 * (b % 3) + 2);
		p[1] = flags[b];
		for (int k = 2; k < 16; k++)
			p[k] = (u_char)rnd(&seed);
	}
}

/** @brief Put the SPU in its power-on state with the four samples in RAM, main volume at its reset value and capture on. */
void power_on(void)
{
	if (!g_SpuMutex)
		g_SpuMutex = SDL_CreateMutex();
	memset(&s_SpuMemory, 0, sizeof s_SpuMemory);
	memset(g_SpuVoices, 0, sizeof g_SpuVoices);
	SPUAL_Common_Reset();
	g_spuInit = 1;
	s_SpuMemory.writeptr = s_SpuMemory.samplemem;
	put_sample(kLoop, 0x04, 0x00, 0x03);
	put_sample(kPlain, 0x00, 0x00, 0x03);
	put_sample(kLate, 0x00, 0x04, 0x03);
	put_sample(kShot, 0x00, 0x00, 0x01);
	PsyX_SPUAL_SetSampleOverride(NULL);
	PsyX_SPUAL_SetCapture(1);
	s_now = 0;
}

/** @brief The output sample a register write made now falls inside.
 * @return Its number. */
int now(void) { return s_now; }

/** @brief Run output samples.
 * @param n Sample count.
 * @return The last one's left mix output. */
int run(int n)
{
	short f[2] = { 0, 0 };
	for (int k = 0; k < n; k++, s_now++)
	{
		PsyX_SPUAL_TickEnvelope(1);
		PsyX_SPUAL_CaptureDrain(f, 1);
	}
	return f[0];
}

/** @brief Run output samples until sample `n` is the next.
 * @param n Sample number, not below now(). */
void run_to(int n) { run(n - s_now); }

/** @brief Write a voice's start address, pitch, volumes and ADSR words.
 * @param vi Voice index.
 * @param addr Start address.
 * @param pitch Pitch register. */
void set_voice(int vi, uint32_t addr, int pitch)
{
	SpuVoiceAttr a;
	memset(&a, 0, sizeof a);
	a.voice = SPU_VOICECH(vi);
	a.mask = SPU_VOICE_WDSA | SPU_VOICE_PITCH | SPU_VOICE_VOLL | SPU_VOICE_VOLR | SPU_VOICE_ADSR_ADSR1 |
	         SPU_VOICE_ADSR_ADSR2;
	a.addr = addr;
	a.pitch = (unsigned short)pitch;
	a.volume.left = a.volume.right = 0x3FFF;
	a.adsr1 = kFastAttack;
	a.adsr2 = kHoldSustain;
	PsyX_SPUAL_SetVoiceAttr(&a);
}

/** @brief Write a voice's repeat address register.
 * @param vi Voice index.
 * @param addr Repeat address. */
void write_repeat(int vi, uint32_t addr)
{
	SpuVoiceAttr a;
	memset(&a, 0, sizeof a);
	a.voice = SPU_VOICECH(vi);
	a.mask = SPU_VOICE_LSAX;
	a.loop_addr = addr;
	PsyX_SPUAL_SetVoiceAttr(&a);
}

/** @brief Write a voice's pitch register.
 * @param vi Voice index.
 * @param pitch Pitch. */
void write_pitch(int vi, int pitch)
{
	SpuVoiceAttr a;
	memset(&a, 0, sizeof a);
	a.voice = SPU_VOICECH(vi);
	a.mask = SPU_VOICE_PITCH;
	a.pitch = (unsigned short)pitch;
	PsyX_SPUAL_SetVoiceAttr(&a);
}

/** @brief Write key-on for one voice.
 * @param vi Voice index. */
void key_on(int vi) { PsyX_SPUAL_SetKey(SPU_ON, SPU_VOICECH(vi)); }
/** @brief Write key-off for one voice.
 * @param vi Voice index. */
void key_off(int vi) { PsyX_SPUAL_SetKey(SPU_OFF, SPU_VOICECH(vi)); }
/** @brief A voice's ENVX.
 * @param vi Voice index.
 * @return The level. */
int level(int vi) { return PsyX_SPUEnv_Level(&g_SpuVoices[vi].env); }
/** @brief A voice's ADSR phase.
 * @param vi Voice index.
 * @return The phase. */
int phase(int vi) { return PsyX_SPUEnv_Phase(&g_SpuVoices[vi].env); }
/** @brief A voice's output of the sample just run.
 * @param vi Voice index.
 * @return The output after ENVX. */
int out(int vi) { return g_SpuVoices[vi].out; }
/** @brief The instrument's count of source samples, in 1/4096ths.
 * @param vi Voice index.
 * @return The count. */
int head_fp(int vi) { return (int)g_SpuVoices[vi].consumed_dec_fp; }

/** @brief The sample that services a key-on: the first odd-numbered one after the write's.
 * @param w Sample the key-on was written in.
 * @return The service sample. */
int service_of(int w) { return w % 2 ? w + 2 : w + 1; }

/** @brief A sample's decoded source sequence with its repeats unrolled.
 * @param addr Start address; the sample repeats over itself.
 * @param n Least number of source samples.
 * @return The samples. */
std::vector<int16_t> unroll(uint32_t addr, int n)
{
	std::vector<int16_t> pcm;
	int16_t o = 0, oo = 0;
	for (int b = 0; (int)pcm.size() < n; b++)
	{
		int16_t blk[kBlockSamples];
		SPUAL_DecodeBlock(addr + 16u * (uint32_t)(b % kBlocks), blk, &o, &oo);
		pcm.insert(pcm.end(), blk, blk + kBlockSamples);
	}
	return pcm;
}

/** @brief The 4-point gaussian at a head whose integer part is the newest tap; taps before source sample 0 are 0.
 * @param pcm Source sequence.
 * @param h Head in 1/4096 source samples.
 * @return The interpolated sample. */
int at_head(const std::vector<int16_t>& pcm, int64_t h)
{
	const int64_t k = h >> 12;
	const int i = (int)((h >> 4) & 0xFF);
	const int g[4] = { kGauss[0x0FF - i], kGauss[0x1FF - i], kGauss[0x100 + i], kGauss[i] };
	int s = 0;
	for (int t = 0; t < 4; t++)
	{
		const int64_t j = k - 3 + t;
		s += j < 0 ? 0 : (g[t] * pcm[(size_t)j]) >> 15;
	}
	return s;
}

/** @brief Rules 1, 2 and ENDX of rule 4: a key-on written in sample w is serviced at the first odd sample after w, whatever w is.
 *
 * The service is seen as ENDX, set beforehand, clearing. */
void case_grid_and_latency(void)
{
	for (int w = 0; w < 12; w++)
	{
		power_on();
		set_voice(0, kPlain, 0x1000);
		run_to(w);
		g_SpuVoices[0].endx = 1;
		key_on(0);
		int s = -1;
		for (int n = w; n < w + 6 && s < 0; n++)
		{
			run(1);
			if (!g_SpuVoices[0].endx)
				s = n;
		}
		check(s == service_of(w), "write in sample %d: serviced at %d, want %d", w, s, service_of(w));
	}
}

/** @brief Rule 3: through the service sample the voice puts out what it would without the key-on. */
void case_earlier_sound_plays_on(void)
{
	for (int w = 40; w < 42; w++)
	{
		std::vector<int> with, without;
		for (int pass = 0; pass < 2; pass++)
		{
			power_on();
			set_voice(0, kLoop, 0x0E00);
			key_on(0);
			run_to(w);
			if (pass)
				key_on(0);
			while (now() <= service_of(w))
			{
				run(1);
				(pass ? with : without).push_back(out(0));
			}
		}
		check(with == without && with.back() != 0, "earlier sound changed before the service of a write in %d", w);
	}
	power_on();
	set_voice(0, kLoop, 0x1000);
	key_on(0);
	run(2);
	check(out(0) == 0 && level(0) == 0, "silent voice put out %d", out(0));
}

/** @brief Rule 4: at the service the envelope is in attack at level 0, the head in the start block, ENDX clear and the earlier sound gone. */
void case_service_restarts_voice(void)
{
	power_on();
	set_voice(0, kLoop, 0x1000);
	key_on(0);
	run_to(200);
	check(level(0) > 0x7000 && g_SpuVoices[0].endx, "earlier sound: level %d", level(0));
	set_voice(0, kPlain, 0x1000);
	key_on(0);
	run_to(201);
	check(level(0) > 0x7000 && g_SpuVoices[0].endx, "restarted before the service sample");
	run(1);
	check(phase(0) == PSYX_SPU_ENV_ATTACK && level(0) == 0, "after the service: phase %d level %d", phase(0), level(0));
	check(g_SpuVoices[0].cur_addr == kPlain && !g_SpuVoices[0].endx, "after the service: head or ENDX");
	run(1);
	check(out(0) == 0, "earlier sound still heard: %d", out(0));
}

/** @brief Rule 5: Loop Start in the first header wins over a repeat address written up to S+2; one written from S+3 on holds until a block with Loop Start is entered. */
void case_header_reads(void)
{
	for (int at = -1; at <= 6; at++)
	{
		for (uint32_t addr : { (uint32_t)kLoop, (uint32_t)kPlain })
		{
			power_on();
			run(20);
			set_voice(0, addr, 0x1000);
			key_on(0);
			const int s = service_of(now());
			run_to(s + at);
			write_repeat(0, kElsewhere);
			run_to(s + 8);
			const bool replaced = addr == kLoop && at <= 2;
			const uint32_t want = replaced ? addr : (uint32_t)kElsewhere;
			check(g_SpuVoices[0].attr.loop_addr == want, "repeat written at S%+d of %x: %x, want %x", at, addr,
			      g_SpuVoices[0].attr.loop_addr, want);
		}
	}
	power_on();
	set_voice(0, kLate, 0x1000);
	key_on(0);
	run_to(10);
	write_repeat(0, kElsewhere);
	run_to(20);
	check(g_SpuVoices[0].attr.loop_addr == kElsewhere, "repeat address lost before the block with Loop Start");
	run_to(40);
	check(g_SpuVoices[0].attr.loop_addr == kLate + 16, "Loop Start of a later block not taken");
}

/** @brief Rule 6: samples S+1 to S+3 are 0 in the mix, the reverb input and as a pitch modulator, for a noise voice too, with the envelope held. */
void case_silence(void)
{
	for (unsigned non = 0; non < 2; non++)
	{
		power_on();
		PsyX_SPUAL_SetNoisePitchMod(0, 4, non, 2u);
		s_common.reverb_master = 1;
		PsyX_SPUAL_SetReverbVoice(1, SPU_VOICECH(0));
		set_voice(0, kLoop, 0x1000);
		set_voice(1, kLoop, 0x0800);
		g_SpuVoices[1].attr.volume.left = 0;
		PsyX_SPUSweep_Write(&g_SpuVoices[1].vol[0], 0);
		key_on(1);
		run_to(60);
		key_on(0);
		run_to(62);
		for (int k = 1; k <= 3; k++)
		{
			const int before = head_fp(1);
			const int mix = run(1);
			check(out(0) == 0 && mix == 0, "S+%d: out %d mix %d (noise %u)", k, out(0), mix, non);
			check(s_common.rev_in[0][s_common.rev_pos & 63] == 0, "S+%d: reverb input", k);
			check(head_fp(1) - before == 0x0800, "S+%d: modulated step %x", k, head_fp(1) - before);
			check(level(0) == 0 && phase(0) == PSYX_SPU_ENV_ATTACK, "S+%d: level %d", k, level(0));
		}
	}
}

/** @brief Rule 7: the level leaves 0 at the end of S+4, whose own output is 0, and S+5 is heard. */
void case_first_envelope_step(void)
{
	for (int w = 0; w < 2; w++)
	{
		power_on();
		set_voice(0, kLoop, 0x1000);
		run_to(w);
		key_on(0);
		const int s = service_of(w);
		run_to(s + 4);
		check(level(0) == 0, "level %d after S+3", level(0));
		run(1);
		check(level(0) == 7 << 11 && out(0) == 0, "S+4: level %d out %d", level(0), out(0));
		run(1);
		check(level(0) == 14 << 11 && out(0) != 0, "S+5: level %d out %d", level(0), out(0));
	}
}

/** @brief One pitch of rules 8, 9 and 17: from S+4 on every output is the gaussian at 3 source samples plus the steps, over several repeats.
 * @param addr Start address.
 * @param pitch Pitch register.
 * @param late Pitch written in sample S+`when`.
 * @param when Offset of that write from the service. */
void start_position(uint32_t addr, int pitch, int late, int when)
{
	power_on();
	write_repeat(0, addr);
	set_voice(0, addr, pitch);
	key_on(0);
	const int s = service_of(0), last = s + 260;
	const std::vector<int16_t> pcm = unroll(addr, 4 * 270);
	run_to(s + 1);
	check(head_fp(0) == 3 << 12, "count of source samples at the service: %d/4096", head_fp(0));
	int64_t h = 3 << 12;
	int bad = 0, heard = 0;
	for (int n = s + 1; n <= last; n++)
	{
		if (n == s + when)
			write_pitch(0, late);
		const int lv = level(0);
		run(1);
		if (n >= s + 4)
		{
			const int want = (at_head(pcm, h) * lv) >> 15;
			bad += out(0) != want;
			heard += want != 0;
		}
		if (n >= s + 3)
			h += n >= s + when ? late : pitch;
		bad += head_fp(0) != h;
	}
	check(bad == 0 && heard > 200, "pitch %x then %x at S+%d: %d mismatches, %d outputs heard", pitch, late, when, bad,
	      heard);
}

/** @brief Rules 8 and 17: the start position at several pitches, and the step of sample S+3 taken from the pitch written in it. */
void case_start_position(void)
{
	for (int p : { 0x0400, 0x0800, 0x1000, 0x1300, 0x2000, 0x3FFF })
		start_position(kLoop, p, p, 0);
	start_position(kLoop, 0x0800, 0x1555, 2);
	start_position(kLoop, 0x0800, 0x1555, 3);
	start_position(kLoop, 0x0800, 0x1555, 4);
}

/** @brief Rule 9: a sample that repeats through the repeat register only plays its repeats without a gap. */
void case_repeat_has_no_delay(void)
{
	start_position(kPlain, 0x1C71, 0x1C71, 0);
}

/** @brief Rules 10 and 13: a key-off in the key-on's sample, in either order, or before it acts on the earlier sound and leaves the new one in attack. */
void case_key_off_not_after_key_on(void)
{
	for (int before = 0; before <= 4; before++)
	{
		for (int off_first = before ? 1 : 0; off_first < 2; off_first++)
		{
			power_on();
			set_voice(0, kLoop, 0x1000);
			key_on(0);
			run_to(60 - before);
			if (off_first)
				key_off(0);
			run_to(60);
			key_on(0);
			if (!off_first)
				key_off(0);
			run_to(61);
			check(phase(0) == PSYX_SPU_ENV_RELEASE, "key-off %d before: earlier sound in phase %d", before, phase(0));
			run_to(67);
			check(phase(0) != PSYX_SPU_ENV_RELEASE && level(0) == 14 << 11,
			      "key-off %d before: new sound phase %d level %d", before, phase(0), level(0));
		}
	}
}

/** @brief Rule 11: a key-off written while a key-on waits leaves the earlier sound alone and releases the new one a sample after its service. */
void case_key_off_during_wait(void)
{
	for (int w = 60; w < 62; w++)
	{
		for (int k = w + 1; k <= service_of(w); k++)
		{
			power_on();
			set_voice(0, kLoop, 0x1000);
			key_on(0);
			run_to(w);
			key_on(0);
			run_to(k);
			key_off(0);
			for (int n = k; n < service_of(w); n++)
			{
				run(1);
				check(phase(0) == PSYX_SPU_ENV_SUSTAIN, "earlier sound in phase %d", phase(0));
			}
			run(1);
			check(phase(0) == PSYX_SPU_ENV_ATTACK, "w %d k %d: phase %d at the service", w, k, phase(0));
			run(1);
			check(phase(0) == PSYX_SPU_ENV_RELEASE, "w %d k %d: phase %d after S+1", w, k, phase(0));
		}
	}
}

/** @brief Rule 12: a key-off on a silent sample releases the new sound at that sample's end, at level 0. */
void case_key_off_during_silence(void)
{
	for (int k = 1; k <= 3; k++)
	{
		power_on();
		set_voice(0, kLoop, 0x1000);
		key_on(0);
		run_to(1 + k);
		check(phase(0) == PSYX_SPU_ENV_ATTACK && level(0) == 0, "S+%d: phase %d level %d", k, phase(0), level(0));
		key_off(0);
		run(1);
		check(phase(0) == PSYX_SPU_ENV_RELEASE, "S+%d: phase %d", k, phase(0));
		run(20);
		check(level(0) == 0 && out(0) == 0, "S+%d: released sound heard at level %d", k, level(0));
	}
}

/** @brief Rule 14: of two key-ons before a service the second one's wait counts. */
void case_second_key_on(void)
{
	power_on();
	run_to(21);
	set_voice(0, kLoop, 0x1000);
	g_SpuVoices[0].endx = 1;
	key_on(0);
	run_to(23);
	key_on(0);
	run_to(25);
	check(g_SpuVoices[0].endx == 1, "serviced from the first write");
	run_to(26);
	check(g_SpuVoices[0].endx == 0, "not serviced from the second write");
}

/** @brief Rules 15 and 16: the key flag follows the write, the key status reads on from it through the silence, and ENVX reads 0 to the first step. */
void case_reports(void)
{
	power_on();
	run_to(21);
	set_voice(0, kLoop, 0x1000);
	int flag = -1;
	key_on(0);
	for (int n = 21; n <= 23 + 3; n++)
	{
		check(PsyX_SPUAL_GetVoiceEnvelope(0, &flag) == 0 && flag == 1, "sample %d: ENVX or key flag", n);
		check(PsyX_SPUAL_GetKeyStatus(SPU_VOICECH(0)) == SPU_ON, "sample %d: key status", n);
		PsyX_SPUAL_VoiceHead h;
		check(PsyX_SPUAL_GetVoiceHead(0, &h) == 1 && h.key_on_pending == (n <= 23), "sample %d: voice head", n);
		run(1);
	}
	run(1);
	check(PsyX_SPUAL_GetVoiceEnvelope(0, &flag) > 0, "ENVX 0 after S+4");
	key_off(0);
	PsyX_SPUAL_GetVoiceEnvelope(0, &flag);
	check(flag == 0, "key flag after key-off");
}

std::vector<short> s_ov_pcm;    /* the replacement the callback returns */
int s_ov_calls = 0;             /* callback calls */

/** @brief Sample override callback: replaces every sample by s_ov_pcm at 44100 Hz.
 * @param ov Receives the override.
 * @return 1. */
int override_cb(int, unsigned, int, int, PsyX_SPUAL_SampleOverride* ov)
{
	s_ov_calls++;
	ov->pcm = s_ov_pcm.data();
	ov->count = (int)s_ov_pcm.size();
	ov->rate = 44100;
	return 1;
}

/** @brief Rule 18: a replacement chosen at the write starts at its sample 0 with output S+4, also when the state was saved and restored during the wait.
 * @param rollback Save and restore the state in the sample after the write. */
void override_start(bool rollback)
{
	power_on();
	uint32_t seed = 5;
	s_ov_pcm.clear();
	for (int k = 0; k < 400; k++)
		s_ov_pcm.push_back((short)rnd(&seed));
	const std::vector<int16_t> pcm(s_ov_pcm.begin(), s_ov_pcm.end());
	PsyX_SPUAL_SetSampleOverride(override_cb);
	set_voice(0, kLoop, 0x1000);
	run_to(21);
	s_ov_calls = 0;
	key_on(0);
	check(s_ov_calls == 1, "%d override calls at the write", s_ov_calls);
	PsyX_SPUAL_SetSampleOverride(NULL);
	run(1);
	if (rollback)
	{
		std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
		PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
		PsyX_SPUAL_TickEnvelope(9);
		PsyX_SPUAL_CaptureDrain(s_ov_pcm.data(), 9);
		PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
	}
	run_to(23 + 4);
	int bad = 0;
	for (int k = 0; k < 60; k++)
	{
		const int lv = level(0);
		run(1);
		bad += out(0) != (at_head(pcm, (int64_t)(k + 2) << 12) * lv) >> 15;
	}
	check(bad == 0, "%d of 60 replacement outputs differ (rollback %d)", bad, rollback);
}

/** @brief Rule 18, with and without a rollback during the wait. */
void case_override(void)
{
	override_start(false);
	override_start(true);
}

/** @brief Every value rules 1 to 17 can be seen through, after one sample.
 * @param t Receives the trace, appended to. */
void trace(std::vector<int>* t)
{
	run(1);
	for (int vi = 0; vi < 2; vi++)
		for (int x : { out(vi), level(vi), phase(vi), head_fp(vi), (int)g_SpuVoices[vi].endx,
		               (int)g_SpuVoices[vi].attr.loop_addr })
			t->push_back(x);
}

/** @brief Rule 19, rollback: a state saved after any sample from the write to the sound and restored after samples ran on gives the same samples again. */
void case_state_rollback(void)
{
	std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
	for (int cut = 0; cut <= 9; cut++)
	{
		for (int ahead = 1; ahead <= 2; ahead++)
		{
			power_on();
			set_voice(0, kLoop, 0x1000);
			set_voice(1, kShot, 0x0800);
			key_on(1);
			run_to(21);
			key_on(0);
			run(cut);
			PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
			std::vector<int> once, again;
			for (int n = 0; n < 40; n++)
				trace(&once);
			PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
			run(ahead);
			PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
			for (int n = 0; n < 40; n++)
				trace(&again);
			check(once == again, "state saved %d samples after the write replays differently", cut);
		}
	}
}

/** @brief Rule 19, layout: the state's size and member positions, and a state with 0 in every byte new members may use playing on and serving its latched key-on. */
void case_state_layout(void)
{
	check(PsyX_SPUAL_StateSize() == 7784 && sizeof(SPUALVoice) == 296 && sizeof(SPUALCommon) == 668, "state size");
	check(offsetof(SPUALVoice, key_on_pending) == 100 && offsetof(SPUALVoice, out) == 184 &&
	      offsetof(SPUALVoice, consumed_dec_fp) == 192 && offsetof(SPUALVoice, ov_serial) == 248 &&
	      offsetof(SPUALVoice, ov_pos) == 256 && offsetof(SPUALVoice, decode_hi) == 288 &&
	      offsetof(SPUALCommon, noise_shift) == 56 && offsetof(SPUALCommon, pmon) == 60, "member positions");

	power_on();
	set_voice(0, kLoop, 0x1000);
	key_on(0);
	run_to(51);
	set_voice(1, kLoop, 0x1000);
	key_on(1);
	std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
	PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
	for (int vi = 0; vi < 24; vi++)
	{
		unsigned char* v = st.data() + offsetof(SPUALState, voices) + (size_t)vi * sizeof(SPUALVoice);
		memset(v + 186, 0, 6);
		memset(v + 252, 0, 4);
		memset(v + 292, 0, 4);
	}
	memset(st.data() + offsetof(SPUALState, common) + 57, 0, 3);
	int latched = 0;
	memcpy(&latched, st.data() + offsetof(SPUALState, voices) + sizeof(SPUALVoice) + 100, sizeof latched);
	check(latched == 1, "key-on latch in the state is %d", latched);
	const int lv = level(0), h = head_fp(0);
	PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
	run(1);
	check(level(0) == lv && out(0) != 0 && head_fp(0) == h + 0x1000, "playing voice disturbed");
	run(2);
	check(phase(1) == PSYX_SPU_ENV_ATTACK && level(1) == 0, "latched key-on not serviced: phase %d", phase(1));
	run(8);
	check(out(1) != 0, "latched key-on not heard");
}

/** @brief The whole SPU state as bytes.
 * @return The snapshot. */
std::vector<unsigned char> snapshot(void)
{
	std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
	PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
	return st;
}

/** @brief A state with any one byte damaged either is refused or plays on: samples run and a transfer lands without an access outside the SPU's arrays (which a sanitizer build reports). */
void case_state_swept(void)
{
	power_on();
	set_voice(0, kLoop, 0x1000);
	set_voice(1, kShot, 0x3FFF);
	key_on(0);
	key_on(1);
	run_to(30);
	const std::vector<unsigned char> st = snapshot();
	u_char block[64] = { 0 };
	int refused = 0, taken = 0;
	for (size_t i = 0; i < st.size(); i++)
		for (const int d : { 0x80, 0x7F, 1 })
		{
			std::vector<unsigned char> bad = st;
			bad[i] = (unsigned char)(bad[i] + d);
			if (PsyX_SPUAL_CheckState(bad.data(), (unsigned)bad.size()))
			{
				refused++;
				continue;
			}
			taken++;
			PsyX_SPUAL_RestoreStateEx(bad.data(), (unsigned)bad.size(), 1);
			PsyX_SPUAL_TickEnvelope(24);
			PsyX_SPUAL_Write(block, sizeof block);
		}
	check(refused > 0 && taken > refused, "%d damaged states refused, %d taken", refused, taken);
	check(PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1) == 0 && snapshot() == st, "the whole state");
}

/** @brief Rule 20: voices keyed on in different samples each start from their own write, on the common grid, and leave a playing voice alone. */
void case_voices_apart(void)
{
	power_on();
	set_voice(7, kLoop, 0x1000);
	key_on(7);
	const int w[3] = { 40, 41, 42 };
	run_to(40);
	for (int k = 0; k < 3; k++)
	{
		run_to(w[k]);
		set_voice(k, kLoop, 0x1000);
		key_on(k);
	}
	for (int n = 42; n < 60; n++)
	{
		const int h = head_fp(7);
		run(1);
		check(head_fp(7) == h + 0x1000 && level(7) >= 0x7FFF - 0x800, "playing voice disturbed");
		for (int k = 0; k < 3; k++)
			check((level(k) > 0) == (n >= service_of(w[k]) + 4), "voice %d at sample %d: level %d", k, n, level(k));
	}
}

/** @brief Run until voice 0's key-on is serviced, seen as ENDX, set here, clearing.
 * @return The service sample, -1 when none came within eight samples. */
int run_to_service(void)
{
	g_SpuVoices[0].endx = 1;
	for (int k = 0; k < 8; k++)
	{
		run(1);
		if (!g_SpuVoices[0].endx)
			return now() - 1;
	}
	return -1;
}

/** @brief Rule 21, idle voice: the grid alternates from the phase set, for a key-on in the next sample and later ones, also after a state saved behind the call is restored.
 * @param at Sample the phase is set before.
 * @param next Whether that sample services key-ons.
 * @param later Samples from the call to the key-on write. */
void grid_set_while_idle(int at, int next, int later)
{
	std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
	for (int restore = 0; restore < 2; restore++)
	{
		power_on();
		set_voice(0, kPlain, 0x1000);
		run_to(at);
		PsyX_SPUAL_SetKeyOnGrid(next);
		if (restore)
		{
			PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
			PsyX_SPUAL_TickEnvelope(1);
			PsyX_SPUAL_SetKeyOnGrid(next);
			PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
		}
		run_to(at + later);
		key_on(0);
		const int s = run_to_service(), first = next ? at : at + 1;
		const int want = at + later + ((at + later - first) % 2 ? 1 : 2);
		check(s == want, "phase %d set at %d, key-on at +%d, restore %d: serviced at %d, want %d", next, at, later, restore,
		      s, want);
	}
}

/** @brief Rule 21, the rest: a waiting key-on takes the next service of the new phase, and a voice in its silent samples keeps its timing.
 * @param next The phase set: whether the next sample services key-ons. */
void grid_set_beside_key_on(int next)
{
	for (int w = 20; w < 22; w++)
	{
		power_on();
		set_voice(0, kPlain, 0x1000);
		run_to(w);
		key_on(0);
		run(1);
		PsyX_SPUAL_SetKeyOnGrid(next);
		const int s = run_to_service();
		check(s == w + (next ? 1 : 2), "phase %d set in the wait of a write at %d: serviced at %d", next, w, s);
	}
	for (int k = 1; k <= 3; k++)
	{
		std::vector<int> plain, set;
		for (std::vector<int>* t : { &plain, &set })
		{
			power_on();
			set_voice(0, kLoop, 0x1000);
			key_on(0);
			run_to(1 + k);
			if (t == &set)
				PsyX_SPUAL_SetKeyOnGrid(next);
			for (int n = 0; n < 20; n++)
				trace(t);
		}
		check(plain == set, "phase %d set at S+%d changed the voice", next, k);
	}
}

/** @brief Rule 21: the host's grid phase, both values from both present phases. */
void case_host_grid_phase(void)
{
	for (int next = 0; next < 2; next++)
	{
		for (int at = 20; at < 22; at++)
			for (int later = 0; later < 4; later++)
				grid_set_while_idle(at, next, later);
		grid_set_beside_key_on(next);
	}
}

enum { kRandomSamples = 600, kRandomVoices = 6 };

/** @brief The register writes of one random run for one voice, by sample. */
struct Script
{
	bool on[kRandomSamples + 8] = {};
	bool off[kRandomSamples + 8] = {};
	bool shot[kRandomSamples + 8] = {};       /* the key-on's start address is kShot, else kLoop */
	int pitch[kRandomSamples + 8] = {};       /* the register in force in the sample */
	bool serviced[kRandomSamples + 8] = {};   /* a key-on is serviced at the sample's end */
	bool released[kRandomSamples + 8] = {};   /* a key-off applies at the sample's end */
};

/** @brief The last key-on write at or before a sample.
 * @param s The script.
 * @param n The sample.
 * @return Its sample, -9 for none. */
int last_on(const Script& s, int n)
{
	while (n >= 0 && !s.on[n])
		n--;
	return n < 0 ? -9 : n;
}

/** @brief Draw a voice's writes and derive from rules 1, 2, 10 to 14 the samples at which its key changes apply.
 * @param seed Generator state.
 * @return The script. */
Script draw(uint32_t* seed)
{
	Script s;
	int pitch = 0x1000;
	for (int n = 0; n < kRandomSamples; n++)
	{
		s.on[n] = rnd(seed) % 11 == 0;
		s.off[n] = rnd(seed) % 11 == 0;
		s.shot[n] = rnd(seed) & 1;
		if (rnd(seed) % 9 == 0)
			pitch = (int)(rnd(seed) & 0x3FFF);
		s.pitch[n] = pitch;
	}
	for (int n = 1; n < kRandomSamples; n += 2)
	{
		const int w = last_on(s, n);
		s.serviced[n] = w >= 0 && w < n && service_of(w) == n;
	}
	for (int k = 0; k < kRandomSamples; k++)
	{
		if (!s.off[k])
			continue;
		const int w = last_on(s, k);
		int at = k;
		if (w >= 0 && w < k && k <= service_of(w))
		{
			/* Held for the waiting key-on; one that a second key-on
			 * overtakes goes to the sound still playing. */
			for (at = k + 1; at <= service_of(w) && !s.on[at]; at++) {}
		}
		s.released[at] = true;
	}
	return s;
}

/** @brief What a voice must show, derived from its script by the test's own envelope and a head counted from the service. */
struct Model
{
	PsyX_SPUEnvelope env = {};
	int service = -9;       /* service sample of the sound playing */
	bool shot = false;
	int64_t head = 0;
	int out = 0;

	/** @brief Advance by sample `n` of the script.
	 * @param s The script.
	 * @param n The sample.
	 * @param pcm Unrolled source of kLoop and of kShot. */
	void step(const Script& s, int n, const std::vector<int16_t>* pcm)
	{
		const bool playing = env.phase != PSYX_SPU_ENV_OFF;
		const bool sounding = playing && n >= service + 4;
		out = sounding ? (at_head(pcm[shot], head) * env.level) >> 15 : 0;
		if (playing && n >= service + 3)
			head += s.pitch[n] > 0x3FFF ? 0x4000 : s.pitch[n];
		if (sounding)
		{
			if (shot && (head >> 12) >= kBlocks * kBlockSamples)
				PsyX_SPUEnv_Silence(&env);
			else
				PsyX_SPUEnv_Tick(&env);
		}
		if (s.released[n])
			PsyX_SPUEnv_KeyOff(&env);
		if (s.serviced[n])
		{
			PsyX_SPUEnv_KeyOn(&env);
			service = n;
			shot = s.shot[last_on(s, n)];
			head = 3 << 12;
		}
	}
};

/** @brief Make the register writes a script holds for the sample in progress.
 * @param vi Voice index.
 * @param s The voice's script. */
void apply(int vi, const Script& s)
{
	const int n = now();
	write_pitch(vi, s.pitch[n]);
	if (s.on[n])
	{
		SpuVoiceAttr a;
		memset(&a, 0, sizeof a);
		a.voice = SPU_VOICECH(vi);
		a.mask = SPU_VOICE_WDSA;
		a.addr = s.shot[n] ? kShot : kLoop;
		PsyX_SPUAL_SetVoiceAttr(&a);
		key_on(vi);
	}
	if (s.off[n])
		key_off(vi);
}

/** @brief One random run: every voice's output, level, phase and source count follow from its writes, with a rolled-back speculation every few samples.
 * @param seed Generator state.
 * @param pcm Unrolled source of kLoop and of kShot.
 * @param sounds Service count, added to. */
void random_run(uint32_t* seed, const std::vector<int16_t>* pcm, int* sounds)
{
	power_on();
	std::vector<Script> s;
	Model m[kRandomVoices];
	for (int vi = 0; vi < kRandomVoices; vi++)
	{
		s.push_back(draw(seed));
		set_voice(vi, kLoop, 0x1000);
		m[vi].env = g_SpuVoices[vi].env;
	}
	std::vector<unsigned char> st(PsyX_SPUAL_StateSize());
	while (now() < kRandomSamples)
	{
		const int n = now();
		for (int vi = 0; vi < kRandomVoices; vi++)
			apply(vi, s[(size_t)vi]);
		if (n % 5 == 0)
		{
			PsyX_SPUAL_SnapshotState(st.data(), (unsigned)st.size());
			PsyX_SPUAL_Speculate(1, 0);
			PsyX_SPUAL_TickEnvelope(1 + n % 4);
			PsyX_SPUAL_Speculate(0, 0);
			PsyX_SPUAL_RestoreStateEx(st.data(), (unsigned)st.size(), 1);
		}
		run(1);
		for (int vi = 0; vi < kRandomVoices; vi++)
		{
			m[vi].step(s[(size_t)vi], n, pcm);
			*sounds += s[(size_t)vi].serviced[n];
			const bool same = out(vi) == m[vi].out && level(vi) == m[vi].env.level && phase(vi) == m[vi].env.phase;
			check(same, "voice %d sample %d: out %d/%d level %d/%d phase %d/%d", vi, n, out(vi), m[vi].out, level(vi),
			      m[vi].env.level, phase(vi), m[vi].env.phase);
			check(m[vi].env.phase == PSYX_SPU_ENV_OFF || head_fp(vi) == m[vi].head, "voice %d sample %d: head %d/%d", vi, n,
			      head_fp(vi), (int)m[vi].head);
		}
	}
}

/** @brief Random key-on, key-off and pitch writes on six voices over 40 runs. */
void case_random(void)
{
	power_on();
	const std::vector<int16_t> pcm[2] = { unroll(kLoop, 4 * kRandomSamples + 64), unroll(kShot, 256) };
	uint32_t seed = 20241;
	int sounds = 0;
	for (int r = 0; r < 40; r++)
		random_run(&seed, pcm, &sounds);
	check(sounds > 5000, "only %d sounds started", sounds);
}

/** @brief A named case. */
struct Case
{
	const char* name;
	void (*fn)(void);
};

const Case kCases[] = {
	{ "rules 1,2     service grid and latency", case_grid_and_latency },
	{ "rule 3        earlier sound plays on", case_earlier_sound_plays_on },
	{ "rule 4        service restarts the voice", case_service_restarts_voice },
	{ "rule 5        header reads", case_header_reads },
	{ "rule 6        silent samples", case_silence },
	{ "rule 7        first envelope step", case_first_envelope_step },
	{ "rules 8,17    start position", case_start_position },
	{ "rule 9        repeats without delay", case_repeat_has_no_delay },
	{ "rules 10,13   key-off with or before key-on", case_key_off_not_after_key_on },
	{ "rule 11       key-off during the wait", case_key_off_during_wait },
	{ "rule 12       key-off during the silence", case_key_off_during_silence },
	{ "rule 14       second key-on", case_second_key_on },
	{ "rules 15,16   reported state", case_reports },
	{ "rule 18       sample override", case_override },
	{ "rule 19       rollback", case_state_rollback },
	{ "rule 19       state layout", case_state_layout },
	{ "damaged state swept", case_state_swept },
	{ "rule 20       voices apart", case_voices_apart },
	{ "rule 21       grid phase from the host", case_host_grid_phase },
	{ "all           random writes", case_random },
};

} // namespace

/** @brief Runs every case, one line each.
 * @return 0 when all pass. */
int main(void)
{
	int fail = 0;
	for (const Case& c : kCases)
	{
		s_case_fail = 0;
		c.fn();
		printf("%s  %s\n", s_case_fail ? "FAIL" : "PASS", c.name);
		fflush(stdout);
		fail += s_case_fail != 0;
	}
	printf(fail ? "spual_voice_start_test: FAIL (%d cases)\n" : "spual_voice_start_test: PASS\n", fail);
	return fail ? 1 : 0;
}
