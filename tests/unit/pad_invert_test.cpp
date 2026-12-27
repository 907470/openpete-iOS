/* tests/unit/pad_invert_test.cpp - an inverted stick axis over its whole range.
 *
 * SDL reports an axis from -32768 to 32767, so the negative end has no
 * negation in 16 bits. A virtual gamepad is set to both ends, to the value
 * beside each and to rest, and the pad decode's bytes are read with the left
 * stick's axes inverted and the right stick's as they are.
 *
 * PsyX_pad.cpp is compiled into this TU; its other PsyCross dependencies are
 * stubbed. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"  // warning-ratchet: PsyCross source compiled in unchanged
#pragma GCC diagnostic ignored "-Wunused-variable"   // warning-ratchet: PsyCross source compiled in unchanged; a counter its loop shadows
#include "../../third_party/PsyCross/src/pad/PsyX_pad.cpp"
#pragma GCC diagnostic pop

#include <stdio.h>

/** @brief PsyCross stub. */
void PsyX_Log(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
void PsyX_Log_Info(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
void PsyX_Log_Warning(const char* fmt, ...) { (void)fmt; }
/** @brief PsyCross stub. */
void PsyX_Log_Error(const char* fmt, ...) { (void)fmt; }
PsyXControllerMapping g_cfg_controllerMapping;
PsyXKeyboardMapping g_cfg_keyboardMapping;
int g_activeKeyboardControllers = 0;
extern "C" { int g_padCommEnable = 0; }

static int s_fail;

/** @brief Set all four stick axes to one value and check the inverted and the plain bytes. */
static void check(SDL_Joystick* js, SDL_Gamepad* gp, int value, int inverted, int plain)
{
    for (int a = SDL_GAMEPAD_AXIS_LEFTX; a <= SDL_GAMEPAD_AXIS_RIGHTY; a++)
        SDL_SetJoystickVirtualAxis(js, a, (Sint16)value);
    SDL_UpdateJoysticks();
    unsigned short bits = 0;
    unsigned char axes[4] = { 0, 0, 0, 0 };   /* RX, RY, LX, LY */
    PsyX_Pad_DecodeGamepad(gp, &bits, axes);
    const int want[4] = { plain, plain, inverted, inverted };
    for (int i = 0; i < 4; i++)
    {
        if (axes[i] == want[i]) continue;
        s_fail++;
        printf("FAIL axis at %d: byte %d is %d, want %d\n", value, i, axes[i], want[i]);
    }
}

int main(void)
{
    if (!SDL_Init(SDL_INIT_GAMEPAD))
    {
        printf("FAIL SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    SDL_Gamepad* gp = id ? SDL_OpenGamepad(id) : NULL;
    if (!gp)
    {
        printf("FAIL no virtual gamepad: %s\n", SDL_GetError());
        return 1;
    }
    PsyXControllerMapping& m = g_cfg_controllerMapping;
    m = PsyXControllerMapping{};
    const int inv = CONTROLLER_MAP_FLAG_AXIS | CONTROLLER_MAP_FLAG_INVERSE;
    m.gc_axis_left_x  = SDL_GAMEPAD_AXIS_LEFTX | inv;
    m.gc_axis_left_y  = SDL_GAMEPAD_AXIS_LEFTY | inv;
    m.gc_axis_right_x = SDL_GAMEPAD_AXIS_RIGHTX | CONTROLLER_MAP_FLAG_AXIS;
    m.gc_axis_right_y = SDL_GAMEPAD_AXIS_RIGHTY | CONTROLLER_MAP_FLAG_AXIS;

    SDL_Joystick* js = SDL_GetGamepadJoystick(gp);
    check(js, gp, 0, 128, 128);
    check(js, gp, 32767, 1, 255);
    check(js, gp, -32767, 255, 1);
    check(js, gp, -32768, 255, 0);

    SDL_CloseGamepad(gp);
    SDL_Quit();
    printf(s_fail ? "pad_invert_test: FAILED\n" : "pad_invert_test: ok\n");
    return s_fail != 0;
}
