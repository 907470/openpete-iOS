/* mod_shader.c - the mod GLSL compile service.
 *
 * Mods ship GLSL source; the ENGINE compiles it to SPIR-V at load through
 * mod_glsl.c (in-process glslang, the dialect of the engine's own
 * shaders). Compiles are cached under <mod>/.build/shaders/ by the key of
 * all that glslang is given (openpete_mod_glsl_key) and the content of
 * every file it includes (mod_shader_stamp.h).
 * A prebuilt "<path>.spv" beside a MISSING source loads instead
 * (binary-mod parity) but only with a "<path>.spv.ihash" sidecar
 * matching the current hash of its interface - a stale prebuilt refuses
 * cleanly instead of misrendering.
 *
 * A broken shader is a log line + an unavailable effect, never a
 * bricked boot. Registration is entry/tick context (file IO - refused
 * in present hooks).
 *
 * The postfx pass registry and the GPU half of the material-selector tier
 * (shader-handle validation, the locked mutators, the GPU descriptions of
 * a resolved material) are implemented below the shader service in this
 * file; the material table and its resolution rules are in
 * mod_material_resolve.c.
 */

#include "openpete_mods.h"
#include "openpete_crash.h"   /* the breadcrumb of a compile in progress */
#include "openpete_env_rows.h"
#include "openpete_atomic_file.h"
#include "openpete_fnv1a64.h"
#include "openpete_log.h"
#include "openpete_thread_roles.h"
#include "mod_vec.h"
#include "openpete_native_render.h"   /* set_tag_split arming (material selectors) */
#include "../host/sha256.h"
#include "mod_filter_stages.h"
#include "mod_form.h"
#include "mod_glsl.h"
#include "mod_shader_stamp.h"
#include "mod_shader_ihash.h"
#include "mod_spv_alpha.h"
#include "mod_spv_cdata.h"
#include "mod_spv_reflect.h"
#include "mod_mat_link.h"
#include "mod_material_resolve.h"
#include "mod_files.h"
#include "mod_prepare.h"
#include "mod_link_prefetch.h"
#include "mod_twin.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

/* Registry lock. The tables below (shaders, postfx passes, pipelines,
 * materials) are mutated from mod hooks on the thread that runs the guest
 * and read by the compose, which may run on a present thread. Mutators take
 * the write side; a compose holds the read side for its whole duration, so
 * a tick boundary that retunes a material waits for the present in flight
 * rather than shading half of it under the old key. Uncontended in the
 * common case: the tables change at tick boundaries and mod load/unload. */
static SDL_RWLock* s_reg_lock;
/** @brief Return the registry lock, creating it on first use.
 *
 * The creation is not synchronized: the first call must not race another
 * thread's first call.
 *
 * @return The lock, or NULL when SDL cannot create one. */
static SDL_RWLock* reg_lock(void) {
    if (!s_reg_lock) s_reg_lock = SDL_CreateRWLock();
    return s_reg_lock;
}
/* A mutator called from INSIDE the compose (a mod UI section retuning a
 * selector, a postfx uniform set from the dev overlay) runs on the thread
 * that holds the read side; taking the write side there would deadlock, and
 * the mutation is by the reader itself, which is the single-threaded case
 * this lock exists to preserve. Only one compose runs at a time, so one
 * reader thread id suffices. */
static _Atomic(SDL_ThreadID) s_reg_reader_tid;   /* read by writers on other threads */
/** @brief Take the registry write lock unless the caller is the compose reader thread.
 *
 * The thread recorded by openpete_mods_registry_read_lock() already holds
 * the read side, so it proceeds unlocked instead of deadlocking.
 *
 * @return 1 when the write lock was taken, 0 when it was not. */
static int reg_wr_begin(void) {
    const SDL_ThreadID reader = atomic_load_explicit(&s_reg_reader_tid, memory_order_relaxed);
    if (reader && reader == SDL_GetCurrentThreadID()) return 0;
    SDL_LockRWLockForWriting(reg_lock());
    return 1;
}
/** @brief Release the registry write lock when reg_wr_begin() took it.
 *
 * @param locked The value reg_wr_begin() returned. */
static void reg_wr_end(int locked) { if (locked) SDL_UnlockRWLock(s_reg_lock); }
#define REG_WR()     const int reg_l_ = reg_wr_begin()
#define REG_WR_END() reg_wr_end(reg_l_)
void openpete_mods_registry_read_lock(void) {
    SDL_LockRWLockForReading(reg_lock());
    atomic_store_explicit(&s_reg_reader_tid, SDL_GetCurrentThreadID(), memory_order_relaxed);
}
void openpete_mods_registry_read_unlock(void) {
    atomic_store_explicit(&s_reg_reader_tid, (SDL_ThreadID)0, memory_order_relaxed);
    SDL_UnlockRWLock(s_reg_lock);
}
#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define shader_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define shader_mkdir(p) mkdir((p), 0755)
#endif

/* Shaders the table's first block holds; it grows by whole blocks. */
#define MOD_SHADER_BLOCK    256
#define MOD_SHADER_PATH_MAX OPENPETE_MOD_GLSL_PATH_MAX
/* Fragment profiles a material compiles, indexed 0 stock, 1 terrain,
 * 2 portal (the OPENPETE_MOD_LINK_* order) and MOD_SHADER_ACTOR. */
#define MOD_SHADER_PROFILES 4
#define MOD_SHADER_ACTOR    3

typedef struct {
    const char* owner;       /* mod id: the loader's string, valid for the process (openpete_mods_id_of) */
    char        path[MOD_SHADER_PATH_MAX]; /* as registered, mod-relative */
    char        mod_dir[MOD_SHADER_PATH_MAX * 2]; /* the owner's directory, for a later source read */
    char        made_dir[OPENPETE_PATH_MAX]; /* that of the files its prepare step made, "" for none */
    int         stage;       /* GLSLANG_STAGE_VERTEX / _FRAGMENT */
    uint32_t*   spv;         /* malloc'd SPIR-V words */
    size_t      spv_words;
    /* The same source compiled for the retained terrain pipelines
     * (OP_PROFILE_TERRAIN). NULL for anything that is not a material
     * fragment, and for one whose terrain profile failed to compile -
     * terrain draws then stay stock rather than the mod failing. */
    uint32_t*   spv_ter;
    size_t      spv_ter_words;
    /* FNV-1a 64 of spv_ter's bytes after the table move (the pipeline
     * cache's stage hash, rhi_pc_bytes_hash); 0 with no terrain profile. */
    uint64_t    spv_ter_hash;
    /* The same source compiled with OP_PROFILE_PORTAL, the walked scene
     * half that discards what a portal preview covers. NULL like spv_ter. */
    uint32_t*   spv_portal;
    size_t      spv_portal_words;
    /* The same source compiled with OP_PROFILE_ACTOR, the walked scene half
     * whose main() writes the depth of the opaque ACTOR group and of the blended
     * faces the sunk-pickup snap reaches. NULL like spv_ter. */
    uint32_t*   spv_actor;
    size_t      spv_actor_words;
    /* OPENPETE_MATERIAL_CONTRACT_* of the stock profile, read from its
     * SPIR-V at registration (shader_spv_contract). */
    int         contract;
    /* The constant tables moved out of each fragment profile (stock,
     * terrain, portal, actor: MOD_SHADER_PROFILES; mod_spv_cdata.h) and the
     * renderer's cache slot for each one's device copy. */
    openpete_mod_spv_cdata_t cdata[MOD_SHADER_PROFILES];
    void*       cdata_gpu[MOD_SHADER_PROFILES];
    /* The composition member of each fragment profile (mod_mat_link.h),
     * prepared at registration for a material fragment; link_n is the
     * profile count prepared, 0 for anything else. */
    openpete_mod_link_member_t link[OPENPETE_MOD_LINK_PROFILES];
    int         link_n;
    /* Bit p: profile p's module (the cdata order) is proven to keep the alpha
     * of its texel and to drop no pixel (mod_spv_alpha.h). */
    unsigned    alpha_kept;
    /* The build key of the stock module (shader_source_key), empty for a
     * prebuilt; and the filtered twins of the walked profiles, made with the
     * table entry of a material fragment built from source. */
    char        key[65];
    openpete_mod_twin* twin;
    int         live;        /* 0 = swept slot (stale handle) */
} mod_shader_t;

/* What a profile's cache files are called after the shader's name, and the
 * text glslang injects after `#version`: the stock module, the
 * retained-terrain half, the portal profile and the actor profile. */
static const struct { const char* suffix; const char* preamble; } k_profile[MOD_SHADER_PROFILES] = {
    { "", NULL },
    { ".terrain", OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE },
    { ".portal", OPENPETE_MOD_GLSL_PORTAL_PREAMBLE },
    { ".actor", OPENPETE_MOD_GLSL_ACTOR_PREAMBLE },
};

_Static_assert(OPENPETE_MOD_LINK_CONTRACT_SCENE == OPENPETE_MATERIAL_CONTRACT_SCENE &&
               OPENPETE_MOD_LINK_CONTRACT_DECAL == OPENPETE_MATERIAL_CONTRACT_DECAL,
               "mod_mat_link.h contracts mirror openpete_mods.h");

/* Chunked: a handle is an index into this table and the renderer reads
 * an entry's SPIR-V under the registry read lock; entries never move, so a
 * registration made by the compose thread itself (which skips the write
 * lock) cannot invalidate a pointer the compose holds. */
static mod_cvec s_shaders;   /* mod_shader_t */

/** @brief Return the number of slots in the shader table, live or swept. */
static int shader_count(void) { return (int)mod_cvec_count(&s_shaders); }
/** @brief Return the shader table slot at an index; the caller bounds the index by shader_count(). */
static mod_shader_t* shader_at(int i) {
    return (mod_shader_t*)mod_cvec_at(&s_shaders, (size_t)i);
}

/** @brief Return the shading contract a SPIR-V module was compiled against.
 *
 * Scans the module's OpName instructions (opcode 5) for the decal
 * profile's push-block name `OP_DECAL_PC`, which only
 * openpete_psx_decal.glsl declares. A module that names it is
 * OPENPETE_MATERIAL_CONTRACT_DECAL; every other module, including one
 * whose debug names are stripped, is OPENPETE_MATERIAL_CONTRACT_SCENE.
 * The walk stops at a zero word count or one that runs past the module.
 * @param w The SPIR-V words, starting with the magic number.
 * @param n The word count.
 * @return The OPENPETE_MATERIAL_CONTRACT_* value. */
static int shader_spv_contract(const uint32_t* w, size_t n) {
    static const char k_decal_block[] = "OP_DECAL_PC";
    return openpete_mod_spv_has_name(w, n, k_decal_block, sizeof k_decal_block)
        ? OPENPETE_MATERIAL_CONTRACT_DECAL : OPENPETE_MATERIAL_CONTRACT_SCENE;
}

/** @brief Move the large run-time-indexed constant tables of a material fragment's profiles into storage-block data.
 *
 * Applies to a fragment module that names the contract function
 * `op_material(` (both material contracts; a module with stripped names
 * keeps its tables). Each profile's SPIR-V is rewritten in place by
 * openpete_mod_spv_cdata_extract and its table block kept in sh->cdata;
 * the cache files stay the glslang output, so the rewrite runs on every
 * registration, prebuilt modules included. A profile the rewrite rejects
 * as malformed keeps its module. OPENPETE_MOD_SPV_CDATA=0 skips the
 * rewrite (an A/B instrument for the moved and unmoved module). Logs
 * nothing (shader_tables_log), so it runs on the prepare worker.
 * @param sh The shader, its profiles loaded.
 * @return The mask of profiles (bit p, the MOD_SHADER_PROFILES order) whose tables moved. */
static unsigned shader_move_tables(mod_shader_t* sh) {
    static const char k_material_fn[] = "op_material(";
    const char* off = op_envrow_get("OPENPETE_MOD_SPV_CDATA");
    if ((off && strcmp(off, "0") == 0) || sh->stage != OPENPETE_MOD_GLSL_STAGE_FRAG ||
        !openpete_mod_spv_has_name(sh->spv, sh->spv_words, k_material_fn, sizeof k_material_fn - 1))
        return 0;
    uint32_t** spv[MOD_SHADER_PROFILES] = { &sh->spv, &sh->spv_ter, &sh->spv_portal, &sh->spv_actor };
    size_t* words[MOD_SHADER_PROFILES] = { &sh->spv_words, &sh->spv_ter_words, &sh->spv_portal_words,
                                           &sh->spv_actor_words };
    unsigned moved = 0;
    for (int p = 0; p < MOD_SHADER_PROFILES; p++) {
        uint32_t* out = NULL;
        size_t out_n = 0;
        if (!*spv[p] ||
            openpete_mod_spv_cdata_extract(*spv[p], *words[p], &out, &out_n, &sh->cdata[p]) <= 0)
            continue;
        free(*spv[p]);
        *spv[p] = out;
        *words[p] = out_n;
        moved |= 1u << p;
    }
    return moved;
}

/** @brief Log one line per profile whose constant tables shader_move_tables moved.
 *
 * @param sh The shader.
 * @param id The mod id.
 * @param moved The profile mask shader_move_tables returned. */
static void shader_tables_log(const mod_shader_t* sh, const char* id, unsigned moved) {
    for (int p = 0; p < MOD_SHADER_PROFILES; p++)
        if (moved & (1u << p))
            OPL_INFO_F("mods", "%s: shader %s%s: %d constant table(s), %zu B, moved to "
                       "the material table block", id, sh->path, k_profile[p].suffix,
                       sh->cdata[p].tables, sh->cdata[p].len);
}

/** @brief Return the mask of a material fragment's profiles whose module, as it is bound, is proven to keep the alpha (mod_spv_alpha.h).
 *
 * @param sh The shader, its tables moved.
 * @return Bit p per proven profile, in the MOD_SHADER_PROFILES order; 0 for anything but a material fragment. */
static unsigned shader_alpha_mask(const mod_shader_t* sh) {
    const uint32_t* spv[MOD_SHADER_PROFILES] = { sh->spv, sh->spv_ter, sh->spv_portal, sh->spv_actor };
    const size_t words[MOD_SHADER_PROFILES] = { sh->spv_words, sh->spv_ter_words, sh->spv_portal_words,
                                                sh->spv_actor_words };
    unsigned mask = 0;
    for (int p = 0; sh->stage == OPENPETE_MOD_GLSL_STAGE_FRAG && p < MOD_SHADER_PROFILES; p++)
        if (spv[p] && openpete_mod_spv_alpha_kept(spv[p], words[p], OPENPETE_MOD_SPV_MATERIAL_FN, NULL))
            mask |= 1u << p;
    return mask;
}

/** @brief Finish a shader's modules for the table: move their constant tables (shader_move_tables), hash the terrain profile and read which profiles keep the alpha.
 *
 * @param sh The shader, its profiles loaded.
 * @return The profile mask of moved tables, for shader_tables_log. */
static unsigned shader_finish_modules(mod_shader_t* sh) {
    const unsigned moved = shader_move_tables(sh);
    sh->spv_ter_hash = sh->spv_ter ? openpete_fnv1a64(sh->spv_ter, sh->spv_ter_words * 4u) : 0u;
    sh->alpha_kept = shader_alpha_mask(sh);
    return moved;
}

/* ------------------------------------------------------------------ */
/* small file helpers                                                  */

/** @brief Flatten a mod-relative shader path into a cache file name.
 *
 * Replaces each `/` and `\\` with `_`, so `shaders/crt.frag` becomes
 * `shaders_crt.frag`, and truncates to `cap - 1` bytes. */
static void flatten_path(const char* path, char* out, size_t cap) {
    size_t i = 0;
    for (; path[i] && i + 1 < cap; i++)
        out[i] = (path[i] == '/' || path[i] == '\\') ? '_' : path[i];
    out[i] = '\0';
}

#define MOD_SHADER_STAGE_VERT OPENPETE_MOD_GLSL_STAGE_VERT
#define MOD_SHADER_STAGE_FRAG OPENPETE_MOD_GLSL_STAGE_FRAG

/* ------------------------------------------------------------------ */
/* build key                                                           */

/** @brief Feed a NUL-terminated string, without its terminator, to a SHA-256 context. */
static void key_update_str(openpete_sha256_ctx* hc, const char* s) {
    openpete_sha256_update(hc, s, strlen(s));
}

/** @brief Feed the contents of a file to a SHA-256 context.
 *
 * An empty file feeds nothing and succeeds.
 *
 * @return 0, or -1 when the file cannot be read. */
static int key_update_file(openpete_sha256_ctx* hc, const char* path) {
    size_t len = 0;
    char* data = openpete_mod_glsl_read_file(path, &len);
    if (!data) return -1;
    openpete_sha256_update(hc, data, len);
    free(data);
    return 0;
}

/** @brief Return the directories a shader record was built from; they are the record's texts. */
static openpete_mod_files_t files_of(const mod_shader_t* sh) {
    return (openpete_mod_files_t){ sh->mod_dir, sh->made_dir, sh->made_dir[0] != '\0' };
}

/** @brief Find a shader's source by its mod-relative path (openpete_mod_files_find).
 *
 * A shader may be prebuilt: its path is then the one beside which
 * `<path>.spv` lies. In each place the source stands before the module, and
 * the module in the mod's folder before a made source.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param out Receives the path of the source, there or not.
 * @param cap Size of @p out. */
static void source_path(const openpete_mod_files_t* at, const char* path, char* out, size_t cap) {
    char spv[MOD_SHADER_PATH_MAX + 8], module[OPENPETE_PATH_MAX];
    const int source = openpete_mod_files_find(at, path, out, cap);
    if (source == 0) return;
    snprintf(spv, sizeof spv, "%s.spv", path);
    const int prebuilt = openpete_mod_files_find(at, spv, module, sizeof module);
    if (prebuilt == 0 || (prebuilt > 0 && source < 0)) snprintf(out, cap, "%.*s", (int)(strlen(module) - 4), module);
}

/** @brief Fill the compile input of a text that stands in a mod for one of its shaders: the source itself, or a module text made from it.
 *
 * @param in The input.
 * @param text The text; must outlive the input.
 * @param stage Its stage.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path. */
static void shader_input(openpete_mod_glsl_input_t* in, const char* text, int stage, const openpete_mod_files_t* at,
                         const char* path) {
    openpete_mod_glsl_input_init(in, text, stage, at->dir, path, openpete_mods_sdk_dir());
    openpete_mod_glsl_input_made(in, at->made, path);
}

/** @brief Compute the key that names a shader source: the build key of its stock module.
 *
 * It changes with the source and with the compiler, not with an included
 * file, which the stamps check (openpete_mod_shader_stamp_current). */
static void shader_source_key(const openpete_mod_files_t* at, const char* path, int stage, const char* src, char key[65]) {
    openpete_mod_glsl_input_t in;
    shader_input(&in, src, stage, at, path);
    openpete_mod_glsl_key(&in, key);
}

/* ------------------------------------------------------------------ */
/* compile                                                             */

/* A module's place in the compile cache, and how the log names it. The files
 * are called `<build_dir>/<flat><suffix>`, then digits and an extension
 * (mod_shader_stamp.h). */
typedef struct {
    const char* build_dir;
    const char* flat;
    const char* suffix;
    int         alone;      /* one source at a time has this name: what an earlier one left under it goes */
    const char* log_path;   /* a failure's log */
    const char* id;         /* the mod id, for log lines */
    const char* path;       /* the shader's mod-relative path, for log lines */
    char* const* from;      /* the stamps of the modules the text was made from, NULL for one that did not read */
    int         from_n;
} cache_slot_t;

/** @brief Load a module's cached SPIR-V when its stamp is current for a build key.
 *
 * The stamp must name the key, every file the compile that wrote it probed
 * must be unchanged (openpete_mod_shader_stamp_current), and the words it
 * names must be a whole module (openpete_mod_spv_whole), so a cut cache file
 * is a miss and compiled again.
 * @param stamp_path The stamp.
 * @param key The build key.
 * @param out_words Receives the malloc'd words on a hit.
 * @return The word count, 0 on a miss. */
static size_t cache_load(const char* stamp_path, const char* key, uint32_t** out_words) {
    char spv_path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    MOD_LT_BEGIN(lt);
    const int current = openpete_mod_shader_stamp_current(stamp_path, key, openpete_mods_sdk_dir(), spv_path,
                                                          sizeof spv_path);
    MOD_LT_END(MOD_LT_STAMP, lt);
    if (!current) return 0;
    size_t len = 0;
    MOD_LT_BEGIN(lt_spv);
    char* cached = openpete_mod_glsl_read_file(spv_path, &len);
    MOD_LT_END(MOD_LT_C_SPV, lt_spv);
    if (cached && (len & 3u) == 0 && openpete_mod_spv_whole((const uint32_t*)cached, len / 4)) {
        *out_words = (uint32_t*)cached;
        return len / 4;
    }
    free(cached);
    return 0;
}


/* SPIR-V Capability enumerant Float64: a module declaring it needs the
 * shaderFloat64 device feature, which the device is never created with. */
#define MOD_SPV_CAP_FLOAT64 10u

/** @brief Refuse a module that declares the Float64 capability: log it naming the mod file and free the words.
 *
 * @param id The mod id.
 * @param path The shader's mod-relative path.
 * @param what The module's origin for the log line ("" for the stock profile, a profile suffix, or ".spv" for a prebuilt).
 * @param words The module; freed and set to NULL on a refusal.
 * @param n Its word count.
 * @return 1 when refused, else 0. */
static int shader_refuse_float64(const char* id, const char* path, const char* what,
                                 uint32_t** words, size_t n) {
    if (!openpete_mod_spv_has_capability(*words, n, MOD_SPV_CAP_FLOAT64)) return 0;
    OPL_ERROR_F("mods", "%s: shader %s%s: declares OpCapability Float64 (a double, dvec or "
                "dmat type) - refused: the device is created without shaderFloat64, so "
                "no pipeline may use it", id, path, what);
    free(*words);
    *words = NULL;
    return 1;
}

/* ------------------------------------------------------------------ */
/* off-thread prepare                                                  */

/* The thread that runs the tick boundary (openpete_mods_shader_note_sim_thread)
 * and the glslang runs counted on it and on the prepare worker. */
static _Atomic SDL_ThreadID s_sim_tid;
static _Atomic unsigned s_compiles_sim, s_compiles_prep, s_compiles_all;
/* Set on the prepare worker while it warms a mod's cache: profile failures
 * are left for the entry to log, and failed compiles are remembered. */
static _Thread_local int t_preparing;
/* Set on the prepare worker when a profile failure was left for the entry
 * to log: that shader is not parked, so its entry builds it and logs. */
static _Thread_local int t_prep_unlogged;

/* A compile the prepare worker ran and that failed, by stamp path, which
 * holds the build key's first digits: the entry that follows takes the failure without running glslang
 * again. Under s_failed_mx; written by the worker, read and cleared by the
 * entry on the sim thread. */
typedef struct {
    char stamp[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
} prep_failed_t;
#define PREP_FAILED_MAX 64
static const op_lock_cap_t s_failed_lock;
static SDL_Mutex* s_failed_mx;
static prep_failed_t s_failed[PREP_FAILED_MAX] OP_GUARDED_BY_CAP(s_failed_lock);
static int s_n_failed OP_GUARDED_BY_CAP(s_failed_lock);

/** @brief Lock the failure memo and the parked shaders (s_parked); its mutex exists (failed_mx ran on the first tick boundary). */
static void failed_lock(void) OP_ACQUIRE_CAP(s_failed_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_LockMutex(s_failed_mx);
}

/** @brief Unlock the failure memo and the parked shaders. */
static void failed_unlock(void) OP_RELEASE_CAP(s_failed_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_UnlockMutex(s_failed_mx);
}

/** @brief Return the failure memo's lock, created on first use by the sim thread's first tick boundary, before any prepare runs. */
static SDL_Mutex* failed_mx(void) {
    if (!s_failed_mx) s_failed_mx = SDL_CreateMutex();
    return s_failed_mx;
}

/** @brief Record a prepare-worker compile failure of one module under its stamp path; a full memo, or one without its lock, drops the record, so the entry recompiles it. */
static void prep_failed_add(const char* stamp_path) {
    if (!s_failed_mx) return;
    failed_lock();
    if (s_n_failed < PREP_FAILED_MAX) {
        snprintf(s_failed[s_n_failed].stamp, sizeof s_failed[0].stamp, "%s", stamp_path);
        s_n_failed++;
    }
    failed_unlock();
}

/** @brief Return whether the prepare worker failed the compile of this stamp path. */
static int prep_failed_has(const char* stamp_path) {
    if (!s_failed_mx) return 0;
    int hit = 0;
    failed_lock();
    for (int i = 0; i < s_n_failed && !hit; i++)
        hit = strcmp(s_failed[i].stamp, stamp_path) == 0;
    failed_unlock();
    return hit;
}

unsigned openpete_mods_shader_compiles(void) { return atomic_load(&s_compiles_all); }

void openpete_mods_shader_count_runs(unsigned n, int worker) {
    atomic_fetch_add(&s_compiles_all, n);
    if (worker) atomic_fetch_add(&s_compiles_prep, n);
    else if (SDL_GetCurrentThreadID() == atomic_load(&s_sim_tid)) atomic_fetch_add(&s_compiles_sim, n);
}

void openpete_mods_shader_note_sim_thread(void) {
    if (atomic_load(&s_sim_tid)) return;
    (void)failed_mx();
    atomic_store(&s_sim_tid, SDL_GetCurrentThreadID());
}

void openpete_mods_shader_compile_counts(unsigned* sim, unsigned* prepare) {
    if (sim) *sim = atomic_load(&s_compiles_sim);
    if (prepare) *prepare = atomic_load(&s_compiles_prep);
}

/** @brief Make the shader handed to glslang the calling thread's crash breadcrumb, so that the report of a fault inside the parser names the mod and the file.
 *
 * openpete_crash_crumb_clear ends it.
 * @param doing "compiling" or "reading".
 * @param id The mod id, or "material composition" for a combined module.
 * @param path The shader's mod-relative path, or the combined module's name.
 * @param suffix The profile's name in the cache files, "" for the stock one. */
static void shader_crumb_set(const char* doing, const char* id, const char* path, const char* suffix) {
    char line[OPENPETE_CRASH_CRUMB_MAX];
    snprintf(line, sizeof line, "%s mod shader %s: %s%s%s%s", doing, id, path,
             *suffix ? " (profile " : "", *suffix ? suffix + 1 : "", *suffix ? ")" : "");
    openpete_crash_crumb_set(line);
}

/* How compile_cached came by a module, or why it has none. */
enum { CACHE_FAILED, CACHE_NO_MEMORY, CACHE_HIT, CACHE_COMPILED };

/** @brief Produce the module of one compile input, from the cache when a stamp of the input's key is current, else by compiling it.
 *
 * A compile records every file its includes probe, and its words and stamp
 * are written (openpete_mod_shader_cache_store); a write that fails costs a
 * compile at the next boot. A failed compile writes nothing: a stamp of the
 * same key stays, and holds again when the include that broke it is put
 * back. A module, cached or compiled, that declares the Float64 capability
 * is refused (shader_refuse_float64). A miss that the prepare worker already
 * failed under the same key fails without a second glslang run
 * (prep_failed_has); a failure on the worker is recorded for that check.
 * Each glslang run is counted by thread (openpete_mods_shader_count_runs).
 * @param s The module's place in the cache.
 * @param in All that glslang is given.
 * @param how Receives how it went; may be NULL.
 * @param out_words Receives the malloc'd SPIR-V words.
 * @return The word count, 0 on failure. */
static size_t compile_cached(const cache_slot_t* s, const openpete_mod_glsl_input_t* in, int* how,
                             uint32_t** out_words) {
    int unread;
    how = how ? how : &unread;
    *how = CACHE_FAILED;
    char name[MOD_SHADER_PATH_MAX + 32], stamp_path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX], key[65];
    MOD_LT_BEGIN(lt_key);
    openpete_mod_glsl_key(in, key);
    MOD_LT_END(MOD_LT_C_SHA, lt_key);
    snprintf(name, sizeof name, "%s%s", s->flat, s->suffix);
    openpete_mod_shader_stamp_path(s->build_dir, name, key, stamp_path, sizeof stamp_path);
    const size_t hit = cache_load(stamp_path, key, out_words);
    if (hit) {
        MOD_LT_BEGIN(lt);
        const int refused = shader_refuse_float64(s->id, s->path, s->suffix, out_words, hit);
        MOD_LT_END(MOD_LT_C_TAIL, lt);
        if (!refused) *how = CACHE_HIT;
        return refused ? 0 : hit;
    }
    if (!t_preparing && prep_failed_has(stamp_path)) return 0;
    /* The compile rewrites the stamp: a later read opens it. */
    openpete_mod_link_prefetch_drop(stamp_path);
    openpete_mods_shader_count_runs(1, t_preparing);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    shader_crumb_set("compiling", s->id, s->path, s->suffix);
    const size_t n = openpete_mod_glsl_compile(in, deps, s->log_path, out_words);
    openpete_crash_crumb_clear();
    if (n == 0 && t_preparing) prep_failed_add(stamp_path);
    for (int i = 0; n != 0 && deps && i < s->from_n; i++)
        if (s->from[i]) openpete_mod_shader_dep_add(deps, s->from[i]);
    if (n != 0 && deps)
        (void)openpete_mod_shader_cache_store(stamp_path, key, openpete_mods_sdk_dir(), deps, *out_words, n, s->alone);
    if (n == 0 && (!deps || deps->no_memory)) *how = CACHE_NO_MEMORY;
    free(deps);
    if (n == 0) return 0;
    OPL_INFO_F("mods", "%s: shader %s%s compiled (%zu words)", s->id, s->path, s->suffix, n);
    if (shader_refuse_float64(s->id, s->path, s->suffix, out_words, n)) return 0;
    *how = CACHE_COMPILED;
    return n;
}

/** @brief Compile the extra profiles of a material fragment: the retained-terrain half, the portal profile and the actor profile.
 *
 * The retained terrain pipelines take flat per-face varyings instead of a
 * per-draw push block (OP_PROFILE_TERRAIN); terrain that yields to a portal
 * preview draws through the portal profile (OP_PROFILE_PORTAL); the opaque
 * ACTOR group, and a blended moby face while the sunk-pickup snap holds an
 * entry, draw through the actor profile (OP_PROFILE_ACTOR). The source
 * is the same source: only the profile define differs. Anything that is not
 * a material fragment (postfx, decal, mesh vertex stages) has one profile
 * and gets neither. A failed profile is logged and left NULL; its draws stay
 * on the engine's own stages. On the prepare worker a failure is not
 * logged: the entry that follows logs it.
 * @param slot The stock module's place in the cache.
 * @param stock The stock module's input.
 * @param sh Receives spv_ter, spv_portal and spv_actor with their word counts. */
static void compile_material_profiles(const cache_slot_t* slot, const openpete_mod_glsl_input_t* stock,
                                      mod_shader_t* sh) {
    if (!openpete_mod_glsl_has_terrain_profile(stock->src, stock->stage)) return;
    static const char* const k_name[MOD_SHADER_PROFILES] = { NULL, "terrain", "portal", "actor" };
    static const char* const k_loss[MOD_SHADER_PROFILES] = { NULL, "terrain draws stay stock",
        "terrain behind portal previews draws stock", "opaque mobys draw the stock profile" };
    uint32_t** const spv[MOD_SHADER_PROFILES] = { NULL, &sh->spv_ter, &sh->spv_portal, &sh->spv_actor };
    size_t* const words[MOD_SHADER_PROFILES] = { NULL, &sh->spv_ter_words, &sh->spv_portal_words,
                                                 &sh->spv_actor_words };
    for (int p = 1; p < MOD_SHADER_PROFILES; p++) {
        cache_slot_t s = *slot;
        openpete_mod_glsl_input_t in = *stock;
        s.suffix = k_profile[p].suffix;
        in.preamble = k_profile[p].preamble;
        *words[p] = compile_cached(&s, &in, NULL, spv[p]);
        if (*words[p]) continue;
        if (t_preparing) t_prep_unlogged = 1;
        else OPL_ERROR_F("mods", "%s: shader %s: %s profile FAILED (see %s) - %s", s.id, s.path, k_name[p],
                         s.log_path, k_loss[p]);
    }
}

/* ------------------------------------------------------------------ */
/* composition members                                                 */

/* The link context of the staged SDK (mod_mat_link.h); created by the first
 * material registration, under the registry write lock or on the compose
 * thread that holds the read side, which never run at once. */
static openpete_mod_link_ctx_t* s_link_ctx;

/** @brief Return the link context, created on first use; NULL on allocation failure. */
static openpete_mod_link_ctx_t* link_ctx(void) {
    if (!s_link_ctx) s_link_ctx = openpete_mod_link_ctx_new(openpete_mods_sdk_dir());
    return s_link_ctx;
}

/** @brief Return whether registration decides composition members at once (OPENPETE_MATERIAL_LINK_EAGER=1), a census instrument; read on each call. */
static int link_eager(void) {
    const char* e = op_envrow_get("OPENPETE_MATERIAL_LINK_EAGER");
    return e && *e && *e != '0';
}

/* What a one-member compile needs to go through the shader's compile cache. */
typedef struct {
    cache_slot_t slot;      /* log_path is the compile's own */
    openpete_mod_files_t at; /* the shader's, for its includes */
} link_cache_t;

/** @brief Compile a one-member module through the shader's compile cache (an openpete_mod_link_compile_fn).
 *
 * The cache files are named `<flat><profile>.link`. The build key covers the
 * generated text and the stamp the files it includes, so an edit to the
 * source, an included file, the compiler or the generator recompiles.
 * @param user The link_cache_t.
 * @param text The module text.
 * @param preamble The profile preamble, or NULL.
 * @param log_path The failure log path.
 * @param out Receives the words.
 * @return The word count, 0 on failure. */
static size_t link_compile_cached(void* user, const char* text, const char* preamble,
                                  const char* log_path, uint32_t** out) {
    const link_cache_t* c = (const link_cache_t*)user;
    cache_slot_t slot = c->slot;
    slot.log_path = log_path;
    openpete_mod_glsl_input_t in;
    shader_input(&in, text, MOD_SHADER_STAGE_FRAG, &c->at, slot.path);
    in.preamble = preamble;
    MOD_LT_BEGIN(lt);
    const int io_was = openpete_mod_link_trace_io(1);
    const size_t n = compile_cached(&slot, &in, NULL, out);
    openpete_mod_link_trace_io(io_was);
    MOD_LT_END(MOD_LT_CACHE, lt);
    return n;
}

/** @brief Return whether a module is a material fragment: it names the contract function `op_material(`. */
static int shader_is_material(int stage, const uint32_t* w, size_t n) {
    static const char k_material_fn[] = "op_material(";
    return stage == MOD_SHADER_STAGE_FRAG &&
           openpete_mod_spv_has_name(w, n, k_material_fn, sizeof k_material_fn - 1);
}

/** @brief Refuse the modules of a material fragment pinned at api 13 or later whose op_material reaches a discard.
 *
 * The stock module's refusal refuses the shader; a refused terrain,
 * portal or actor profile is freed and its draws stay on the engine's own
 * stages (the actor profile's on the stock profile), as for a profile that
 * fails to compile.
 * @param pin The owner's api pin.
 * @param words The stock module.
 * @param n Its word count.
 * @param prof The extra profiles; a refused one is freed and cleared.
 * @return 0, or -1 when the stock module is refused. */
static int shader_refuse_discard(int pin, const char* id, const char* path, const uint32_t* words,
                                 size_t n, mod_shader_t* prof) {
    if (openpete_mod_link_discard_refused(pin, words, n)) {
        OPL_ERROR_F("mods", "%s: shader %s: op_material reaches a discard, which the material "
                    "contract forbids (api %d) - refused", id, path, pin);
        return -1;
    }
    static const char* const k_name[3] = { "terrain", "portal", "actor" };
    uint32_t** spv[3] = { &prof->spv_ter, &prof->spv_portal, &prof->spv_actor };
    size_t* words_n[3] = { &prof->spv_ter_words, &prof->spv_portal_words, &prof->spv_actor_words };
    for (int p = 0; p < 3; p++) {
        if (!*spv[p] || !openpete_mod_link_discard_refused(pin, *spv[p], *words_n[p])) continue;
        OPL_ERROR_F("mods", "%s: shader %s: %s profile's op_material reaches a discard - "
                    "refused, its draws stay stock", id, path, k_name[p]);
        free(*spv[p]);
        *spv[p] = NULL;
        *words_n[p] = 0;
    }
    return 0;
}

/** @brief Log a material fragment's composition verdict per profile. */
static void shader_link_log(const char* id, const char* path, const mod_shader_t* prof) {
    static const char* const k_prof[OPENPETE_MOD_LINK_PROFILES] = { "stock", "terrain", "portal" };
    for (int p = 0; p < prof->link_n; p++) {
        const openpete_mod_link_member_t* m = &prof->link[p];
        OPL_INFO_F("mods", "%s: shader %s [%s]: composition %s%s%s%s", id, path, k_prof[p],
                   openpete_mod_link_verdict_name(m->verdict), m->identity ? ", identity" : "",
                   m->reason[0] ? " - " : "", m->reason);
    }
}

/** @brief Inspect the composition member of each profile of a material fragment at registration (mod_mat_link.h).
 *
 * Reads SPIR-V only: identity, discard and the block layout, verdict
 * pending until openpete_mods_shader_link_resolve runs the source checks
 * and the one-member compile. A prebuilt (no source) is unlinkable on every
 * profile; a profile with no module (its compile failed or it was refused)
 * is unlinkable.
 * @param has_src Nonzero when the shader was compiled from source.
 * @param words The stock module, before the table move.
 * @param n Its word count.
 * @param prof The extra profiles; receives link and link_n. */
static void shader_link_members(int has_src, const uint32_t* words, size_t n, mod_shader_t* prof) {
    const int contract = shader_spv_contract(words, n);
    const uint32_t* spv[OPENPETE_MOD_LINK_PROFILES] = { words, prof->spv_ter, prof->spv_portal };
    const size_t wn[OPENPETE_MOD_LINK_PROFILES] = { n, prof->spv_ter_words, prof->spv_portal_words };
    prof->link_n = contract == OPENPETE_MATERIAL_CONTRACT_SCENE ? OPENPETE_MOD_LINK_PROFILES : 1;
    for (int p = 0; p < prof->link_n; p++) {
        openpete_mod_link_member_t* m = &prof->link[p];
        if (!spv[p]) {
            memset(m, 0, sizeof *m);
            m->verdict = OPENPETE_MOD_LINK_COMPILE;
            m->contract = contract;
            m->profile = p;
            m->block_fields = -1;
            snprintf(m->reason, sizeof m->reason, "no module in this profile");
        } else if (has_src) {
            openpete_mod_link_inspect(contract, p, spv[p], wn[p], m);
        } else {
            openpete_mod_link_prebuilt(contract, p, spv[p], wn[p], m);
        }
    }
}

/** @brief Apply the discard refusal to a material fragment's modules and inspect its composition members.
 *
 * @param pin The owner's api pin.
 * @param has_src Nonzero when the shader was compiled from source.
 * @param id The mod id, for log lines.
 * @param path The shader's mod-relative path, for log lines.
 * @param words The stock module.
 * @param n Its word count.
 * @param prof The extra profiles; receives link and link_n.
 * @return 0, or -1 when the stock module is refused. */
static int shader_material_members(int pin, int has_src, const char* id, const char* path,
                                   const uint32_t* words, size_t n, mod_shader_t* prof) {
    if (shader_refuse_discard(pin, id, path, words, n, prof) != 0) return -1;
    shader_link_members(has_src, words, n, prof);
    return 0;
}

/** @brief Decide the pending composition members of one shader through a link context: preprocess, source checks and the one-member compile through its compile cache.
 *
 * Reads the source again from `<mod>/<path>` and recomputes its build key;
 * a source that no longer reads, or whose key cannot be computed, leaves
 * the members pending. Logs each decided profile's verdict. Reads only
 * the shader's owner, path, directory and members, so it runs on a copy.
 * @param ctx The link context, used by one thread at a time.
 * @param sh The shader, or a copy of it.
 * @return The number of profiles decided. */
static int shader_link_decide_ctx(openpete_mod_link_ctx_t* ctx, mod_shader_t* sh) {
    static const char* const k_suffix[OPENPETE_MOD_LINK_PROFILES] = { ".link", ".terrain.link",
                                                                      ".portal.link" };
    char src_path[MOD_SHADER_PATH_MAX * 3], build_dir[MOD_SHADER_PATH_MAX * 3], read_path[OPENPETE_PATH_MAX];
    char flat[MOD_SHADER_PATH_MAX];
    char log_path[sizeof build_dir + sizeof flat + sizeof ".link.log"];
    const openpete_mod_files_t at = files_of(sh);
    openpete_mod_glsl_input_t dirs;
    snprintf(src_path, sizeof src_path, "%s/%s", sh->mod_dir, sh->path);
    openpete_mod_glsl_input_made(&dirs, at.made, sh->path);
    source_path(&at, sh->path, read_path, sizeof read_path);
    snprintf(build_dir, sizeof build_dir, "%s/.build/shaders", sh->mod_dir);
    flatten_path(sh->path, flat, sizeof flat);
    snprintf(log_path, sizeof log_path, "%s/%s.link.log", build_dir, flat);
    MOD_LT_BEGIN(lt_src);
    char* src = ctx ? openpete_mod_glsl_read_file(read_path, NULL) : NULL;
    MOD_LT_END(MOD_LT_SRC, lt_src);
    if (!src) return 0;
    int decided = 0;
    for (int p = 0; p < sh->link_n; p++) {
        if (sh->link[p].verdict != OPENPETE_MOD_LINK_PENDING) continue;
        link_cache_t c = { { build_dir, flat, k_suffix[p], 1, NULL, sh->owner, sh->path, NULL, 0 }, at };
        /* Covers the member's preprocess; its compile (compile_cached) sets
         * and clears a line of its own. */
        // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage): link_n is 0, 1 or the size of k_suffix
        shader_crumb_set("reading", sh->owner, sh->path, k_suffix[p]);
        openpete_mod_link_prepare(ctx, src, src_path, dirs.made_shader_dir, link_compile_cached, &c, log_path, &sh->link[p]);
        openpete_crash_crumb_clear();
        decided++;
    }
    free(src);
    MOD_LT_BEGIN(lt_log);
    if (decided) shader_link_log(sh->owner, sh->path, sh);
    MOD_LT_END(MOD_LT_LOG, lt_log);
    return decided;
}

/** @brief Decide the pending composition members of one shader through the registry's link context (shader_link_decide_ctx).
 *
 * @param sh The shader.
 * @return The number of profiles decided. */
static int shader_link_decide(mod_shader_t* sh) {
    return shader_link_decide_ctx(link_ctx(), sh);
}

/** @brief Test a prebuilt module's `<path>.spv.ihash` sidecar against the interface the module was compiled against, as it is now (mod_shader_ihash.h).
 *
 * The log line of a missing or stale sidecar names the current hash, which
 * is how an author obtains it.
 * @param id The mod id, for log lines.
 * @param path The shader's mod-relative path, for log lines.
 * @param src_path The missing source's full path.
 * @param words The module.
 * @param n_words Its word count.
 * @return 0, or -1 (logged) for a missing or stale sidecar. */
static int shader_prebuilt_vouched(const char* id, const char* path, const char* src_path,
                                   const uint32_t* words, size_t n_words) {
    char want[65];
    const int iface = openpete_mod_shader_interface_of(openpete_mod_glsl_stage_from_path(path), words, n_words);
    if (openpete_mod_shader_interface_hash(openpete_mods_sdk_dir(), iface, want) != 0) {
        OPL_ERROR_F("mods", "%s: shader %s: out of memory hashing the shader interface - "
                    "refusing the prebuilt", id, path);
        return -1;
    }
    char side_path[OPENPETE_PATH_MAX + 16];
    snprintf(side_path, sizeof side_path, "%s.spv.ihash", src_path);
    char* side = openpete_mod_glsl_read_file(side_path, NULL);
    if (!side) {
        OPL_ERROR_F("mods", "%s: shader %s: no source and no %s.spv.ihash "
                    "sidecar - refusing the prebuilt (unverifiable "
                    "interface; this SDK's hash for it is %s)", id, path, path, want);
        return -1;
    }
    side[strcspn(side, "\r\n")] = '\0';
    const int stale = !openpete_mod_shader_interface_serves(side, want);
    free(side);
    if (stale)
        OPL_ERROR_F("mods", "%s: shader %s: prebuilt .spv was built "
                    "against a DIFFERENT shader interface - refused "
                    "(re-issue with the current SDK, whose hash for it is %s)", id, path, want);
    return stale ? -1 : 0;
}

/** @brief Load an author-shipped prebuilt module: `<path>.spv` beside a missing source, accepted only with a sidecar shader_prebuilt_vouched accepts.
 *
 * @param id The mod id, for log lines.
 * @param path The shader's mod-relative path, for log lines.
 * @param src_path The missing source's full path.
 * @param words Receives the malloc'd words.
 * @param n_words Receives their count.
 * @return 0, or -1 (logged) for a missing or malformed module, a missing or stale sidecar, or a module declaring the Float64 capability. */
static int shader_load_prebuilt(const char* id, const char* path, const char* src_path,
                                uint32_t** words, size_t* n_words) {
    char pre_path[OPENPETE_PATH_MAX + 8];
    snprintf(pre_path, sizeof pre_path, "%s.spv", src_path);
    size_t len = 0;
    char* pre = openpete_mod_glsl_read_file(pre_path, &len);
    if (!pre || (len & 3u) != 0 || !openpete_mod_spv_whole((const uint32_t*)pre, len / 4)) {
        OPL_ERROR_F("mods", "%s: shader %s: %s.spv is %s", id, path, path,
                    pre ? "damaged or cut short - refused" : "missing");
        free(pre);
        return -1;
    }
    if (shader_prebuilt_vouched(id, path, src_path, (const uint32_t*)pre, len / 4) != 0) {
        free(pre);
        return -1;
    }
    *words = (uint32_t*)pre;
    *n_words = len / 4;
    if (shader_refuse_float64(id, path, ".spv", words, *n_words)) return -1;
    OPL_INFO_F("mods", "%s: shader %s: prebuilt .spv accepted (%zu words)",
               id, path, *n_words);
    return 0;
}

/** @brief Free a registration's modules before they reach the table: the stock words, the extra profiles and the composition members. */
static void shader_modules_free(uint32_t* words, mod_shader_t* prof) {
    free(words);
    free(prof->spv_ter);
    free(prof->spv_portal);
    free(prof->spv_actor);
    for (int p = 0; p < prof->link_n; p++) openpete_mod_link_member_free(&prof->link[p]);
}

/* ------------------------------------------------------------------ */
/* the service                                                         */

/* The cache and source paths of one shader. */
typedef struct {
    char build_dir[MOD_SHADER_PATH_MAX * 2];
    char flat[MOD_SHADER_PATH_MAX];
    char log_path[MOD_SHADER_PATH_MAX * 3 + sizeof ".log"];
    char src_path[OPENPETE_PATH_MAX];
} shader_paths_t;

/** @brief Fill a shader's cache and source paths, creating `<mod>/.build/shaders/` when absent.
 *
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param p Receives the paths. */
static void shader_paths(const openpete_mod_files_t* at, const char* path, shader_paths_t* p) {
    const char* const mod_dir = at->dir;
    snprintf(p->build_dir, sizeof p->build_dir, "%s/.build", mod_dir);
    shader_mkdir(p->build_dir);
    snprintf(p->build_dir, sizeof p->build_dir, "%s/.build/shaders", mod_dir);
    shader_mkdir(p->build_dir);
    flatten_path(path, p->flat, sizeof p->flat);
    snprintf(p->log_path, sizeof p->log_path, "%s/%s.log", p->build_dir, p->flat);
    source_path(at, path, p->src_path, sizeof p->src_path);
}

void openpete_mods_shader_cache_path(const char* mod_dir, const char* path, const char* suffix, char* out, size_t cap) {
    const openpete_mod_files_t at = { mod_dir, NULL, 0 };
    shader_paths_t p;
    shader_paths(&at, path, &p);
    snprintf(out, cap, "%s/%s%s", p.build_dir, p.flat, suffix);
}

/** @brief Build a shader source's stock module and, for a material fragment, its extra profiles, each from the cache when current.
 *
 * Shared by registration and the off-thread prepare, so both produce and
 * read the same cache files. Logs nothing on failure; the caller does.
 * @param id The mod id, for log lines.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param stage Its stage.
 * @param p Its paths (shader_paths).
 * @param src The source text.
 * @param words Receives the stock module.
 * @param n_words Receives its word count.
 * @param prof Receives the extra profiles.
 * @return 0, or -1 when the stock module failed to build. */
static int shader_build_source(const char* id, const openpete_mod_files_t* at, const char* path, int stage,
                               const shader_paths_t* p, const char* src, uint32_t** words,
                               size_t* n_words, mod_shader_t* prof) {
    shader_source_key(at, path, stage, src, prof->key);
    const cache_slot_t slot = { p->build_dir, p->flat, "", 1, p->log_path, id, path, NULL, 0 };
    openpete_mod_glsl_input_t in;
    shader_input(&in, src, stage, at, path);
    *n_words = compile_cached(&slot, &in, NULL, words);
    if (*n_words == 0) return -1;
    compile_material_profiles(&slot, &in, prof);
    return 0;
}

/** @brief Fill a shader table record from a shader's built modules: its path, directory, stage, modules, stock contract and composition members; owner NULL, live 0.
 *
 * @param sh Receives the record.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param stage Its stage.
 * @param words The stock module; owned by the record.
 * @param n_words Its word count.
 * @param prof The extra profiles and composition members; owned by the record. */
static void shader_fill(mod_shader_t* sh, const openpete_mod_files_t* at, const char* path, int stage,
                        uint32_t* words, size_t n_words, const mod_shader_t* prof) {
    memset(sh, 0, sizeof *sh);
    snprintf(sh->path, sizeof sh->path, "%s", path);
    snprintf(sh->mod_dir, sizeof sh->mod_dir, "%s", at->dir);
    snprintf(sh->made_dir, sizeof sh->made_dir, "%s", at->made ? at->made : "");
    sh->stage = stage;
    sh->spv = words;
    sh->spv_words = n_words;
    sh->spv_ter = prof->spv_ter;
    sh->spv_ter_words = prof->spv_ter_words;
    sh->spv_portal = prof->spv_portal;
    sh->spv_portal_words = prof->spv_portal_words;
    sh->spv_actor = prof->spv_actor;
    sh->spv_actor_words = prof->spv_actor_words;
    sh->contract = shader_spv_contract(words, n_words);
    memcpy(sh->link, prof->link, sizeof sh->link);
    sh->link_n = prof->link_n;
    memcpy(sh->key, prof->key, sizeof sh->key);
}

/** @brief Free a shader record's modules, moved tables and composition members, and clear them. */
static void shader_slot_free(mod_shader_t* sh) {
    free(sh->spv);
    free(sh->spv_ter);
    free(sh->spv_portal);
    free(sh->spv_actor);
    sh->spv = sh->spv_ter = sh->spv_portal = sh->spv_actor = NULL;
    sh->spv_words = sh->spv_ter_words = sh->spv_portal_words = sh->spv_actor_words = 0;
    sh->spv_ter_hash = 0;
    for (int p = 0; p < MOD_SHADER_PROFILES; p++) {
        free(sh->cdata[p].bytes);
        memset(&sh->cdata[p], 0, sizeof sh->cdata[p]);
    }
    for (int p = 0; p < sh->link_n; p++) openpete_mod_link_member_free(&sh->link[p]);
    sh->link_n = 0;
    mod_twin_release(sh->twin);
    sh->twin = NULL;
}

/* What a shader's twin build reads: where the source is and the key the plain
 * modules were built under. */
typedef struct {
    char path[MOD_SHADER_PATH_MAX];
    char mod_dir[MOD_SHADER_PATH_MAX * 2];
    char made_dir[OPENPETE_PATH_MAX];
    char key[65];
} shader_twin_in_t;

/** @brief Report whether a file the plain module was compiled from changed since that compile.
 *
 * Its cache stamp lists them by content (openpete_mod_shader_stamp_current).
 * A module with no stamp on disk, whose cache could not be written, is taken
 * as unchanged.
 * @param p The shader's paths.
 * @param key The build key the plain modules were built under.
 * @return 1 when the stamp is there and no longer holds, else 0. */
static int shader_plain_stale(const shader_paths_t* p, const char* key) {
    char stamp[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    openpete_mod_shader_stamp_path(p->build_dir, p->flat, key, stamp, sizeof stamp);
    char* text = openpete_mod_glsl_read_file(stamp, NULL);
    const int stale = text && !openpete_mod_shader_stamp_current(stamp, key, openpete_mods_sdk_dir(), NULL, 0);
    free(text);
    return stale;
}

/* A form's compile through the cache: its place there, but for the ending. */
typedef struct {
    cache_slot_t slot;
    const char*  suffix;    /* the profile's */
} form_cache_t;

/** @brief Compile a form under the profile's suffix and its own ending (mod_form_job_t.compile). */
static int form_compile_cached(void* ud, const openpete_mod_glsl_input_t* in, const char* ending, uint32_t** words,
                               size_t* n) {
    static const int k_how[] = { [CACHE_FAILED] = MOD_FORM_FAILED, [CACHE_NO_MEMORY] = MOD_FORM_NO_MEMORY,
                                 [CACHE_HIT] = MOD_FORM_CACHED, [CACHE_COMPILED] = MOD_FORM_COMPILED };
    const form_cache_t* const c = (const form_cache_t*)ud;
    char suffix[80];
    int how;
    snprintf(suffix, sizeof suffix, "%s%s", c->suffix, ending);
    cache_slot_t slot = c->slot;
    slot.suffix = suffix;
    *n = compile_cached(&slot, in, &how, words);
    return k_how[how];
}

/** @brief Delete the files of a form a shader no longer comes to (mod_form_job_t.forget). */
static void form_forget_cached(void* ud, const char* ending) {
    const form_cache_t* const c = (const form_cache_t*)ud;
    char name[MOD_SHADER_PATH_MAX + 80];
    snprintf(name, sizeof name, "%s%s%s", c->slot.flat, c->suffix, ending);
    openpete_mod_shader_cache_forget(c->slot.build_dir, name);
}

/* The profiles of a head in the order of k_profile. */
static const int k_twin_profile[OPENPETE_MOD_TWIN_PROFILES] = {
    [OPENPETE_MOD_TWIN_STOCK] = 0, [OPENPETE_MOD_TWIN_TERRAIN] = 1, [OPENPETE_MOD_TWIN_PORTAL] = 2,
    [OPENPETE_MOD_TWIN_ACTOR] = MOD_SHADER_ACTOR };

/** @brief Return whether a record has a module to make for a profile: a plain one stands there, and the engine's filter has none for the ground. */
static int form_wants(const openpete_mod_form* f, int profile) {
    return ((f->head->has >> profile) & 1u) && (f->filter || profile != OPENPETE_MOD_TWIN_TERRAIN);
}

/** @brief Compile a shader's modules for one filter from its source through the shader compile cache (a mod_twin_build_fn).
 *
 * The cache files take the profile's suffix and the filter's. A source edited
 * since its shader was registered has another build key, and an edited include
 * leaves the plain module's stamp stale (shader_plain_stale): the shader then
 * draws plain until the edit is registered.
 * @param f The record; its head's input is the shader_twin_in_t. */
static void shader_twin_build(openpete_mod_form* f) {
    const shader_twin_in_t* in = (const shader_twin_in_t*)f->head->in;
    shader_paths_t p;
    char key[65], log[sizeof p.log_path + 32];
    const openpete_mod_files_t at = { in->mod_dir, in->made_dir, in->made_dir[0] != '\0' };
    shader_paths(&at, in->path, &p);
    snprintf(log, sizeof log, "%s/%s%s%.16s.log", p.build_dir, p.flat, f->filter ? ".flt-" : "", f->filter ? f->filter->key : "");
    const unsigned starved = openpete_mod_glsl_reads_starved();
    char* src = openpete_mod_glsl_read_file(p.src_path, NULL);
    if (src) shader_source_key(&at, in->path, MOD_SHADER_STAGE_FRAG, src, key);
    const int changed = !src || strcmp(key, in->key) != 0 || shader_plain_stale(&p, key);
    if (openpete_mod_glsl_reads_starved() != starved) {
        for (int i = 0; i < OPENPETE_MOD_TWIN_PROFILES; i++)
            if (form_wants(f, i)) mod_form_fail(f, i, 1);
        free(src);
        return;
    }
    if (changed) {
        OPL_WARN_F("mods", "%s: shader %s: the source or an include changed since it was registered - its draws stay "
                   "unfiltered", f->head->owner, in->path);
        free(src);
        return;
    }
    openpete_mod_glsl_input_t glsl;
    shader_input(&glsl, src, MOD_SHADER_STAGE_FRAG, &at, in->path);
    for (int i = 0; i < OPENPETE_MOD_TWIN_PROFILES; i++) {
        if (!form_wants(f, i)) continue;
        form_cache_t c = { { p.build_dir, p.flat, NULL, 1, log, f->head->owner, in->path, NULL, 0 },
                           k_profile[k_twin_profile[i]].suffix };
        glsl.preamble = k_profile[k_twin_profile[i]].preamble;
        const mod_form_job_t j = { f, i, &glsl, form_compile_cached, form_forget_cached, &c, in->path, log };
        mod_form_make(&j);
    }
    free(src);
}

/** @brief Give a table entry its head when it is a material fragment built from source; on allocation failure it has none and draws unfiltered.
 *
 * @param sh The entry, its modules finished. */
static void shader_twin_attach(mod_shader_t* sh) {
    if (!sh->key[0] || !shader_is_material(sh->stage, sh->spv, sh->spv_words)) return;
    shader_twin_in_t* in = (shader_twin_in_t*)calloc(1, sizeof *in);
    if (!in) return;
    snprintf(in->path, sizeof in->path, "%s", sh->path);
    snprintf(in->mod_dir, sizeof in->mod_dir, "%s", sh->mod_dir);
    snprintf(in->made_dir, sizeof in->made_dir, "%s", sh->made_dir);
    memcpy(in->key, sh->key, sizeof in->key);
    sh->twin = mod_twin_new(shader_twin_build, sh->owner, in, 1);
    if (!sh->twin) { free(in); return; }
    const uint32_t* const spv[MOD_SHADER_PROFILES] = { sh->spv, sh->spv_ter, sh->spv_portal, sh->spv_actor };
    const size_t words[MOD_SHADER_PROFILES] = { sh->spv_words, sh->spv_ter_words, sh->spv_portal_words, sh->spv_actor_words };
    for (int i = 0; i < OPENPETE_MOD_TWIN_PROFILES; i++) {
        const int p = k_twin_profile[i];
        if (spv[p]) mod_twin_plain(sh->twin, i, spv[p], words[p], &sh->cdata[p], (sh->alpha_kept >> p) & 1u);
    }
}

/* The heads of the engine's stages, by their place in mod_filter_stages.h. */
#define STAGE_TWINS_MAX 16
static _Atomic(openpete_mod_twin*) s_stage_twins[STAGE_TWINS_MAX];

/** @brief Compile a stage of the engine with a mod's filter in it, from its source in the SDK (a mod_twin_build_fn).
 *
 * Its cache files lie with the filter's mod, `flt-<16 digits>-<stage>`.
 * @param f The record; its head's input is the openpete_mod_filter_stage_t. */
static void stage_twin_build(openpete_mod_form* f) {
    const openpete_mod_filter_stage_t* const row = (const openpete_mod_filter_stage_t*)f->head->in;
    char path[MOD_SHADER_PATH_MAX], flat[MOD_SHADER_PATH_MAX];
    shader_paths_t p;
    snprintf(path, sizeof path, "shaders/%s", row->source);
    snprintf(flat, sizeof flat, "flt-%.16s-%.*s", f->filter ? f->filter->key : "", (int)strcspn(row->stock, "."), row->stock);
    if (!f->filter) return;   /* the engine has those of its own filter */
    const openpete_mod_files_t at = { f->dir, NULL, 0 };
    shader_paths(&at, flat, &p);
    char src_path[MOD_SHADER_PATH_MAX * 3];
    snprintf(src_path, sizeof src_path, "%s/%s", openpete_mods_sdk_dir(), path);
    const unsigned starved = openpete_mod_glsl_reads_starved();
    char* const src = openpete_mod_glsl_read_file(src_path, NULL);
    if (!src) {
        const int memory = openpete_mod_glsl_reads_starved() != starved;
        if (!memory)
            OPL_ERROR_F("mods", "%s: %s does not read: no face can be drawn with a mod's texture filter", f->mod, src_path);
        mod_form_fail(f, OPENPETE_MOD_TWIN_STOCK, memory);
        return;
    }
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, src, MOD_SHADER_STAGE_FRAG, openpete_mods_sdk_dir(), src_path, openpete_mods_sdk_dir());
    in.preamble = row->defines;
    form_cache_t c = { { p.build_dir, p.flat, NULL, 1, p.log_path, f->mod, row->stock, NULL, 0 }, "" };
    const mod_form_job_t j = { f, OPENPETE_MOD_TWIN_STOCK, &in, form_compile_cached, NULL, &c, row->stock, p.log_path };
    mod_form_make(&j);
    free(src);
}

openpete_mod_twin* openpete_mods_stage_twin(const char* frag_spv) {
    const openpete_mod_filter_stage_t* const row = openpete_mod_filter_stage_find(frag_spv);
    if (!row) return NULL;
    int at = 0;
    while (openpete_mod_filter_stage(at) != row) at++;
    if (at >= STAGE_TWINS_MAX) return NULL;
    openpete_mod_twin* t = atomic_load(&s_stage_twins[at]);
    if (t) return t;
    openpete_mod_twin* const made = mod_twin_new(stage_twin_build, "engine", (void*)(uintptr_t)row, 0);
    if (!made) return NULL;
    made->engine = 1;
    made->has = 1u << OPENPETE_MOD_TWIN_STOCK;
    if (atomic_compare_exchange_strong(&s_stage_twins[at], &t, made)) return made;
    mod_twin_release(made);
    return t;
}

/** @brief Append a finished shader record to the table under a mod's ownership, log its moved tables, and decide its composition members when OPENPETE_MATERIAL_LINK_EAGER is set.
 *
 * @param built The record (shader_fill, shader_finish_modules); its modules
 *        move to the table, or are freed when the table cannot grow.
 * @param id The owning mod id.
 * @param moved The profile mask shader_finish_modules returned.
 * @return The handle, or -1 when the table cannot grow. */
static int shader_table_add(mod_shader_t* built, const char* id, unsigned moved) {
    if (!s_shaders.elem_size)
        mod_cvec_init(&s_shaders, sizeof(mod_shader_t), MOD_SHADER_BLOCK,
                      "shaders", MOD_SHADER_BLOCK);
    mod_shader_t* sh = (mod_shader_t*)mod_cvec_push(&s_shaders);
    if (!sh) {
        OPL_ERROR_F("mods", "%s: shader table allocation failed", id);
        shader_slot_free(built);
        return -1;
    }
    *sh = *built;
    sh->owner = id;
    sh->live = 1;
    shader_twin_attach(sh);
    shader_tables_log(sh, id, moved);
    if (link_eager()) shader_link_decide(sh);
    return shader_count() - 1;
}

/* ------------------------------------------------------------------ */
/* shaders the prepare worker hands to the entry                       */

/* A file a parked shader was built from: its size and modification time,
 * read before the worker re-verified the stamps; present 0 for a path the
 * include resolution probed and found absent. */
typedef struct {
    char      path[OPENPETE_PATH_MAX];
    long long size, mtime_ns;
    int       present;
} prep_file_t;

/* A shader the prepare worker built whole for the entry that follows: the
 * record registration would make (modules, composition members inspected,
 * tables moved, terrain profile hashed) and the files it was built from.
 * Listed in s_parked under s_failed_lock; taken by the entry's registration
 * of the same directory, path, stage and api pin; freed unused by
 * openpete_mods_shader_prepare_forget. */
typedef struct prep_park {
    struct prep_park* next;
    mod_shader_t      sh;      /* owner NULL, live 0 */
    int               pin;
    unsigned          moved;   /* shader_finish_modules' mask, for the entry's log lines */
    prep_file_t*      files;
    int               n_files, cap_files;
    int               oom;     /* a file record could not be stored */
} prep_park_t;
static prep_park_t* s_parked OP_GUARDED_BY_CAP(s_failed_lock);

/** @brief Read a file's size and modification time into a file record, or mark it absent.
 *
 * @param path The file.
 * @param f Receives present, size and mtime_ns; the path is not written. */
static void file_sig(const char* path, prep_file_t* f) {
    struct stat st;
    f->present = stat(path, &st) == 0;
    f->size = f->present ? (long long)st.st_size : -1;
#if defined(_WIN32)
    f->mtime_ns = f->present ? (long long)st.st_mtime * 1000000000LL : 0;
#elif defined(__APPLE__)
    f->mtime_ns = f->present ? (long long)st.st_mtimespec.tv_sec * 1000000000LL +
                               st.st_mtimespec.tv_nsec : 0;
#else
    f->mtime_ns = f->present ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
#endif
}

/** @brief Record one file of a parked shader with its current signature, once per path (an openpete_mod_shader_stamp_each_dep callback).
 *
 * @param ud The prep_park_t; its oom is set when the list cannot grow.
 * @param path The file. */
static void park_add_file(void* ud, const char* path) {
    prep_park_t* pk = (prep_park_t*)ud;
    for (int i = 0; i < pk->n_files; i++)
        if (strcmp(pk->files[i].path, path) == 0) return;
    if (pk->n_files == pk->cap_files) {
        const int cap = pk->cap_files ? pk->cap_files * 2 : 32;
        prep_file_t* grown = (prep_file_t*)realloc(pk->files, (size_t)cap * sizeof *grown);
        if (!grown) { pk->oom = 1; return; }
        pk->files = grown;
        pk->cap_files = cap;
    }
    prep_file_t* f = &pk->files[pk->n_files++];
    snprintf(f->path, sizeof f->path, "%s", path);
    file_sig(path, f);
}

/** @brief Record the files a parked shader was built from, then check that its source and every profile's stamp still hold.
 *
 * The source and every dependency its profiles' stamps list are recorded
 * first and the key and stamps checked after, so a file the entry finds
 * with the recorded signature has the content the stamps hashed.
 * @param pk The parked shader, its record filled.
 * @param p Its paths.
 * @param src The source it was built from.
 * @return 0, or -1 when the source changed, a stamp does not read or no longer holds, or a record could not be stored. */
static int park_collect(prep_park_t* pk, const shader_paths_t* p, const char* src) {
    const void* mod[MOD_SHADER_PROFILES] = { pk->sh.spv, pk->sh.spv_ter, pk->sh.spv_portal,
                                             pk->sh.spv_actor };
    char stamp[MOD_SHADER_PROFILES][OPENPETE_MOD_SHADER_CACHE_PATH_MAX], key[MOD_SHADER_PROFILES][65];
    openpete_mod_glsl_input_t in;
    const openpete_mod_files_t at = files_of(&pk->sh);
    shader_input(&in, src, pk->sh.stage, &at, pk->sh.path);
    park_add_file(pk, p->src_path);
    for (int i = 0; i < MOD_SHADER_PROFILES; i++) {
        if (!mod[i]) continue;
        char name[sizeof p->flat + 32];
        snprintf(name, sizeof name, "%s%s", p->flat, k_profile[i].suffix);
        in.preamble = k_profile[i].preamble;
        openpete_mod_glsl_key(&in, key[i]);
        openpete_mod_shader_stamp_path(p->build_dir, name, key[i], stamp[i], sizeof stamp[i]);
        if (openpete_mod_shader_stamp_each_dep(stamp[i], openpete_mods_sdk_dir(), park_add_file, pk) < 0) return -1;
    }
    char* now = pk->oom ? NULL : openpete_mod_glsl_read_file(p->src_path, NULL);
    int rc = now && strcmp(now, src) == 0 ? 0 : -1;
    free(now);
    for (int i = 0; i < MOD_SHADER_PROFILES && rc == 0; i++)
        if (mod[i] && !openpete_mod_shader_stamp_current(stamp[i], key[i], openpete_mods_sdk_dir(), NULL, 0)) rc = -1;
    return rc;
}

/** @brief Report whether every file a parked shader was built from still has its recorded signature.
 *
 * @param pk The parked shader.
 * @return 1 when none changed, appeared or went away, else 0. */
static int park_files_current(const prep_park_t* pk) {
    for (int i = 0; i < pk->n_files; i++) {
        prep_file_t now;
        file_sig(pk->files[i].path, &now);
        if (now.present != pk->files[i].present || now.size != pk->files[i].size ||
            now.mtime_ns != pk->files[i].mtime_ns)
            return 0;
    }
    return 1;
}

/** @brief Free a parked shader, with its record's modules when they were not handed to the table.
 *
 * @param pk The parked shader, unlinked.
 * @param modules Nonzero to free the record's modules too. */
static void park_free(prep_park_t* pk, int modules) {
    if (modules) shader_slot_free(&pk->sh);
    free(pk->files);
    free(pk);
}

/** @brief Report whether a material fragment's stock module or any extra profile reaches a discard its owner's api pin refuses (openpete_mod_link_discard_refused); logs nothing. */
static int shader_discard_any(int pin, const uint32_t* words, size_t n, const mod_shader_t* prof) {
    const uint32_t* spv[3] = { prof->spv_ter, prof->spv_portal, prof->spv_actor };
    const size_t wn[3] = { prof->spv_ter_words, prof->spv_portal_words, prof->spv_actor_words };
    int refused = openpete_mod_link_discard_refused(pin, words, n);
    for (int p = 0; p < 3 && !refused; p++)
        refused = spv[p] && openpete_mod_link_discard_refused(pin, spv[p], wn[p]);
    return refused;
}

/** @brief Park a shader the prepare worker built, for its entry to install without rebuilding it.
 *
 * Runs what registration runs after the build, which logs nothing: the
 * composition member inspection, the table move and the terrain-profile
 * hash. A shader whose entry has a line to log (a profile failure, a
 * discard refusal) is not parked, nor one whose stamps no longer hold
 * (park_collect); its entry builds it from the cache as before.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param stage Its stage.
 * @param pin The owner's api pin.
 * @param p Its paths.
 * @param src The source it was built from.
 * @param words The stock module; taken.
 * @param n_words Its word count.
 * @param prof The extra profiles; taken. */
static void shader_park(const openpete_mod_files_t* at, const char* path, int stage, int pin,
                        const shader_paths_t* p, const char* src, uint32_t* words, size_t n_words,
                        mod_shader_t* prof) {
    const int material = shader_is_material(stage, words, n_words);
    prep_park_t* pk = !t_prep_unlogged && s_failed_mx &&
                      !(material && shader_discard_any(pin, words, n_words, prof))
        ? (prep_park_t*)calloc(1, sizeof *pk) : NULL;
    if (!pk) {
        shader_modules_free(words, prof);
        return;
    }
    if (material) shader_link_members(1, words, n_words, prof);
    shader_fill(&pk->sh, at, path, stage, words, n_words, prof);
    pk->pin = pin;
    pk->moved = shader_finish_modules(&pk->sh);
    if (park_collect(pk, p, src) != 0) {
        park_free(pk, 1);
        return;
    }
    failed_lock();
    pk->next = s_parked;
    s_parked = pk;
    failed_unlock();
}

/** @brief Take the newest parked shader of a directory, path, stage and api pin off the list.
 *
 * @return The parked shader, unlinked, or NULL. */
static prep_park_t* park_take(const openpete_mod_files_t* at, const char* path, int stage, int pin) {
    if (!s_failed_mx) return NULL;
    prep_park_t* hit = NULL;
    failed_lock();
    for (prep_park_t** pp = &s_parked; *pp; pp = &(*pp)->next) {
        prep_park_t* pk = *pp;
        if (pk->sh.stage != stage || pk->pin != pin || strcmp(pk->sh.path, path) != 0 ||
            strcmp(pk->sh.mod_dir, at->dir) != 0 || strcmp(pk->sh.made_dir, at->made ? at->made : "") != 0)
            continue;
        *pp = pk->next;
        hit = pk;
        break;
    }
    failed_unlock();
    return hit;
}

/** @brief Install the shader the prepare worker parked for this registration, when there is one and no file it was built from has changed since.
 *
 * @param id The owning mod id.
 * @param at The mod's directories.
 * @param path The shader's mod-relative path.
 * @param stage Its stage.
 * @param pin The owner's api pin.
 * @param handle Receives the handle, or -1 when the table cannot grow.
 * @return 1 when a parked shader was taken (installed or freed with the table full), 0 when the caller builds the shader. */
static int shader_install_parked(const char* id, const openpete_mod_files_t* at, const char* path, int stage,
                                 int pin, int* handle) {
    prep_park_t* pk = park_take(at, path, stage, pin);
    if (!pk) return 0;
    if (!park_files_current(pk)) {
        OPL_INFO_F("mods", "%s: shader %s: a file changed since its prepare - building it again",
                   id, path);
        park_free(pk, 1);
        return 0;
    }
    *handle = shader_table_add(&pk->sh, id, pk->moved);
    park_free(pk, 0);
    if (*handle >= 0) OPL_INFO_F("mods", "%s: shader %s: installed as prepared", id, path);
    return 1;
}

void openpete_mods_shader_prepare_forget(const char* mod_dir) {
    if (!s_failed_mx || !mod_dir) return;
    const size_t n = strlen(mod_dir);
    failed_lock();
    int kept = 0;
    for (int i = 0; i < s_n_failed; i++)
        if (strncmp(s_failed[i].stamp, mod_dir, n) != 0) s_failed[kept++] = s_failed[i];
    s_n_failed = kept;
    prep_park_t* drop = NULL;
    for (prep_park_t** pp = &s_parked; *pp;) {
        prep_park_t* pk = *pp;
        if (strcmp(pk->sh.mod_dir, mod_dir) != 0) { pp = &pk->next; continue; }
        *pp = pk->next;
        pk->next = drop;
        drop = pk;
    }
    failed_unlock();
    while (drop) {
        prep_park_t* next = drop->next;
        park_free(drop, 1);
        drop = next;
    }
}

int openpete_mods_shader_prepare(const char* id, const openpete_mod_files_t* at, const char* path, int pin) {
    if (!id || !at || !path || !*path || strstr(path, "..") ||
        strlen(path) >= MOD_SHADER_PATH_MAX)
        return -1;
    const int stage = openpete_mod_glsl_stage_from_path(path);
    if (stage < 0) return -1;
    shader_paths_t p;
    shader_paths(at, path, &p);
    char* src = openpete_mod_glsl_read_file(p.src_path, NULL);
    if (!src) return 0;                /* a prebuilt loads at entry; nothing compiles */
    uint32_t* words = NULL;
    size_t n_words = 0;
    mod_shader_t prof;
    memset(&prof, 0, sizeof prof);
    t_preparing = 1;
    t_prep_unlogged = 0;
    const int rc = shader_build_source(id, at, path, stage, &p, src, &words, &n_words,
                                       &prof);
    t_preparing = 0;
    if (rc != 0) shader_modules_free(words, &prof);
    else shader_park(at, path, stage, pin, &p, src, words, n_words, &prof);
    free(src);
    return rc;
}

/** @brief Prepare-worker step: build glslang's built-in symbol table (openpete_mod_glsl_prewarm), then the contract header names link contexts share (openpete_mod_link_prewarm_headers).
 *
 * @param arg The SDK root, a malloc'd string the job frees.
 * @return 0, or -1 when the glslang preprocess failed. */
static int shader_prewarm_run(void* arg) {
    const int rc = openpete_mod_glsl_prewarm();
    openpete_mod_link_prewarm_headers((const char*)arg);
    return rc;
}

/** @brief Queue glslang's one-time built-in table build and the shared contract header names on the prepare worker, once per process, unless OPENPETE_GLSL_PREWARM=0.
 *
 * Called on the first registration of a shader with source, so both
 * overlap the rest of mod loading and boot instead of stalling the first
 * link resolve: every thread's first preprocess waits on the table under
 * glslang's init lock, and every link context preprocesses each contract
 * header it uses. */
static void shader_prewarm_once(void) {
    static atomic_int s_queued;
    if (atomic_exchange(&s_queued, 1)) return;
    const char* e = op_envrow_get("OPENPETE_GLSL_PREWARM");
    if (e && strcmp(e, "0") == 0) return;
    char* sdk = strdup(openpete_mods_sdk_dir());
    if (!sdk) return;
    mod_prep_release(mod_prep_submit("glslang prewarm", shader_prewarm_run, sdk, free));
}

/** @brief Body of openpete_mods_shader_register, run under the registry write lock. */
static int openpete_mods_shader_register_locked(openpete_mod_t* self, const char* path) {
    const char* id = openpete_mods_id_of(self);
    openpete_mod_files_t files;
    openpete_mods_files_of(self, &files);
    const openpete_mod_files_t* const at = &files;
    if (!id || !files.dir || !path || !*path) return -1;
    if (openpete_mods_in_present) {
        OPL_ERROR_F("mods", "%s: shader_register refused inside a present "
                    "hook (file IO; register at entry)", id);
        return -1;
    }
    if (strstr(path, "..")) return -1;    /* stay inside the mod dir */
    if (strlen(path) >= MOD_SHADER_PATH_MAX) return -1;
    int stage = openpete_mod_glsl_stage_from_path(path);
    if (stage < 0) {
        OPL_ERROR_F("mods", "%s: shader %s: unknown stage (want .vert/.frag)",
                    id, path);
        return -1;
    }
    /* A registration after mod load (a hot reload, a live enable) may follow
     * an edit to a file the link-cache prefetch holds: reads go to the files. */
    (void)openpete_mod_link_prefetch_end(NULL);
    const int pin = openpete_mods_api_pin_of(self);
    int handle = -1;
    if (shader_install_parked(id, at, path, stage, pin, &handle)) return handle;
    shader_paths_t p;
    shader_paths(at, path, &p);

    uint32_t* words = NULL;
    size_t n_words = 0;
    mod_shader_t prof;                 /* the extra material profiles */
    memset(&prof, 0, sizeof prof);

    char* src = openpete_mod_glsl_read_file(p.src_path, NULL);
    if (src) {
        shader_prewarm_once();
        const int rc = shader_build_source(id, at, path, stage, &p, src, &words,
                                           &n_words, &prof);
        if (rc != 0) {
            OPL_ERROR_F("mods", "%s: shader %s: compile FAILED (see %s) "
                        "- effect unavailable", id, path, p.log_path);
            free(src);
            shader_modules_free(words, &prof);
            return -1;
        }
    } else if (shader_load_prebuilt(id, path, p.src_path, &words, &n_words) != 0) {
        return -1;
    }
    const int refused = shader_is_material(stage, words, n_words) &&
        shader_material_members(pin, src != NULL, id, path, words, n_words, &prof) != 0;
    free(src);
    if (refused) { shader_modules_free(words, &prof); return -1; }

    mod_shader_t built;
    shader_fill(&built, at, path, stage, words, n_words, &prof);
    const unsigned moved = shader_finish_modules(&built);
    return shader_table_add(&built, id, moved);
}
int openpete_mods_shader_register(openpete_mod_t* self, const char* path) { REG_WR(); int r_ = openpete_mods_shader_register_locked(self, path); REG_WR_END(); return r_; }


const uint32_t* openpete_mods_shader_spv(int handle, size_t* words,
                                         int* stage) {
    const mod_shader_t* sh;
    if (handle < 0 || handle >= shader_count()) return NULL;
    sh = shader_at(handle);
    if (!sh->live) return NULL;
    if (words) *words = sh->spv_words;
    if (stage) *stage = sh->stage;
    return sh->spv;
}

/* The retained-terrain profile of a material fragment; NULL when it has none. */
const uint32_t* openpete_mods_shader_spv_terrain(int handle, size_t* words) {
    const mod_shader_t* sh;
    if (handle < 0 || handle >= shader_count()) return NULL;
    sh = shader_at(handle);
    if (!sh->live) return NULL;
    if (words) *words = sh->spv_ter_words;
    return sh->spv_ter;
}

/* The portal profile of a material fragment; NULL when it has none. */
const uint32_t* openpete_mods_shader_spv_portal(int handle, size_t* words) {
    const mod_shader_t* sh;
    if (handle < 0 || handle >= shader_count()) return NULL;
    sh = shader_at(handle);
    if (!sh->live) return NULL;
    if (words) *words = sh->spv_portal_words;
    return sh->spv_portal;
}

/** @brief Return the actor profile of a material fragment (OP_PROFILE_ACTOR), the walked scene half with a depth export, for moby faces.
 *
 * @param handle Shader handle.
 * @param words Receives the word count.
 * @return The words, or NULL when the handle is out of range or swept, or
 *         the shader has no actor profile. */
static const uint32_t* shader_spv_actor(int handle, size_t* words) {
    *words = 0;
    if (handle < 0 || handle >= shader_count()) return NULL;
    const mod_shader_t* sh = shader_at(handle);
    if (!sh->live || !sh->spv_actor) return NULL;
    *words = sh->spv_actor_words;
    return sh->spv_actor;
}

int openpete_mods_shader_alpha_kept(int handle, int profile) {
    if (handle < 0 || handle >= shader_count() || profile < 0 || profile >= MOD_SHADER_PROFILES) return 0;
    const mod_shader_t* sh = shader_at(handle);
    return sh->live && ((sh->alpha_kept >> profile) & 1u);
}

const struct openpete_mod_link_member* openpete_mods_shader_link(int handle, int profile) {
    if (handle < 0 || handle >= shader_count()) return NULL;
    const mod_shader_t* sh = shader_at(handle);
    if (!sh->live || profile < 0 || profile >= sh->link_n) return NULL;
    return &sh->link[profile];
}

/** @brief Copy a fragment shader's composition verdicts onto every material it shades: bit p of the link mask for each linkable profile p, of the identity mask for each identity profile.
 *
 * @param handle The fragment shader handle.
 * @param sh The shader. */
static void shader_link_to_materials(int handle, const mod_shader_t* sh) {
    unsigned link = 0, ident = 0;
    for (int p = 0; p < sh->link_n; p++) {
        if (sh->link[p].verdict == OPENPETE_MOD_LINK_OK) link |= 1u << p;
        if (sh->link[p].identity) ident |= 1u << p;
    }
    mod_mat_set_link_of_frag(handle, link, ident);
}

int openpete_mods_shader_link_resolve(int handle) {
    if (handle < 0 || handle >= shader_count()) return 0;
    mod_shader_t* sh = shader_at(handle);
    if (!sh->live) return 0;
    const int decided = shader_link_decide(sh);
    if (decided) shader_link_to_materials(handle, sh);
    return decided;
}

/** @brief Describe one fragment profile's moved constant tables for the renderer.
 *
 * @param handle Shader handle; out of range, swept or negative gives none.
 * @param profile 0 stock, 1 terrain, 2 portal, MOD_SHADER_ACTOR.
 * @param out Receives the table block bytes, their length (0 = none) and
 *        the renderer's cache slot for the device copy. */
static void shader_cdata(int handle, int profile, openpete_mod_cdata_t* out) {
    memset(out, 0, sizeof *out);
    if (handle < 0 || handle >= shader_count()) return;
    mod_shader_t* sh = shader_at(handle);
    if (!sh->live || !sh->cdata[profile].len) return;
    out->bytes = sh->cdata[profile].bytes;
    out->len = sh->cdata[profile].len;
    out->gpu = &sh->cdata_gpu[profile];
}

/** @brief Body of openpete_mods_shader_remove_owner, run under the registry write lock.
 *
 * Frees the SPIR-V profiles, moved tables and composition members of every
 * live shader the mod owns and marks the slot dead; the slot is not reused,
 * so a stale handle reads as swept. */
static void openpete_mods_shader_remove_owner_locked(const char* mod_id) {
    for (int i = 0; i < shader_count(); i++) {
        mod_shader_t* sh = shader_at(i);
        if (!sh->live || !sh->owner) continue;
        if (strcmp(sh->owner, mod_id) != 0) continue;
        shader_slot_free(sh);
        sh->live = 0;   /* slot stays dead: stale handles error */
    }
}
void openpete_mods_shader_remove_owner(const char* mod_id) { REG_WR(); openpete_mods_shader_remove_owner_locked(mod_id); REG_WR_END(); }


/* Watch key of <mod>/shaders/ for the loader's hot-reload poll. */
int openpete_mods_shader_watch_key(const char* mod_dir, char key_out[65]) {
    char dir[MOD_SHADER_PATH_MAX * 2];
    snprintf(dir, sizeof dir, "%s/shaders", mod_dir);
    char names[64][128];
    int n = openpete_mod_shader_list_dir_sorted(dir, ".vert;.frag;.glsl;.spv;.ihash", names, 64);
    if (n <= 0) { snprintf(key_out, 65, "-"); return 0; }
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    for (int i = 0; i < n; i++) {
        char p[MOD_SHADER_PATH_MAX * 2 + 128];
        snprintf(p, sizeof p, "%s/%.*s", dir, (int)sizeof names[i] - 1, names[i]);
        key_update_str(&hc, names[i]);
        (void)key_update_file(&hc, p);
    }
    uint8_t digest[32];
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, key_out);
    return 0;
}

/* ------------------------------------------------------------------ */
/* STUB_ONCE logs one warning per use site that a mod API entry is not
 * available in this engine build. No entry point in this file uses it. */

#define STUB_ONCE(what)                                                     \
    do {                                                                    \
        static int s_warned = 0;                                            \
        if (!s_warned) {                                                    \
            s_warned = 1;                                                   \
            OPL_WARN_F("mods", "%s: " what " is not available in this "     \
                       "engine build yet", openpete_mods_id_of(self));      \
        }                                                                   \
    } while (0)

/* ------------------------------------------------------------------ */
/* postfx: registry + the renderer-facing collect. The GPU
 * pipeline object is executor-owned (native_render.c) but cached in
 * the slot via pass.pipeline_slot; a sweep moves it to the retirement
 * list, drained by the renderer under its own frame discipline. */

/* Passes the postfx table's first block holds, and retired pipelines the
 * drain list allocates up front; both grow past these. */
#define MOD_POSTFX_BLOCK 64

typedef struct {
    const char* owner;
    int  shader;                 /* frag handle (s_shaders) */
    int  point;                  /* OP_POSTFX_* */
    int  order;                  /* tie-break within a mod */
    int  load_index;             /* enabled-list position of the owner */
    int  enabled;
    int  live;
    void* pipeline;              /* executor-cached rhi_pipeline* */
    unsigned generation;         /* slot_generation_next at register and at each retirement */
    unsigned char uniforms[OPENPETE_POSTFX_UNIFORMS_MAX];
    uint32_t uniforms_len;
} mod_postfx_t;

/* Slot generations: one registry-wide counter, so a value names one
 * (registration, retirement) epoch of one slot. A compile job records the
 * generation its slot had at enqueue; a slot whose generation moved since
 * was retired or swept, and the job's result is stale. Written under the
 * registry write lock. */
static unsigned s_slot_generation;

/** @brief Return a fresh slot generation.
 *
 * @return The next value of the registry-wide counter, never 0. */
static unsigned slot_generation_next(void) {
    if (++s_slot_generation == 0) s_slot_generation = 1;
    return s_slot_generation;
}

/* Chunked: the renderer holds &fx->pipeline as its executor-cached
 * pipeline slot across presents. */
static mod_cvec s_fx;               /* mod_postfx_t */
static mod_fvec s_retired_pipelines; /* void*, drained by the renderer */

/** @brief Append a cached pipeline to the retirement list the renderer drains.
 *
 * NULL, OPENPETE_POSTFX_PIPE_FAILED and OPENPETE_POSTFX_PIPE_PENDING (a
 * compile in flight, which the stale generation discards) are ignored. The
 * list grows, so a
 * sweep that retires every variant of a material at once keeps them all;
 * an allocation failure logs an error and leaks that pipeline. The
 * renderer takes the list with openpete_mods_postfx_take_retired() and
 * destroys each pipeline. */
static void retire_pipeline(void* pipe) {
    void** slot;
    if (!pipe || pipe == OPENPETE_POSTFX_PIPE_FAILED || pipe == OPENPETE_POSTFX_PIPE_PENDING)
        return;
    if (!s_retired_pipelines.elem_size)
        mod_fvec_init(&s_retired_pipelines, sizeof(void*),
                      MOD_POSTFX_BLOCK, "postfx_retired", MOD_POSTFX_BLOCK);
    slot = (void**)mod_fvec_push(&s_retired_pipelines);
    if (!slot) {
        OPL_ERROR_F("mods", "postfx: retirement list allocation failed - "
                    "a cached pipeline is leaked");
        return;
    }
    *slot = pipe;
}

/** @brief Return the number of slots in the postfx table, live or swept. */
static int fx_count(void) { return (int)mod_cvec_count(&s_fx); }
/** @brief Return the postfx table slot at an index; the caller bounds the index by fx_count(). */
static mod_postfx_t* fx_at(int i) {
    return (mod_postfx_t*)mod_cvec_at(&s_fx, (size_t)i);
}

/** @brief Body of openpete_mods_postfx_register, run under the registry write lock.
 *
 * Appends a disabled pass that records the owner, the shader handle, the
 * insertion point, the order and the owner's load index. */
static int openpete_mods_postfx_register_locked(openpete_mod_t* self, int frag_shader,
                                  int point, int order) {
    const char* id = openpete_mods_id_of(self);
    if (!id) return -1;
    if (openpete_mods_in_present) {
        OPL_ERROR_F("mods", "%s: postfx_register refused inside a present "
                    "hook (register at entry)", id);
        return -1;
    }
    if (point != 0 /* COMPOSITE */ && point != 1 /* SCENE */) {
        OPL_WARN_F("mods", "%s: postfx point %d not available "
                   "(COMPOSITE / SCENE; PRESENT is future)", id, point);
        return -1;
    }
    size_t words = 0; int stage = -1;
    if (!openpete_mods_shader_spv(frag_shader, &words, &stage) ||
        stage != MOD_SHADER_STAGE_FRAG) {
        OPL_ERROR_F("mods", "%s: postfx_register: bad fragment shader "
                    "handle %d", id, frag_shader);
        return -1;
    }
    if (!s_fx.elem_size)
        mod_cvec_init(&s_fx, sizeof(mod_postfx_t), MOD_POSTFX_BLOCK,
                      "postfx", MOD_POSTFX_BLOCK);
    mod_postfx_t* fx = (mod_postfx_t*)mod_cvec_push(&s_fx);
    if (!fx) {
        OPL_ERROR_F("mods", "%s: postfx table allocation failed", id);
        return -1;
    }
    fx->owner = id;
    fx->shader = frag_shader;
    fx->point = point;
    fx->order = order;
    fx->load_index = openpete_mods_load_index_of(self);
    fx->enabled = 0;             /* explicit postfx_enable arms it */
    fx->live = 1;
    fx->generation = slot_generation_next();
    return fx_count() - 1;
}
int openpete_mods_postfx_register(openpete_mod_t* self, int frag_shader,
                                  int point, int order) { REG_WR(); int r_ = openpete_mods_postfx_register_locked(self, frag_shader, point, order); REG_WR_END(); return r_; }


/** @brief Body of openpete_mods_postfx_enable, run under the registry write lock.
 *
 * Refuses a pass another mod owns. */
static int openpete_mods_postfx_enable_locked(openpete_mod_t* self, int fx, int enabled) {
    const char* id = openpete_mods_id_of(self);
    if (!id || fx < 0 || fx >= fx_count() || !fx_at(fx)->live) return -1;
    if (strcmp(fx_at(fx)->owner, id) != 0) return -1;   /* not yours */
    fx_at(fx)->enabled = enabled ? 1 : 0;
    return 0;
}
int openpete_mods_postfx_enable(openpete_mod_t* self, int fx, int enabled) { REG_WR(); int r_ = openpete_mods_postfx_enable_locked(self, fx, enabled); REG_WR_END(); return r_; }


/** @brief Body of openpete_mods_postfx_set_uniforms, run under the registry write lock.
 *
 * Copies at most OPENPETE_POSTFX_UNIFORMS_MAX bytes; a longer block is
 * truncated and still succeeds. */
static int openpete_mods_postfx_set_uniforms_locked(openpete_mod_t* self, int fx,
                                      const void* data, uint32_t size) {
    const char* id = openpete_mods_id_of(self);
    if (!id || fx < 0 || fx >= fx_count() || !fx_at(fx)->live || !data)
        return -1;
    if (strcmp(fx_at(fx)->owner, id) != 0) return -1;
    if (size > OPENPETE_POSTFX_UNIFORMS_MAX) size = OPENPETE_POSTFX_UNIFORMS_MAX;
    memcpy(fx_at(fx)->uniforms, data, size); /* copy-on-call, any context */
    fx_at(fx)->uniforms_len = size;
    return 0;
}
int openpete_mods_postfx_set_uniforms(openpete_mod_t* self, int fx,
                                      const void* data, uint32_t size) { REG_WR(); int r_ = openpete_mods_postfx_set_uniforms_locked(self, fx, data, size); REG_WR_END(); return r_; }


/** @brief Warn once per run per insertion point that the enabled postfx passes exceed the renderer's cap.
 *
 * The renderer's pass ceiling is its own bound, so a set that exceeds it
 * keeps the highest-priority passes; the line names the number of dropped
 * passes and is not repeated per present. Points outside the table are
 * ignored.
 * @param point Postfx insertion point (OP_POSTFX_*).
 * @param have Enabled passes at the point.
 * @param cap Passes the renderer runs. */
static void postfx_truncation_notice(int point, int have, int cap) {
    static unsigned char s_said[OP_POSTFX_PRESENT + 1];
    if (point < 0 || point >= (int)(sizeof s_said / sizeof s_said[0])) return;
    if (s_said[point]) return;
    s_said[point] = 1;
    OPL_WARN_F("mods", "postfx point %d: %d enabled passes, the renderer "
               "runs %d - the %d lowest-priority pass(es) are dropped",
               point, have, cap, have - cap);
}

int openpete_mods_postfx_collect(int point, openpete_postfx_pass_t* out,
                                 int cap) {
    /* The whole enabled set is collected and sorted into run order, lowest
     * priority first, before the cap is applied; mod_postfx_rank drops the
     * lowest-priority passes, so the passes the renderer runs are the
     * highest-priority ones. Static, cleared per call: this runs per
     * present and the storage is worth keeping. */
    static mod_fvec s_idx;   /* mod_postfx_rank_t, one per enabled pass */
    int n, have;
    if (!s_idx.elem_size)
        mod_fvec_init(&s_idx, sizeof(mod_postfx_rank_t), MOD_POSTFX_BLOCK, NULL, 0);
    mod_fvec_clear(&s_idx);
    for (int i = 0; i < fx_count(); i++) {
        const mod_postfx_t* f = fx_at(i);
        mod_postfx_rank_t* slot;
        if (!f->live || !f->enabled || f->point != point) continue;
        if (!openpete_mods_is_enabled(f->owner)) continue;  /* live toggle */
        if (mod_owner_held(f->owner)) continue;             /* activates next present */
        slot = (mod_postfx_rank_t*)mod_fvec_push(&s_idx);
        if (!slot) break;
        slot->index = i;
        slot->load_index = f->load_index;
        slot->order = f->order;
    }
    have = (int)mod_fvec_count(&s_idx);
    mod_postfx_rank_t* rank = (mod_postfx_rank_t*)mod_fvec_data(&s_idx);
    n = mod_postfx_rank(rank, have, cap);
    if (have > cap) postfx_truncation_notice(point, have, cap);
    for (int i = 0; i < n; i++) {
        const int idx = rank[i].index;
        mod_postfx_t* fx = fx_at(idx);
        out[i].frag_spv = openpete_mods_shader_spv(fx->shader,
                                                   &out[i].frag_words, NULL);
        out[i].index = idx;
        out[i].point = fx->point;
        out[i].generation = fx->generation;
        out[i].uniforms = fx->uniforms;
        out[i].uniforms_len = fx->uniforms_len;
        out[i].pipeline_slot = &fx->pipeline;
        out[i].owner = fx->owner;
    }
    return n;
}

int openpete_mods_postfx_enum_count(void) { return fx_count(); }

int openpete_mods_postfx_enum_at(int i, openpete_postfx_pass_t* out) {
    if (!out || i < 0 || i >= fx_count()) return -1;
    mod_postfx_t* fx = fx_at(i);
    if (!fx->live) return -1;
    memset(out, 0, sizeof *out);
    out->frag_spv = openpete_mods_shader_spv(fx->shader, &out->frag_words, NULL);
    if (!out->frag_spv) return -1;
    out->pipeline_slot = &fx->pipeline;
    out->owner = fx->owner;
    out->generation = fx->generation;
    out->index = i;
    out->point = fx->point;
    return 0;
}

/* Drain executor-cached pipelines orphaned by a sweep (hot reload).
 * The renderer destroys them under its own synchronization. */
int openpete_mods_postfx_take_retired(void** out, int cap) {
    int have = (int)mod_fvec_count(&s_retired_pipelines);
    int n = have < cap ? have : cap;
    void** base = (void**)mod_fvec_data(&s_retired_pipelines);
    if (n <= 0) return 0;
    memcpy(out, base, (size_t)n * sizeof(void*));
    memmove(base, base + n, (size_t)(have - n) * sizeof(void*));
    mod_fvec_truncate(&s_retired_pipelines, (size_t)(have - n));
    return n;
}

/** @brief Move the cached pipeline of every live postfx pass, enabled or not, to the retirement list.
 *
 * Used at shutdown, under the registry write lock; the registrations stay
 * live and rebuild their pipelines on next use. */
static void openpete_mods_postfx_retire_all_locked(void) {
    for (int i = 0; i < fx_count(); i++) {
        mod_postfx_t* f = fx_at(i);
        if (!f->live) continue;
        retire_pipeline(f->pipeline);
        f->pipeline = NULL;
        f->generation = slot_generation_next();
    }
}
void openpete_mods_postfx_retire_all(void) { REG_WR(); openpete_mods_postfx_retire_all_locked(); REG_WR_END(); }


/** @brief Body of openpete_mods_postfx_remove_owner, run under the registry write lock.
 *
 * Retires the cached pipeline of each live pass the mod owns and marks the
 * slot dead. */
static void openpete_mods_postfx_remove_owner_locked(const char* mod_id) {
    for (int i = 0; i < fx_count(); i++) {
        mod_postfx_t* f = fx_at(i);
        if (!f->live || strcmp(f->owner, mod_id) != 0) continue;
        retire_pipeline(f->pipeline);
        f->pipeline = NULL;
        f->live = 0;
        f->generation = slot_generation_next();
    }
}
void openpete_mods_postfx_remove_owner(const char* mod_id) { REG_WR(); openpete_mods_postfx_remove_owner_locked(mod_id); REG_WR_END(); }


/* ------------------------------------------------------------------ */
/* material selectors (declarative + per-instance): the GPU half.
 *
 * The material table, its predicates, winner scans, refine calls and slot
 * interning are in mod_material_resolve.c. This half validates shader
 * handles, takes the registry lock around each mutator, and fills the
 * renderer's GPU descriptions (SPIR-V, pipeline slots, constant tables). */

static int chain_terrain_bucket_gpu(int bucket, int pipe_idx, openpete_mod_material_terrain_t* out);

int openpete_mods_material_terrain_bucket_gpu(
        int bucket, int pipe_idx, openpete_mod_material_terrain_t* out) {
    if (!out || pipe_idx < 0 || pipe_idx >= OPENPETE_MATERIAL_TER_PIPES) return -1;
    if (bucket >= OPENPETE_MATERIAL_TER_PASS_CHAIN) return chain_terrain_bucket_gpu(bucket, pipe_idx, out);
    if (bucket <= 0 || bucket > mod_mat_count()) return -1;
    mod_material_t* m = mod_mat_at(bucket - 1);
    if (!m->live || !m->user_enabled || !openpete_mods_is_enabled(m->owner) ||
        mod_owner_held(m->owner) || mod_mat_slot_newer(bucket - 1))
        return -1;
    if (m->frag < 0) return -1;
    if (m->per_instance) {
        /* The outcome the sim thread computed for the composed scene; no
         * callback runs on the compose. A pass lists a refine only when a
         * class resolved to it, so a missing outcome is a pass from
         * another present's tables: those faces are already claimed out
         * of the stock pass, so the caller draws them with the STOCK
         * pipeline. */
        int slot = mod_mat_terrain_bucket_slot(bucket - 1);
        if (slot == OPENPETE_MATERIAL_TERRAIN_STOCK || slot <= 0) return -1;
        out->uniform_slot = slot;
    } else {
        out->uniform_slot = mod_mat_view_static_slot(bucket - 1);
    }
    out->frag_spv = openpete_mods_shader_spv_terrain(m->frag, &out->frag_words);
    if (!out->frag_spv || out->frag_words == 0) return -1;
    out->frag_hash = shader_at(m->frag)->spv_ter_hash;
    out->twin = shader_at(m->frag)->twin;
    out->pipeline_slot = &m->pipeline_ter[pipe_idx];
    shader_cdata(m->frag, 1, &out->frag_cdata);
    out->owner = m->owner;
    out->generation = m->generation;
    out->index = bucket - 1;
    out->chain = out->chain_module = -1;
    mod_mat_census_bucket_pass(bucket - 1);
    return 0;
}

/** @brief Log a registered material the texture filter does not reach: one whose fragment is a prebuilt module, or one with a vertex shader.
 *
 * The filter draws with a twin compiled from the fragment's source, which a
 * prebuilt has none of (shader_twin_attach), and it reads words the engine's
 * own vertex stage hands on. Terrain is always drawn with the engine's, so a
 * vertex shader leaves a terrain material filtered.
 * @param id The mod id.
 * @param channel The selector's channel, -1 for any.
 * @param vert_shader The vertex handle, or -1.
 * @param frag_shader The fragment handle, or -1. */
static void material_unfiltered_log(const char* id, int channel, int vert_shader, int frag_shader) {
    if (frag_shader >= 0 && !shader_at(frag_shader)->key[0])
        OPL_INFO_F("mods", "%s: material with prebuilt frag %s: the texture filter does not reach it", id,
                   shader_at(frag_shader)->path);
    else if (vert_shader >= 0 && channel != OP_CHAN_TERRAIN)
        OPL_INFO_F("mods", "%s: material with vert %s: the texture filter does not reach it%s", id,
                   shader_at(vert_shader)->path, channel == -1 ? " outside terrain" : "");
}

/** @brief Warn of a material that can cover ground and came without its source: the ground of the terrain cache draws without it.
 *
 * The cache draws a material's ground with the module compiled from the source
 * under OP_PROFILE_TERRAIN (openpete_mods_shader_spv_terrain), and a prebuilt is
 * the stock module alone, which only ground the CPU walk draws takes. With the
 * source beside it the author sees the material, and a player of the prebuilt does
 * not.
 * @param id The mod id.
 * @param channel The selector's channel, -1 for any.
 * @param frag_shader The fragment handle, or -1. */
static void material_sourceless_ground_log(const char* id, int channel, int frag_shader) {
    if (frag_shader < 0 || (channel != OP_CHAN_TERRAIN && channel != -1) || shader_at(frag_shader)->key[0]) return;
    OPL_WARN_F("mods", "%s: material with prebuilt frag %s: it is not drawn on the ground while the terrain cache is on, "
               "as it is by default - ship the shader's source", id, shader_at(frag_shader)->path);
}

/** @brief Body of openpete_mods_material_register, run under the registry write lock.
 *
 * Validates the selector, the shader handles and, for a refine material,
 * where the refine can take effect (mod_mat_refine_valid), then appends the material
 * through mod_mat_append, which registers it enabled, bumps the terrain
 * epoch when it could bucket terrain, and re-arms the tag split. A material
 * the texture filter does not reach is logged (material_unfiltered_log), and one
 * the cached ground draws without (material_sourceless_ground_log). */
static int openpete_mods_material_register_locked(openpete_mod_t* self,
                                    const openpete_mod_material_selector_t* sel,
                                    int vert_shader, int frag_shader,
                                    openpete_mod_material_fn per_instance) {
    const char* id = openpete_mods_id_of(self);
    if (!id || !sel) return -1;
    if (openpete_mods_in_present) {
        OPL_ERROR_F("mods", "%s: material_register refused inside a present "
                    "hook - register at entry, and retune a live selector "
                    "with material_set_selector", id);
        return -1;
    }
    if (!mod_mat_sel_valid(id, sel, openpete_mods_api_pin_of(self))) return -1;
    if (frag_shader >= 0) {
        size_t w = 0; int st = -1;
        if (!openpete_mods_shader_spv(frag_shader, &w, &st) ||
            st != MOD_SHADER_STAGE_FRAG) {
            OPL_ERROR_F("mods", "%s: material: bad frag handle %d", id,
                        frag_shader);
            return -1;
        }
    }
    if (vert_shader >= 0) {
        size_t w = 0; int st = -1;
        if (!openpete_mods_shader_spv(vert_shader, &w, &st) ||
            st != MOD_SHADER_STAGE_VERT) {
            OPL_ERROR_F("mods", "%s: material: bad vert handle %d", id,
                        vert_shader);
            return -1;
        }
    }
    const int contract = frag_shader >= 0 ? shader_at(frag_shader)->contract
                                          : OPENPETE_MATERIAL_CONTRACT_SCENE;
    if (per_instance && !mod_mat_refine_valid(id, sel, contract)) return -1;
    /* A generation is drawn only for a material the table accepts. */
    const int fits = (vert_shader >= 0 || frag_shader >= 0) && mod_mat_has_room();
    const int idx = mod_mat_append(id, sel, vert_shader, frag_shader, contract, per_instance,
                                   openpete_mods_load_index_of(self),
                                   openpete_mods_api_pin_of(self),
                                   fits ? slot_generation_next() : 0u);
    if (idx >= 0 && frag_shader >= 0) shader_link_to_materials(frag_shader, shader_at(frag_shader));
    if (idx >= 0) material_unfiltered_log(id, sel->channel, vert_shader, frag_shader);
    if (idx >= 0) material_sourceless_ground_log(id, sel->channel, frag_shader);
    return mod_mat_handle(idx);
}
int openpete_mods_material_register(openpete_mod_t* self,
                                    const openpete_mod_material_selector_t* sel,
                                    int vert_shader, int frag_shader,
                                    openpete_mod_material_fn per_instance) { REG_WR(); int r_ = openpete_mods_material_register_locked(self, sel, vert_shader, frag_shader, per_instance); REG_WR_END(); return r_; }

int openpete_mods_material_enable(openpete_mod_t* self, int material, int on) { (void)self; REG_WR(); int r_ = mod_mat_enable(material, on); REG_WR_END(); return r_; }

int openpete_mods_material_set_params(openpete_mod_t* self, int material,
                                      const void* block, uint32_t len) { (void)self; REG_WR(); int r_ = mod_mat_set_params(material, block, len); REG_WR_END(); return r_; }

int openpete_mods_material_set_selector(
        openpete_mod_t* self, int material,
        const openpete_mod_material_selector_t* sel) { REG_WR(); int r_ = mod_mat_set_selector(openpete_mods_id_of(self), material, sel); REG_WR_END(); return r_; }

void openpete_mods_material_apply_pending(void) {
    if (!mod_mat_pending()) return;     /* nothing parked: never take the lock */
    REG_WR(); mod_mat_apply_pending(); REG_WR_END();
}

void openpete_mods_material_overlap_tick(void) {
    if (!mod_mat_overlap_due()) return;   /* nothing moved: never take the lock */
    { REG_WR(); mod_mat_overlap_snapshot(); REG_WR_END(); }
    mod_mat_overlap_compute();
    { REG_WR(); mod_mat_overlap_publish(); REG_WR_END(); }
}

int openpete_mods_material_overlap_count(void) {
    const int total = mod_mat_overlap_total();
    return total < MOD_MAT_OVERLAP_MAX ? total : MOD_MAT_OVERLAP_MAX;
}

int openpete_mods_material_overlap_total(void) { return mod_mat_overlap_total(); }

int openpete_mods_material_overlap_at(int i, openpete_mods_material_overlap_info_t* out) {
    const mod_mat_overlap_t* p = mod_mat_overlap_at(i);
    if (!p || !out) return -1;
    out->hi = p->hi;
    out->lo = p->lo;
    out->hi_owner = mod_mat_at(p->hi)->owner;
    out->lo_owner = mod_mat_at(p->lo)->owner;
    out->hi_refine = mod_mat_at(p->hi)->per_instance != NULL;
    out->lo_refine = mod_mat_at(p->lo)->per_instance != NULL;
    out->verdict = mod_mat_shadow_name(p->verdict);
    out->chans = p->chans;
    out->accept_all = p->accept_all;
    return 0;
}

/** @brief Fill a draw's GPU material description from a material index and a uniform slot.
 *
 * Copies the vertex and fragment SPIR-V (NULL with 0 words for a stock
 * stage), the portal and actor profiles, the pipeline variant slots, the
 * stencil-mark pipeline slot and the owner. The uniform slot is `uniform_slot` when positive, else the
 * material's static slot in the current view (0 = no params).
 * @return `best`. */
static int material_fill_gpu(int best, int uniform_slot,
                             openpete_mod_material_gpu_t* out) {
    mod_material_t* m = mod_mat_at(best);
    out->vert_spv = m->vert >= 0
        ? openpete_mods_shader_spv(m->vert, &out->vert_words, NULL) : NULL;
    out->frag_spv = m->frag >= 0
        ? openpete_mods_shader_spv(m->frag, &out->frag_words, NULL) : NULL;
    if (m->vert < 0) out->vert_words = 0;
    if (m->frag < 0) out->frag_words = 0;
    for (int b = 0; b < OPENPETE_MATERIAL_PIPE_VARIANTS; b++)
        out->pipeline_slot[b] = &m->pipeline[b];
    out->pipeline_mark_slot = &m->pipeline_mark;
    out->frag_portal_spv = m->frag >= 0
        ? openpete_mods_shader_spv_portal(m->frag, &out->frag_portal_words) : NULL;
    if (!out->frag_portal_spv) out->frag_portal_words = 0;
    for (int b = 0; b < OPENPETE_MATERIAL_PORTAL_PIPES; b++)
        out->pipeline_portal_slot[b] = &m->pipeline_portal[b];
    out->frag_actor_spv = shader_spv_actor(m->frag, &out->frag_actor_words);
    for (int b = 0; b < OPENPETE_MATERIAL_ACTOR_PIPES; b++)
        out->pipeline_actor_slot[b] = &m->pipeline_actor[b];
    shader_cdata(m->frag, 0, &out->frag_cdata);
    shader_cdata(m->frag, 2, &out->frag_portal_cdata);
    shader_cdata(m->frag, MOD_SHADER_ACTOR, &out->frag_actor_cdata);
    out->twin = m->frag >= 0 && m->frag < shader_count() ? shader_at(m->frag)->twin : NULL;
    out->owner = m->owner;
    out->generation = m->generation;
    out->index = best;
    out->chain = out->chain_module = -1;
    out->chain_vvar = 0;
    /* A per-instance slot always wins; otherwise fall back to this
     * material's static block (0 = no params at all). */
    out->uniform_slot = uniform_slot > 0 ? uniform_slot : mod_mat_view_static_slot(best);
    return best;
}

int openpete_mods_material_enum_count(void) { return mod_mat_count(); }

int openpete_mods_material_enum_at(int i, int* contract, int* terrain,
                                   openpete_mod_material_gpu_t* out) {
    if (!out || i < 0 || i >= mod_mat_count() || !mod_mat_at(i)->live) return -1;
    const mod_material_t* m = mod_mat_at(i);
    size_t words = 0;
    const int ter_sel = m->sel.channel == -1 || m->sel.channel == OP_CHAN_TERRAIN ||
        (m->sel_dirty && (m->sel_pending.channel == -1 ||
                          m->sel_pending.channel == OP_CHAN_TERRAIN));
    if (contract) *contract = m->contract;
    if (terrain)
        *terrain = m->contract == OPENPETE_MATERIAL_CONTRACT_SCENE && ter_sel && m->frag >= 0 &&
                   openpete_mods_shader_spv_terrain(m->frag, &words) != NULL && words > 0;
    material_fill_gpu(i, 0, out);
    return 0;
}

int openpete_mods_material_enum_terrain(int i, int pipe_idx,
                                        openpete_mod_material_terrain_t* out) {
    if (!out || i < 0 || i >= mod_mat_count() || !mod_mat_at(i)->live || mod_mat_at(i)->frag < 0) return -1;
    if (pipe_idx < 0 || pipe_idx >= OPENPETE_MATERIAL_TER_PIPES) return -1;
    mod_material_t* m = mod_mat_at(i);
    memset(out, 0, sizeof *out);
    out->frag_spv = openpete_mods_shader_spv_terrain(m->frag, &out->frag_words);
    if (!out->frag_spv || out->frag_words == 0) return -1;
    out->frag_hash = shader_at(m->frag)->spv_ter_hash;
    out->twin = shader_at(m->frag)->twin;
    out->pipeline_slot = &m->pipeline_ter[pipe_idx];
    shader_cdata(m->frag, 1, &out->frag_cdata);
    out->owner = m->owner;
    out->generation = m->generation;
    out->index = i;
    out->chain = out->chain_module = -1;
    return 0;
}

/** @brief Move a material's cached pipelines to the retirement list and clear them.
 *
 * @param m The material. */
static void material_retire_pipelines(mod_material_t* m) {
    for (int b = 0; b < OPENPETE_MATERIAL_PIPE_VARIANTS; b++)
        retire_pipeline(m->pipeline[b]);
    retire_pipeline(m->pipeline_mark);
    for (int b = 0; b < OPENPETE_MATERIAL_TER_PIPES; b++)
        retire_pipeline(m->pipeline_ter[b]);
    for (int b = 0; b < OPENPETE_MATERIAL_PORTAL_PIPES; b++) {
        retire_pipeline(m->pipeline_portal[b]);
        m->pipeline_portal[b] = NULL;
    }
    for (int b = 0; b < OPENPETE_MATERIAL_ACTOR_PIPES; b++) {
        retire_pipeline(m->pipeline_actor[b]);
        m->pipeline_actor[b] = NULL;
    }
    for (int b = 0; b < OPENPETE_MATERIAL_PIPE_VARIANTS; b++) m->pipeline[b] = NULL;
    for (int b = 0; b < OPENPETE_MATERIAL_TER_PIPES; b++) m->pipeline_ter[b] = NULL;
    m->pipeline_mark = NULL;
}

/** @brief Body of openpete_mods_material_remove_owner, run under the registry write lock.
 *
 * For each live material the mod owns: retires every cached pipeline, drops
 * a parked selector, marks the slot dead and bumps the terrain epoch. In a
 * full table a later registration takes the slot (mod_mat_append). Re-arms
 * the tag split once. */
static void openpete_mods_material_remove_owner_locked(const char* mod_id) {
    for (int i = 0; i < mod_mat_count(); i++) {
        mod_material_t* m = mod_mat_at(i);
        if (!m->live || strcmp(m->owner, mod_id) != 0) continue;
        material_retire_pipelines(m);
        m->sel_dirty = 0;   /* a parked retune dies with the material */
        m->live = 0;
        m->generation = slot_generation_next();
        mod_mat_ter_epoch_bump();
        mod_mat_overlap_bump();
    }
    mod_mat_rearm_split();
}
void openpete_mods_material_remove_owner(const char* mod_id) { REG_WR(); openpete_mods_material_remove_owner_locked(mod_id); REG_WR_END(); }


static void chain_retire_pipelines(void);

/** @brief Body of openpete_mods_material_retire_all, run under the registry write lock.
 *
 * Moves the cached pipelines of every live material to the retirement list
 * and clears the slots; the materials stay live and rebuild on next use. */
static void openpete_mods_material_retire_all_locked(void) {
    for (int i = 0; i < mod_mat_count(); i++) {
        mod_material_t* m = mod_mat_at(i);
        if (!m->live) continue;
        material_retire_pipelines(m);
        m->generation = slot_generation_next();
    }
    chain_retire_pipelines();
}
void openpete_mods_material_retire_all(void) { REG_WR(); openpete_mods_material_retire_all_locked(); REG_WR_END(); }

/* ------------------------------------------------------------------ */
/* combined modules: the composition stages of the scene contract       */

/* Vertex variants one combined module serves: the stock vertex stage and
 * the vertex stages of chains whose lowest member has one. */
#define CHAIN_VVARS 8
/* Combined module pairs kept for the session: each member-set change
 * builds one; an installed pair stays until a newer one installs. */
#define CHAIN_MODULES 32

/* One combined module set (stock, portal and terrain profile of the
 * scene contract, and the decal contract's module) with its member set and
 * pipeline slots; and the actor module, the stock members compiled under
 * the actor preamble (OPENPETE_MOD_LINK_ACTOR), which shares the stock
 * profile's case ids and chain blocks. Never moved or freed before shutdown, so a published set
 * and every slot pointer stay valid. */
typedef struct {
    openpete_mods_material_chain_set_t set;
    int      ns, nd;                     /* scene and decal members: set.shader[0..ns) and [ns..ns+nd) */
    openpete_mod_link_module_t mod[OPENPETE_MATERIAL_CHAIN_PROFILES];   /* words 0 = none */
    void*    cdata_gpu[OPENPETE_MATERIAL_CHAIN_PROFILES];
    int      vvar_shader[CHAIN_VVARS];   /* [0] = -1, the stock vertex stage */
    int      vvar_n;
    /* [v][OPENPETE_MATERIAL_PIPE_DECAL] is the decal module's pipeline: no
     * scene draw requests that variant, and a late compile finds the slot
     * again through the scene description (openpete_mods_material_chain_gpu). */
    void*    pipeline[CHAIN_VVARS][OPENPETE_MATERIAL_PIPE_VARIANTS];
    void*    pipeline_mark[CHAIN_VVARS];
    void*    pipeline_portal[CHAIN_VVARS][OPENPETE_MATERIAL_PORTAL_PIPES];
    openpete_mod_link_module_t actor;    /* words 0 = none: the ACTOR group draws mod[0] */
    void*    actor_cdata_gpu;
    void*    pipeline_actor[CHAIN_VVARS][OPENPETE_MATERIAL_ACTOR_PIPES];
    /* Retained-terrain pipelines of the terrain module, one per (arena
     * vertex stage x colour slot), as a material's pipeline_ter. */
    void*    pipeline_ter[OPENPETE_MATERIAL_TER_PIPES];
    /* The filtered twins of the scene modules and of the decal module
     * (OPENPETE_MOD_TWIN_STOCK), made when the set's compile ends. */
    openpete_mod_twin* twin;
    openpete_mod_twin* twin_decal;
    unsigned generation;                 /* slot generation of every pipeline slot */
    /* The member lists the sync asked for (chain_find_built matches on
     * them), and what the compile needs off the sync's thread. */
    int      req_n, req_nd, req_nt;      /* set.shader[0..req_n): req_n - req_nd scene, req_nd decal */
    char     build_dir[MOD_SHADER_PATH_MAX * 2 + 16];  /* cache and log directory */
    char     sdk_dir[MOD_SHADER_PATH_MAX * 2];
    /* The cache stamp of each member's stock module, which its files record
     * (chain_member_stamp); a member without memory for it is left out. */
    char*    member_stamp[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    int      members;
    const char* named;                   /* the first member's mod, for the menus (openpete_mod_twin.named) */
    atomic_int state;                    /* CHAIN_* */
} chain_module_t;

/* A combined module set's compile state. The texts and the member set are
 * written at the sync; only a READY set's modules are read by the compose,
 * and only a READY set installs. */
enum { CHAIN_TEXT = 0, CHAIN_CLAIMED, CHAIN_READY, CHAIN_FAILED };

static chain_module_t* s_chain_mods[CHAIN_MODULES];
static atomic_int s_chain_mod_n;         /* written by a sync alone; read by a compile without the registry lock */
static int      s_chain_installed = -1;   /* published module, or -1 */
static unsigned s_chain_seen_gen;         /* material table generation last synced */
static int      s_chain_seen;
static unsigned s_chain_set_gen;
static _Atomic(SDL_ThreadID) s_chain_sync_tid;  /* the thread of the last sync, for the compile's log line */
static int      s_chain_want = -1;        /* the module the newest sync asked for, or -1 */
static unsigned s_chain_reused;           /* syncs served by a module already built */
static atomic_uint s_chain_glslang;       /* combined-module glslang compiles */
static atomic_uint s_chain_cache_hits;    /* combined modules served by the .build cache */

/** @brief Return whether a shader has a composition member still pending its source checks. */
static int shader_link_pending(const mod_shader_t* sh) {
    for (int p = 0; p < sh->link_n; p++)
        if (sh->link[p].verdict == OPENPETE_MOD_LINK_PENDING) return 1;
    return 0;
}

/** @brief Collect the member shaders of one profile: distinct fragment shaders of live materials of a contract, linkable and not identity in that profile, ascending by handle.
 *
 * @param contract OPENPETE_MATERIAL_CONTRACT_*.
 * @param bit The profile's bit in the material link and identity masks.
 * @param out Receives the handles.
 * @param cap Capacity of @p out.
 * @return The count. */
static int chain_members(int contract, unsigned bit, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < mod_mat_count(); i++) {
        const mod_material_t* m = mod_mat_at(i);
        if (!m->live || m->frag < 0 || m->contract != contract) continue;
        if (!(m->link_mask & bit) || (m->identity_mask & bit)) continue;
        int j = n, dup = 0;
        for (int k = 0; k < n; k++) dup |= out[k] == m->frag;
        if (dup || n == cap) continue;
        while (j > 0 && out[j - 1] > m->frag) { out[j] = out[j - 1]; j--; }
        out[j] = m->frag;
        n++;
    }
    return n;
}

/** @brief Return a chain profile's module name, as the log lines and cache files spell it. */
static const char* chain_profile_name(int profile) {
    static const char* const k_name[OPENPETE_MATERIAL_CHAIN_PROFILES] = { "stock", "portal", "terrain", "decal" };
    return profile >= 0 && profile < OPENPETE_MATERIAL_CHAIN_PROFILES ? k_name[profile] : "actor";
}

/** @brief Generate one profile's combined module text of a member list; logs and returns -1 on failure.
 *
 * @param members Shader handles.
 * @param n Their count.
 * @param contract OPENPETE_MATERIAL_CONTRACT_*: the decal contract has the stock profile only.
 * @param profile OPENPETE_MOD_LINK_STOCK, _TERRAIN, _PORTAL or _ACTOR (the stock members).
 * @param case_of Receives each member's case id.
 * @param out Receives the module text. */
static int chain_text_profile(const int* members, int n, int contract, int profile, int* case_of,
                              openpete_mod_link_module_t* out) {
    const openpete_mod_link_member_t* mm[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    const int mp = profile == OPENPETE_MOD_LINK_ACTOR ? OPENPETE_MOD_LINK_STOCK : profile;
    for (int k = 0; k < n; k++) mm[k] = &shader_at(members[k])->link[mp];
    if (openpete_mod_link_build_text(link_ctx(), mm, n, contract, profile, case_of, out) == 0) return 0;
    OPL_ERROR_F("mods", "material composition: the combined module text of %d member(s) failed (%s) - "
                "the installed module stays, and the new members draw alone", n, out->log);
    openpete_mod_link_module_free(out);
    return -1;
}

/** @brief Generate the actor module text of a scene member list: the stock members under the actor preamble, kept only when its case ids equal the stock module's.
 *
 * A failed or mismatched text leaves @p out empty; the opaque ACTOR group
 * then draws the stock module.
 * @param members The stock module's member shaders.
 * @param n Their count.
 * @param stock_cases The stock module's case id per member.
 * @param out Receives the module text. */
static void chain_text_actor(const int* members, int n, const int* stock_cases,
                             openpete_mod_link_module_t* out) {
    int ca[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    if (chain_text_profile(members, n, OPENPETE_MATERIAL_CONTRACT_SCENE, OPENPETE_MOD_LINK_ACTOR, ca, out) != 0)
        return;
    if (memcmp(ca, stock_cases, (size_t)n * sizeof *ca) == 0) return;
    OPL_ERROR_F("mods", "material composition: the actor combined module numbers its cases unlike the "
                "stock module - dropped, opaque mobys draw the stock module");
    openpete_mod_link_module_free(out);
}

/* What one combined-module compile reads: the module set's cache directory
 * and SDK, and the profile's name for the cache files. */
typedef struct {
    const chain_module_t* cm;
    const char* name;
} chain_cache_t;

/** @brief Return the path of the cache stamp of a member's stock module, which stands for the member's source and every file it includes.
 *
 * It is spelled from the directory of the set, by `..` where the member's
 * mod lies beside it, so that a stamp that records it holds after the mods'
 * directory has moved.
 * @param sh The member.
 * @param home The mod directory the set's cache lies in.
 * @return The malloc'd path, or NULL. */
static char* chain_member_stamp(const mod_shader_t* sh, const char* home) {
    char dir[MOD_SHADER_PATH_MAX * 4], flat[MOD_SHADER_PATH_MAX], out[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    const char* const a = strrchr(home, '/');
    const char* const b = strrchr(sh->mod_dir, '/');
    const int beside = a && b && a - home == b - sh->mod_dir && strcmp(home, sh->mod_dir) != 0 &&
                       strncmp(home, sh->mod_dir, (size_t)(a - home)) == 0;
    if (beside) snprintf(dir, sizeof dir, "%s/../%s/.build/shaders", home, b + 1);
    else snprintf(dir, sizeof dir, "%s/.build/shaders", sh->mod_dir);
    flatten_path(sh->path, flat, sizeof flat);
    openpete_mod_shader_stamp_path(dir, flat, sh->key, out, sizeof out);
    return strdup(out);
}

/** @brief Return the place of a combined module in the compile cache.
 *
 * @param cm The module set.
 * @param name The profile's name.
 * @param log_path The failure log path.
 * @param flat Receives the module's name; outlives the result.
 * @param cap Its size. */
static cache_slot_t chain_slot(const chain_module_t* cm, const char* name, const char* log_path, char* flat, size_t cap) {
    snprintf(flat, cap, "chain-%s", name);
    return (cache_slot_t){ cm->build_dir, flat, "", 0, log_path, "material composition", flat, cm->member_stamp, cm->members };
}

/** @brief Fill the compile input of a combined module's text. */
static void chain_input(const chain_module_t* cm, const char* text, const char* preamble, openpete_mod_glsl_input_t* in) {
    openpete_mod_glsl_input_init(in, text, MOD_SHADER_STAGE_FRAG, cm->build_dir, "x", cm->sdk_dir);
    in->preamble = preamble;
}

/** @brief Compile a combined module text through the mod shader compile cache (an openpete_mod_link_compile_fn), counting glslang runs and cache hits.
 *
 * The cache files are named `chain-<profile>` in the module set's build
 * directory. Many texts share that name, each under its own build key; the
 * stamp also records the members', by which chain_sweep finds the files
 * nothing asks for any more.
 * @param user The chain_cache_t.
 * @param text The module text.
 * @param preamble The profile preamble, or NULL.
 * @param log_path The failure log path.
 * @param out Receives the words.
 * @return The word count, 0 on failure. */
static size_t chain_compile_cached(void* user, const char* text, const char* preamble,
                                   const char* log_path, uint32_t** out) {
    const chain_cache_t* c = (const chain_cache_t*)user;
    char flat[64];
    const cache_slot_t slot = chain_slot(c->cm, c->name, log_path, flat, sizeof flat);
    openpete_mod_glsl_input_t in;
    chain_input(c->cm, text, preamble, &in);
    int how;
    const size_t n = compile_cached(&slot, &in, &how, out);
    atomic_fetch_add(how == CACHE_HIT ? &s_chain_cache_hits : &s_chain_glslang, 1u);
    return n;
}

/** @brief Compile one module of a set from its text; logs and frees the module on failure.
 *
 * @param cm The module set.
 * @param m The module, holding its text; an empty one compiles nothing.
 * @param profile Its chain profile (chain_profile_name), or -1 for the actor module.
 * @return 0, or -1 when the module had text and failed. */
static int chain_compile_module(chain_module_t* cm, openpete_mod_link_module_t* m, int profile) {
    if (!m->text) return 0;
    const int decal = profile == OPENPETE_MATERIAL_CHAIN_DECAL;
    const int lp = profile < 0 ? OPENPETE_MOD_LINK_ACTOR
                 : profile == 1 ? OPENPETE_MOD_LINK_PORTAL
                 : profile == OPENPETE_MATERIAL_CHAIN_TERRAIN ? OPENPETE_MOD_LINK_TERRAIN : OPENPETE_MOD_LINK_STOCK;
    const chain_cache_t c = { cm, chain_profile_name(profile) };
    char log_path[sizeof cm->build_dir + 32];
    snprintf(log_path, sizeof log_path, "%s/chain-%s.log", cm->build_dir, c.name);
    if (openpete_mod_link_build_compile(NULL, decal ? OPENPETE_MATERIAL_CONTRACT_DECAL : OPENPETE_MATERIAL_CONTRACT_SCENE,
                                        lp, chain_compile_cached, (void*)&c, log_path, m) == 0)
        return 0;
    OPL_ERROR_F("mods", "material composition: the %s combined module of set %d failed (%s) - "
                "the installed module stays, and the new members draw alone", c.name, cm->set.module, m->log);
    openpete_mod_link_module_free(m);
    return -1;
}

/** @brief Compile a form of a combined module (mod_form_job_t.compile), counted as the plain modules are. */
static int chain_form_compile(void* ud, const openpete_mod_glsl_input_t* in, const char* ending, uint32_t** words, size_t* n) {
    const int how = form_compile_cached(ud, in, ending, words, n);
    atomic_fetch_add(how == MOD_FORM_CACHED ? &s_chain_cache_hits : &s_chain_glslang, 1u);
    return how;
}

/** @brief Compile one combined module with a record's filter, from the module's own text, counted as the plain ones are.
 *
 * @param cm The module set.
 * @param m The module.
 * @param f The record, claimed.
 * @param profile The profile it stands for in the record.
 * @param name The cache files' profile name. */
static void chain_form(const chain_module_t* cm, const openpete_mod_link_module_t* m, openpete_mod_form* f, int profile,
                       const char* name) {
    if (!form_wants(f, profile)) return;
    char log_path[sizeof cm->build_dir + 64], flat[64];
    snprintf(log_path, sizeof log_path, "%s/chain-%s%s%.16s.log", cm->build_dir, name, f->filter ? ".flt-" : "",
             f->filter ? f->filter->key : "");
    form_cache_t c = { chain_slot(cm, name, log_path, flat, sizeof flat), "" };
    openpete_mod_glsl_input_t in;
    chain_input(cm, m->text, k_profile[k_twin_profile[profile]].preamble, &in);
    const mod_form_job_t j = { f, profile, &in, chain_form_compile, NULL, &c, name, log_path };
    mod_form_make(&j);
}

static void chain_sweep(const chain_module_t* cm);

/** @brief Compile a set's scene modules with a record's filter (a mod_twin_build_fn). */
static void chain_twin_build(openpete_mod_form* f) {
    const chain_module_t* cm = (const chain_module_t*)f->head->in;
    chain_form(cm, &cm->mod[0], f, OPENPETE_MOD_TWIN_STOCK, "stock");
    chain_form(cm, &cm->mod[1], f, OPENPETE_MOD_TWIN_PORTAL, "portal");
    chain_form(cm, &cm->actor, f, OPENPETE_MOD_TWIN_ACTOR, "actor");
    chain_form(cm, &cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN], f, OPENPETE_MOD_TWIN_TERRAIN, "terrain");
}

/** @brief Compile a set's decal module with a record's filter (a mod_twin_build_fn). */
static void chain_twin_build_decal(openpete_mod_form* f) {
    const chain_module_t* cm = (const chain_module_t*)f->head->in;
    chain_form(cm, &cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL], f, OPENPETE_MOD_TWIN_STOCK, "decal");
}

/** @brief Give a compiled set its heads, one for the scene modules and one for the decal module.
 *
 * @param cm The set, its modules compiled and not yet published. */
static void chain_twins_attach(chain_module_t* cm) {
    const openpete_mod_link_module_t* const m[OPENPETE_MOD_TWIN_PROFILES] = {
        [OPENPETE_MOD_TWIN_STOCK] = &cm->mod[0], [OPENPETE_MOD_TWIN_PORTAL] = &cm->mod[1],
        [OPENPETE_MOD_TWIN_ACTOR] = &cm->actor, [OPENPETE_MOD_TWIN_TERRAIN] = &cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN] };
    if (m[0]->words) cm->twin = mod_twin_new(chain_twin_build, "material composition", cm, 0);
    if (cm->twin) cm->twin->named = cm->named;
    for (int p = 0; cm->twin && p < OPENPETE_MOD_TWIN_PROFILES; p++)
        if (m[p]->words) mod_twin_plain(cm->twin, p, m[p]->spv, m[p]->words, &m[p]->cdata, m[p]->alpha_kept);
    const openpete_mod_link_module_t* d = &cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL];
    if (d->words) cm->twin_decal = mod_twin_new(chain_twin_build_decal, "material composition", cm, 0);
    if (!cm->twin_decal) return;
    cm->twin_decal->named = cm->named;
    mod_twin_plain(cm->twin_decal, OPENPETE_MOD_TWIN_STOCK, d->spv, d->words, &d->cdata, d->alpha_kept);
}

void openpete_mods_forms_trim(const openpete_filter_t* const* use, int n) {
    for (int i = 0; i < STAGE_TWINS_MAX; i++) mod_twin_trim(atomic_load(&s_stage_twins[i]), use, n);
    for (int i = 0; i < shader_count(); i++) mod_twin_trim(shader_at(i)->twin, use, n);
    for (int i = 0; i < s_chain_mod_n; i++) {
        if (openpete_mods_material_chain_compile_state(i) != 1) continue;
        mod_twin_trim(s_chain_mods[i]->twin, use, n);
        mod_twin_trim(s_chain_mods[i]->twin_decal, use, n);
    }
}

/** @brief Drop one profile from a set whose module failed: its members take no case in that profile. */
static void chain_drop_profile(chain_module_t* cm, int profile) {
    for (int k = 0; k < cm->set.n; k++) cm->set.case_id[profile][k] = -1;
}

int openpete_mods_material_chain_compile_claim(int module) {
    if (module < 0 || module >= s_chain_mod_n) return 0;
    int want = CHAIN_TEXT;
    return atomic_compare_exchange_strong(&s_chain_mods[module]->state, &want, CHAIN_CLAIMED);
}

int openpete_mods_material_chain_compile_state(int module) {
    if (module < 0 || module >= s_chain_mod_n) return -1;
    const int st = atomic_load(&s_chain_mods[module]->state);
    return st == CHAIN_READY ? 1 : st == CHAIN_FAILED ? -1 : 0;
}

void openpete_mods_material_chain_compile(int module) {
    if (module < 0 || module >= s_chain_mod_n) return;
    chain_module_t* cm = s_chain_mods[module];
    const unsigned g0 = atomic_load(&s_chain_glslang), h0 = atomic_load(&s_chain_cache_hits);
    const Uint64 t0 = SDL_GetTicksNS();  /* clock-guard: wall: compile duration for the log */
    const int scene = cm->req_n > cm->req_nd;
    if (scene && chain_compile_module(cm, &cm->mod[0], 0) != 0) {
        atomic_store(&cm->state, CHAIN_FAILED);
        return;
    }
    if (chain_compile_module(cm, &cm->mod[1], 1) != 0) chain_drop_profile(cm, 1);
    if (chain_compile_module(cm, &cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN], OPENPETE_MATERIAL_CHAIN_TERRAIN) != 0)
        chain_drop_profile(cm, OPENPETE_MATERIAL_CHAIN_TERRAIN);
    if (chain_compile_module(cm, &cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL], OPENPETE_MATERIAL_CHAIN_DECAL) != 0) {
        if (!scene) { atomic_store(&cm->state, CHAIN_FAILED); return; }
        cm->set.n = cm->ns;   /* the decal members leave the set */
        cm->nd = 0;
    }
    (void)chain_compile_module(cm, &cm->actor, -1);
    if (atomic_load(&s_chain_glslang) != g0) chain_sweep(cm);
    chain_twins_attach(cm);
    const double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;  /* clock-guard: wall: compile duration for the log */
    OPL_INFO_F("mods", "material composition: combined module %d compiled in %.3f ms on %s: %u glslang "
               "compile(s), %u cache hit(s); stock %zu words, portal %zu, terrain %zu, decal %zu, actor %zu",
               module, ms, SDL_GetCurrentThreadID() == s_chain_sync_tid ? "the sync's thread" : "another thread",
               atomic_load(&s_chain_glslang) - g0, atomic_load(&s_chain_cache_hits) - h0, cm->mod[0].words,
               cm->mod[1].words, cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN].words,
               cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL].words, cm->actor.words);
    atomic_store_explicit(&cm->state, CHAIN_READY, memory_order_release);
}

/** @brief Return whether a composable material of a contract is live: a fragment stage, not terminal; with @p terrain set, also on channel -1 or OP_CHAN_TERRAIN with a linkable terrain profile.
 *
 * @param contract OPENPETE_MATERIAL_CONTRACT_*.
 * @param terrain Nonzero to ask for a composable material retained terrain can draw. */
static int chain_composable_live(int contract, int terrain) {
    for (int i = 0; i < mod_mat_count(); i++) {
        const mod_material_t* m = mod_mat_at(i);
        if (!m->live || m->frag < 0 || m->contract != contract || mod_mat_terminal(m))
            continue;
        if (!terrain) return 1;
        if ((m->link_mask & (1u << OPENPETE_MOD_LINK_TERRAIN)) &&
            (m->sel.channel == -1 || m->sel.channel == OP_CHAN_TERRAIN))
            return 1;
    }
    return 0;
}

/** @brief Write one profile's case ids into a member set: each set shader's case in that profile's module, -1 where the module lacks it.
 *
 * @param set The member set, its shaders filled.
 * @param profile A chain profile: 0 stock, 1 portal, OPENPETE_MATERIAL_CHAIN_TERRAIN, OPENPETE_MATERIAL_CHAIN_DECAL.
 * @param members The profile module's member shaders.
 * @param n Their count, 0 for no module.
 * @param cases Their case ids. */
static void chain_map_cases(openpete_mods_material_chain_set_t* set, int profile, const int* members, int n,
                            const int* cases) {
    for (int k = 0; k < set->n; k++) {
        set->case_id[profile][k] = -1;
        for (int j = 0; j < n; j++)
            if (members[j] == set->shader[k]) set->case_id[profile][k] = cases[j];
    }
}

/** @brief Find a module set built this session, its compile not failed, whose requested member lists and terrain coverage equal a candidate's.
 *
 * @param stock The candidate's scene members.
 * @param ns Their count.
 * @param decal Its decal members.
 * @param nd Their count.
 * @param nt Its terrain-profile member count (0 for no terrain module).
 * @return The module id, or -1. */
static int chain_find_built(const int* stock, int ns, const int* decal, int nd, int nt) {
    for (int i = s_chain_mod_n - 1; i >= 0; i--) {
        const chain_module_t* cm = s_chain_mods[i];
        if (atomic_load(&cm->state) == CHAIN_FAILED || cm->req_n != ns + nd || cm->req_nd != nd ||
            (cm->req_nt != 0) != (nt != 0))
            continue;
        if (memcmp(cm->set.shader, stock, (size_t)ns * sizeof *stock) == 0 &&
            memcmp(cm->set.shader + ns, decal, (size_t)nd * sizeof *decal) == 0)
            return i;
    }
    return -1;
}

/** @brief Record in a new module set what is asked for, which chain_find_built compares: its members, the terrain coverage and the stamps of the members' own modules.
 *
 * @param cm The set.
 * @param stock Its scene members.
 * @param ns Their count.
 * @param decal Its decal members.
 * @param nd Their count; one of the two is not 0.
 * @param nt The terrain-profile member count asked for, whether or not that module has a text. */
static void chain_request_put(chain_module_t* cm, const int* stock, int ns, const int* decal, int nd, int nt) {
    cm->ns = ns;
    cm->nd = nd;
    cm->members = cm->req_n = cm->set.n = ns + nd;
    cm->req_nd = nd;
    cm->req_nt = nt;
    memcpy(cm->set.shader, stock, (size_t)ns * sizeof *stock);
    memcpy(cm->set.shader + ns, decal, (size_t)nd * sizeof *decal);
    /* The files of a combined module lie with its first member's. */
    const char* dir = shader_at(cm->set.shader[0])->mod_dir;
    snprintf(cm->build_dir, sizeof cm->build_dir, "%s/.build/shaders", dir);
    snprintf(cm->sdk_dir, sizeof cm->sdk_dir, "%s", openpete_mods_sdk_dir());
    cm->named = shader_at(cm->set.shader[0])->owner;
    for (int k = 0; k < cm->members; k++) cm->member_stamp[k] = chain_member_stamp(shader_at(cm->set.shader[k]), dir);
}

/** @brief Ask for a module set already built: the compose installs it when it is not the installed one. */
static void chain_want(int module) {
    if (module == s_chain_want) return;
    s_chain_want = module;
    s_chain_reused++;
    mod_mat_chain_pending_set(module != s_chain_installed);
    OPL_INFO_F("mods", "material composition: member set served by combined module %d, already built "
               "(%u reuse(s))", module, s_chain_reused);
}

/* The pending-member resolve of a synchronous sync, shared by the sync's
 * thread and the pool tasks it queues (openpete_mods_material_chain_link_pool_set).
 * Each participant takes the next shader by index and decides its pending
 * members in place through its own link context, so each shader is written
 * by the one participant that took it, while the sync's thread holds the
 * registry write lock and no reader runs. A task that runs after the last
 * shader was taken decides nothing; the last participant to release the job
 * frees it, so a task queued behind other work never reads a freed job. */
#define LINK_POOL_TASKS 8
/* One shader's link-trace record. */
typedef struct {
    unsigned long long ph[MOD_LT_N];   /* ns per phase (mod_glsl.h) */
    Uint64       start, end;           /* ns from the resolve's open */
    SDL_ThreadID tid;
    int          task;                 /* decided by a pool task */
} link_trace_t;
typedef struct {
    int*           handle;    /* the pending shaders, in material-table order */
    mod_shader_t** sh;
    int*           decided;   /* profiles decided, per shader */
    int*           rep;       /* per shader, the index of the shader whose decision it takes: its own,
                               * or an earlier twin's (link_shader_twin) */
    int*           todo;      /* the shaders decided by a participant: each rep[i] == i, in table order */
    int            n;
    int            n_todo;
    atomic_int     next;      /* the next shader to take */
    atomic_int     slots;     /* task link contexts taken */
    atomic_int     by_tasks;  /* shaders the tasks decided */
    atomic_int     refs;      /* the sync's thread plus each queued task */
    int            done;      /* todo shaders decided, under mx */
    SDL_Mutex*     mx;
    SDL_Condition* cv;
    Uint64         t0;        /* the resolve's open, for the link trace */
    link_trace_t*  trace;     /* per shader, OPENPETE_MATERIAL_LINK_TRACE; NULL when off */
    struct dep_memo* memo;    /* the digests its stamp checks share; NULL reads each file */
} link_pool_job_t;
static _Atomic(openpete_mods_task_submit_fn) s_link_submit;
/* One link context per task slot, created by the task that first takes the
 * slot and kept for the session; a job's slots are taken at most once each,
 * and jobs never overlap, since the sync waits for every shader taken. */
static _Atomic(openpete_mod_link_ctx_t*) s_link_ctx_task[LINK_POOL_TASKS];

void openpete_mods_material_chain_link_pool_set(openpete_mods_task_submit_fn submit) {
    atomic_store(&s_link_submit, submit);
}

/** @brief Return the link trace's ns clock (SDL_GetTicksNS). */
static unsigned long long link_trace_clock(void) {
    return (unsigned long long)SDL_GetTicksNS();  /* clock-guard: wall: link trace instrument */
}

/* A link resolve's dependency digests: each file a stamp check names is
 * read and hashed once per resolve, by the first thread that asks; a
 * thread asking for a path another thread is hashing waits for it. */
typedef struct {
    char* path;
    int   state;        /* 0 being hashed, 1 read, 2 does not read */
    char  hex[65];
} dep_memo_ent_t;
typedef struct dep_memo {
    SDL_Mutex*      mx;
    SDL_Condition*  cv;
    dep_memo_ent_t* e;
    int             n, cap;
} dep_memo_t;

/** @brief Create an empty dependency memo; NULL on allocation failure. */
static dep_memo_t* dep_memo_new(void) {
    dep_memo_t* m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->mx = SDL_CreateMutex();
    m->cv = SDL_CreateCondition();
    if (!m->mx || !m->cv) {
        if (m->mx) SDL_DestroyMutex(m->mx);
        if (m->cv) SDL_DestroyCondition(m->cv);
        free(m);
        return NULL;
    }
    return m;
}

/** @brief Free a dependency memo; NULL does nothing. */
static void dep_memo_free(dep_memo_t* m) {
    if (!m) return;
    for (int i = 0; i < m->n; i++) free(m->e[i].path);
    free(m->e);
    SDL_DestroyCondition(m->cv);
    SDL_DestroyMutex(m->mx);
    free(m);
}

/** @brief Return a path's entry index in a memo, appending one in state 0 when absent, or -1 when the append fails.
 *
 * Called under the memo's mutex.
 * @param m The memo.
 * @param path The dependency path.
 * @param added Set to 1 when the entry was appended. */
static int dep_memo_slot(dep_memo_t* m, const char* path, int* added) {
    *added = 0;
    for (int i = 0; i < m->n; i++)
        if (strcmp(m->e[i].path, path) == 0) return i;
    if (m->n == m->cap) {
        const int cap = m->cap ? m->cap * 2 : 32;
        dep_memo_ent_t* e = realloc(m->e, (size_t)cap * sizeof *e);
        if (!e) return -1;
        m->e = e;
        m->cap = cap;
    }
    char* dup = strdup(path);
    if (!dup) return -1;
    m->e[m->n] = (dep_memo_ent_t){ dup, 0, "" };
    *added = 1;
    return m->n++;
}

/** @brief Answer a stamp check's dependency from a resolve's memo, hashing the file on the path's first request (an openpete_mod_shader_dep_fn).
 *
 * The file is read and hashed outside the mutex; a second thread asking
 * for the same path waits on the condition until the first publishes.
 * @param ud The dep_memo_t.
 * @param path The dependency path.
 * @param hex Receives the digest when the file reads.
 * @return 1 when the file reads, 0 when it does not. */
static int dep_memo_hex(void* ud, const char* path, char hex[65]) {
    dep_memo_t* m = (dep_memo_t*)ud;
    SDL_LockMutex(m->mx);
    int added = 0;
    const int i = dep_memo_slot(m, path, &added);
    if (i < 0) {
        SDL_UnlockMutex(m->mx);
        return openpete_mod_shader_file_hex(path, hex) == 0;
    }
    if (added) {
        SDL_UnlockMutex(m->mx);
        char h[65] = "";
        const int st = openpete_mod_shader_file_hex(path, h) == 0 ? 1 : 2;
        SDL_LockMutex(m->mx);
        m->e[i].state = st;
        memcpy(m->e[i].hex, h, sizeof h);
        SDL_BroadcastCondition(m->cv);
    } else if (m->e[i].state == 0) {
        MOD_LT_BEGIN(lt);
        while (m->e[i].state == 0) SDL_WaitCondition(m->cv, m->mx);
        MOD_LT_END(MOD_LT_S_WAIT, lt);
    }
    const int present = m->e[i].state == 1;
    if (present) memcpy(hex, m->e[i].hex, 65);
    SDL_UnlockMutex(m->mx);
    return present;
}

/** @brief Delete the files of combined modules that nothing can ask for any more from a set's cache directory, after a compile put new ones there (openpete_mod_shader_cache_sweep). */
static void chain_sweep(const chain_module_t* cm) {
    dep_memo_t* memo = dep_memo_new();   /* the stamps name the same headers; NULL reads each again */
    if (memo) openpete_mod_shader_stamp_dep_hook(dep_memo_hex, memo);
    const int gone = openpete_mod_shader_cache_sweep(cm->build_dir, "chain-", cm->sdk_dir);
    if (memo) openpete_mod_shader_stamp_dep_hook(NULL, NULL);
    dep_memo_free(memo);
    if (gone) OPL_DEBUG_F("mods", "material composition: %d cache file(s) no module can ask for deleted", gone);
}

/** @brief Return a pool task slot's link context, created on first use; NULL on allocation failure. */
static openpete_mod_link_ctx_t* link_task_ctx(int slot) {
    openpete_mod_link_ctx_t* ctx = atomic_load(&s_link_ctx_task[slot]);
    if (!ctx) {
        ctx = openpete_mod_link_ctx_new(openpete_mods_sdk_dir());
        atomic_store(&s_link_ctx_task[slot], ctx);
    }
    return ctx;
}

/** @brief Drop one participant's hold on a link pool job, freeing the job at the last; NULL does nothing. */
static void link_pool_release(link_pool_job_t* j) {
    if (!j || atomic_fetch_sub(&j->refs, 1) != 1) return;
    if (j->cv) SDL_DestroyCondition(j->cv);
    if (j->mx) SDL_DestroyMutex(j->mx);
    free(j->handle);
    free(j->sh);
    free(j->decided);
    free(j->rep);
    free(j->todo);
    free(j->trace);
    dep_memo_free(j->memo);
    free(j);
}

/** @brief Return whether a string is equal to another, NULL equal only to NULL. */
static int link_str_eq(const char* a, const char* b) {
    return a == b || (a && b && strcmp(a, b) == 0);
}

/** @brief Return whether two composition members, pending or decided, are equal in every field the compose reads. */
static int link_member_equal(const openpete_mod_link_member_t* a, const openpete_mod_link_member_t* b) {
    if (a->verdict != b->verdict || a->contract != b->contract || a->profile != b->profile ||
        a->identity != b->identity || a->kills != b->kills || a->block_fields != b->block_fields ||
        a->block_bytes != b->block_bytes)
        return 0;
    int nf = a->block_fields > 0 ? a->block_fields : 0;
    if (nf > OPENPETE_MOD_LINK_FIELDS_MAX) nf = OPENPETE_MOD_LINK_FIELDS_MAX;
    return strcmp(a->reason, b->reason) == 0 && memcmp(a->sha, b->sha, sizeof a->sha) == 0 &&
           memcmp(a->block_offs, b->block_offs, (size_t)nf * sizeof a->block_offs[0]) == 0 &&
           link_str_eq(a->text, b->text) && link_str_eq(a->exts, b->exts);
}

/** @brief Return whether two shaders decide the same composition members: the same owner, file and stage, and every member equal before the decision.
 *
 * A mod that names one fragment in several materials registers it once per
 * material, and each registration is a separate shader. The decision reads
 * only the owner, the source file under mod_dir/path, and the members, so
 * twins decide equal members and write the same cache files.
 * @param a A shader.
 * @param b Another shader.
 * @return 1 for twins, else 0. */
static int link_shader_twin(const mod_shader_t* a, const mod_shader_t* b) {
    if (a->owner != b->owner || a->stage != b->stage || a->link_n != b->link_n ||
        strcmp(a->path, b->path) != 0 || strcmp(a->mod_dir, b->mod_dir) != 0 || strcmp(a->made_dir, b->made_dir) != 0)
        return 0;
    for (int p = 0; p < a->link_n; p++)
        if (!link_member_equal(&a->link[p], &b->link[p])) return 0;
    return 1;
}

/** @brief Copy a decided composition member, duplicating its text and extension lines.
 *
 * @param dst Receives the copy; its previous text is freed first.
 * @param src The member.
 * @return 0, or -1 on allocation failure with dst left pending and textless. */
static int link_member_copy(openpete_mod_link_member_t* dst, const openpete_mod_link_member_t* src) {
    openpete_mod_link_member_free(dst);
    char* text = src->text ? strdup(src->text) : NULL;
    char* exts = src->exts ? strdup(src->exts) : NULL;
    if ((src->text && !text) || (src->exts && !exts)) {
        free(text);
        free(exts);
        return -1;
    }
    *dst = *src;
    dst->text = text;
    dst->exts = exts;
    return 0;
}

/** @brief Add a shader to a link pool job unless its handle is already there, as a todo shader or as the twin of one.
 *
 * @param j The job, with room for the shader.
 * @param handle The shader's handle.
 * @param sh The shader. */
static void link_pool_job_add(link_pool_job_t* j, int handle, mod_shader_t* sh) {
    for (int k = 0; k < j->n; k++)
        if (j->handle[k] == handle) return;
    int twin = -1;
    for (int k = 0; k < j->n_todo && twin < 0; k++)
        if (link_shader_twin(j->sh[j->todo[k]], sh)) twin = j->todo[k];
    if (twin < 0) j->todo[j->n_todo++] = j->n;
    j->rep[j->n] = twin < 0 ? j->n : twin;
    j->handle[j->n] = handle;
    j->sh[j->n++] = sh;
}

/** @brief Collect every live material's live fragment shader with a pending member, once each, in material-table order, into a new link pool job.
 *
 * A shader whose twin (link_shader_twin) is already in the job takes the
 * twin's decision (link_pool_copy_twins) instead of being decided, so
 * each cache file is written by one participant.
 * @return The job, held once by the caller; NULL when no shader is pending
 *         or on allocation failure. */
static link_pool_job_t* link_pool_job_new(void) {
    const int cap = mod_mat_count();
    link_pool_job_t* j = cap > 0 ? calloc(1, sizeof *j) : NULL;
    if (!j) return NULL;
    atomic_init(&j->refs, 1);
    j->handle = calloc((size_t)cap, sizeof(int));
    j->sh = calloc((size_t)cap, sizeof(mod_shader_t*));
    j->decided = calloc((size_t)cap, sizeof(int));
    j->rep = calloc((size_t)cap, sizeof(int));
    j->todo = calloc((size_t)cap, sizeof(int));
    j->mx = SDL_CreateMutex();
    j->cv = SDL_CreateCondition();
    j->memo = dep_memo_new();         /* NULL: each stamp check reads its files */
    if (!j->handle || !j->sh || !j->decided || !j->rep || !j->todo || !j->mx || !j->cv) { link_pool_release(j); return NULL; }
    for (int i = 0; i < cap; i++) {
        const mod_material_t* m = mod_mat_at(i);
        if (!m->live || m->frag < 0) continue;
        mod_shader_t* sh = shader_at(m->frag);
        if (!sh->live || !shader_link_pending(sh)) continue;
        link_pool_job_add(j, m->frag, sh);
    }
    if (j->n == 0) { link_pool_release(j); return NULL; }
    return j;
}

/** @brief Decide the todo shaders of a link pool job until none is left to take.
 *
 * @param j The job.
 * @param ctx The link context, or NULL for a pool task, which takes a
 *        slot's context at its first shader.
 * @param task Nonzero for a pool task. */
static void link_pool_take(link_pool_job_t* j, openpete_mod_link_ctx_t* ctx, int task) {
    int slotted = !task;
    for (int k = atomic_fetch_add(&j->next, 1); k < j->n_todo; k = atomic_fetch_add(&j->next, 1)) {
        const int i = j->todo[k];
        if (!slotted) {
            slotted = 1;
            ctx = link_task_ctx(atomic_fetch_add(&j->slots, 1));
        }
        link_trace_t* tr = j->trace ? &j->trace[i] : NULL;
        if (tr) {
            tr->start = SDL_GetTicksNS() - j->t0;  /* clock-guard: wall: link trace instrument */
            tr->tid = SDL_GetCurrentThreadID();
            tr->task = task;
            openpete_mod_link_trace_set(tr->ph, link_trace_clock);
        }
        if (j->memo) openpete_mod_shader_stamp_dep_hook(dep_memo_hex, j->memo);
        j->decided[i] = shader_link_decide_ctx(ctx, j->sh[i]);
        openpete_mod_shader_stamp_dep_hook(NULL, NULL);
        if (tr) {
            openpete_mod_link_trace_set(NULL, NULL);
            tr->end = SDL_GetTicksNS() - j->t0;  /* clock-guard: wall: link trace instrument */
        }
        if (task) atomic_fetch_add(&j->by_tasks, 1);
        SDL_LockMutex(j->mx);
        if (++j->done == j->n_todo) SDL_SignalCondition(j->cv);
        SDL_UnlockMutex(j->mx);
    }
}

/** @brief Compile-pool task: decide shaders of a link pool job (link_pool_take), then release it. */
static void link_pool_task(void* tag) {
    link_pool_job_t* j = (link_pool_job_t*)tag;
    link_pool_take(j, NULL, 1);
    link_pool_release(j);
}

/** @brief Return whether the sync re-decides each pooled member serially and compares (OPENPETE_MATERIAL_LINK_VERIFY=1), a debug instrument; read on each call. */
static int link_verify_on(void) {
    const char* e = op_envrow_get("OPENPETE_MATERIAL_LINK_VERIFY");
    return e && *e && *e != '0';
}

/** @brief Copy every shader of a link pool job before it is decided, for link_verify; NULL when verification is off or on allocation failure. */
static mod_shader_t* link_verify_snap(const link_pool_job_t* j) {
    mod_shader_t* snap = link_verify_on() ? calloc((size_t)j->n, sizeof(mod_shader_t)) : NULL;
    for (int i = 0; snap && i < j->n; i++) snap[i] = *shader_at(j->handle[i]);
    return snap;
}

/** @brief Decide the copies of a link pool job's shaders serially in table order on the sync's link context, compare each pending member with the pooled verdict, log the counts and free the copies.
 *
 * A pending member owns no text, so the copies share none with the shaders.
 * @param j The decided job.
 * @param snap The copies (link_verify_snap); NULL does nothing. */
static void link_verify(const link_pool_job_t* j, mod_shader_t* snap) {
    if (!snap) return;
    int compared = 0, bad = 0;
    for (int i = 0; i < j->n; i++) {
        mod_shader_t* c = &snap[i];
        unsigned pending = 0;
        for (int p = 0; p < c->link_n; p++)
            if (c->link[p].verdict == OPENPETE_MOD_LINK_PENDING) pending |= 1u << p;
        (void)shader_link_decide_ctx(link_ctx(), c);
        for (int p = 0; p < c->link_n; p++) {
            if (!(pending & (1u << p))) continue;
            compared++;
            if (!link_member_equal(&c->link[p], &j->sh[i]->link[p])) {
                bad++;
                OPL_ERROR_F("mods", "material composition: link verify: shader %d (%s) profile %d: pooled "
                            "verdict %s differs from the serial verdict %s", j->handle[i], c->path, p,
                            openpete_mod_link_verdict_name(j->sh[i]->link[p].verdict),
                            openpete_mod_link_verdict_name(c->link[p].verdict));
            }
            openpete_mod_link_member_free(&c->link[p]);
        }
    }
    free(snap);
    OPL_INFO_F("mods", "material composition: link verify: %d shader(s) re-decided serially in table order, "
               "%d member(s) compared, %d mismatch(es)", j->n, compared, bad);
}

/** @brief Return the link trace mode (OPENPETE_MATERIAL_LINK_TRACE): 0 off, 1 trace, 2 trace with no pool task queued; read on each call. */
static int link_trace_mode(void) {
    const char* e = op_envrow_get("OPENPETE_MATERIAL_LINK_TRACE");
    return e && *e ? atoi(e) : 0;
}

/** @brief Withdraw the link-cache prefetch (openpete_mod_link_prefetch_end) and, under the link trace, log its engagement counts. */
static void link_prefetch_finish(void) {
    openpete_mod_link_prefetch_stats_t st;
    if (!openpete_mod_link_prefetch_end(&st) || !link_trace_mode()) return;
    OPL_INFO_F("mods", "material composition: link prefetch: %d file(s) listed, %d read ahead (%llu B), %d read(s) "
               "served from memory, %d fallback(s) to the file, %d wait(s) on the prefetch read", st.listed,
               st.files, st.bytes, st.hits, st.fallbacks, st.waits);
}

/** @brief Log one line per decided shader of a traced link pool job: thread, start and end from the resolve's open, and the us in each phase. */
static void link_trace_log(const link_pool_job_t* j) {
    static const char* const k_ph[MOD_LT_N] = { "src", "pre_setup", "pre_run", "pre_inc", "pre_del",
                                                "header", "checks", "text", "cache", "stamp", "post",
                                                "layout", "log", "c_sha", "c_spv", "c_tail", "s_read",
                                                "s_dep", "s_sha", "s_wait", "io_open", "io_size", "io_alloc",
                                                "io_read", "io_close", "n_files", "n_kb" };
    if (!j->trace) return;
    for (int i = 0; i < j->n; i++) {
        if (j->rep[i] != i) continue;   /* a twin copies its decision: nothing traced */
        const link_trace_t* t = &j->trace[i];
        char buf[1024];
        int o = 0;
        for (int p = 0; p < MOD_LT_N && o < (int)sizeof buf; p++)
            o += snprintf(buf + o, sizeof buf - (size_t)o, " %s=%llu", k_ph[p],
                          p >= MOD_LT_N_FILES ? t->ph[p] : t->ph[p] / 1000ull);
        OPL_INFO_F("mods", "material composition: link trace: shader %d %s thread %" PRIu64 "%s start_us=%llu "
                   "end_us=%llu us:%s", j->handle[i], j->sh[i]->path, (uint64_t)t->tid, t->task ? " task" : " sync",
                   (unsigned long long)(t->start / 1000), (unsigned long long)(t->end / 1000), buf);
    }
}

/** @brief Queue up to LINK_POOL_TASKS tasks on the link pool, one fewer than the job's todo shaders, each holding the job.
 *
 * @return The tasks queued. */
static int link_pool_queue(link_pool_job_t* j) {
    const openpete_mods_task_submit_fn submit = atomic_load(&s_link_submit);
    const int want = link_trace_mode() == 2 ? 0 : j->n_todo - 1 < LINK_POOL_TASKS ? j->n_todo - 1 : LINK_POOL_TASKS;
    int tasks = 0;
    while (submit && tasks < want) {
        atomic_fetch_add(&j->refs, 1);
        if (submit(link_pool_task, j) != 0) { atomic_fetch_sub(&j->refs, 1); break; }
        tasks++;
    }
    return tasks;
}

/** @brief Give each twin of a decided link pool job its representative's decided members, and log its verdicts as the representative's were logged.
 *
 * A member whose copy fails to allocate is decided from the twin's own
 * files on the sync's link context, which by then finds every cache file
 * the representative wrote.
 * @param j The job, every todo shader decided.
 * @return The twins copied. */
static int link_pool_copy_twins(link_pool_job_t* j) {
    int twins = 0;
    for (int i = 0; i < j->n; i++) {
        if (j->rep[i] == i) continue;
        mod_shader_t* sh = j->sh[i];
        const mod_shader_t* from = j->sh[j->rep[i]];
        int copied = 1;
        for (int p = 0; p < sh->link_n; p++) {
            if (sh->link[p].verdict != OPENPETE_MOD_LINK_PENDING) continue;
            copied &= link_member_copy(&sh->link[p], &from->link[p]) == 0;
        }
        j->decided[i] = j->decided[j->rep[i]];
        if (!copied) {
            (void)shader_link_decide_ctx(link_ctx(), sh);   /* decides and logs what stayed pending */
            continue;
        }
        if (j->decided[i]) shader_link_log(sh->owner, sh->path, sh);
        twins++;
    }
    return twins;
}

/** @brief Decide the composition verdict of every live material's fragment shader still pending its source checks, on the link pool and the calling thread, then copy each decided shader's verdicts onto its materials in material-table order.
 *
 * The decided state equals that of openpete_mods_shader_link_resolve run
 * on each shader in table order: each shader is decided once, from its own
 * files, or takes the decision of its twin (link_shader_twin), which the
 * serial order would have found in the cache its twin wrote; the
 * materials are written only here, after every shader is. */
static void chain_resolve_pending_links(void) {
    const Uint64 t0 = SDL_GetTicksNS();  /* clock-guard: wall: resolve duration for the log */
    link_pool_job_t* j = link_pool_job_new();
    if (!j) { link_prefetch_finish(); return; }
    j->t0 = t0;
    if (link_trace_mode()) j->trace = calloc((size_t)j->n, sizeof(link_trace_t));
    mod_shader_t* snap = link_verify_snap(j);
    const int tasks = link_pool_queue(j);
    link_pool_take(j, link_ctx(), 0);
    SDL_LockMutex(j->mx);
    while (j->done < j->n_todo) SDL_WaitCondition(j->cv, j->mx);
    SDL_UnlockMutex(j->mx);
    const int twins = link_pool_copy_twins(j);
    int members = 0;
    for (int i = 0; i < j->n; i++) {
        members += j->decided[i];
        if (j->decided[i]) shader_link_to_materials(j->handle[i], j->sh[i]);
    }
    OPL_INFO_F("mods", "material composition: link resolve: %d shader(s), %d member(s) in %.3f ms wall on "
               "thread %" PRIu64 "%s, %d pool task(s) queued, %d shader(s) decided by them, %d twin(s) copied", j->n, members,
               (double)(SDL_GetTicksNS() - t0) / 1e6, (uint64_t)SDL_GetCurrentThreadID(),  /* clock-guard: wall: resolve duration for the log */
               SDL_GetCurrentThreadID() == atomic_load(&s_sim_tid) ? " (the sim thread)" : "", tasks,
               atomic_load(&j->by_tasks), twins);
    link_trace_log(j);
    link_prefetch_finish();
    link_verify(j, snap);
    link_pool_release(j);
}

/* The pending composition members a sync hands to the compile pool while
 * the live present compiles asynchronously: a copy of each shader whose
 * members are pending, decided on a worker and applied by a later sync.
 * The copy's owner is the record's own pointer to the loader's id string,
 * which outlives the job; the entry holds no pointer into the job array,
 * which grows by realloc while the post fills it. */
typedef struct {
    int          handle;
    unsigned     pending;            /* the profiles pending at the post: only these move back */
    mod_shader_t snap;               /* the copy the worker decides */
} link_job_ent_t;
enum { LINKS_IDLE = 0, LINKS_POSTED, LINKS_CLAIMED, LINKS_DONE };
static struct {
    atomic_int      state;           /* LINKS_* */
    link_job_ent_t* ent;
    int             n;
} s_links;
static atomic_int s_chain_async;     /* the live present compiles off its thread */
static openpete_mod_link_ctx_t* s_link_ctx_pool;   /* the pool task's own context */

void openpete_mods_material_chain_async_set(int on) { atomic_store(&s_chain_async, on ? 1 : 0); }

/** @brief Mark a shader's pending members linkable on its materials while a link job decides them, so the walks treat them as absent from the installed set, as a member whose module is pending, rather than as unlinkable.
 *
 * @param handle The fragment shader handle.
 * @param sh The shader. */
static void chain_links_mark_absent(int handle, const mod_shader_t* sh) {
    unsigned link = 0, ident = 0;
    for (int p = 0; p < sh->link_n; p++) {
        if (sh->link[p].verdict == OPENPETE_MOD_LINK_OK || sh->link[p].verdict == OPENPETE_MOD_LINK_PENDING)
            link |= 1u << p;
        if (sh->link[p].identity) ident |= 1u << p;
    }
    mod_mat_set_link_of_frag(handle, link, ident);
}

/** @brief Copy every live material's fragment shader with a pending member into a link job and post it for the compose to queue.
 *
 * @return The shaders posted; 0 posts nothing. */
static int chain_links_post(void) {
    int n = 0;
    link_job_ent_t* ent = NULL;
    for (int i = 0; i < mod_mat_count(); i++) {
        const mod_material_t* m = mod_mat_at(i);
        if (!m->live || m->frag < 0 || !shader_link_pending(shader_at(m->frag))) continue;
        int dup = 0;
        for (int k = 0; k < n; k++) dup |= ent[k].handle == m->frag;
        if (dup) continue;
        link_job_ent_t* grown = realloc(ent, (size_t)(n + 1) * sizeof *ent);
        if (!grown) break;
        ent = grown;
        link_job_ent_t* e = &ent[n++];
        const mod_shader_t* sh = shader_at(m->frag);
        e->handle = m->frag;
        e->snap = *sh;
        e->pending = 0;
        for (int p = 0; p < sh->link_n; p++)
            if (sh->link[p].verdict == OPENPETE_MOD_LINK_PENDING) e->pending |= 1u << p;
        chain_links_mark_absent(m->frag, sh);
    }
    if (!n) { free(ent); return 0; }
    s_links.ent = ent;
    s_links.n = n;
    atomic_store_explicit(&s_links.state, LINKS_POSTED, memory_order_release);
    mod_mat_rearm_split();   /* the masks moved: the tick's kept outcomes are void */
    mod_mat_chain_pending_set(1);   /* a set is pending its build, as a set pending its pipelines */
    return n;
}

/** @brief Move a finished link job's decided members into their shaders and onto their materials, then retire the job.
 *
 * Under the registry write lock. A member decided on the copy replaces
 * the shader's member only while that one is still pending and the shader
 * live; otherwise the decided copy is freed. */
static void chain_links_apply(void) {
    for (int i = 0; i < s_links.n; i++) {
        link_job_ent_t* e = &s_links.ent[i];
        mod_shader_t* sh = shader_at(e->handle);
        for (int p = 0; p < e->snap.link_n; p++) {
            if (!(e->pending & (1u << p))) continue;
            if (sh->live && sh->link[p].verdict == OPENPETE_MOD_LINK_PENDING) {
                openpete_mod_link_member_free(&sh->link[p]);
                sh->link[p] = e->snap.link[p];
            } else {
                openpete_mod_link_member_free(&e->snap.link[p]);
            }
        }
        if (sh->live) shader_link_to_materials(e->handle, sh);
    }
    free(s_links.ent);
    s_links.ent = NULL;
    s_links.n = 0;
    atomic_store(&s_links.state, LINKS_IDLE);
    mod_mat_rearm_split();
    mod_mat_chain_pending_set(s_chain_want >= 0 && s_chain_want != s_chain_installed);
}

int openpete_mods_material_chain_links_claim(void) {
    int want = LINKS_POSTED;
    return atomic_compare_exchange_strong(&s_links.state, &want, LINKS_CLAIMED);
}

void openpete_mods_material_chain_links_resolve(void) {
    if (atomic_load_explicit(&s_links.state, memory_order_acquire) != LINKS_CLAIMED) return;
    if (!s_link_ctx_pool) s_link_ctx_pool = openpete_mod_link_ctx_new(openpete_mods_sdk_dir());
    const Uint64 t0 = SDL_GetTicksNS();  /* clock-guard: wall: resolve duration for the log */
    for (int i = 0; i < s_links.n; i++) (void)shader_link_decide_ctx(s_link_ctx_pool, &s_links.ent[i].snap);
    OPL_INFO_F("mods", "material composition: %d pending member shader(s) decided in %.3f ms off the sync's thread",
               s_links.n, (double)(SDL_GetTicksNS() - t0) / 1e6);  /* clock-guard: wall: resolve duration for the log */
    atomic_store_explicit(&s_links.state, LINKS_DONE, memory_order_release);
}

/** @brief Bring every live material's pending composition member to a verdict before a set is built: at once while compiles run on the caller's thread, else through a link job.
 *
 * A finished job is applied first. A posted job a synchronous context
 * finds unclaimed is withdrawn and the members decided here.
 * @return 1 when no member is pending (the sync builds), 0 while a job is
 *         posted or running (the installed set stays). */
static int chain_links_settle(void) {
    int st = atomic_load_explicit(&s_links.state, memory_order_acquire);
    if (st == LINKS_DONE) { chain_links_apply(); st = LINKS_IDLE; }
    const int async = atomic_load(&s_chain_async);
    int want = LINKS_POSTED;
    if (st == LINKS_POSTED && !async && atomic_compare_exchange_strong(&s_links.state, &want, LINKS_IDLE)) {
        free(s_links.ent);   /* the copies own nothing: a pending member has no text */
        s_links.ent = NULL;
        s_links.n = 0;
        mod_mat_chain_pending_set(s_chain_want >= 0 && s_chain_want != s_chain_installed);
        st = LINKS_IDLE;
    }
    if (st != LINKS_IDLE) return 0;
    if (!async) { chain_resolve_pending_links(); return 1; }
    return chain_links_post() == 0;
}

/** @brief Body of openpete_mods_material_chain_sync, run under the registry write lock.
 *
 * While a composable scene material is live: the stock module of the
 * scene member set, the portal module of its members with a linkable
 * portal profile, and the terrain module of those with a linkable terrain
 * profile while a composable material retained terrain can draw is live.
 * While a composable decal material is live: the decal module of the
 * decal member set. A failed portal, terrain or decal module leaves that
 * profile without cases; a failed stock module builds nothing. */
static void chain_sync_locked(void) {
    const int scene = chain_composable_live(OPENPETE_MATERIAL_CONTRACT_SCENE, 0);
    const int decal = chain_composable_live(OPENPETE_MATERIAL_CONTRACT_DECAL, 0);
    if (!scene && !decal) return;
    if (!chain_links_settle()) return;
    const int S = OPENPETE_MATERIAL_CONTRACT_SCENE, cap = OPENPETE_MATERIAL_CHAIN_SET_MAX;
    int stock[OPENPETE_MATERIAL_CHAIN_SET_MAX], portal[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    int ter[OPENPETE_MATERIAL_CHAIN_SET_MAX], dec[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    const int ns = scene ? chain_members(S, 1u << OPENPETE_MOD_LINK_STOCK, stock, cap) : 0;
    int np = ns ? chain_members(S, 1u << OPENPETE_MOD_LINK_PORTAL, portal, cap) : 0;
    int nt = ns && chain_composable_live(S, 1) ? chain_members(S, 1u << OPENPETE_MOD_LINK_TERRAIN, ter, cap) : 0;
    int nd = decal ? chain_members(OPENPETE_MATERIAL_CONTRACT_DECAL, 1u << OPENPETE_MOD_LINK_STOCK, dec, cap - ns) : 0;
    if (ns == 0 && nd == 0) return;
    const int built = chain_find_built(stock, ns, dec, nd, nt);
    if (built >= 0) { chain_want(built); return; }
    if (s_chain_mod_n == CHAIN_MODULES) {
        OPL_ERROR_F("mods", "material composition: %d combined modules built this session - no more; "
                    "the installed module stays", CHAIN_MODULES);
        return;
    }
    chain_module_t* cm = calloc(1, sizeof *cm);
    if (!cm) return;
    int cs[OPENPETE_MATERIAL_CHAIN_SET_MAX], cp[OPENPETE_MATERIAL_CHAIN_SET_MAX], ct[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    int cd[OPENPETE_MATERIAL_CHAIN_SET_MAX];
    const int req_nt = nt;
    if (ns && chain_text_profile(stock, ns, S, OPENPETE_MOD_LINK_STOCK, cs, &cm->mod[0]) != 0) { free(cm); return; }
    if (np && chain_text_profile(portal, np, S, OPENPETE_MOD_LINK_PORTAL, cp, &cm->mod[1]) != 0) np = 0;
    if (nt && chain_text_profile(ter, nt, S, OPENPETE_MOD_LINK_TERRAIN, ct,
                                 &cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN]) != 0)
        nt = 0;
    if (nd && chain_text_profile(dec, nd, OPENPETE_MATERIAL_CONTRACT_DECAL, OPENPETE_MOD_LINK_STOCK, cd,
                                 &cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL]) != 0) {
        if (!ns) { free(cm); return; }
        nd = 0;
    }
    if (ns) chain_text_actor(stock, ns, cs, &cm->actor);
    cm->set.generation = ++s_chain_set_gen;
    cm->set.module = s_chain_mod_n;
    chain_request_put(cm, stock, ns, dec, nd, req_nt);
    chain_map_cases(&cm->set, 0, stock, ns, cs);
    chain_map_cases(&cm->set, 1, portal, np, cp);
    chain_map_cases(&cm->set, OPENPETE_MATERIAL_CHAIN_TERRAIN, ter, nt, ct);
    chain_map_cases(&cm->set, OPENPETE_MATERIAL_CHAIN_DECAL, dec, nd, cd);
    atomic_init(&cm->state, CHAIN_TEXT);
    cm->vvar_shader[0] = -1;
    cm->vvar_n = 1;
    cm->generation = slot_generation_next();
    s_chain_mods[cm->set.module] = cm;
    s_chain_mod_n++;
    s_chain_want = cm->set.module;
    mod_mat_chain_pending_set(1);
    OPL_INFO_F("mods", "material composition: combined module %d built: %d scene member shader(s), %d case(s), "
               "portal profile %d member(s), terrain profile %d member(s), decal %d member(s), actor module %s; "
               "its compile is queued", cm->set.module, ns, cm->mod[0].cases, np, nt, nd,
               cm->actor.text ? "yes" : "no");
}

void openpete_mods_material_chain_sync(void) {
    const unsigned gen = mod_mat_table_gen();
    if (s_chain_seen && gen == s_chain_seen_gen &&
        atomic_load_explicit(&s_links.state, memory_order_acquire) != LINKS_DONE)
        return;
    REG_WR();
    s_chain_seen = 1;
    s_chain_seen_gen = mod_mat_table_gen();
    s_chain_sync_tid = SDL_GetCurrentThreadID();
    const unsigned n0 = atomic_load(&s_chain_glslang);
    const Uint64 t0 = SDL_GetTicksNS();  /* clock-guard: wall: sync duration for the log */
    chain_sync_locked();
    /* A sync that leaves no link job posted or running has read every link
     * cache it needs: the prefetch is withdrawn (a no-op after the first). */
    if (atomic_load(&s_links.state) == LINKS_IDLE) link_prefetch_finish();
    const Uint64 dt = SDL_GetTicksNS() - t0;  /* clock-guard: wall: sync duration for the log */
    REG_WR_END();
    OPL_INFO_F("mods", "material composition: member-set sync %.3f ms on the calling thread, %u glslang "
               "compile(s)", (double)dt / 1e6, atomic_load(&s_chain_glslang) - n0);
}

/** @brief Fill a draw's GPU description from one combined module pair and vertex variant. */
static void chain_fill_gpu(chain_module_t* cm, int vvar, openpete_mod_material_gpu_t* out) {
    memset(out, 0, sizeof *out);
    const int vs = cm->vvar_shader[vvar];
    out->vert_spv = vs >= 0 ? openpete_mods_shader_spv(vs, &out->vert_words, NULL) : NULL;
    if (!out->vert_spv) out->vert_words = 0;
    out->frag_spv = cm->mod[0].spv;
    out->frag_words = cm->mod[0].words;
    out->frag_portal_spv = cm->mod[1].words ? cm->mod[1].spv : NULL;
    out->frag_portal_words = cm->mod[1].words;
    for (int b = 0; b < OPENPETE_MATERIAL_PIPE_VARIANTS; b++) out->pipeline_slot[b] = &cm->pipeline[vvar][b];
    out->pipeline_mark_slot = &cm->pipeline_mark[vvar];
    for (int b = 0; b < OPENPETE_MATERIAL_PORTAL_PIPES; b++)
        out->pipeline_portal_slot[b] = &cm->pipeline_portal[vvar][b];
    out->frag_actor_spv = cm->actor.words ? cm->actor.spv : NULL;
    out->frag_actor_words = cm->actor.words;
    for (int b = 0; b < OPENPETE_MATERIAL_ACTOR_PIPES; b++)
        out->pipeline_actor_slot[b] = &cm->pipeline_actor[vvar][b];
    out->twin = cm->twin;
    if (cm->actor.cdata.len) {
        out->frag_actor_cdata.bytes = cm->actor.cdata.bytes;
        out->frag_actor_cdata.len = cm->actor.cdata.len;
        out->frag_actor_cdata.gpu = &cm->actor_cdata_gpu;
    }
    for (int p = 0; p < OPENPETE_MATERIAL_CHAIN_TERRAIN; p++) {   /* the stock and portal stages */
        openpete_mod_cdata_t* cd = p ? &out->frag_portal_cdata : &out->frag_cdata;
        if (!cm->mod[p].cdata.len) continue;
        cd->bytes = cm->mod[p].cdata.bytes;
        cd->len = cm->mod[p].cdata.len;
        cd->gpu = &cm->cdata_gpu[p];
    }
    out->owner = "material-composition";
    out->generation = cm->generation;
    out->index = -1;
    out->chain = -1;
    out->chain_module = cm->set.module;
    out->chain_vvar = vvar;
}

int openpete_mods_material_chain_modules(void) { return s_chain_mod_n; }

int openpete_mods_material_chain_alpha_kept(int module, int profile) {
    if (module < 0 || module >= s_chain_mod_n || profile < 0 || profile > OPENPETE_MATERIAL_CHAIN_PROFILES ||
        openpete_mods_material_chain_compile_state(module) != 1)
        return 0;
    const chain_module_t* cm = s_chain_mods[module];
    const openpete_mod_link_module_t* m =
        profile == OPENPETE_MATERIAL_CHAIN_PROFILES ? &cm->actor : &cm->mod[profile];
    return m->words && m->alpha_kept;
}

int openpete_mods_material_chain_gpu(int module, int vvar, openpete_mod_material_gpu_t* out) {
    if (!out || module < 0 || module >= s_chain_mod_n ||
        openpete_mods_material_chain_compile_state(module) != 1)
        return -1;
    chain_module_t* cm = s_chain_mods[module];
    if (vvar < 0 || vvar >= cm->vvar_n) return -1;
    chain_fill_gpu(cm, vvar, out);
    return 0;
}

/** @brief Fill a draw's GPU description from one module set's decal module and vertex variant: the decal fragment stage and its decal-profile pipeline slot. */
static void chain_fill_gpu_decal(chain_module_t* cm, int vvar, openpete_mod_material_gpu_t* out) {
    memset(out, 0, sizeof *out);
    const openpete_mod_link_module_t* dm = &cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL];
    const int vs = cm->vvar_shader[vvar];
    out->vert_spv = vs >= 0 ? openpete_mods_shader_spv(vs, &out->vert_words, NULL) : NULL;
    if (!out->vert_spv) out->vert_words = 0;
    out->frag_spv = dm->spv;
    out->frag_words = dm->words;
    out->pipeline_slot[OPENPETE_MATERIAL_PIPE_DECAL] = &cm->pipeline[vvar][OPENPETE_MATERIAL_PIPE_DECAL];
    out->twin = cm->twin_decal;
    if (dm->cdata.len) {
        out->frag_cdata.bytes = dm->cdata.bytes;
        out->frag_cdata.len = dm->cdata.len;
        out->frag_cdata.gpu = &cm->cdata_gpu[OPENPETE_MATERIAL_CHAIN_DECAL];
    }
    out->owner = "material-composition";
    out->generation = cm->generation;
    out->index = -1;
    out->chain = -1;
    out->chain_module = cm->set.module;
    out->chain_vvar = vvar;
}

int openpete_mods_material_chain_decal_gpu(int module, int vvar, openpete_mod_material_gpu_t* out) {
    if (!out || module < 0 || module >= s_chain_mod_n ||
        openpete_mods_material_chain_compile_state(module) != 1)
        return -1;
    chain_module_t* cm = s_chain_mods[module];
    if (vvar < 0 || vvar >= cm->vvar_n || !cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL].words) return -1;
    chain_fill_gpu_decal(cm, vvar, out);
    return 0;
}

int openpete_mods_material_chain_terrain_gpu(int module, int pipe_idx, openpete_mod_material_terrain_t* out) {
    if (!out || module < 0 || module >= s_chain_mod_n || pipe_idx < 0 || pipe_idx >= OPENPETE_MATERIAL_TER_PIPES ||
        openpete_mods_material_chain_compile_state(module) != 1)
        return -1;
    chain_module_t* cm = s_chain_mods[module];
    const openpete_mod_link_module_t* tm = &cm->mod[OPENPETE_MATERIAL_CHAIN_TERRAIN];
    if (!tm->words) return -1;
    memset(out, 0, sizeof *out);
    out->frag_spv = tm->spv;
    out->frag_words = tm->words;
    out->pipeline_slot = &cm->pipeline_ter[pipe_idx];
    if (tm->cdata.len) {
        out->frag_cdata.bytes = tm->cdata.bytes;
        out->frag_cdata.len = tm->cdata.len;
        out->frag_cdata.gpu = &cm->cdata_gpu[OPENPETE_MATERIAL_CHAIN_TERRAIN];
    }
    out->twin = cm->twin;
    out->owner = "material-composition";
    out->generation = cm->generation;
    out->index = -1;
    out->chain = -1;
    out->chain_module = module;
    return 0;
}

int openpete_mods_material_chain_pending(void) {
    return s_chain_want >= 0 && s_chain_installed != s_chain_want ? s_chain_want : -1;
}

int openpete_mods_material_chain_installed(void) { return s_chain_installed >= 0; }

void openpete_mods_material_chain_install(int module) {
    if (module < 0 || module >= s_chain_mod_n) return;
    s_chain_installed = module;
    openpete_mods_material_chain_set_publish(&s_chain_mods[module]->set);
    mod_mat_chain_pending_set(module != s_chain_want);
    OPL_INFO_F("mods", "material composition: combined module %d installed (member set generation %u)",
               module, s_chain_mods[module]->set.generation);
}

/** @brief Return a module's vertex variant for a vertex shader, adding it when there is room; -1 when full. */
static int chain_vvar(chain_module_t* cm, int vert) {
    for (int v = 0; v < cm->vvar_n; v++)
        if (cm->vvar_shader[v] == vert) return v;
    if (cm->vvar_n == CHAIN_VVARS) return -1;
    cm->vvar_shader[cm->vvar_n] = vert;
    return cm->vvar_n++;
}

int openpete_mods_material_resolve(uint32_t tag, int contract,
                                   openpete_mod_material_gpu_t* out) {
    mod_mat_chain_res_t ch;
    const int c = mod_mat_resolve_chain(tag, contract, &ch);
    if (c < 0) return -1;
    if (c == 0) {
        int slot = 0;
        const int best = mod_mat_resolve_index(tag, contract, &slot, &ch);
        if (best == -1) return -1;
        if (best != MOD_MAT_RESOLVE_CHAIN) return material_fill_gpu(best, slot, out);
    }
    if (!ch.set || ch.set->module < 0 || ch.set->module >= s_chain_mod_n) return -1;
    chain_module_t* cm = s_chain_mods[ch.set->module];
    const int vvar = chain_vvar(cm, mod_mat_at(ch.mat[0])->vert);
    if (vvar < 0) return -1;
    if (contract == OPENPETE_MATERIAL_CONTRACT_DECAL) {
        if (!cm->mod[OPENPETE_MATERIAL_CHAIN_DECAL].words) return -1;
        chain_fill_gpu_decal(cm, vvar, out);
    } else {
        chain_fill_gpu(cm, vvar, out);
    }
    out->chain = ch.entry;
    out->uniform_slot = ch.entry;
    return ch.mat[ch.n - 1];
}

/** @brief Fill a retained-terrain chain pass's GPU binding: the installed set's terrain module, its slot for the variant, and the chain entry.
 *
 * @param bucket OPENPETE_MATERIAL_TER_PASS_CHAIN + terrain chain entry id.
 * @param pipe_idx Variant * OPENPETE_MATERIAL_TER_SLOTS + colour slot.
 * @param out Receives the binding.
 * @return 0, or -1 when the chain draws stock (mod_mat_resolve_terrain_chain) or no terrain module serves it. */
static int chain_terrain_bucket_gpu(int bucket, int pipe_idx, openpete_mod_material_terrain_t* out) {
    mod_mat_chain_res_t ch;
    if (mod_mat_resolve_terrain_chain(bucket, &ch) != 1) return -1;
    if (!ch.set || openpete_mods_material_chain_terrain_gpu(ch.set->module, pipe_idx, out) != 0) return -1;
    out->chain = ch.entry;
    out->uniform_slot = ch.entry;
    return 0;
}

/** @brief Move every combined module's cached pipelines to the retirement list and clear them; they rebuild on next use. */
static void chain_retire_pipelines(void) {
    for (int i = 0; i < s_chain_mod_n; i++) {
        chain_module_t* cm = s_chain_mods[i];
        for (int v = 0; v < CHAIN_VVARS; v++) {
            for (int b = 0; b < OPENPETE_MATERIAL_PIPE_VARIANTS; b++) {
                retire_pipeline(cm->pipeline[v][b]);
                cm->pipeline[v][b] = NULL;
            }
            retire_pipeline(cm->pipeline_mark[v]);
            cm->pipeline_mark[v] = NULL;
            for (int b = 0; b < OPENPETE_MATERIAL_PORTAL_PIPES; b++) {
                retire_pipeline(cm->pipeline_portal[v][b]);
                cm->pipeline_portal[v][b] = NULL;
            }
            for (int b = 0; b < OPENPETE_MATERIAL_ACTOR_PIPES; b++) {
                retire_pipeline(cm->pipeline_actor[v][b]);
                cm->pipeline_actor[v][b] = NULL;
            }
        }
        for (int b = 0; b < OPENPETE_MATERIAL_TER_PIPES; b++) {
            retire_pipeline(cm->pipeline_ter[b]);
            cm->pipeline_ter[b] = NULL;
        }
        cm->generation = slot_generation_next();
    }
}
