// core/mods/mod_host_control.h - the api 13 host-control entries and the
// engine hooks that serve them (core/mods/mod_host_control.c).
#pragma once

#include "openpete_mod_api.h"
#include "openpete_thread_roles.h"

#ifdef __cplusplus
extern "C" {
#endif

struct knob_desc;

/** @brief Install the registry's write observer, writer clock and save filter, and build the handle table from the rows registered so far.
 *
 * Called once at mod init, after the game module added its rows. */
void openpete_mods_hc_init(void);

/** @brief Queue the restore of a disabled mod's host-control writes; the drain runs it after the requests the mod's toggle-off hook queued.
 * @param mod The mod just disabled. */
void openpete_mods_hc_on_disable(openpete_mod_t *mod);

/** @brief Drop a mod's host hook, at a strip of its registrations (hot reload, unload).
 * @param mod The mod. */
void openpete_mods_hc_remove_owner(openpete_mod_t *mod);

/** @brief Run every enabled mod's host hook once, each inside a host-hook dispatch site; the host loop calls it once per iteration after the request drain. */
void openpete_mods_host_hooks_run(void) OP_REQUIRES(sim);

/** @brief The settings writer's filter (knob_save_filter_fn): name the player's value of a row on which a mod's write stands.
 * @param k The row.
 * @param num Receives the player's number.
 * @param str Receives the player's text, KNOB_STR_MAX bytes.
 * @return 0 when no mod's write stands on the row, 1 when the player's value was written out, -1 when the player set none this session. */
int openpete_mods_hc_player_value(const struct knob_desc *k, double *num, char *str);

/** @brief Resolve a retired control id to the id that replaced it.
 * @param id The id a mod asked for.
 * @return The replacement, or @p id itself. */
const char *openpete_mods_hc_alias(const char *id);

/** @brief Log the host-control engagement counters at exit when any call was made. */
void openpete_mods_hc_report(void);

/** @brief See openpete_mod_api::register_host_hook. @param self The mod. @param fn The callback. @return 0 or -1. */
int openpete_mods_hc_register_host_hook(openpete_mod_t *self, openpete_mod_host_fn fn);
/** @brief See openpete_mod_api::host_control_count. @param self The mod. @return The count or -1. */
int openpete_mods_hc_count(openpete_mod_t *self);
/** @brief See openpete_mod_api::host_control_info_at. @param self The mod. @param i The handle. @param out The description. @return 0 or -1. */
int openpete_mods_hc_info_at(openpete_mod_t *self, int i, openpete_mod_host_control_t *out);
/** @brief See openpete_mod_api::host_control_find. @param self The mod. @param id The id. @return The handle or -1. */
openpete_mod_hc_t openpete_mods_hc_find(openpete_mod_t *self, const char *id);
/** @brief See openpete_mod_api::host_control_get_num. @param self The mod. @param h The handle. @param out The value. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_get_num(openpete_mod_t *self, openpete_mod_hc_t h, double *out);
/** @brief See openpete_mod_api::host_control_get_str. @param self The mod. @param h The handle. @param buf The text. @param cap Its size. @return The length or -1. */
int openpete_mods_hc_get_str(openpete_mod_t *self, openpete_mod_hc_t h, char *buf, uint32_t cap);
/** @brief See openpete_mod_api::host_control_set_num. @param self The mod. @param h The handle. @param v The value. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_set_num(openpete_mod_t *self, openpete_mod_hc_t h, double v);
/** @brief See openpete_mod_api::host_control_set_str. @param self The mod. @param h The handle. @param v The token or text. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_set_str(openpete_mod_t *self, openpete_mod_hc_t h, const char *v);
/** @brief Decide whether a call with an effect on the presentation alone counts from the calling context, as a write of such a row does; a mod with `runahead = "pure"` is warned once.
 *
 * @param self The calling mod.
 * @return 1 when it counts; 0 in a tick that is discarded or replayed; -1 in
 *         a shutdown hook or a save-record callback. */
int openpete_mods_hc_effect_gate(openpete_mod_t *self);
/** @brief See openpete_mod_api::host_control_fire. @param self The mod. @param h The handle. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_fire(openpete_mod_t *self, openpete_mod_hc_t h);
/** @brief See openpete_mod_api::host_control_ready. @param self The mod. @param h The handle. @return 1, 0 or -1. */
int openpete_mods_hc_ready(openpete_mod_t *self, openpete_mod_hc_t h);
/** @brief See openpete_mod_api::host_control_token. @param self The mod. @param h The handle. @param i The token index. @param buf The token. @param cap Its size. @return The length or -1. */
int openpete_mods_hc_token(openpete_mod_t *self, openpete_mod_hc_t h, int i, char *buf, uint32_t cap);
/** @brief See openpete_mod_api::camlock_pose_get. @param self The mod. @param out The pose. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_camlock_pose_get(openpete_mod_t *self, openpete_mod_cam_pose_t *out);
/** @brief See openpete_mod_api::camlock_pose_set. @param self The mod. @param p The pose. @return 0, -1 or OPENPETE_MOD_ERR_UNSUPPORTED. */
int openpete_mods_hc_camlock_pose_set(openpete_mod_t *self, const openpete_mod_cam_pose_t *p);
/** @brief See openpete_mod_api::freecam_pose_get. @param self The mod. @param cpu The tick hook's CPU or NULL. @param out The pose. @return 0 or -1. */
int openpete_mods_hc_freecam_pose_get(openpete_mod_t *self, CPUState *cpu, openpete_mod_cam_pose_t *out);
/** @brief See openpete_mod_api::freecam_pose_set. @param self The mod. @param p The pose. @return 0 or -1. */
int openpete_mods_hc_freecam_pose_set(openpete_mod_t *self, const openpete_mod_cam_pose_t *p);

#ifdef __cplusplus
}
#endif
