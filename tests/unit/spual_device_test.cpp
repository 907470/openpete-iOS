/* tests/unit/spual_device_test.cpp - which output device the SPU opens.
 *
 * OpenAL Soft's null device ("No Output") plays nothing, and its mixer hangs
 * the close when the wall clock is set back, so it never gets a context. An
 * empty list does not keep the default device from being tried. The
 * first case runs the linked OpenAL with ALSOFT_DRIVERS=null; the others
 * replace the ALC calls with a table of listed names and an opened name.
 * Each case drives PsyX_SPUAL_OpenDeviceAsync to its end and then closes.
 *
 * PsyX_SPUAL.cpp is compiled into this TU; its other PsyCross dependencies are
 * stubbed. */
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The ALC a case sees: `listed` NULL passes every call to the linked OpenAL. */
static const char* g_listed;      // names ended by an empty one
static const char* g_openedName;  // name of the device the default open yields, or NULL when it fails
static int g_opens, g_contexts, g_closes;
static char g_fakeDevice, g_fakeContext;

/** @brief alcIsExtensionPresent of the case. */
static ALCboolean test_alcIsExtensionPresent(ALCdevice* dev, const ALCchar* ext)
{
	return g_listed ? ALC_TRUE : alcIsExtensionPresent(dev, ext);
}

/** @brief alcGetString of the case. */
static const ALCchar* test_alcGetString(ALCdevice* dev, ALCenum what)
{
	if (!g_listed) return alcGetString(dev, what);
	if (what != ALC_ALL_DEVICES_SPECIFIER) return "OpenAL Soft\0";
	return dev ? g_openedName : g_listed;
}

/** @brief alcOpenDevice of the case, counted. */
static ALCdevice* test_alcOpenDevice(const ALCchar* name)
{
	g_opens++;
	if (!g_listed) return alcOpenDevice(name);
	return g_openedName ? (ALCdevice*)&g_fakeDevice : NULL;
}

/** @brief alcCreateContext of the case, counted. */
static ALCcontext* test_alcCreateContext(ALCdevice* dev, const ALCint* attrs)
{
	g_contexts++;
	return g_listed ? (ALCcontext*)&g_fakeContext : alcCreateContext(dev, attrs);
}

/** @brief alcCloseDevice of the case, counted. */
static ALCboolean test_alcCloseDevice(ALCdevice* dev)
{
	g_closes++;
	return g_listed ? ALC_TRUE : alcCloseDevice(dev);
}

/** @brief alcGetError of the case. */
static ALCenum test_alcGetError(ALCdevice* dev)
{
	if (!g_listed) return alcGetError(dev);
	return dev || g_openedName ? ALC_NO_ERROR : ALC_INVALID_VALUE;
}

/** @brief alcMakeContextCurrent of the case. */
static ALCboolean test_alcMakeContextCurrent(ALCcontext* ctx)
{
	return g_listed ? ALC_TRUE : alcMakeContextCurrent(ctx);
}

/** @brief alcDestroyContext of the case. */
static void test_alcDestroyContext(ALCcontext* ctx)
{
	if (!g_listed) alcDestroyContext(ctx);
}

#define alcIsExtensionPresent test_alcIsExtensionPresent
#define alcGetString test_alcGetString
#define alcOpenDevice test_alcOpenDevice
#define alcCreateContext test_alcCreateContext
#define alcCloseDevice test_alcCloseDevice
#define alcGetError test_alcGetError
#define alcMakeContextCurrent test_alcMakeContextCurrent
#define alcDestroyContext test_alcDestroyContext
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"     // warning-ratchet: PsyCross source compiled in unchanged; its stubs leave parameters unused
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"  // warning-ratchet: PsyCross source compiled in unchanged; ADPCM decode history GCC cannot prove set
#pragma GCC diagnostic ignored "-Wsign-compare"         // warning-ratchet: PsyCross source compiled in unchanged; its mingw-only u_int against long comparison
#include "../../third_party/PsyCross/src/audio/PsyX_SPUAL.cpp"
#pragma GCC diagnostic pop

static int g_noDeviceLines, g_errorLines, g_feedOpens;

/** @brief PsyCross stub. */
void PsyX_Log(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub: count the line that reports a missing device. */
void PsyX_Log_Info(const char* fmt, ...)
{
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	if (strstr(line, "no sound device")) g_noDeviceLines++;
}
/** @brief PsyCross stub: count the error line. */
void PsyX_Log_Error(const char* fmt, ...) { (void)fmt; g_errorLines++; }
/** @brief PsyCross stub: count the feeds opened. */
int PsyX_SPUFeed_Open(void) { g_feedOpens++; return 1; }
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Close(void) {}
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Prepare(void) {}
/** @brief PsyCross stub. */
void PsyX_SPUFeed_Push(const short* frames, int n) { (void)frames; (void)n; }
/** @brief PsyCross stub. */
void PsyX_XA_Init(void) {}

/* What one open and close must do. */
struct Case
{
	const char* what;
	const char* listed;
	const char* opened;
	int opens, contexts, closes, feeds, noDeviceLines, errorLines;
};

/** @brief Open and close the device once and compare the calls and log lines with the case.
 * @param c The case.
 * @return 0 when all agree, else 1. */
static int run_case(const Case& c)
{
	g_listed = c.listed;
	g_openedName = c.opened;
	g_opens = g_contexts = g_closes = g_feedOpens = g_noDeviceLines = g_errorLines = 0;
	PsyX_SPUAL_OpenDeviceAsync();
	for (int i = 0; i < 1000 && s_alState.load() == SPUAL_DEV_OPENING; i++)
		SDL_Delay(10);
	PsyX_SPUAL_OpenDeviceAsync();  // a finished attempt is not repeated
	SPUAL_DeviceClose();
	const bool ok = g_opens == c.opens && g_contexts == c.contexts && g_closes == c.closes &&
	                g_feedOpens == c.feeds && g_noDeviceLines == c.noDeviceLines && g_errorLines == c.errorLines;
	printf("%s: %s: opens %d contexts %d closes %d feeds %d no-device lines %d error lines %d\n",
	       ok ? "ok" : "FAIL", c.what, g_opens, g_contexts, g_closes, g_feedOpens, g_noDeviceLines, g_errorLines);
	return ok ? 0 : 1;
}

/** @brief Run the cases.
 * @return 0 when all pass. */
int main(void)
{
	SDL_setenv_unsafe("ALSOFT_DRIVERS", "null", 1);
	const Case cases[] = {
		{ "linked OpenAL, null driver", NULL, NULL, 0, 0, 0, 0, 1, 0 },
		{ "only the null device", "No Output\0", "No Output", 0, 0, 0, 0, 1, 0 },
		{ "only the null device, prefixed", "OpenAL Soft on No Output\0", "OpenAL Soft on No Output", 0, 0, 0, 0, 1, 0 },
		{ "empty list, default yields the null device", "\0", "No Output", 1, 0, 1, 0, 1, 0 },
		{ "empty list, default opens", "\0", "Speakers", 1, 1, 1, 1, 0, 0 },
		{ "empty list, default does not open", "\0", NULL, 1, 0, 0, 0, 0, 1 },
		{ "default yields the null device", "Speakers\0No Output\0", "No Output", 1, 0, 1, 0, 1, 0 },
		{ "a device", "Speakers\0", "Speakers", 1, 1, 1, 1, 0, 0 },
		{ "a device that does not open", "Speakers\0", NULL, 1, 0, 0, 0, 0, 1 },
	};
	int fail = 0;
	for (const Case& c : cases)
		fail += run_case(c);
	return fail ? 1 : 0;
}
