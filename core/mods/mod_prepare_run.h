/* core/mods/mod_prepare_run.h - one run of a mod's prepare step.
 *
 * A step owns everything its run reads: a copy of the inputs, their key, the
 * settings, a copy of the mod's object and a handle on each disc. It runs on the
 * conversion lane (mod_prepare.h), where one step runs at a time, and its
 * table refuses every input that the key does not cover. Its owner watches it,
 * asks it to stop, and takes the outcome or, when the mod does not return,
 * abandons it: its next call other than `cancelled` never returns, what it
 * wrote is no result, and the lane stays taken until its thread returns.
 * Engine-internal. */
#ifndef OPENPETE_MODS_MOD_PREPARE_RUN_H
#define OPENPETE_MODS_MOD_PREPARE_RUN_H

#include "mod_config.h"
#include "mod_config_edits.h"
#include "mod_prepare_store.h"
#include "openpete_mod_prepare.h"

/** How long a step that was asked to stop is waited for. */
#define OPENPETE_PREP_STOP_MS 2000

/** The mod's export. */
typedef int (*openpete_prep_step_fn)(const openpete_mod_prepare_api_t* api, openpete_mod_t* self);

/** Load a copy of a mod's object and return its openpete_mod_prepare, or NULL
 * with a reason of OPENPETE_PREP_WHY_MAX bytes. Runs on the lane's thread. */
typedef openpete_prep_step_fn (*openpete_prep_open_fn)(const char* mod_id, const char* path, int kind, char* why);

/** What a step runs. Texts are copied. */
typedef struct openpete_prep_step_desc {
    const openpete_prep_inputs_t* in;     /**< Copied. */
    openpete_prep_key_t*          key;    /**< Its key, from a lookup; the step takes it over. */
    openpete_mod_config_t*        config; /**< The settings the key was made from; the step takes it over. */
    const openpete_mod_edits_t*   edits;  /**< Settings of the key that config.toml does not hold yet, or NULL. Copied. */
    const char*                   log_tag;
    const char*                   object; /**< The object to copy. */
    int                           kind;   /**< Passed to @p open. */
    openpete_prep_open_fn         open;
} openpete_prep_step_desc_t;

/** A step, queued, running or ended. */
typedef struct openpete_prep_step openpete_prep_step_t;

/** What prepare steps did in this process. */
typedef struct openpete_prep_counts {
    int runs;       /**< Calls of a mod's openpete_mod_prepare. */
    int records;    /**< Runs that ended with a stored result. */
    int refusals;   /**< Refused calls. */
    int active_max; /**< The most steps that ran at one time. */
    int abandoned;  /**< Steps given up while the mod's code still ran. */
} openpete_prep_counts_t;

/** @brief Fill an inputs' settings from a config table, name by name.
 * @param cfg The table.
 * @param rows The settings, their names set; each value receives a text of its own or NULL.
 * @param n Their number. */
void openpete_prep_settings_fill(const openpete_mod_config_t* cfg, openpete_prep_setting_t* rows, int n);

/** @brief Free the values openpete_prep_settings_fill made.
 * @param rows The settings; each value becomes NULL.
 * @param n Their number. */
void openpete_prep_settings_drop(openpete_prep_setting_t* rows, int n);

/** @brief Queue a step on the conversion lane.
 * @param desc What to run; its key and config are taken over, also on failure.
 * @return The step, for openpete_prep_step_finish or openpete_prep_step_abandon; NULL when out of memory. */
openpete_prep_step_t* openpete_prep_step_start(const openpete_prep_step_desc_t* desc);

/** @brief Report whether a step has ended.
 * @param step The step.
 * @return 1 when it has. */
int openpete_prep_step_done(const openpete_prep_step_t* step);

/** @brief Report whether the lane has taken a step up; until then it waits for another mod's.
 * @param step The step.
 * @return 1 when it has. */
int openpete_prep_step_begun(const openpete_prep_step_t* step);

/** @brief Read what the mod last reported.
 * @param step The step.
 * @param done Receives the work done.
 * @param total Receives the whole work, 0 when it is unknown.
 * @param label Receives the mod's text, "" for none.
 * @param cap Size of @p label. */
void openpete_prep_step_progress(openpete_prep_step_t* step, uint64_t* done, uint64_t* total, char* label, size_t cap);

/** @brief Ask a step to stop; it then ends as cancelled unless it has ended.
 * @param step The step. */
void openpete_prep_step_cancel(openpete_prep_step_t* step);

/** @brief Cancel a step and give it up at once when none of the mod's code has begun to run.
 * @param step The step.
 * @return 1 when it is gone, 0 when it runs or has ended and stays the caller's. */
int openpete_prep_step_drop(openpete_prep_step_t* step);

/** @brief Take an ended step's outcome and free the step.
 * @param step The step; openpete_prep_step_done has returned 1.
 * @param out Receives a hit with the result's directory, or a failure, a change, a cancel or an error with its reason. */
void openpete_prep_step_finish(openpete_prep_step_t* step, openpete_prep_found_t* out);

/** @brief Give up a step whose mod does not return; its thread frees it if it ever does.
 *
 * The process then has to end through openpete_crash_terminate_now.
 * @param step The step. */
void openpete_prep_step_abandon(openpete_prep_step_t* step);

/** @brief Report whether an abandoned step still occupies the lane.
 * @return 1 while its thread has not returned. */
int openpete_prep_lane_blocked(void);

/** @brief Read the counts.
 * @param out Receives them. */
void openpete_prep_counts(openpete_prep_counts_t* out);

#endif /* OPENPETE_MODS_MOD_PREPARE_RUN_H */
