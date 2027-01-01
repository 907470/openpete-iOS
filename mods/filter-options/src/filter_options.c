/**
 * @file filter_options.c
 * @brief filter-options: which of the mod's filters draws which surfaces, by
 *        the player's settings.
 *
 * The engine calls the entry point when the mod is loaded and again after
 * each Apply in the Mods tab, so reading the settings here is enough. The
 * slider is not read at all: the shaders have it by `params` in mod.toml.
 */

#include <openpete_mod_api.h>

/**
 * @brief Mod entry point: hand the chosen look to the surfaces that are switched on.
 * @param api  The engine's function table.
 * @param self This mod's handle.
 * @return 0; a look that is no filter of the mod is refused by the engine
 *         with a line in the log, and `any` of mod.toml stays.
 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    char look[16];
    api->config_str(self, "look.style", "soft", look, sizeof look);
    const char* ground = api->config_bool(self, "where.ground", 1) ? look : "none";       /* "none" is hard squares */
    const char* others = api->config_bool(self, "where.characters", 1) ? look : "none";

    api->texture_filter_set(self, OP_CHAN_TERRAIN, ground);
    api->texture_filter_set(self, -1, others);             /* every other kind of surface */
    api->log(self, OP_MOD_LOG_INFO, "filter-options: %s on the ground, %s on everything else", ground, others);
    return 0;
}
