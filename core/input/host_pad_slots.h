/* core/input/host_pad_slots.h - which connected gamepad drives which pad slot. */
#ifndef OPENPETE_HOST_PAD_SLOTS_H
#define OPENPETE_HOST_PAD_SLOTS_H

#include "openpete_input_log.h"   /* OPENPETE_PAD_SLOTS */

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Gamepads openpete opened for slots 1-3.
 *
 * SDL_GetGamepadFromID resolves only devices somebody has already OPENED as a
 * gamepad, and PsyCross opens at most its own two. A third and fourth
 * controller are therefore invisible to enumeration until opened here - the
 * slots stay empty with the devices sitting right there. openpete owns these
 * handles because it owns those slots; PsyCross's own are never closed here. */
#define HOST_OWNED_PADS 8
typedef struct {
    struct { SDL_JoystickID id; SDL_Gamepad* gp; } pad[HOST_OWNED_PADS];
} host_owned_pads_t;

/** @brief Fill out with the gamepad handle that drives each pad slot.
 *
 * Slot 0 is the gamepad PsyCross holds as the game's player 1, so the host's
 * menus, hotkeys and binding capture read the pad the game obeys. PsyCross
 * gives a reconnected pad its old slot while SDL may list it behind another,
 * so SDL's order does not name player 1. While PsyCross holds none (before
 * the game runs, or with that pad unplugged) slot 0 is the first open gamepad
 * of SDL's enumeration.
 *
 * Slots 1 .. OPENPETE_PAD_SLOTS - 1 take the remaining gamepads in SDL's
 * order. A device nobody has opened is opened here, and handles opened here
 * whose device has left are closed first. When SDL_GetGamepads fails only
 * slot 0 is filled. The order is stable for a fixed device set but not across
 * a replug.
 * @param owned the caller's table of the handles opened here, zero at first.
 * @param out receives one handle per slot; NULL marks an unfilled slot. */
void host_slot_gamepads(host_owned_pads_t* owned, SDL_Gamepad* out[OPENPETE_PAD_SLOTS]);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_HOST_PAD_SLOTS_H */
