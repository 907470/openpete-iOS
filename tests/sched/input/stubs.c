/* stubs.c - what core/input/host_input.c links against in the host-input
 * harness: SDL's device reads and PsyCross's decoders answer from the
 * calling thread's sample number (input_pattern.h), four gamepads are
 * attached, no variable but the synthetic pad's is set, and a call the publish, sample and latch
 * paths do not make fails the schedule. SDL itself is not linked. */
#include "input_pattern.h"
#include "op_sched.h"

#include "openpete_config.h"
#include "openpete_env_rows.h"
#include "openpete_fiber.h"
#include "openpete_host_mouse.h"
#include "openpete_input_lock.h"
#include "openpete_input_log.h"
#include "openpete_keymap.h"
#include "openpete_log.h"
#include "openpete_pace_log.h"
#include "openpete_paths.h"
#include "openpete_rumble.h"
#include "openpete_stick_response.h"
#include "openpete_time.h"

#include "PsyX/PsyX_public.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

__thread unsigned hi_sample;
int hi_synth;

/* ---- engine and PsyCross state host_input.c reads or writes ---- */

unsigned openpete_frame;
static _Atomic unsigned s_frame_published;
SDL_AtomicInt openpete_vbl;
unsigned short g_PsyX_Pad_InputOverride;
int g_PsyX_Pad_OverrideActive;
unsigned char g_PsyX_Pad_AnalogOverride[4];
PsyX_Pad_StickMapFn g_PsyX_Pad_StickMap;

void openpete_frame_set(unsigned frame)
{
    openpete_frame = frame;
    atomic_store_explicit(&s_frame_published, frame, memory_order_relaxed);
}
unsigned openpete_frame_published(void) { return atomic_load_explicit(&s_frame_published, memory_order_relaxed); }

op_time_t op_now(void) { return (op_time_t)hi_sample * 1000; }
const char *op_envrow_get(const char *name) { return hi_synth && !strcmp(name, "OPENPETE_INPUT_SYNTH") ? "1" : NULL; }
const char *openpete_config_env(const char *name) { (void)name; return NULL; }
int openpete_input_lock_active(void) { return 0; }
int openpete_host_mouse_accepting(void) { return 1; }
unsigned char openpete_stick_byte_current(int value) { return (unsigned char)((value + 32768) >> 8); }
int openpete_keymap_action_bound(openpete_action_t a) { (void)a; return 0; }
void openpete_logf(openpete_log_level_t level, const char *subsystem, const char *fmt, ...)
{
    (void)level; (void)subsystem; (void)fmt;
}
void openpete_pace_input_edge(int64_t sample_ns, unsigned seq, uint16_t bits, uint16_t bits_delta, int analog_delta)
{
    (void)sample_ns; (void)seq; (void)bits; (void)bits_delta; (void)analog_delta;
}

void openpete_host_mouse_producer_read(openpete_mouse_state_t *out)
{
    out->px = out->py = out->win_w = out->win_h = (float)hi_sample;
    out->buttons = hi_sample;
    out->in_window = (uint8_t)hi_sample;
}

/* ---- device reads ---- */

const bool *SDL_GetKeyboardState(int *numkeys)
{
    static __thread bool keys[SDL_SCANCODE_COUNT];
    memset(keys, (int)(hi_sample & 1u), sizeof keys);
    *numkeys = SDL_SCANCODE_COUNT;
    return keys;
}
SDL_Keymod SDL_GetModState(void) { return (SDL_Keymod)hi_sample; }

/** @brief Return the made-up handle of gamepad id; no code under test dereferences one.
 * @param id Instance id, 1 .. OPENPETE_PAD_SLOTS.
 * @return The handle. */
static SDL_Gamepad *pad_handle(SDL_JoystickID id) { return (SDL_Gamepad *)(uintptr_t)id; }

SDL_JoystickID *SDL_GetGamepads(int *count)
{
    SDL_JoystickID *ids = malloc(sizeof *ids * (OPENPETE_PAD_SLOTS + 1));
    if (!ids) abort();
    for (int i = 0; i < OPENPETE_PAD_SLOTS; i++) ids[i] = (SDL_JoystickID)(i + 1);
    ids[OPENPETE_PAD_SLOTS] = 0;
    *count = OPENPETE_PAD_SLOTS;
    return ids;
}
void SDL_free(void *mem) { free(mem); }
SDL_Gamepad *SDL_GetGamepadFromID(SDL_JoystickID id) { return pad_handle(id); }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *gamepad) { return (SDL_JoystickID)(uintptr_t)gamepad; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *gamepad) { (void)gamepad; return (SDL_GamepadType)hi_sample; }
bool SDL_GetGamepadButton(SDL_Gamepad *gamepad, SDL_GamepadButton button)
{
    (void)gamepad; (void)button;
    return hi_sample & 1u;
}
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *gamepad, SDL_GamepadAxis axis)
{
    (void)gamepad;
    return hi_raw_axis(hi_sample, (int)axis);
}
void *PsyX_Pad_GetGamepad(int slot) { return slot == 0 ? pad_handle(1) : NULL; }

/** @brief Write one slot's decoded pad for the calling thread's sample.
 * @param slot Pad slot.
 * @param out_bits Receives the bits.
 * @param out_axes Receives the axes. */
static void decode(int slot, unsigned short *out_bits, unsigned char out_axes[4])
{
    *out_bits = hi_bits(hi_sample, slot);
    for (int i = 0; i < 4; i++) out_axes[i] = hi_axis(hi_sample, i);
}
void PsyX_Pad_DecodeP1(unsigned short *out_bits, unsigned char out_axes[4]) { decode(0, out_bits, out_axes); }
void PsyX_Pad_DecodeGamepad(void *gamepad, unsigned short *out_bits, unsigned char out_axes[4])
{
    decode((int)(uintptr_t)gamepad - 1, out_bits, out_axes);
}

/* ---- calls outside the paths under test ---- */

#define UNREACHED(ret, call, value) ret call { sched_fail("stub reached: %s", __func__); return value; }
#pragma GCC diagnostic ignored "-Wunused-parameter"  // warning-ratchet: a stub that only fails has no use for its parameters
UNREACHED(int, openpete_keymap_action_down_via(openpete_action_t a, int s, const openpete_keymap_reader_t *r), 0)
UNREACHED(int, openpete_keymap_action_axis_raw_via(openpete_action_t a, int s, const openpete_keymap_reader_t *r), 0)
UNREACHED(int, openpete_exe_dir(char *out, size_t cap), -1)
UNREACHED(int, openpete_paths_user_config_dir(char *out, size_t cap, int create), -1)
void openpete_paths_join(char *out, size_t cap, const char *dir, const char *leaf) { sched_fail("stub reached"); }
void openpete_rumble_set_test_device(unsigned instance_id) { sched_fail("stub reached"); }
UNREACHED(int, PsyX_Pad_P1Ready(void), 0)
UNREACHED(unsigned short, PsyX_Pad_GetLastP1Bits(void), 0)
void PsyX_Pad_GetLastP1Analog(unsigned char out_axes[4]) { sched_fail("stub reached"); }
UNREACHED(int, SDL_AddGamepadMappingsFromFile(const char *file), -1)
UNREACHED(SDL_JoystickID, SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *desc), 0)
void SDL_CloseGamepad(SDL_Gamepad *gamepad) { sched_fail("stub reached"); }
UNREACHED(bool, SDL_CloseIO(SDL_IOStream *context), false)
void SDL_GUIDToString(SDL_GUID guid, char *psz, int cb) { sched_fail("stub reached"); }
UNREACHED(const char *, SDL_GetError(void), "")
UNREACHED(SDL_GamepadAxis, SDL_GetGamepadAxisFromString(const char *str), SDL_GAMEPAD_AXIS_INVALID)
UNREACHED(SDL_GamepadButton, SDL_GetGamepadButtonFromString(const char *str), SDL_GAMEPAD_BUTTON_INVALID)
UNREACHED(char *, SDL_GetGamepadMappingForGUID(SDL_GUID guid), NULL)
UNREACHED(const char *, SDL_GetHint(const char *name), NULL)
UNREACHED(SDL_IOStatus, SDL_GetIOStatus(SDL_IOStream *context), SDL_IO_STATUS_ERROR)
UNREACHED(SDL_GUID, SDL_GetJoystickGUIDForID(SDL_JoystickID id), (SDL_GUID){0})
UNREACHED(const char *, SDL_GetJoystickNameForID(SDL_JoystickID id), NULL)
UNREACHED(SDL_JoystickID *, SDL_GetJoysticks(int *count), NULL)
UNREACHED(SDL_MouseButtonFlags, SDL_GetMouseState(float *x, float *y), 0)
UNREACHED(bool, SDL_GetPathInfo(const char *path, SDL_PathInfo *info), false)
UNREACHED(const char *, SDL_GetPlatform(void), "")
UNREACHED(SDL_IOStream *, SDL_IOFromFile(const char *file, const char *mode), NULL)
UNREACHED(bool, SDL_IsGamepad(SDL_JoystickID id), false)
UNREACHED(bool, SDL_IsJoystickVirtual(SDL_JoystickID id), false)
UNREACHED(SDL_Gamepad *, SDL_OpenGamepad(SDL_JoystickID id), NULL)
UNREACHED(SDL_Joystick *, SDL_OpenJoystick(SDL_JoystickID id), NULL)
UNREACHED(size_t, SDL_ReadIO(SDL_IOStream *context, void *ptr, size_t size), 0)
UNREACHED(bool, SDL_RumbleJoystick(SDL_Joystick *j, Uint16 low, Uint16 high, Uint32 ms), false)
void SDL_SetEventEnabled(Uint32 type, bool enabled) { sched_fail("stub reached"); }
UNREACHED(bool, SDL_SetHintWithPriority(const char *name, const char *value, SDL_HintPriority priority), false)
UNREACHED(bool, SDL_SetJoystickVirtualAxis(SDL_Joystick *joystick, int axis, Sint16 value), false)
UNREACHED(bool, SDL_SetJoystickVirtualButton(SDL_Joystick *joystick, int button, bool down), false)
UNREACHED(SDL_InitFlags, SDL_WasInit(SDL_InitFlags flags), 0)
UNREACHED(int, SDL_strcmp(const char *a, const char *b), 0)
UNREACHED(size_t, SDL_strlcpy(char *dst, const char *src, size_t maxlen), 0)
UNREACHED(size_t, SDL_strlen(const char *str), 0)
UNREACHED(int, SDL_strncasecmp(const char *a, const char *b, size_t maxlen), 0)
UNREACHED(int, SDL_strncmp(const char *a, const char *b, size_t maxlen), 0)
UNREACHED(char *, SDL_strstr(const char *haystack, const char *needle), NULL)
