/**
 * @file openpete_mod_prepare.h
 * @brief The prepare step's API: generate a mod's files from the player's discs.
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
 * another file, config key or game is refused, and the log names the manifest
 * key to extend. `files` and `discs` replace their defaults: a mod that names
 * another game's disc and reads the running game's too names both.
 *
 * No pattern of `files` matches a name that starts with a dot or ends in `~`,
 * which editors use for files of their own, unless it ends in `.c`, or a file
 * more than 16 folders deep. `file_read` refuses such a path. The pattern `**`
 * takes in `config.toml` and `mod.toml`, so that every setting is an input.
 *
 * The step runs before the game starts or, for a mod that is switched on and
 * for a declared config key that changes, beside the running game on a thread
 * of its own. The changed key is saved, and the mod reloaded, when the files
 * for its new value are there; until then, and when the step fails, the mod
 * keeps its old files and settings.
 *
 * A call that fails makes the run fail, whatever ::openpete_mod_prepare
 * returns: a refused one, one with a null pointer where data is needed, a
 * read past the disc's end, a write the disk does not take. The log has one
 * line for the first failed call of each entry and one with their number. An
 * absent file and a game the player does not have are answers, not failures.
 *
 * The step runs in a copy of the mod's object, and the mod itself is loaded
 * separately afterwards: a variable the step sets is not set in the entry,
 * and a library is not found beside the object. Load one by its full path,
 * which starts with `mod_dir`.
 *
 * Every entry may be called from threads the mod starts inside
 * ::openpete_mod_prepare. The mod joins them before it returns: a call after
 * the return, from any thread, is undefined.
 *
 * The player can skip a step or quit the game. `cancelled` then returns 1,
 * and the step has 2 seconds to return. After that it is given up: every
 * call but `cancelled` keeps the thread that makes it and does not return,
 * what was written is deleted, and the game goes on beside whatever the step
 * still does. Ask `cancelled` at least once a second, on every thread, and
 * return #OPENPETE_MOD_PREPARE_RETRY then; the engine ignores the value of a
 * cancelled step.
 *
 * The same happens when the game is asked to end from outside: its window or
 * console is closed, Windows logs off or shuts down, or it gets SIGINT, SIGTERM
 * or SIGHUP. The next start runs the step again.
 *
 * If the game ends while the step runs by a crash, by `exit` or by force, the
 * mod stays off at the next start with a line that says so, until one of its
 * inputs changes or the player switches it on in the Mods tab, which runs the
 * step again. With `required = false` it enters without files until then, and
 * the player switches it off and on.
 */

#ifndef OPENPETE_MOD_PREPARE_H
#define OPENPETE_MOD_PREPARE_H

#include "openpete_mod_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The prepare API version this header describes. A higher one always comes with a higher #OPENPETE_MOD_API_VERSION, the number a manifest's `api` asks for. */
#define OPENPETE_MOD_PREPARE_API_VERSION 1u

/** @name What openpete_mod_prepare returns
 * @{ */
#define OPENPETE_MOD_PREPARE_DONE   0 /**< Every output is written. */
#define OPENPETE_MOD_PREPARE_FAILED 1 /**< It cannot be done with these inputs. The step runs again once an input or the openpete version changes. */
#define OPENPETE_MOD_PREPARE_RETRY  2 /**< It could not be done now, for example for lack of memory. The step runs again at the next start. */
/** @} */

/** @brief `file_read`'s result for a declared file that does not exist. */
#define OPENPETE_MOD_PREPARE_ABSENT (-3)

/** @brief What `disc_info` reports about a disc image. */
typedef struct openpete_mod_disc_info {
    uint32_t struct_size;  /**< Set to sizeof(openpete_mod_disc_info_t) by the caller; receives the bytes this engine filled. */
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
     * @brief Return the full path of the mod's own folder, to load a library from it or to delete files an older version of the mod wrote there.
     *
     * A file read through this path is not an input: read data with
     * `file_read`, which makes the files again when the file changes. The
     * folder's `data` is the one `data_dir` of openpete_mod_api_t returns.
     * @return An absolute path without a slash at the end, valid until the step returns.
     */
    const char* (*mod_dir)(openpete_mod_t* self);
    /**
     * @brief Read consecutive raw sectors of a declared game's disc.
     * @param game An `OPENPETE_MOD_GAME_*` id.
     * @param lba First sector, counted from the start of the image.
     * @param count Number of sectors.
     * @param buf Receives `count * 2352` bytes.
     * @return 0, or -1 when the player does not have the game or the call fails.
     */
    int (*read_sectors)(openpete_mod_t* self, const char* game, uint32_t lba, uint32_t count, uint8_t* buf);
    /**
     * @brief Read a file of the mod that a `files` pattern matches.
     * @param rel Path relative to the mod's folder, with forward slashes.
     * @param buf Receives the first @p cap bytes, or NULL to query the length.
     * @param cap Size of @p buf.
     * @return The file's length in bytes, #OPENPETE_MOD_PREPARE_ABSENT when a
     *         declared file does not exist, or -1 when the call is refused,
     *         also for a name no pattern matches (above), or the read fails.
     */
    int64_t (*file_read)(openpete_mod_t* self, const char* rel, void* buf, uint64_t cap);
    /**
     * @brief Report the size and the SHA-256 of a declared game's disc image.
     * @param out `out->struct_size` must be `sizeof(openpete_mod_disc_info_t)`.
     *            A field that a newer header has and this engine does not know
     *            becomes 0.
     * @return 0, or -1 when the player does not have the game or the call fails.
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
    /** @brief Return 1 once the engine wants the run to stop; the step then has 2 seconds to return #OPENPETE_MOD_PREPARE_RETRY. */
    int (*cancelled)(openpete_mod_t* self);
    /** @brief Record the reason the player is shown when the run fails; the first one is kept. */
    void (*fail)(openpete_mod_t* self, const char* fmt, ...);
    /** @} */
} openpete_mod_prepare_api_t;

/**
 * @brief The mod's prepare step, which the mod defines and the engine calls.
 * @param api The prepare table, valid until the call returns.
 * @param self The run's handle, for the calls of @p api alone.
 * @return #OPENPETE_MOD_PREPARE_DONE, #OPENPETE_MOD_PREPARE_FAILED or
 *         #OPENPETE_MOD_PREPARE_RETRY. Every other value is reserved and
 *         counts as #OPENPETE_MOD_PREPARE_FAILED.
 */
int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_PREPARE_H */
