/* core/input/host_pad_slots.c - which connected gamepad drives which pad slot;
 * see host_pad_slots.h. */
#include "host_pad_slots.h"

#include "openpete_log.h"

#include "PsyX/PsyX_public.h"

/** @brief Return the first gamepad in SDL's enumeration that already has an open handle.
 *
 * SDL_GetGamepadFromID resolves only devices some caller has opened;
 * enumerated gamepads nobody opened are skipped.
 * @return the gamepad handle, or NULL when none is open. */
static SDL_Gamepad* host_first_gamepad(void)
{
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    SDL_Gamepad* found = NULL;
    if (ids) {
        for (int i = 0; i < n && !found; i++)
            found = SDL_GetGamepadFromID(ids[i]);
        SDL_free(ids);
    }
    return found;
}

/** @brief Resolve a joystick instance id to a gamepad handle, opening it into the table when nothing else has.
 *
 * A device already open (by PsyCross or an earlier call) returns its
 * existing handle. A device with no mapping is not a gamepad and returns
 * NULL. Otherwise the device is opened into the first free entry;
 * a full table or a failed open (logged) returns NULL.
 * @param owned the table of handles opened here.
 * @param id SDL joystick instance id.
 * @return the gamepad handle, or NULL. */
static SDL_Gamepad* host_gamepad_for_id(host_owned_pads_t* owned, SDL_JoystickID id)
{
    SDL_Gamepad* gp = SDL_GetGamepadFromID(id);
    if (gp) return gp;
    if (!SDL_IsGamepad(id)) return NULL;   /* no mapping: not a gamepad here */

    for (int i = 0; i < HOST_OWNED_PADS; i++)
        if (owned->pad[i].id == id && owned->pad[i].gp) return owned->pad[i].gp;

    for (int i = 0; i < HOST_OWNED_PADS; i++) {
        if (owned->pad[i].gp) continue;
        gp = SDL_OpenGamepad(id);
        if (!gp) {
            OPL_WARN_F("input", "could not open gamepad id=%u for a pad slot: %s",
                       (unsigned)id, SDL_GetError());
            return NULL;
        }
        owned->pad[i].id = id;
        owned->pad[i].gp = gp;
        return gp;
    }
    return NULL;
}

/** @brief Close the table's gamepad handles whose device is no longer enumerated.
 *
 * Keeps a replug from exhausting the HOST_OWNED_PADS table and leaving a
 * later slot unfillable.
 * @param owned the table of handles opened here.
 * @param ids the currently enumerated gamepad ids.
 * @param n the number of entries in ids. */
static void host_owned_prune(host_owned_pads_t* owned, const SDL_JoystickID* ids, int n)
{
    for (int i = 0; i < HOST_OWNED_PADS; i++) {
        if (!owned->pad[i].gp) continue;
        int live = 0;
        for (int k = 0; k < n; k++) if (ids[k] == owned->pad[i].id) { live = 1; break; }
        if (live) continue;
        SDL_CloseGamepad(owned->pad[i].gp);
        owned->pad[i].gp = NULL;
        owned->pad[i].id = 0;
    }
}

/* Documented at the declaration in host_pad_slots.h. */
void host_slot_gamepads(host_owned_pads_t* owned, SDL_Gamepad* out[OPENPETE_PAD_SLOTS])
{
    for (int i = 0; i < OPENPETE_PAD_SLOTS; i++) out[i] = NULL;

    SDL_Gamepad* p1 = (SDL_Gamepad*)PsyX_Pad_GetGamepad(0);
    if (!p1) p1 = host_first_gamepad();
    out[0] = p1;

    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    if (!ids) return;
    host_owned_prune(owned, ids, n);

    int slot = 1;
    for (int i = 0; i < n && slot < OPENPETE_PAD_SLOTS; i++) {
        SDL_Gamepad* gp = host_gamepad_for_id(owned, ids[i]);
        if (!gp || gp == p1) continue;
        int dup = 0;
        for (int k = 1; k < slot; k++) if (out[k] == gp) dup = 1;
        if (dup) continue;
        out[slot++] = gp;
    }
    SDL_free(ids);
}
