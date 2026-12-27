/* tests/unit/host_pad_slots_test.c - the gamepad of each pad slot.
 *
 * Two of SDL's virtual joysticks stand in for the pads, and the stub of
 * PsyX_Pad_GetGamepad for the pad the game takes as player 1. SDL lists a
 * reconnected pad behind the one that stayed, while the game gives it its old
 * slot back: that is the case where SDL's order and the game's differ. */
#include "host_pad_slots.h"

#include <stdarg.h>
#include <stdio.h>

static SDL_Gamepad* s_game_p1;     /* the game's player 1 */
void* PsyX_Pad_GetGamepad(int slot) { return slot == 0 ? s_game_p1 : NULL; }
void openpete_logf(int level, const char* sub, const char* fmt, ...) { (void)level; (void)sub; (void)fmt; }

static int s_fail;

/** @brief Attach a virtual gamepad and return its instance id, 0 on failure. */
static SDL_JoystickID plug(const char* name) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = name;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    SDL_UpdateJoysticks();
    return id;
}

/** @brief Check the device of slots 0 and 1, 0 for an empty slot, and that no later slot has one. */
static void slots(const char* what, SDL_JoystickID s0, SDL_JoystickID s1) {
    static host_owned_pads_t owned;
    SDL_Gamepad* gp[OPENPETE_PAD_SLOTS];
    host_slot_gamepads(&owned, gp);
    const SDL_JoystickID want[OPENPETE_PAD_SLOTS] = { s0, s1 };
    for (int i = 0; i < OPENPETE_PAD_SLOTS; i++) {
        const SDL_JoystickID got = gp[i] ? SDL_GetGamepadID(gp[i]) : 0;
        if (got == want[i]) continue;
        s_fail++;
        printf("FAIL %s: slot %d holds device %u, want %u\n", what, i, (unsigned)got, (unsigned)want[i]);
    }
}

int main(void) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        printf("FAIL SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int real = 0;
    SDL_free(SDL_GetGamepads(&real));
    if (real) {
        printf("host_pad_slots_test: SKIP, %d gamepad(s) are connected to this machine\n", real);
        SDL_Quit();
        return 77;
    }
    const SDL_JoystickID a = plug("pad A"), b = plug("pad B");
    if (!a || !b) {
        printf("FAIL no virtual joystick: %s\n", SDL_GetError());
        return 1;
    }
    s_game_p1 = SDL_OpenGamepad(a);
    slots("two pads", a, b);

    SDL_CloseGamepad(s_game_p1);
    s_game_p1 = NULL;
    SDL_DetachVirtualJoystick(a);
    SDL_UpdateJoysticks();
    slots("player 1 unplugged", b, 0);

    const SDL_JoystickID a2 = plug("pad A");
    s_game_p1 = SDL_OpenGamepad(a2);
    slots("player 1 back", a2, b);

    SDL_CloseGamepad(s_game_p1);
    s_game_p1 = NULL;
    SDL_Quit();
    printf(s_fail ? "host_pad_slots_test: FAILED\n" : "host_pad_slots_test: ok\n");
    return s_fail != 0;
}
