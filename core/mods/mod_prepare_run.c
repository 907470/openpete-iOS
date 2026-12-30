/* core/mods/mod_prepare_run.c - one run of a mod's prepare step
 * (mod_prepare_run.h). The openpete_mod_t a mod's prepare step receives is the
 * step itself, never the mod's row in the loader's table: that row moves while
 * mods load, and a step outlives nothing it points at. */
#include "mod_prepare_run.h"

#include "../host/sha256.h"
#include "mod_prepare.h"
#include "openpete_atomic_file.h"
#include "openpete_crash.h"
#include "openpete_disc_trace.h"
#include "openpete_disc_image.h"
#include "openpete_log.h"

#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Bytes one read of a disc image asks for. */
#define DISC_CHUNK (512u * DISC_IMAGE_RAW_SECTOR)

/* The failed calls of one entry in a run: the first is logged when it is
 * made, the rest are counted. */
typedef struct { const char* call; int n; } step_fault_t;
#define FAULT_ENTRIES 16

struct openpete_prep_step {
    openpete_prep_inputs_t* in;
    openpete_prep_key_t*    key;
    openpete_mod_config_t*  config;
    openpete_mod_edits_t    edits;    /* settings of the key that config.toml does not hold yet */
    char*                   object;
    char                    log_tag[96];
    char                    mod_dir[OPENPETE_PATH_MAX]; /* the mod's folder as an absolute path */
    int                     kind;
    openpete_prep_open_fn   open;
    openpete_prep_run_t*    run;      /* set while the mod runs */
    disc_image_t**          discs;    /* one per declared disc, opened at its first read */
    SDL_Mutex*              mx;       /* run, discs, label, faults, why, refused, broken */
    char                    label[96];
    step_fault_t            faults[FAULT_ENTRIES];
    char                    why[OPENPETE_PREP_WHY_MAX];     /* the mod's first `fail` */
    char                    refused[OPENPETE_PREP_WHY_MAX]; /* the first refused call: it repeats for the key */
    char                    broken[OPENPETE_PREP_WHY_MAX];  /* the first call that failed for another reason */
    _Atomic uint64_t        done, total;
    _Atomic int             cancel;
    _Atomic int             begun;    /* the lane has taken it up */
    _Atomic int             closed;   /* abandoned: every call but `cancelled` keeps its thread */
    _Atomic int             changed;  /* a file is not what the key says */
    _Atomic int             holds;    /* the owner's and the lane's */
    openpete_prep_found_t   out;      /* written before the job reads as done */
    mod_prep_job_t*         job;
};

static _Atomic int s_runs, s_records, s_refusals, s_active, s_active_max, s_abandoned;

/** @brief Return the step behind the handle a mod passes back. */
static openpete_prep_step_t* step_of(openpete_mod_t* self) { return (openpete_prep_step_t*)(void*)self; }

/** @brief Return the step a call belongs to, or keep the calling thread for good when the step was abandoned.
 *
 * The step's code would otherwise go on beside the running game with the
 * results of failed calls. The process ends without waiting for the thread
 * (openpete_mods_prepare_abandoned). No lock is held here.
 * @return The step, or NULL without a handle. */
static openpete_prep_step_t* step_enter(openpete_mod_t* self) {
    while (self && atomic_load(&step_of(self)->closed)) SDL_Delay(1000);
    return self ? step_of(self) : NULL;
}

/** @brief Write a reason into one of a step's texts unless one stands there.
 * @param s The step.
 * @param slot Its why, refused or broken.
 * @param fmt printf format. */
__attribute__((format(printf, 3, 4)))
static void note(openpete_prep_step_t* s, char* slot, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    SDL_LockMutex(s->mx);
    if (!slot[0]) vsnprintf(slot, OPENPETE_PREP_WHY_MAX, fmt, ap);
    SDL_UnlockMutex(s->mx);
    va_end(ap);
}

/** @brief Fail the run for a call, whatever the step returns: log the entry's first failed call and count the others.
 * @param s The step.
 * @param slot Its refused, for a call that fails again for the same key, or broken.
 * @param call The entry the mod called.
 * @param fmt printf format of what is wrong, which follows the entry's name. */
__attribute__((format(printf, 4, 5)))
static void fault(openpete_prep_step_t* s, char* slot, const char* call, const char* fmt, ...) {
    char text[OPENPETE_PREP_WHY_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (slot == s->refused) atomic_fetch_add(&s_refusals, 1);
    int i = 0;
    SDL_LockMutex(s->mx);
    while (i < FAULT_ENTRIES - 1 && s->faults[i].call && strcmp(s->faults[i].call, call) != 0) i++;
    s->faults[i].call = call;
    const int first = s->faults[i].n++ == 0;
    SDL_UnlockMutex(s->mx);
    if (first) OPL_ERROR_F(s->log_tag, "%s %s", call, text);
    note(s, slot, "%s %s", call, text);
}

/** @brief Log how often each entry failed that failed more than once. */
static void faults_report(const openpete_prep_step_t* s) {
    for (int i = 0; i < FAULT_ENTRIES && s->faults[i].call; i++)
        if (s->faults[i].n > 1) OPL_ERROR_F(s->log_tag, "%s failed %d times in this run", s->faults[i].call, s->faults[i].n);
}

/** @brief Refuse a call that asks for an input the manifest does not declare.
 * @param s The step.
 * @param call The entry.
 * @param what What it asked for.
 * @param row The [prepare] key that would declare it. */
static void refuse(openpete_prep_step_t* s, const char* call, const char* what, const char* row) {
    fault(s, s->refused, call, "asked for \"%s\", which `%s` in the mod's [prepare] does not list", what, row);
}

/** @brief Fail the run for a call without an argument it needs, such as the result of a failed allocation. */
static void missing(openpete_prep_step_t* s, const char* call) {
    fault(s, s->broken, call, "was called with a null pointer");
}

/* ---- the table ----------------------------------------------------------- */

/** @brief api->log for a step: the line goes out under the mod's tag. */
static void step_log(openpete_mod_t* self, int level, const char* fmt, ...) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return;
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt ? fmt : "", ap);
    va_end(ap);
    if (level < OPL_TRACE || level > OPL_ERROR) level = OPL_INFO;
    openpete_logf((openpete_log_level_t)level, s->log_tag, "%s", msg);
}

/** @brief Report whether a config key may be read, refusing it when the manifest does not declare it. */
static int key_declared(openpete_mod_t* self, const char* call, const char* key) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return 0;
    if (!key) {
        missing(s, call);
        return 0;
    }
    for (int i = 0; i < s->in->setting_count; i++)
        if (strcmp(s->in->settings[i].name, key) == 0) return 1;
    refuse(s, call, key, "config");
    return 0;
}

/** @brief api->config_bool for a step. */
static int step_config_bool(openpete_mod_t* self, const char* key, int def) {
    return key_declared(self, "config_bool", key) ? openpete_mod_config_bool(step_of(self)->config, key, def) : def;
}

/** @brief api->config_int for a step. */
static int64_t step_config_int(openpete_mod_t* self, const char* key, int64_t def) {
    return key_declared(self, "config_int", key) ? openpete_mod_config_int(step_of(self)->config, key, def) : def;
}

/** @brief api->config_float for a step. */
static double step_config_float(openpete_mod_t* self, const char* key, double def) {
    return key_declared(self, "config_float", key) ? openpete_mod_config_float(step_of(self)->config, key, def) : def;
}

/** @brief api->config_str for a step. */
static int step_config_str(openpete_mod_t* self, const char* key, const char* def, char* buf, int cap) {
    const int ok = key_declared(self, "config_str", key);
    return openpete_mod_config_str(ok ? step_of(self)->config : NULL, key, def, buf, cap);
}

/** @brief api->game_id for a step. */
static const char* step_game_id(openpete_mod_t* self) {
    const openpete_prep_step_t* s = step_enter(self);
    return s ? s->in->game : "";
}

/** @brief api->mod_dir for a step: the mod's own folder, not the one the object's copy stands in. */
static const char* step_mod_dir(openpete_mod_t* self) {
    const openpete_prep_step_t* s = step_enter(self);
    return s ? s->mod_dir : "";
}

/** @brief Look up a disc, refusing one the manifest does not declare.
 * @param self The step.
 * @param call The entry, for the refusal.
 * @param game The game.
 * @param sectors Receives the image's sectors on 1.
 * @param sha Receives its hash on 1.
 * @return 1, or 0 when the call is refused or the player has no disc of the game. */
static int disc_declared(openpete_mod_t* self, const char* call, const char* game, uint32_t* sectors, char sha[65]) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return 0;
    if (!game) {
        missing(s, call);
        return 0;
    }
    const int have = openpete_prep_key_disc(s->key, game, sectors, sha);
    if (have < 0) refuse(s, call, game, "discs");
    return have > 0;
}

/** @brief api->game_installed for a step. */
static int step_game_installed(openpete_mod_t* self, const char* game) {
    uint32_t sectors;
    char sha[65];
    return disc_declared(self, "game_installed", game, &sectors, sha);
}

/** @brief Return the step's own handle on a declared disc, opening it at the first read. */
static disc_image_t* step_disc(openpete_prep_step_t* s, const char* game) {
    disc_image_t* img = NULL;
    SDL_LockMutex(s->mx);
    for (int i = 0; i < s->in->disc_count && !img; i++) {
        if (strcmp(s->in->discs[i].game, game) != 0 || !s->in->discs[i].image) continue;
        if (!s->discs[i])
            s->discs[i] = disc_image_open(s->in->discs[i].image, DISC_READ_DIRECT, OPENPETE_DISC_TAG_NONE);
        img = s->discs[i];
    }
    SDL_UnlockMutex(s->mx);
    return img;
}

/** @brief Read sectors for one of the two entries that do.
 *
 * A game without a disc fails the call alone, since the key says so. A NULL
 * buffer, a range past the image's end and a failed read also fail the run.
 * @param self The step.
 * @param call The entry.
 * @return 0, or -1. */
static int read_range(openpete_mod_t* self, const char* call, const char* game, uint32_t lba, uint32_t count,
                      uint8_t* buf) {
    uint32_t sectors;
    char sha[65];
    if (!disc_declared(self, call, game, &sectors, sha)) return -1;
    openpete_prep_step_t* s = step_of(self);
    if (!buf) {
        missing(s, call);
        return -1;
    }
    if (lba > sectors || count > sectors - lba) {
        fault(s, s->refused, call, "asked for %u sectors from %u, but the disc of %s has %u", count, lba, game, sectors);
        return -1;
    }
    disc_image_t* img = step_disc(s, game);
    uint64_t off = (uint64_t)lba * DISC_IMAGE_RAW_SECTOR, left = (uint64_t)count * DISC_IMAGE_RAW_SECTOR;
    while (img && left > 0) {
        (void)step_enter(self);
        const size_t n = left < DISC_CHUNK ? (size_t)left : DISC_CHUNK;
        if (disc_image_read_bytes(img, off, buf, n, OPENPETE_DISC_TAG_NONE) < 0) break;
        off += n;
        buf += n;
        left -= n;
    }
    if (img && left == 0) return 0;
    fault(s, s->broken, call, "could not read the disc image of %s", game);
    return -1;
}

/** @brief api->read_sectors for a step. */
static int step_read_sectors(openpete_mod_t* self, const char* game, uint32_t lba, uint32_t count, uint8_t* buf) {
    return read_range(self, "read_sectors", game, lba, count, buf);
}

/** @brief api->read_sector for a step. */
static int step_read_sector(openpete_mod_t* self, const char* game, uint32_t lba, uint8_t* buf) {
    return read_range(self, "read_sector", game, lba, 1, buf);
}

/** @brief api->disc_info: what the key holds about a disc, zeros for what this engine does not know. */
static int step_disc_info(openpete_mod_t* self, const char* game, openpete_mod_disc_info_t* out) {
    openpete_mod_disc_info_t info = { 0 };
    char sha[65];
    if (!disc_declared(self, "disc_info", game, &info.sector_count, sha)) return -1;
    openpete_prep_step_t* s = step_of(self);
    if (!out || out->struct_size < sizeof info.struct_size) {
        fault(s, s->broken, "disc_info", "was called without a struct whose struct_size is set");
        return -1;
    }
    const size_t room = out->struct_size, known = room < sizeof info ? room : sizeof info;
    memcpy(info.sha256, sha, sizeof sha);
    info.struct_size = (uint32_t)known;
    memset(out, 0, room);
    memcpy(out, &info, known);
    return 0;
}

/** @brief Copy a file's start into a buffer and hash the whole file.
 * @param path The file.
 * @param buf Receives the first @p cap bytes; may be NULL.
 * @param cap Size of @p buf.
 * @param sha Receives the hash.
 * @return The file's length, or -1 when it does not open or a read fails. */
static int64_t read_hashed(const char* path, uint8_t* buf, uint64_t cap, uint8_t sha[32]) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    static const size_t CHUNK = 64u * 1024u;
    uint8_t* chunk = (uint8_t*)malloc(CHUNK);
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    uint64_t len = 0;
    size_t n;
    while (chunk && (n = fread(chunk, 1, CHUNK, f)) > 0) {
        openpete_sha256_update(&hc, chunk, n);
        if (buf && len < cap) memcpy(buf + len, chunk, n < cap - len ? n : (size_t)(cap - len));
        len += n;
    }
    const int ok = chunk && !ferror(f);
    fclose(f);
    free(chunk);
    openpete_sha256_final(&hc, sha);
    return ok ? (int64_t)len : -1;
}

/** @brief api->file_read: a declared file, whose content must still be what the key was made from. */
static int64_t step_file_read(openpete_mod_t* self, const char* rel, void* buf, uint64_t cap) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return -1;
    if (!rel) {
        missing(s, "file_read");
        return -1;
    }
    uint8_t want[32], got[32];
    const int have = openpete_prep_key_file(s->key, rel, want);
    if (have == 0) return OPENPETE_MOD_PREPARE_ABSENT;
    if (have == -2) {
        fault(s, s->refused, "file_read", "asked for \"%s\", but " OPENPETE_PREP_NO_INPUT, rel);
        return -1;
    }
    if (have < 0) {
        refuse(s, "file_read", rel, "files");
        return -1;
    }
    char path[OPENPETE_PATH_MAX];
    if (snprintf(path, sizeof path, "%s/%s", s->in->mod_dir, rel) >= (int)sizeof path) {
        fault(s, s->broken, "file_read", "cannot read \"%s\": its path is too long", rel);
        return -1;
    }
    const int64_t len = read_hashed(path, (uint8_t*)buf, cap, got);
    if (len >= 0 && memcmp(want, got, sizeof got) == 0) return len;
    atomic_store(&s->changed, 1);
    return -1;
}

/** @brief api->output_write. */
static int step_output_write(openpete_mod_t* self, const char* rel, const void* data, uint64_t size) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return -1;
    if (!rel || (!data && size)) {
        missing(s, "output_write");
        return -1;
    }
    char why[OPENPETE_PREP_WHY_MAX] = "";
    if (!openpete_prep_path_ok(rel)) {
        fault(s, s->refused, "output_write", "refused \"%s\", which is no valid name for a file on every system", rel);
        return -1;
    }
    const int rc = openpete_prep_run_write(s->run, rel, data, size, why);
    if (rc != 0) fault(s, rc == -2 ? s->refused : s->broken, "output_write", "failed: %s", why);
    return rc == 0 ? 0 : -1;
}

/** @brief api->progress. */
static void step_progress(openpete_mod_t* self, uint64_t done, uint64_t total, const char* label) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return;
    atomic_store(&s->total, total);
    atomic_store(&s->done, done);
    SDL_LockMutex(s->mx);
    snprintf(s->label, sizeof s->label, "%s", label ? label : "");
    SDL_UnlockMutex(s->mx);
}

/** @brief api->cancelled: it also answers once the step was abandoned, so that one which asks late can still end. */
static int step_cancelled(openpete_mod_t* self) { return !self || atomic_load(&step_of(self)->cancel); }

/** @brief api->fail: the first text stays. */
static void step_fail(openpete_mod_t* self, const char* fmt, ...) {
    openpete_prep_step_t* s = step_enter(self);
    if (!s) return;
    char msg[OPENPETE_PREP_WHY_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt ? fmt : "", ap);
    va_end(ap);
    note(s, s->why, "%s", msg);
}

static const openpete_mod_prepare_api_t s_prepare_api = {
    .api_version = OPENPETE_MOD_PREPARE_API_VERSION,
    .struct_size = sizeof(openpete_mod_prepare_api_t),
    .log = step_log,
    .config_bool = step_config_bool,
    .config_int = step_config_int,
    .config_float = step_config_float,
    .config_str = step_config_str,
    .game_id = step_game_id,
    .mod_dir = step_mod_dir,
    .game_installed = step_game_installed,
    .read_sector = step_read_sector,
    .read_sectors = step_read_sectors,
    .file_read = step_file_read,
    .disc_info = step_disc_info,
    .output_write = step_output_write,
    .progress = step_progress,
    .cancelled = step_cancelled,
    .fail = step_fail,
};

/* ---- a run --------------------------------------------------------------- */

void openpete_prep_settings_fill(const openpete_mod_config_t* cfg, openpete_prep_setting_t* rows, int n) {
    for (int i = 0; i < n; i++) {
        char text[256];
        rows[i].value = openpete_mod_config_text(cfg, rows[i].name, text, sizeof text) ? SDL_strdup(text) : NULL;
    }
}

void openpete_prep_settings_drop(openpete_prep_setting_t* rows, int n) {
    for (int i = 0; i < n; i++) {
        SDL_free((void*)rows[i].value);
        rows[i].value = NULL;
    }
}

/** @brief The store's question whether a step was asked to stop (openpete_prep_ctl_t.cancelled). */
static int ctl_cancelled(void* user) {
    const openpete_prep_step_t* s = (const openpete_prep_step_t*)user;
    return atomic_load(&s->cancel) || atomic_load(&s->closed);
}

/** @brief Set a step's outcome without a result.
 * @param s The step.
 * @param state The state.
 * @param why The reason. */
static void step_end(openpete_prep_step_t* s, openpete_prep_state_t state, const char* why) {
    s->out.state = state;
    snprintf(s->out.why, sizeof s->out.why, "%s", why);
}

/** @brief Take a step's run, so that an owner who abandons the step leaves it alone.
 * @return The run. */
static openpete_prep_run_t* step_run_take(openpete_prep_step_t* s) {
    SDL_LockMutex(s->mx);
    openpete_prep_run_t* run = s->run;
    s->run = NULL;
    SDL_UnlockMutex(s->mx);
    return run;
}

/** @brief Turn a run's files into a result when the inputs, read again from the disk, still give its key.
 *
 * The run stays the step's until the store has it: an owner who abandons the
 * step meanwhile takes the mark away.
 * @param s The step. */
static void step_store(openpete_prep_step_t* s) {
    const openpete_prep_ctl_t ctl = { .cancelled = ctl_cancelled, .user = s };
    const int n = s->in->setting_count;
    openpete_mod_config_t* config = openpete_mod_config_read_edited(s->in->mod_dir, s->log_tag, s->edits.n, s->edits.rows);
    openpete_prep_setting_t* rows = (openpete_prep_setting_t*)calloc((size_t)n + 1, sizeof *rows);
    if (!config || !rows) {
        openpete_prep_run_drop(step_run_take(s));
        step_end(s, OPENPETE_PREP_ERROR, "its settings could not be read again");
    } else {
        for (int i = 0; i < n; i++) rows[i].name = s->in->settings[i].name;
        openpete_prep_settings_fill(config, rows, n);
        openpete_prep_inputs_t now = *s->in;
        now.settings = rows;
        openpete_prep_run_finish(step_run_take(s), &now, &ctl, &s->out);
        openpete_prep_settings_drop(rows, n);
    }
    free(rows);
    openpete_mod_config_free(config);
    if (s->out.state == OPENPETE_PREP_HIT) atomic_fetch_add(&s_records, 1);
}

/** @brief Judge a run whose mod has returned, and store its result or drop its files.
 *
 * A failure the mod reports, and a refused call, repeat for the same key
 * and are remembered. A cancel, a changed input, a failed read or write and
 * OPENPETE_MOD_PREPARE_RETRY are not.
 * @param s The step.
 * @param rc What the mod returned. */
static void step_judge(openpete_prep_step_t* s, int rc) {
    faults_report(s);
    if (ctl_cancelled(s)) step_end(s, OPENPETE_PREP_CANCELLED, "cancelled");
    else if (atomic_load(&s->changed)) step_end(s, OPENPETE_PREP_CHANGED, "a file of the mod changed during the run");
    else if (s->broken[0]) step_end(s, OPENPETE_PREP_ERROR, s->broken);
    else if (s->refused[0]) step_end(s, OPENPETE_PREP_FAILED, s->refused);
    else if (rc != OPENPETE_MOD_PREPARE_DONE) {
        note(s, s->why, "the mod's prepare step returned %d", rc);
        step_end(s, rc == OPENPETE_MOD_PREPARE_RETRY ? OPENPETE_PREP_ERROR : OPENPETE_PREP_FAILED, s->why);
    } else {
        step_store(s);
        return;
    }
    openpete_prep_run_drop(step_run_take(s));
    if (s->out.state == OPENPETE_PREP_FAILED) (void)openpete_prep_failure_save(s->in, s->key, s->out.why);
}

/** @brief Copy the mod's object into the store and load the copy, so that nothing the step sets reaches the running mod.
 * @param s The step.
 * @return The export, or NULL with the outcome set. */
static openpete_prep_step_fn step_open(openpete_prep_step_t* s) {
    char dir[OPENPETE_PATH_MAX], path[OPENPETE_PATH_MAX], why[OPENPETE_PREP_WHY_MAX] = "";
    if (openpete_prep_object_dir(s->in, s->key, dir, why) != 0) {
        step_end(s, OPENPETE_PREP_ERROR, why);
        return NULL;
    }
    const char* ext = strrchr(s->object, '.');
    const int n = snprintf(path, sizeof path, "%s/%s%s", dir, s->in->mod_id, ext ? ext : "");
    if (n < 0 || n >= (int)sizeof path || op_atomic_copy_file(s->object, path) != 0) {
        step_end(s, OPENPETE_PREP_ERROR, "the mod's object could not be copied");
        return NULL;
    }
    const openpete_prep_step_fn fn = s->open(s->in->mod_id, path, s->kind, why);
    if (!fn) step_end(s, OPENPETE_PREP_ERROR, why);
    return fn;
}

/** @brief Run a step on the lane (a mod_prep_fn).
 * @param arg The step.
 * @return 0 when it left a result. */
static int step_run(void* arg) {
    openpete_prep_step_t* s = (openpete_prep_step_t*)arg;
    atomic_store(&s->begun, 1);   /* before the test: openpete_prep_step_drop sets the one and then reads the other */
    if (ctl_cancelled(s)) {
        step_end(s, OPENPETE_PREP_CANCELLED, "cancelled");
        return -1;
    }
    /* Its mark stands before the first code of the mod runs, the object's constructors. */
    openpete_prep_run_t* run = openpete_prep_run_begin(s->in, s->key, s->out.why);
    if (!run) {
        s->out.state = OPENPETE_PREP_ERROR;
        return -1;
    }
    SDL_LockMutex(s->mx);
    s->run = run;
    SDL_UnlockMutex(s->mx);
    if (ctl_cancelled(s)) {   /* an owner who gave it up before this saw no run to unmark */
        openpete_prep_run_drop(step_run_take(s));
        step_end(s, OPENPETE_PREP_CANCELLED, "cancelled");
        return -1;
    }
    char crumb[160];
    snprintf(crumb, sizeof crumb, "the prepare step of the mod %s", s->in->mod_id);
    openpete_crash_crumb_set(crumb);
    const openpete_prep_step_fn fn = step_open(s);
    if (!fn) {
        openpete_crash_crumb_clear();
        openpete_prep_run_drop(step_run_take(s));
        return -1;
    }
    atomic_fetch_add(&s_runs, 1);
    const int active = atomic_fetch_add(&s_active, 1) + 1;
    int max = atomic_load(&s_active_max);
    while (active > max && !atomic_compare_exchange_weak(&s_active_max, &max, active)) { }
    OPL_INFO_F(s->log_tag, "prepare: run started (key %.16s)", openpete_prep_key_hex(s->key));
    const int rc = fn(&s_prepare_api, (openpete_mod_t*)(void*)s);
    openpete_crash_crumb_clear();
    atomic_fetch_sub(&s_active, 1);
    step_judge(s, rc);
    return s->out.state == OPENPETE_PREP_HIT ? 0 : -1;
}

/* ---- the owner's side ---------------------------------------------------- */

/** @brief Drop one hold on a step, freeing it with the last (the lane's free callback). */
static void step_unhold(void* arg) {
    openpete_prep_step_t* s = (openpete_prep_step_t*)arg;
    if (atomic_fetch_sub(&s->holds, 1) != 1) return;
    for (int i = 0; s->discs && i < s->in->disc_count; i++) disc_image_close(s->discs[i]);
    openpete_prep_found_free(&s->out);
    openpete_prep_found_t key = { .key = s->key };
    openpete_prep_found_free(&key);
    openpete_prep_inputs_free(s->in);
    openpete_mod_config_free(s->config);
    openpete_mod_edits_clear(&s->edits);
    SDL_DestroyMutex(s->mx);
    SDL_free(s->object);
    free(s->discs);
    free(s);
}

openpete_prep_step_t* openpete_prep_step_start(const openpete_prep_step_desc_t* desc) {
    openpete_prep_step_t* s = (openpete_prep_step_t*)calloc(1, sizeof *s);
    if (!s) {
        openpete_prep_found_t key = { .key = desc->key };
        openpete_prep_found_free(&key);
        openpete_mod_config_free(desc->config);
        return NULL;
    }
    s->in = openpete_prep_inputs_copy(desc->in);
    s->key = desc->key;
    s->config = desc->config;
    s->object = SDL_strdup(desc->object);
    s->kind = desc->kind;
    s->open = desc->open;
    snprintf(s->log_tag, sizeof s->log_tag, "%s", desc->log_tag);
    if (openpete_paths_canonical(s->in->mod_dir, s->mod_dir, sizeof s->mod_dir) != 0)
        snprintf(s->mod_dir, sizeof s->mod_dir, "%s", s->in->mod_dir);
    s->discs = (disc_image_t**)calloc((size_t)s->in->disc_count + 1, sizeof(disc_image_t*));
    s->mx = SDL_CreateMutex();
    const int edits_ok = !desc->edits || openpete_mod_edits_copy(&s->edits, desc->edits) == 0;
    if (!s->object || !s->discs || !s->mx || !edits_ok) {
        atomic_init(&s->holds, 1);
        step_unhold(s);
        return NULL;
    }
    atomic_init(&s->holds, 2);
    s->job = mod_prep_submit_to(MOD_PREP_CONVERSIONS, s->in->mod_id, step_run, s, step_unhold);
    if (s->job) return s;
    step_unhold(s);   /* the lane's hold is gone already */
    return NULL;
}

int openpete_prep_step_begun(const openpete_prep_step_t* step) { return atomic_load(&step->begun); }

int openpete_prep_step_done(const openpete_prep_step_t* step) { return mod_prep_done(step->job); }

void openpete_prep_step_progress(openpete_prep_step_t* step, uint64_t* done, uint64_t* total, char* label, size_t cap) {
    *done = atomic_load(&step->done);
    *total = atomic_load(&step->total);
    SDL_LockMutex(step->mx);
    snprintf(label, cap, "%s", step->label);
    SDL_UnlockMutex(step->mx);
}

void openpete_prep_step_cancel(openpete_prep_step_t* step) { atomic_store(&step->cancel, 1); }

int openpete_prep_step_drop(openpete_prep_step_t* step) {
    atomic_store(&step->cancel, 1);
    if (atomic_load(&step->begun) || mod_prep_done(step->job)) return 0;
    mod_prep_release(step->job);   /* the lane frees it at its turn */
    step_unhold(step);
    return 1;
}

void openpete_prep_step_finish(openpete_prep_step_t* step, openpete_prep_found_t* out) {
    *out = step->out;
    step->out = (openpete_prep_found_t){ 0 };
    if (!out->key) {   /* no result took it: the owner still has to know what failed */
        out->key = step->key;
        step->key = NULL;
    }
    mod_prep_release(step->job);
    step_unhold(step);
}

void openpete_prep_step_abandon(openpete_prep_step_t* step) {
    atomic_store(&step->cancel, 1);
    atomic_store(&step->closed, 1);
    atomic_fetch_add(&s_abandoned, 1);
    SDL_LockMutex(step->mx);
    if (step->run) openpete_prep_run_unmark(step->run);   /* the player's skip is no crash */
    SDL_UnlockMutex(step->mx);
    mod_prep_abandon(step->job);
    step_unhold(step);
}

int openpete_prep_lane_blocked(void) { return mod_prep_blocked(MOD_PREP_CONVERSIONS); }

void openpete_prep_counts(openpete_prep_counts_t* out) {
    out->runs = atomic_load(&s_runs);
    out->records = atomic_load(&s_records);
    out->refusals = atomic_load(&s_refusals);
    out->active_max = atomic_load(&s_active_max);
    out->abandoned = atomic_load(&s_abandoned);
}
