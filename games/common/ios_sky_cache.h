// games/common/ios_sky_cache.h - makes the launcher's level-dome cache (domes.bin) on iOS.
//
// The engine's own launcher writes the cache when a disc is ingested; the iOS start screen
// boots with --disc and never runs that job. This runs it on a background thread for one game's
// disc: hash the disc's .bin, then launcher_cache_update. Join it before the game boots.
#ifndef OPENPETE_IOS_SKY_CACHE_H
#define OPENPETE_IOS_SKY_CACHE_H

#include <string>

// Starts (or restarts for another disc) the job for a game id and disc path. A job already
// running for the same game and disc is left alone. Safe to call from the main thread.
void ios_sky_cache_start(const std::string& gameId, const std::string& discPath);

// Blocks until any job has finished. Call before the game boots.
void ios_sky_cache_wait();

// The path of the game's domes.bin when the cache holds one, else "".
std::string ios_sky_cache_domes_path(const std::string& gameId);

// Bumped each time a job finishes, so the sky view can reload.
int ios_sky_cache_generation();

// The display name of a level id ("Artisans"-style label from the game's level table), or the id.
std::string ios_sky_level_display(const std::string& gameId, const std::string& levelId);

#endif
