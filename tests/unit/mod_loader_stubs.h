/* tests/unit/mod_loader_stubs.h - what core/mods/mod_shader.c calls of the mod
 * loader and the renderer, for a test that links it alone: one enabled mod in
 * s_mod_dir, api pin 13, the SDK in s_sdk_dir, no prepare worker and no link
 * prefetch. Included once per test program. The crash breadcrumb is kept in
 * t_crumb_text. */
#ifndef OPENPETE_MOD_LOADER_STUBS_H
#define OPENPETE_MOD_LOADER_STUBS_H

#include "mod_files.h"
#include "mod_link_prefetch.h"
#include "mod_prepare.h"
#include "openpete_crash.h"
#include "openpete_mods.h"
#include "openpete_native_render.h"

#include <stdio.h>

OPENPETE_THREAD_LOCAL int openpete_mods_in_present;
static char s_mod_dir[512];
static const char *s_sdk_dir = "";
static const char *const k_mod_id = "stress";
static OPENPETE_THREAD_LOCAL char t_crumb_text[OPENPETE_CRASH_CRUMB_MAX];

/** @brief Keep the calling thread's breadcrumb.
 *
 * @param text The line. */
void openpete_crash_crumb_set(const char *text) { snprintf(t_crumb_text, sizeof t_crumb_text, "%s", text); }
/** @brief Empty the calling thread's breadcrumb. */
void openpete_crash_crumb_clear(void) { t_crumb_text[0] = 0; }

/** @brief Return the stress mod's id.
 *
 * @param self Unused.
 * @return "stress". */
const char *openpete_mods_id_of(openpete_mod_t *self) { (void)self; return k_mod_id; }
/** @brief Return the stress mod's directory.
 *
 * @param self Unused.
 * @return The directory. */
const char *openpete_mods_dir_of(openpete_mod_t *self) { (void)self; return s_mod_dir; }
static const char *s_made_dir; /* the directory of the mod's prepared files, NULL for none */
/** @brief Loader stub: the mod directory and s_made_dir. */
void openpete_mods_files_of(openpete_mod_t *self, openpete_mod_files_t *out) { (void)self; *out = (openpete_mod_files_t){ s_mod_dir, s_made_dir, s_made_dir != NULL }; }
/** @brief Return the staged SDK directory.
 *
 * @return s_sdk_dir. */
const char *openpete_mods_sdk_dir(void) { return s_sdk_dir; }
/** @brief Report every mod enabled.
 *
 * @param id Unused.
 * @return 1. */
int openpete_mods_is_enabled(const char *id) { (void)id; return 1; }
/** @brief Return a mod's load index.
 *
 * @param self Unused.
 * @return 0. */
int openpete_mods_load_index_of(openpete_mod_t *self) { (void)self; return 0; }
/** @brief Return a mod's api pin.
 *
 * @param self Unused.
 * @return 13. */
int openpete_mods_api_pin_of(openpete_mod_t *self) { (void)self; return 13; }
/** @brief Return the running game's id.
 *
 * @return "spyro-1". */
const char *game_get_id(void) { return "spyro-1"; }
/** @brief Return the toggle epoch.
 *
 * @return 0. */
unsigned openpete_mods_toggle_epoch(void) { return 0; }
/** @brief Open no guarded stretch: the test installs no guest-byte guard.
 *
 * @param mod_id Unused. */
void openpete_mods_guard_enter(const char *mod_id) { (void)mod_id; }
/** @brief Close no guarded stretch. */
void openpete_mods_guard_leave(void) {}
/** @brief Open no dispatch site.
 * @param ctx the site's kind.
 * @return the enclosing site, always NONE here. */
openpete_mods_site_t openpete_mods_site_open(openpete_mods_ctx ctx) {
    (void)ctx;
    const openpete_mods_site_t none = {OPENPETE_MODS_CTX_NONE, 0, 0, 0};
    return none;
}
/** @brief Close no dispatch site.
 * @param prev the value the open returned. */
void openpete_mods_site_close(openpete_mods_site_t prev) { (void)prev; }
/** @brief Accept the material tag-split arming.
 *
 * @param on Unused. */
void openpete_native_set_tag_split(int on) { (void)on; }

/** @brief Stub of the prepare worker's submit: queues nothing. */
mod_prep_job_t *mod_prep_submit(const char *tag, mod_prep_fn run, void *arg, void (*free_arg)(void *))
{
    (void)tag; (void)run; (void)arg; (void)free_arg;
    return NULL;
}
/** @brief Stub of the prepare worker's release. */
void mod_prep_release(mod_prep_job_t *job) { (void)job; }
/** @brief Stub of the link-cache prefetch's drop: no table is published. */
void openpete_mod_link_prefetch_drop(const char *path) { (void)path; }
/** @brief Stub of the link-cache prefetch's end: no table is published, so the counts are zero.
 *
 * @param out Receives zero counts; may be NULL.
 * @return 0. */
int openpete_mod_link_prefetch_end(openpete_mod_link_prefetch_stats_t *out)
{
    if (out) memset(out, 0, sizeof *out);
    return 0;
}

#endif
