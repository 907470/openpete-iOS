/**
 * @file openpete_mod_prepare.h
 * @brief The prepare step's API: generate a mod's files from the player's discs.
 *
 * No engine runs a prepare step while #OPENPETE_MOD_PREPARE_API_VERSION is 0,
 * and the header is then not staged into the SDK.
 *
 * A mod whose manifest has a `[prepare]` block exports
 * ::openpete_mod_prepare. The engine calls it before
 * `openpete_mod_entry` when the mod has no complete result for its present
 * inputs, and keeps what it writes outside the mod's folder. The calls take
 * a table of their own, ::openpete_mod_prepare_api_t, which holds nothing that
 * reads, hooks or draws into the running game. An entry that openpete_mod_api_t
 * has too keeps its name and type here.
 *
 * The inputs are those the `[prepare]` block declares. A call that asks for
 * another file, config key or game is refused, logs the manifest key to
 * extend, and makes the run fail even if ::openpete_mod_prepare returns 0.
 *
 * Every entry may be called from threads the mod starts inside
 * ::openpete_mod_prepare. The mod joins them before it returns.
 */

#ifndef OPENPETE_MOD_PREPARE_H
#define OPENPETE_MOD_PREPARE_H

#include "openpete_mod_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The prepare API version this header describes; 0 while no engine runs a prepare step. */
#define OPENPETE_MOD_PREPARE_API_VERSION 0u

/** @brief `file_read`'s result for a declared file that does not exist. */
#define OPENPETE_MOD_PREPARE_ABSENT (-3)

/** @brief What `disc_info` reports about a disc image. */
typedef struct openpete_mod_disc_info {
    uint32_t struct_size;  /**< sizeof(openpete_mod_disc_info_t) at the mod's compile time; set by the caller. */
    uint32_t sector_count; /**< Sectors in the image, 2352 bytes each. */
    char     sha256[72];   /**< SHA-256 of the image: 64 lowercase hex digits, then NULs. */
} openpete_mod_disc_info_t;

/** @brief The engine's function table for a prepare step; entries are appended, never moved, retyped or removed. */
typedef struct openpete_mod_prepare_api {
    uint32_t api_version; /**< The engine's #OPENPETE_MOD_PREPARE_API_VERSION; compare with `<`, never `!=`. */
    uint32_t struct_size; /**< sizeof(openpete_mod_prepare_api_t) in the engine. */

    /** @name Shared with openpete_mod_api_t
     * @{ */
    /** @brief Log a line under the mod's id, as `api->log`. */
    void (*log)(openpete_mod_t* self, int level, const char* fmt, ...);
    /** @brief Read a bool of a declared config key, as `api->config_bool`. */
    int (*config_bool)(openpete_mod_t* self, const char* key, int def);
    /** @brief Read an integer of a declared config key, as `api->config_int`. */
    int64_t (*config_int)(openpete_mod_t* self, const char* key, int64_t def);
    /** @brief Read a float of a declared config key, as `api->config_float`. */
    double (*config_float)(openpete_mod_t* self, const char* key, double def);
    /** @brief Copy a string of a declared config key, as `api->config_str`. */
    int (*config_str)(openpete_mod_t* self, const char* key, const char* def, char* buf, int cap);
    /** @brief Return the running game's id, as `api->game_id`. */
    const char* (*game_id)(openpete_mod_t* self);
    /** @brief Whether the player has a declared game, as `api->game_installed`. */
    int (*game_installed)(openpete_mod_t* self, const char* game);
    /** @brief Read one raw sector of a declared game's disc, as `api->read_sector`. */
    int (*read_sector)(openpete_mod_t* self, const char* game, uint32_t lba, uint8_t* buf);
    /** @} */

    /** @name Inputs
     * @{ */
    /**
     * @brief Read consecutive raw sectors of a declared game's disc.
     * @param game An `OPENPETE_MOD_GAME_*` id.
     * @param lba First sector, counted from the start of the image.
     * @param count Number of sectors.
     * @param buf Receives `count * 2352` bytes.
     * @return 0, or -1 when the call is refused or any sector cannot be read.
     */
    int (*read_sectors)(openpete_mod_t* self, const char* game, uint32_t lba, uint32_t count, uint8_t* buf);
    /**
     * @brief Read a file of the mod that a `files` pattern matches.
     * @param rel Path relative to the mod's folder, with forward slashes.
     * @param buf Receives the first @p cap bytes, or NULL to query the length.
     * @param cap Size of @p buf.
     * @return The file's length in bytes, #OPENPETE_MOD_PREPARE_ABSENT when a
     *         declared file does not exist, or -1 when the call is refused or
     *         the read fails.
     */
    int64_t (*file_read)(openpete_mod_t* self, const char* rel, void* buf, uint64_t cap);
    /**
     * @brief Report the size and the SHA-256 of a declared game's disc image.
     * @param out `out->struct_size` must be `sizeof(openpete_mod_disc_info_t)`.
     * @return 0, or -1 when the call is refused or the game has no disc.
     */
    int (*disc_info)(openpete_mod_t* self, const char* game, openpete_mod_disc_info_t* out);
    /** @} */

    /** @name Output and progress
     * @{ */
    /**
     * @brief Write one whole output file, creating its parent directories.
     * @param rel Path relative to the result, with forward slashes. An
     *            absolute path, a `..` component, a name Windows reserves and
     *            a name that differs from another output's in case alone are
     *            refused.
     * @return 0, or -1 on a refusal or a failed write, after which the run fails.
     */
    int (*output_write)(openpete_mod_t* self, const char* rel, const void* data, uint64_t size);
    /**
     * @brief Report how far the run is.
     * @param done Work done, out of @p total; 0 of 0 when the amount is unknown.
     * @param label Short text for the player, or NULL.
     */
    void (*progress)(openpete_mod_t* self, uint64_t done, uint64_t total, const char* label);
    /** @brief Return 1 once the engine wants the run to stop; the mod then returns nonzero soon. */
    int (*cancelled)(openpete_mod_t* self);
    /** @brief Record the reason the player is shown when the run fails; the first one is kept. */
    void (*fail)(openpete_mod_t* self, const char* fmt, ...);
    /** @} */
} openpete_mod_prepare_api_t;

/**
 * @brief The mod's prepare step, which the mod defines and the engine calls.
 * @param api The prepare table, valid until the call returns.
 * @param self The run's handle, for the calls of @p api alone.
 * @return 0 when every output is written, nonzero on failure.
 */
int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_PREPARE_H */
