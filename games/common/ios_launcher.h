// games/common/ios_launcher.h - the iOS start screen (ios_launcher.mm).
#pragma once
#include <string>
#include <vector>

/** @brief Show the start screen until the player taps Play.
 *
 * @param games Documents/Spyro Game, where disc images are kept.
 * @param saves Documents/Saves, the memory cards (card1.mcr, card2.mcr).
 * @param logs  Documents/Logs, one pair of logs per launch.
 * @return The disc image to boot (a .cue, .bin, .iso or .img in @p games). */
std::string openpete_ios_launcher_run(const std::string& games, const std::string& saves,
                                      const std::string& logs);

/** @brief The resolution picked on the start screen: "" for the config's own, else N (times the original raster) for --resolution. */
std::string openpete_ios_launcher_resolution();

/** @brief Flags and values for the other settings picked on the start screen (frame rate, supersampling, VSync, frame counter), none for a setting left on Auto. */
std::vector<std::string> openpete_ios_launcher_extra_args();
