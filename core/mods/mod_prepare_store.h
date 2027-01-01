/* core/mods/mod_prepare_store.h - where the results of mods' prepare steps live.
 *
 * A result is the set of files one run wrote for one key. The key covers the
 * inputs a mod declares: a version, files of the mod, settings and disc
 * images. Results stand in <root>/<mod id>/<game id>/:
 *
 *   <key16>-<n>/files/   what run n wrote; <key16> is the key's first 16 digits
 *   <key16>-<n>/unfinished  stands while the mod's code runs
 *   <key16>-<n>/record   the whole key and each file's path, size and SHA-256
 *   <key16>.failed       the reason the mod gave when it refused the key
 *   obj-<n>/             a copy of a mod's object that a run loaded
 *   .lock                held shared by every process that uses the directory
 *
 * and <root>/.discs keeps the hashes of disc images outside the library.
 *
 * The record is written last, in one step, and only when the key of the
 * inputs as they then are equals the key the run started from. A directory
 * without a sound record is not a result, so a process that ends at any
 * point leaves a whole result or none. Nothing is renamed or replaced: a second run
 * for a key takes the next number, and the highest number wins.
 *
 * At its first use of a directory a process deletes what nobody needs, when no
 * other process uses the directory. A run found unfinished then belongs to a
 * process that has ended: the mod's step crashed, or the game was closed
 * from outside. It becomes a remembered failure of its key. The process then
 * holds the lock shared until it ends, so what it selected stays. A file of a
 * newer format is neither used nor deleted, and a link is never followed.
 *
 * Every function may be called from any thread. Texts and results are copied
 * out. Engine-internal. */
#ifndef OPENPETE_MODS_PREPARE_STORE_H
#define OPENPETE_MODS_PREPARE_STORE_H

#include "openpete_paths.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Capacity of a reason, its NUL included. */
#define OPENPETE_PREP_WHY_MAX 512

/** The remembered reason of a run whose process ended before it. */
#define OPENPETE_PREP_STOPPED \
    "the game stopped while it made them, by a fault in the mod or because it was forced to close. To try again, " \
    "switch the mod on (off and on when it is on)"

/** Why a file is no input under any pattern, for a sentence about it. */
#define OPENPETE_PREP_NO_INPUT \
    "config.toml, whose settings `config` names, a name that starts with a dot or ends in ~, and a file more than 16 folders deep, is never an input"

/** A setting the mod declares. */
typedef struct openpete_prep_setting {
    const char* name;
    const char* value; /**< The value as text, or NULL when the setting is absent. */
} openpete_prep_setting_t;

/** A disc the mod declares. */
typedef struct openpete_prep_disc {
    const char* game;
    const char* image;  /**< The sector image itself, not its cue sheet, or NULL when the player lacks the game. */
    const char* sha256; /**< The hash the library recorded for the image, or NULL to have the store find it. */
} openpete_prep_disc_t;

/** What a result depends on. The arrays and texts belong to the caller. */
typedef struct openpete_prep_inputs {
    const char* root;     /**< The store's directory: openpete_paths_prepared_dir. */
    const char* mod_id;
    const char* game;     /**< The running game. */
    const char* mod_dir;
    const char* engine;   /**< The engine's version. Not in the key; a remembered failure holds for one version. */
    long long   version;
    const char* const* files; /**< Patterns below mod_dir: `*` and `?` within a name, `**` across directories. */
    int         file_count;   /**< 0 stands for every file under src/. */
    const char* object;       /**< The object that will run, when it was not built from the present src/, else NULL. Its hash joins the files'. */
    const openpete_prep_setting_t* settings;
    int         setting_count;
    const openpete_prep_disc_t* discs;
    int         disc_count;
    int         verify;       /**< Hash a result's files before this process first uses it. */
} openpete_prep_inputs_t;

/** Never hash a disc image: OPENPETE_PREP_UNKNOWN when its hash is not known from an earlier read. */
#define OPENPETE_PREP_NO_DISC_READ 1u
/** Pass over a remembered failure. */
#define OPENPETE_PREP_RETRY 2u
/** Read no file: the hash of each comes from this process's last reading of it, by any call without this flag.
 * OPENPETE_PREP_UNKNOWN when a file's size or time is another now, or lay within 2 s of that reading, since an edit
 * within one step of the file system's clock leaves the time as it was. */
#define OPENPETE_PREP_NO_FILE_READ 4u
/** Look for no result and no failure: the outcome is a miss with the key. */
#define OPENPETE_PREP_KEY_ONLY 8u

/** How a long call is watched. A NULL pointer to one stands for all zeros. */
typedef struct openpete_prep_ctl {
    int (*cancelled)(void* user);                              /**< Nonzero stops the call; may be NULL. */
    void (*progress)(void* user, uint64_t done, uint64_t total); /**< Bytes hashed; may be NULL. */
    void*    user;
    unsigned flags;                                            /**< OPENPETE_PREP_*. */
} openpete_prep_ctl_t;

/** How a call ended. */
typedef enum openpete_prep_state {
    OPENPETE_PREP_HIT = 0,   /**< A whole result stands in `dir`. */
    OPENPETE_PREP_MISS,      /**< No result; a run is needed. */
    OPENPETE_PREP_FAILED,    /**< No result, and the mod refused these inputs before: `why`. */
    OPENPETE_PREP_CHANGED,   /**< The inputs changed during the run; its files are gone. */
    OPENPETE_PREP_UNKNOWN,   /**< A hash is needed that OPENPETE_PREP_NO_DISC_READ or OPENPETE_PREP_NO_FILE_READ forbids to make. */
    OPENPETE_PREP_CANCELLED,
    OPENPETE_PREP_ERROR,     /**< The disk or an input could not be read or written: `why`. Never remembered. */
} openpete_prep_state_t;

/** A key with the hashes behind it. Immutable. */
typedef struct openpete_prep_key openpete_prep_key_t;

/** The outcome of a lookup or of a finished run; released with openpete_prep_found_free. */
typedef struct openpete_prep_found {
    openpete_prep_state_t state;
    openpete_prep_key_t*  key;                     /**< NULL when the inputs could not be read. */
    char                  dir[OPENPETE_PATH_MAX];  /**< On a hit the directory that holds the outputs, else "". */
    char                  why[OPENPETE_PREP_WHY_MAX];
    char**                outputs;                 /**< On a hit the outputs' paths below `dir`, sorted; else NULL. */
    int                   output_count;
    char                  digest[65];              /**< On a hit a hash of every output's path, size and content; else "". Equal files give an equal digest, whatever inputs made them. */
} openpete_prep_found_t;

/** @brief Copy inputs with everything they point at, for a job that outlives its caller's tables.
 * @param in The inputs.
 * @return The copy, for openpete_prep_inputs_free. */
openpete_prep_inputs_t* openpete_prep_inputs_copy(const openpete_prep_inputs_t* in);

/** @brief Free a copy openpete_prep_inputs_copy made.
 * @param in The copy, or NULL. */
void openpete_prep_inputs_free(openpete_prep_inputs_t* in);

/** @brief Report whether a path may name an output: relative, `/` between names, each name valid on every platform.
 *
 * Refused are an empty path or name, `.` and `..`, a character Windows keeps for itself
 * (`\ : * ? " < > |` and control characters), a name that ends in a dot or a
 * space, a Windows device name with or without an extension, and bytes that are not UTF-8.
 * @param rel The path.
 * @return 1 when it may, else 0. */
int openpete_prep_path_ok(const char* rel);

/** @brief Return a key's 64 hex digits.
 * @param key The key.
 * @return The digits, valid as long as the key. */
const char* openpete_prep_key_hex(const openpete_prep_key_t* key);

/** @brief Look up a file of the mod in a key.
 * @param key The key.
 * @param rel The file, relative to the mod's directory.
 * @param sha Receives the hash of its content on 1.
 * @return 1 when the key covers it, 0 when it is declared and was absent, -1 when nothing declares it,
 *         -2 when no pattern can (OPENPETE_PREP_NO_INPUT). */
int openpete_prep_key_file(const openpete_prep_key_t* key, const char* rel, uint8_t sha[32]);

/** @brief Look up a disc in a key.
 * @param key The key.
 * @param game The game.
 * @param sectors Receives the image's sectors of 2352 bytes on 1.
 * @param sha Receives the image's hash on 1, 64 hex digits and a NUL.
 * @return 1 when the player has it, 0 when it is declared and absent, -1 when it is not declared. */
int openpete_prep_key_disc(const openpete_prep_key_t* key, const char* game, uint32_t* sectors, char sha[65]);

/** @brief Compute the key and look for its result.
 *
 * It can hash disc images and, with `verify`, a whole result, so the sim
 * thread uses openpete_prep_lookup_start. The first call for a mod and game
 * cleans their directory and takes its lock.
 * @param in The inputs.
 * @param ctl How it is watched, or NULL.
 * @param out Receives the outcome: a hit, a miss, a failure, unknown, cancelled or an error. */
void openpete_prep_lookup(const openpete_prep_inputs_t* in, const openpete_prep_ctl_t* ctl, openpete_prep_found_t* out);

/** @brief Hash the names, sizes and times of the files the patterns match, without reading one.
 * @param in The inputs.
 * @param out Receives 64 hex digits and a NUL, equal while no file was written, added or removed. */
void openpete_prep_files_stamp(const openpete_prep_inputs_t* in, char out[65]);

/** @brief Release what an outcome holds.
 * @param found The outcome; its key and its outputs become NULL. */
void openpete_prep_found_free(openpete_prep_found_t* found);

/** A lookup on the lookup thread. */
typedef struct openpete_prep_job openpete_prep_job_t;

/** @brief Start a lookup on the lookup thread, which serves lookups in order and nothing else.
 * @param in The inputs, copied.
 * @param flags OPENPETE_PREP_*.
 * @return The job, for openpete_prep_lookup_finish; NULL when out of memory. */
openpete_prep_job_t* openpete_prep_lookup_start(const openpete_prep_inputs_t* in, unsigned flags);

/** @brief Report whether a lookup has ended, and how far it is.
 * @param job The job.
 * @param done Receives the bytes hashed of the disc or the result hashed last; may be NULL.
 * @param total Receives its size, 0 when nothing was hashed yet; may be NULL.
 * @return 1 when it has ended. */
int openpete_prep_lookup_done(const openpete_prep_job_t* job, uint64_t* done, uint64_t* total);

/** @brief Ask a lookup to stop; it ends as cancelled unless it already has an outcome.
 *
 * mod_prep_shutdown waits for the lookup that runs, so its owner cancels it first.
 * @param job The job. */
void openpete_prep_lookup_cancel(openpete_prep_job_t* job);

/** @brief Give up a job, which is cancelled when it still runs, and take its outcome.
 * @param job The job, or NULL.
 * @param out Receives the outcome of an ended job, cancelled for any other; may be NULL. */
void openpete_prep_lookup_finish(openpete_prep_job_t* job, openpete_prep_found_t* out);

/** A run's new, incomplete result. */
typedef struct openpete_prep_run openpete_prep_run_t;

/** @brief Claim a directory for a run's outputs and mark it unfinished, before any of the mod's code runs.
 * @param in The inputs.
 * @param key Their key.
 * @param why Receives the reason on NULL, OPENPETE_PREP_WHY_MAX bytes.
 * @return The run, for openpete_prep_run_finish or openpete_prep_run_drop; NULL when nothing can be written. */
openpete_prep_run_t* openpete_prep_run_begin(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, char* why);

/** @brief Write one whole output, flushed to the device; a second write of a path replaces the first.
 * @param run The run; its threads may write at the same time.
 * @param rel The output's path (openpete_prep_path_ok).
 * @param data The content.
 * @param size Its size.
 * @param why Receives the reason on failure, OPENPETE_PREP_WHY_MAX bytes.
 * @return 0, -1 on a failed write, or -2 when the path is refused or taken by another output; the run cannot succeed after either. */
int openpete_prep_run_write(openpete_prep_run_t* run, const char* rel, const void* data, uint64_t size, char* why);

/** @brief Turn a run's files into a result when the inputs are still those of its key, and free the run.
 *
 * The run's mark goes first: none of the mod's code runs any more, so an end
 * of the process from here on is no crash of the mod. On any outcome but a hit
 * the run's directory is deleted.
 * @param run The run; none of its threads writes any more.
 * @param now The inputs as they are now, the settings read again.
 * @param ctl How it is watched, or NULL.
 * @param out Receives a hit, changed, cancelled or an error. */
void openpete_prep_run_finish(openpete_prep_run_t* run, const openpete_prep_inputs_t* now, const openpete_prep_ctl_t* ctl,
                              openpete_prep_found_t* out);

/** @brief Say that a run which goes on is no reason to take the end of the process for a crash.
 * @param run The run. */
void openpete_prep_run_unmark(openpete_prep_run_t* run);

/** @brief Delete a run's directory, its mark first, and free the run.
 * @param run The run, or NULL; none of its threads writes any more. */
void openpete_prep_run_drop(openpete_prep_run_t* run);

/** @brief Remember that the mod refused these inputs, until a run for them succeeds.
 * @param in The inputs.
 * @param key Their key.
 * @param text The reason for the player.
 * @return 0, or -1 when it could not be written. */
int openpete_prep_failure_save(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, const char* text);

/** @brief Forget the failure remembered for a key, so that the next start runs the step again.
 * @param in The inputs.
 * @param key Their key. */
void openpete_prep_failure_forget(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key);

/** @brief Create a directory for a copy of the mod's object; a later process deletes it.
 * @param in The inputs.
 * @param key Their key.
 * @param dir Receives the directory, OPENPETE_PATH_MAX bytes.
 * @param why Receives the reason on failure, OPENPETE_PREP_WHY_MAX bytes.
 * @return 0, or -1. */
int openpete_prep_object_dir(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, char* dir, char* why);

/** @brief Return how many disc images this process has read to hash them.
 * @return The number. */
int openpete_prep_disc_hashes(void);

/** @brief Delete everything stored for one mod and game.
 *
 * The caller has made sure that this process uses none of it. A copy of the
 * mod's object that is still loaded can stay on Windows, for a later clean.
 * @param root The store's directory.
 * @param mod_id The mod, installed or not.
 * @param game The game.
 * @return 0 when no result is left, 1 when another process or a run of this one uses it, -1 when something could not be deleted. */
int openpete_prep_remove(const char* root, const char* mod_id, const char* game);

/** Receives what one mod and game take: the ids are the names of their directories. */
typedef void (*openpete_prep_size_fn)(void* user, const char* mod_id, const char* game, uint64_t bytes);

/** @brief Add up the sizes of everything stored, mod by mod and game by game, without opening a file.
 *
 * A mod and game with nothing but empty files, a lock or copies of the mod's
 * object are left out, and so is a link.
 * @param root The store's directory; one that is missing holds nothing.
 * @param row Called once for each mod and game, in no order.
 * @param user Passed to @p row. */
void openpete_prep_sizes(const char* root, openpete_prep_size_fn row, void* user);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MODS_PREPARE_STORE_H */
