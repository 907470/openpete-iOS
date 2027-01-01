// core/mods/mod_loader.c - discover, build, and load mods.
//
// The mod layout:
//   mods/<id>/mod.toml     manifest ([mod] id/version/api)
//   mods/<id>/src/*.c      mod source, compiled on load
//   mods/enabled.txt       one mod id per line; order IS priority
//                          (later lines override earlier - S3AIR
//                          semantics). Missing file = all discovered
//                          mods, lexicographic order. --mods (env
//                          OPENPETE_MODS) overrides the file with a
//                          comma-separated id list, same semantics.
//
// Mods compile against <exe>/sdk/games/<game-id>/ (the running game's
// generated headers and openpete_game.h) before <exe>/sdk/ (the
// game-neutral openpete_mod_api.h, psx_runtime.h, ...), staged there by
// the build, into mods/<id>/.build/<game-id>/<id>.so, rebuilt when the
// CONTENT-HASH build key (api version + compiler identity + game id +
// compile flags + SDK files + sources + the files the sources include,
// which the compiler lists: mod_deps.h) differs from the stamped one -
// mtime churn never forces a rebuild. An object records the game it was built for
// (openpete_mod_game); the loader refuses one that does not fit the
// running game (mod_check_game). Mods may also ship as <id>.zip
// (unpacked to .unpacked/<id>/, content-stamped; "folder or zip,
// identical"). The shared object is dlopen'd and its
// openpete_mod_entry(api, self) is called to register overrides.
//
// Failure posture: a mod that fails to parse/build/load is disabled with
// an error log (compile log at mods/<id>/.build/<game-id>/compile.log) - mods
// never brick a launch. Zero mods loaded leaves the engine byte-
// identical to a modless build (openpete_mods_active == 0).
//
// Platform (openpete-mod-compile-on-boot): every platform compiles
// src/ mods on load - Windows resolves the bundled llvm-mingw the
// distribution package ships (recomp/tools/llvm-mingw), falling back to
// a prebuilt object only when no compiler exists. A mod with NO src/ but
// a prebuilt object is a binary-only mod: loaded as-is, never hashed or
// compiled. Prebuilt objects are looked up in .build/<game-id>/, then
// .build/any/, then the legacy .build/<id>.{so,dll} (mod_find_prebuilt).
// openpete_mods_prepare() lets the game compile stale mods behind its
// splash (progress UI) before openpete_mods_init() loads them from the
// warmed cache.

#include "openpete_mods.h"
#include "openpete_env_rows.h"
#include "openpete_modsave.h"
#include "mod_vec.h"
#include "mod_bus.h"          /* bus table, snapshot, key table */
#include "mod_host_control.h"  /* host-control entries, host hooks, restore */
#include "mod_prepare.h"       /* the off-thread prepare of a live enable */
#include "mod_link_prefetch.h"  /* the link-cache prefetch started at load */
#include "mod_shader_stamp.h"  /* openpete_mod_shader_list_dir_sorted */
#include "mod_object.h"        /* MOD_DL_EXT, the object stamp and placement */
#include "mod_deps.h"          /* what a mod's sources include */
#include "mod_glsl.h"          /* openpete_mod_glsl_read_file */
#include "openpete_osd.h"
#include "openpete_text_bom.h"
#include "../host/texture_pack.h"   /* texpack_fog_shift */
#include "openpete_input_log.h"
#include "openpete_psx.h"   /* openpete_psx_resolve_disc_bin */
#include "openpete_disc_image.h"   /* read_sector */
#include "openpete_disc_trace.h"   /* OPENPETE_DISC_TAG_NONE */
#include "openpete_mod_api.h"
#include "openpete_mod_ui.h"
#include "openpete_log.h"
#include "openpete_config.h"      /* openpete_config_env: OPENPETE_CC */
#include "openpete_psxtrace.h" /* openpete_psxtrace_gate_host_enter: a host-initiated guest call */
#include "openpete_fiber.h"      /* openpete_speculative / openpete_replaying */
#include "openpete_host_input.h"
#include "openpete_host_mouse.h" /* mouse_read / mouse_capture */
#include "openpete_bugrec.h"
#include "openpete_rumble.h"   /* pad_rumble: the one byte-to-motor path */
#include "openpete_keymap.h"     /* [keys.mod.<id>] binding overrides */
#include "game_extras.h"      /* game_get_id: [mod] game targeting */
#include "mod_config.h"
#include "mod_files.h"
#include "mod_prepare_run.h"
#include "mod_prepare_task.h"
#include "mod_prepare_shelf.h"
#include "mod_prepare_end.h"
#include "openpete_build_id.h"
#include "mod_copies.h"       /* which of several copies of a mod loads */
#include "mod_games.h"        /* requires_games / optional_games */
#include "mod_mat_keys.h"     /* the keys of a [[material]] row */
#include "mod_filter_mark.h"  /* the mark against a texture filter that stops the graphics card */
#include "mod_filter_state.h" /* [[filter]] and [texture_filter] */
#include "mod_filter_store.h" /* the prepare worker's check of a filter's file */
#include "openpete_mod_id.h"  /* which texts can be an id */
#include "openpete_identify.h" /* registered game ids */
#include "openpete_launcher.h" /* the library's disc of another game */
#include "../ui/openpete_imgui_guard.h" /* ImGui table bind */
#include "../host/sha256.h"     /* content-hash build cache key */
#include "../host/host_spawn.h" /* silent compiler spawn + cc identity */
#include "openpete_atomic_file.h" /* the unpacked zip's stamp */
#include "mod_unpack.h"        /* zip mods (folder or zip, identical) */
#include <SDL3/SDL.h>            /* SDL_OpenURL, SDL_CreateDirectory: the mods folder */

#include <stdarg.h>
#include <stdatomic.h>
#include "openpete_present_thread.h" /* the display is borrowed for a reload and a first enable */
#include "openpete_thread_roles.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>

#include <dirent.h> /* MinGW provides it too */
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <process.h> /* _getpid */
#define mod_getpid() ((int)_getpid())
#define mod_mkdir(p) _mkdir(p)
/** @brief Load a mod's shared object with LoadLibraryA.
 *
 * @param path Path of the .dll.
 * @return The module handle, or NULL on failure; mod_dlerror describes it. */
static void* mod_dlopen(const char* path) {
    return (void*)LoadLibraryA(path);
}
/** @brief Look up an exported symbol in a loaded mod object with GetProcAddress.
 *
 * The function pointer converts to void* through a union.
 * @param h Handle from mod_dlopen.
 * @param name Exported symbol name.
 * @return The symbol address, or NULL when the object does not export it. */
static void* mod_dlsym(void* h, const char* name) {
    union { FARPROC fp; void* p; } u;
    u.fp = GetProcAddress((HMODULE)h, name);
    return u.p;
}
/** @brief Describe the last LoadLibrary/GetProcAddress failure.
 *
 * Formats GetLastError() into a static buffer, so the text is overwritten
 * by the next call and the function is not thread-safe.
 * @return The message, never NULL. */
static const char* mod_dlerror(void) {
    static char buf[64];
    snprintf(buf, sizeof buf, "LoadLibrary/GetProcAddress error %lu",
             (unsigned long)GetLastError());
    return buf;
}
#else
#include <dlfcn.h>
#include <unistd.h> /* getpid */
#define mod_getpid() ((int)getpid())
#define mod_mkdir(p) mkdir((p), 0755)
/** @brief Load a mod's shared object with dlopen, binding every symbol now and keeping them local.
 *
 * @param path Path of the .so.
 * @return The handle, or NULL on failure; mod_dlerror describes it. */
static void* mod_dlopen(const char* path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
/** @brief Look up an exported symbol in a loaded mod object with dlsym.
 *
 * @param h Handle from mod_dlopen.
 * @param name Exported symbol name.
 * @return The symbol address, or NULL when the object does not export it. */
static void* mod_dlsym(void* h, const char* name) { return dlsym(h, name); }
/** @brief Return dlerror()'s text for the last failed dlopen or dlsym on this thread.
 *
 * @return The libc-owned message, or NULL when no error is pending. */
static const char* mod_dlerror(void) { return dlerror(); }
#endif

#include <SDL3/SDL.h> /* SDL_GetBasePath - shipped sdk/ + toolchain */
#include "openpete_paths.h" /* mods/ lives with the writable user data */

#include "openpete_psx.h"   /* openpete_psx_get_ram - api->guest() */
#include "openpete_state.h" /* savestate slots - engine services */

#include "../../third_party/tomlc99/toml.h"

/* mod_chain.c internals shared within core/mods. */
int  openpete_mods_chain_add(uint32_t addr, openpete_mod_override_fn fn,
                             const char* owner_id);
int  openpete_mods_chain_add_ovl(uint32_t addr, uint32_t overlay,
                                 openpete_mod_override_fn fn,
                                 const char* owner_id);

/* The first api whose manifests are read on the overlay-scoped rules: the
 * api that adds override_ovl. A manifest pinned below it, or with no pin,
 * was written against the Spyro 1 SDK. */
#define MOD_API_SCOPED 13
/* The api a manifest with a [prepare] block asks for: an older engine would
 * run the entry without its files. */
#define MOD_API_PREPARE 14
/* The first api whose materials compose and whose [[material]] rows read
 * the exclusive key; mod_material_resolve.h's MOD_MAT_API_COMPOSE. */
#define MOD_API_COMPOSE 13
/* The first api whose [[material]] env_anim = false selects the static
 * terrain faces (OP_SEL_ENV_STATIC); below it false narrows nothing. */
#define MOD_API_ENV_STATIC 13
void openpete_mods_base(CPUState* cpu);

/* Mods the live table's first block holds; it grows by whole blocks. */
#define MODS_BLOCK        64
#define MOD_ID_MAX        64
_Static_assert(MOD_ID_MAX == OPENPETE_ARENA_OWNER_MAX,
               "arena ledger owner field must hold a full mod id");
#define MOD_BINDINGS_INIT 8

typedef struct {
    char name[24];    /* binding_down() key within the mod's namespace */
    char key[24];     /* host key name (host_key_down vocabulary) */
    char purpose[64]; /* human text for conflict messages / mod menu */
} mod_binding_t;

/* One [[config]] schema row from mod.toml - what the engine renders in
 * the Mods panel for this mod. Values themselves live in config.toml. */
/* Rows a [[config]] table declares, and the choices a string row offers.
 * Both are the mod author's content, so both grow; the constants are the
 * initial allocation. */
#define MOD_CFG_ROWS_INIT  32
#define MOD_CFG_ITEMS_INIT 8
/* One combo choice. A fixed-width element keeps the row's storage one
 * allocation rather than one per string. */
typedef struct { char s[24]; } mod_cfg_item_t;
typedef struct {
    char    key[96];   /* dotted config path */
    char    type;      /* 'b' bool, 'i' int, 'd' float, 's' string */
    char    label[64];
    char    group[32];
    char    help[128];
    double  min, max;  /* numeric range; min >= max = free input */
    mod_fvec items;    /* mod_cfg_item_t; the combo choices, in order */
    int64_t def_i;     /* default: bool/int */
    double  def_d;     /* default: float */
    char    def_s[64]; /* default: string */
    int     secret;    /* `secret = true`: the value never leaves the machine in a bug report */
} mod_cfg_row_t;
/* One [[material]] row from mod.toml - the zero-C material tier. Holds
 * exactly what `material_register` takes, in manifest spelling, so a mod
 * that only wants "reshade this channel with this frag" needs no C at
 * all. Rows register BEFORE openpete_mod_entry, so a mixed mod's C code
 * registers later and therefore wins (last match takes the pixels): the
 * manifest states the default, code refines it. */
#define MOD_MATERIAL_ROWS_INIT 16
#define MOD_MATERIAL_PARAMS_MAX 64   /* floats; capped again by the ABI's
                                      * OPENPETE_MATERIAL_UNIFORMS_MAX */
/** @brief Map a manifest channel spelling to its OP_CHAN_* value.
 *
 * "any" maps to -1, and the caller leaves an absent key at -1. An
 * unrecognised name returns -2 so the caller refuses the row instead of
 * widening it to every channel. The match is exact and case-sensitive.
 * @param s the channel spelling.
 * @return OP_CHAN_*, -1 for "any", or -2 for an unknown name. */
static int mod_channel_from_name(const char* s) {
    static const struct { const char* name; int chan; } k[] = {
        { "any",      -1 },              { "moby",     OP_CHAN_MOBY },
        { "terrain",  OP_CHAN_TERRAIN }, { "player",   OP_CHAN_PLAYER },
        { "flame",    OP_CHAN_FLAME },   { "particle", OP_CHAN_PARTICLE },
        { "sky",      OP_CHAN_SKY },     { "shadow",   OP_CHAN_SHADOW },
        { "tracer",   OP_CHAN_TRACER },  { "portal",   OP_CHAN_PORTAL },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (strcmp(s, k[i].name) == 0) return k[i].chan;
    return -2;
}

typedef struct {
    char  frag[128];   /* "shaders/<name>.frag" - relative to the mod dir */
    char  vert[128];   /* optional "shaders/<name>.vert" */
    int   channel;     /* OP_CHAN_*; -1 = any */
    int   ident, moby_class, texture, level;   /* -1 = any */
    unsigned flags;    /* OP_SEL_* narrowing bits */
    float params[MOD_MATERIAL_PARAMS_MAX];
    int   n_params;
    int   enabled;     /* [[material]] enabled = false starts it off */
} mod_material_row_t;
/* [[level]] blocks a mod declares. The process-global claimable-slot
 * count is a separate bound (LEVEL_SLOTS_MAX in mod_registry.c). */
#define MOD_LEVELS_INIT 4

/* openpete_mod::reload_deferred causes; the low 32 bits carry the parked
 * override's guest address with RELOAD_WAIT_FRAME. */
#define RELOAD_WAIT_FRAME (1ull << 32)
#define RELOAD_WAIT_LEVEL (1ull << 33)
/* One [[level]] block: a declarative custom level. */
typedef struct {
    char name[64]; char files[64]; char donor[24]; int replace;
    char music[64]; char title[40];
    /* Target totals; -1 = the block declared none, leaving that table on
     * its stock row. */
    int dragons; int gems; int eggs;
} mod_level_row_t;

#define MOD_PATH_MAX      1024
/* One src/<n>.c path. The list is heap-held and has no fixed count: the
 * sources reach the compiler through a response file, so the cmd.exe
 * line-length limit does not bound it. */
typedef struct { char path[MOD_PATH_MAX]; } mod_src_t;
#define MOD_SRCS_INIT     64
#define MOD_DEPS_INIT     8
/* One declared dependency id. */
typedef struct { char id[MOD_ID_MAX]; } mod_dep_t;

/* One override-order event of a mod (openpete_modset_event_t without the
 * id), stamped with its place in the session's sequence. */
typedef struct {
    int      seq;     /* 1-based, unique across every mod */
    int      kind;    /* openpete_modset_event_kind_t */
    uint32_t addr;    /* LINK: the chain's guest vaddr */
    uint32_t overlay; /* LINK: the link's overlay binding */
} mod_order_ev_t;

/* One name of a manifest's [prepare] block. */
typedef enum { MOD_PREP_ROW_FILE = 1, MOD_PREP_ROW_CONFIG, MOD_PREP_ROW_DISC } mod_prep_row_kind_t;
typedef struct { mod_prep_row_kind_t kind; char text[256]; } mod_prep_row_t;
#define MOD_PREP_ROWS_INIT 8

/* Whether a mod with a [prepare] block may enter. */
typedef enum {
    MOD_PREP_NONE = 0,   /* no result was looked for, or the mod is held */
    MOD_PREP_READY,      /* the directory is whole and belongs to the key */
    MOD_PREP_WITHOUT,    /* the step failed and the manifest allows entry without it */
} mod_prep_state_t;

/* The result a mod's entry reads. */
typedef struct {
    mod_prep_state_t state;
    char             key[65];                /* its key */
    char             asked[65];              /* the key it was looked for with, also without a result */
    char             dir[OPENPETE_PATH_MAX]; /* its directory, "" for none */
    char             why[OPENPETE_PREP_WHY_MAX]; /* why there is none, for MOD_PREP_WITHOUT; "" for the others */
    char             digest[65];             /* of the files in it, "" for none */
    int              overridden;             /* how many of them the mod's folder overrides */
    char             own[256];               /* the files that do, one a line, as many as fit */
} mod_prep_sel_t;

/* What a mod's task is for (struct openpete_mod's task). */
typedef enum {
    MOD_TASK_ENABLE = 0, /* a waiting enable, its own or a dependent's */
    MOD_TASK_STORE,      /* files for later, asked for while the mod is off */
    MOD_TASK_CHANGE,     /* new files for a mod that runs (mod_change_t) */
} mod_task_for_t;

/* A change of a running mod that waits for its files. The mod keeps its
 * object, settings and files until the change is complete. Sim thread; the
 * edits change under s_toggle_in_lock, since the Mods tab reads them. */
typedef struct {
    int    active;
    int    sync;      /* the sim thread waits for it (a scheduled edit) */
    int    moved;     /* something else than its settings asked for it too, and goes on without them */
    int    again;     /* make the files anew, whatever is stored */
    int    retry;     /* a person asked: a remembered failure is tried again */
    int    optional;  /* its manifest says `required = false` */
    int    restart;   /* the task that runs is of older settings: start over once it has ended */
    int    quiet;     /* only a file moved: without another result there is nothing to reload */
    int    tries;     /* how often inputs changed that nobody applied here */
    int    restless;  /* the last one was given up because they went on changing */
    Uint64 settle_by; /* when unsettled files are given up; 0 while all are settled */
    openpete_mod_edits_t edits; /* settings to write once their files are there */
    mod_prep_sel_t chosen; /* what it will run with, while the shaders of it are compiled */
    char   why[OPENPETE_PREP_WHY_MAX]; /* how the last one failed, "" for well */
} mod_change_t;

/* What a player asked for, whose end one notice tells (files_notice). */
typedef enum { MOD_ASK_NONE = 0, MOD_ASK_ENABLE, MOD_ASK_CHANGE, MOD_ASK_STORE } mod_ask_t;

/* Who asks for a change (change_begin). */
enum {
    CHANGE_SETTINGS = 0, /* its settings alone */
    CHANGE_MOVED = 1,    /* something else */
    CHANGE_QUIET = 2,    /* a file that need not matter to the running mod (quiet) */
    CHANGE_RETRY = 4,
    CHANGE_AGAIN = 8,
};

struct openpete_mod;
struct toggle_req;
static void mod_order_note(struct openpete_mod* mod, int kind, uint32_t addr,
                           uint32_t overlay);

struct openpete_mod {
    int   load_index;    /* position in the live table, set at the copy
                          * into it; the table is chunked, so the index
                          * cannot be recovered by pointer subtraction */
    char  id[MOD_ID_MAX];
    char  version[32];
    char  name[64];      /* manifest display name (fallback: id) */
    char  dir[MOD_PATH_MAX];
    char  data_dir[MOD_PATH_MAX + 8]; /* "<dir>/data", made on demand */
    char  assets_dir[MOD_PATH_MAX + 48]; /* "<dir>/assets/<game id>" when
                                          * that directory exists, else
                                          * "<dir>/assets"; set at load.
                                          * The [[level]] rows read it. */
    openpete_mod_asset_dirs_t assets; /* where an asset is looked for, own
                                       * files first (mod_files.h); of an
                                       * entered mod, its registered roots */
    char  files_digest[65]; /* what a savestate's tag takes of the made files
                             * (mod_scan_levels), "" without any */
    char  log_tag[MOD_ID_MAX + 8]; /* "mod:<id>" */
    mod_fvec deps;       /* mod_dep_t */
    mod_game_list_t games; /* [mod] requires_games and optional_games */
    int   disc_refused_logged; /* a disc call for an unlisted game was
                                * logged (once per mod) */
    int   raw_warned;  /* raw-tier warning issued (once per mod) */
    uint32_t api_pin;  /* [mod] api, the minimum api the mod's calls need;
                        * 0 when the key is absent. Below MOD_API_SCOPED
                        * it selects the unscoped overlay-window path. */
    int   unscoped_warned; /* unscoped overlay-window deprecation issued
                            * (once per mod, apart from raw_warned) */
    char  state_decl;  /* manifest state: 0 undeclared, 'n' none,
                        * 'r' rebuildable (host state re-derives from
                        * guest RAM) - gates savestate/rewind arming */
    char  ra_decl;     /* manifest runahead: 0 undeclared, 'p' pure,
                        * 'h' host-fx - gates speculative re-execution */
    int   level_files;  /* its assets hold level data (wad/), which the
                         * game reads into guest RAM */
    int   sim_mutative; /* [mod] sim_mutative: -1 undeclared (the engine
                        * derives it), 0 the mod never writes guest RAM,
                        * 1 it does. Drives the save modset tag. */
    mod_fvec bindings;   /* mod_binding_t; declared host keys */
    /* mouse_read markers, one set per hook kind (0 tick/entry, 1 present):
     * the totals this mod last consumed from that cadence. */
    struct {
        uint64_t press[OPENPETE_MOUSE_BUTTONS];
        int64_t  mx, my, wheel;
        int      valid;
    } mouse_mark[2];
    /* pad_read reports its two quiet outcomes once per mod, not per tick:
     * bit per slot for an absent slot, and one flag for a present-hook
     * call, which an always-on UI section would otherwise repeat every
     * present. */
    unsigned pad_absent_logged;
    int      pad_present_logged;
    int      pad_rumble_slot0_logged;
    mod_fvec cfg_rows;   /* mod_cfg_row_t; [[config]] schema */
    mod_fvec mat_rows;   /* mod_material_row_t; [[material]] */
    openpete_mod_filter_own_t filters; /* [[filter]] and [texture_filter] */
    int       prep_declared; /* the manifest has a [prepare] block */
    int       prep_optional; /* its `required = false` */
    int       prep_verify;
    long long prep_version;
    mod_fvec  prep_rows;     /* mod_prep_row_t */
    int       prep_rebuilt;  /* a run was made in this process */
    mod_prep_sel_t prep_sel; /* the selected result; its text stays in place
                          * until the object that read it has shut down */
    mod_prep_sel_t prep_next; /* the one a reload selected for the object it
                          * swaps in */
    openpete_prep_task_t* task; /* what gets its files now, or NULL; sim thread */
    mod_task_for_t task_for;
    mod_change_t change;
    openpete_mods_files_t files; /* what the menus copy, under s_toggle_in_lock (files_publish) */
    mod_ask_t ask;         /* what its row could cancel at the last boundary */
    int       ask_made;    /* that made or compiled something, or waited for another mod */
    int       ask_told;    /* a notice about its end is on the screen already */
    int       make_again;  /* the next task of an enable passes over a stored result */
    int       enter_later; /* the boot left it out for a reason that can pass: an enable is queued */
    _Atomic int applied;   /* settings written for it while it was off */
    int       applied_seen; /* how many of them its enables have taken in */
    char      staged[MOD_PATH_MAX]; /* an object compiled for a reload that has not run, "" for none */
    char      staged_key[65];       /* the build key of its sources */
    char      src_stamp[65];        /* names, sizes and times of src/ when its object was chosen or compiled, "" to look again */
    char      poll_tried[65];       /* the inputs the hot-reload poll asked for last */
    char      poll_toml[65];        /* mod.toml as that poll saw it last, "" before its first look */
    char      held[OPENPETE_PREP_WHY_MAX]; /* why the mod is loaded but may not
                          * enter: its files, or those of a mod it needs,
                          * are missing; "" for none */
    int   keys_only;     /* parsed beside the load, which parses the manifest
                          * again and gives the warnings about its rows */
    _Atomic int cfg_reload_pending; /* Apply wrote config.toml; reload at the
                               * next tick boundary re-reads it */
    /* A hot reload is requested and waits: RELOAD_WAIT_FRAME with the
     * parked override's guest address in the low 32 bits (the mod's code
     * is on the frame stack), or RELOAD_WAIT_LEVEL (a level-ready hook walk
     * is parked); 0 when none waits. Written on the sim thread as one word,
     * so the Mods panel reads a consistent cause and address. */
    _Atomic uint64_t reload_deferred;
    /* [[level]] blocks: declarative custom levels (registered with the
     * content registry at load; the engine owns slot/TOC/warp). */
    mod_fvec levels;     /* mod_level_row_t */
    int   build_again;   /* the last reload's new object was never run: the next
                          * reload builds the sources again, changed or not */
    char  build_key[65]; /* content-hash build key (hot-reload watch);
                          * empty for a prebuilt object loaded without
                          * the SDK */
    char  obj_src[MOD_PATH_MAX]; /* the file obj_path is a reload's copy of, "" when it is none */
    char  obj_path[MOD_PATH_MAX]; /* the object dl was opened from; a
                          * reload with an unchanged build key copies
                          * it instead of compiling */
    int   obj_picked;    /* mod_pick_object's answer is stored */
    int   obj_found;     /* that answer */
    int   obj_from_src;  /* the object was built from the src/ that was hashed */
    int   obj_kind;      /* mod_obj_kind_t of obj_path: the lookup path
                          * the object came from, which decides the game
                          * identity it must carry */
    int   game_any;      /* the object recorded openpete_mod_game "*":
                          * built for every game, so a raw address or a
                          * func_ name may mean another function here */
    char  cfg_key[65];   /* config.toml content hash (hot-reload watch;
                          * a config edit re-enters entry without a
                          * recompile - the cached object is reused) */
    char  shader_key[65];/* <mod>/shaders/ content hash (hot-reload watch;
                          * a shader-only edit reloads against the cached
                          * C object - the per-shader .spv stamps decide
                          * what actually recompiles) */
    int   has_src;       /* 0 = binary-only/assets-only: never compiled,
                          * skipped by the hot-reload watch */
    /* Live-toggle state. Atomic because an always section makes the
     * compose thread read it on every present while the tick boundary
     * writes it. */
    _Atomic int enabled;
    int   boot_on;       /* in the boot enabled set (vs a deferred-entry
                          * load-all row, which starts disabled) */
    _Atomic int inert;   /* the last reload took the registrations away and
                          * did not enter: nothing of the mod serves, and
                          * switching it on reloads it */
    int   entered;       /* openpete_mod_entry has run; load-all rows
                          * defer it to their first enable so a
                          * boot-disabled mod runs zero code */
    _Atomic unsigned toggles; /* live toggles applied this session; a
                          * mod's own threads read it in pad_rumble */
    unsigned last_toggle_tick; /* canonical tick of the last one */
    int   in_entry;      /* its entry is running: links it registers are
                          * implied by the entry's order event */
    mod_fvec order_ev;   /* mod_order_ev_t; its override-order events
                          * (mod_order_note), in session order */
    /* Set by a deferred entry on the guest thread, taken by the renderer's
     * next compose (openpete_mods_take_entered), which queues the mod's
     * pipelines. */
    _Atomic int late_entered;
    /* The off-thread prepare a live enable waits on (toggle_enter), or
     * NULL; sim thread only. */
    mod_prep_job_t* prep;
    /* Atomic for the same reason as enabled, plus hot reload: the swap
     * happens on the sim thread while the compose thread may be about to
     * call through the pointer. The old object stays resident, so a body
     * already running finishes against valid code. */
    _Atomic openpete_mod_ui_body_fn ui_body; /* UI section descriptor body
                                      * (openpete_mod_ui_section symbol,
                                      * resolved at dlopen, ABI-checked;
                                      * NULL = none) */
    int   ui_always;     /* OPENPETE_MOD_UI_ALWAYS: the body runs from the
                          * overlay's top-level always pass on every
                          * present instead of inside the mod's node */
    /* ui_status line block: accumulates within a tick, lazily reset on
     * the mod's first call in a NEW tick - a one-shot line printed at
     * entry or on a level event persists until repainted. */
    char     status[24][120];
    int      status_n;
    int      status_trunc;
    unsigned status_tick;
    openpete_mod_toggle_fn toggle_fn; /* live-toggle notification */
    openpete_mod_shutdown_fn shutdown_fn; /* exit pass and hot reload */
    /* Set when the exit pass has run this mod's shutdown hook (or found
     * none): from then on every api entry the mod calls is refused. Read
     * by the mod's own threads, hence atomic. */
    _Atomic int api_closed;
    _Atomic int api_refuse_logged; /* the first refusal has been logged */
    uint32_t bus_key;   /* openpete_mod_key_of(id); 0 when keyless (key 0,
                         * a collision with another discovered mod, or an
                         * id of MOD_ID_MAX bytes or more). Set at discovery,
                         * immutable after: a reload cannot change the id */
    int      id_long;   /* the manifest id did not fit id[] (it was cut) */
    _Atomic uint32_t retired; /* strips of this mod's registrations; a bus
                         * snapshot row records it (mod_bus.c) */
    uint64_t imgui_calls;  /* ImGui calls the last body made */
    int      imgui_engaged;/* the first non-zero count has been logged */
    void* dl;
};

/** @brief Count a mod's dependency rows.
 *
 * This and the accessors below reach each per-mod table, a mod_fvec owned
 * by the struct, by index, never by a held address (the getter that hands
 * a row out copies what the caller needs). */
static int   mod_dep_count(const struct openpete_mod* m) {
    return (int)mod_fvec_count(&m->deps);
}
/// @brief Return the mod's dependency row at index i, or NULL when i is out of range.
static mod_dep_t* mod_dep_at(const struct openpete_mod* m, int i) {
    return (mod_dep_t*)mod_fvec_at(&m->deps, (size_t)i);
}
/// @brief Count a mod's [[binding]] rows.
static int   mod_binding_count(const struct openpete_mod* m) {
    return (int)mod_fvec_count(&m->bindings);
}
/// @brief Return the mod's binding row at index i, or NULL when i is out of range.
static mod_binding_t* mod_binding_at(const struct openpete_mod* m, int i) {
    return (mod_binding_t*)mod_fvec_at(&m->bindings, (size_t)i);
}
/// @brief Count a mod's config rows.
static int   mod_cfg_count(const struct openpete_mod* m) {
    return (int)mod_fvec_count(&m->cfg_rows);
}
/// @brief Return the mod's config row at index i, or NULL when i is out of range.
static mod_cfg_row_t* mod_cfg_at(const struct openpete_mod* m, int i) {
    return (mod_cfg_row_t*)mod_fvec_at(&m->cfg_rows, (size_t)i);
}
/** @brief Count a mod's declarative [[material]] rows. */
static int   mod_mat_count(const struct openpete_mod* m) {
    return (int)mod_fvec_count(&m->mat_rows);
}
/** @brief Return row i of a mod's material table, or NULL at or past the count. */
static mod_material_row_t* mod_mat_at(const struct openpete_mod* m, int i) {
    return (mod_material_row_t*)mod_fvec_at(&m->mat_rows, (size_t)i);
}
/** @brief Count a mod's [[level]] rows. */
static int   mod_level_count(const struct openpete_mod* m) {
    return (int)mod_fvec_count(&m->levels);
}
/** @brief Return row i of a mod's level table, or NULL at or past the count. */
static mod_level_row_t* mod_level_at(const struct openpete_mod* m, int i) {
    return (mod_level_row_t*)mod_fvec_at(&m->levels, (size_t)i);
}
/// @brief Count the enumeration items of a config row.
static int   mod_cfg_item_count(const mod_cfg_row_t* r) {
    return (int)mod_fvec_count(&r->items);
}
/// @brief Return item i of a config row, or the empty string when i is out of range.
static const char* mod_cfg_item_at(const mod_cfg_row_t* r, int i) {
    const mod_cfg_item_t* it =
        (const mod_cfg_item_t*)mod_fvec_at(&r->items, (size_t)i);
    return it ? it->s : "";
}

/** @brief Release every heap row a mod owns: config rows and their items, deps, bindings, material rows, filters and level rows.
 *
 * There is no unload path, so this runs only on a slot that is being
 * dropped or reused: the key-defaults scratch slot, a pending slot after a
 * failed parse or a failed dependency, a live row whose load_mod failed,
 * and the sweep over the pending rows after the transfer. A disowned
 * slot's empty vec headers make it a no-op. */
static void mod_rows_free(struct openpete_mod* m) {
    for (int i = 0; i < mod_cfg_count(m); i++)
        mod_fvec_free(&mod_cfg_at(m, i)->items);
    mod_fvec_free(&m->cfg_rows);
    mod_fvec_free(&m->deps);
    mod_fvec_free(&m->bindings);
    mod_fvec_free(&m->mat_rows);
    openpete_mods_filters_free(&m->filters);
    mod_fvec_free(&m->levels);
    mod_fvec_free(&m->prep_rows);
    mod_fvec_free(&m->order_ev);
}

/** @brief Give up a mod's row ownership without freeing, after the rows moved to another struct.
 *
 * Zeroes the vec headers so a later mod_rows_free over this slot is a
 * no-op rather than a double free. */
static void mod_rows_disown(struct openpete_mod* m) {
    memset(&m->deps, 0, sizeof m->deps);
    memset(&m->bindings, 0, sizeof m->bindings);
    memset(&m->cfg_rows, 0, sizeof m->cfg_rows);
    memset(&m->mat_rows, 0, sizeof m->mat_rows);
    memset(&m->filters, 0, sizeof m->filters);
    memset(&m->levels, 0, sizeof m->levels);
    memset(&m->prep_rows, 0, sizeof m->prep_rows);
    memset(&m->order_ev, 0, sizeof m->order_ev);
}

/** @brief Drop every row of a mod, keeping the table storage, for a re-parse in place.
 *
 * Config rows' item lists are freed; the tables themselves are cleared.
 * mod_hot_reload calls this before parse_manifest so the re-parse does
 * not append duplicates. */
static void mod_rows_clear(struct openpete_mod* m) {
    for (int i = 0; i < mod_cfg_count(m); i++)
        mod_fvec_free(&mod_cfg_at(m, i)->items);
    mod_fvec_clear(&m->cfg_rows);
    mod_fvec_clear(&m->deps);
    mod_fvec_clear(&m->bindings);
    mod_fvec_clear(&m->mat_rows);
    openpete_mods_filters_free(&m->filters);
    mod_fvec_clear(&m->levels);
    mod_fvec_clear(&m->prep_rows);
}

/* Chunked: a mod holds its own openpete_mod_t* for the session and the
 * registries keep mod->id pointers, so an element address must outlive
 * every later load. */
static mod_cvec s_mods;   /* struct openpete_mod */

/// @brief Return the loaded mod at index i in load order, or NULL when i is out of range.
static struct openpete_mod* mod_at(int i) {
    return (struct openpete_mod*)mod_cvec_at(&s_mods, (size_t)i);
}
/// @brief Count the mods in the live table.
static int mod_count(void) { return (int)mod_cvec_count(&s_mods); }

/* Rows of the loader's working lists. Each list is a mod_fvec sized by
 * the mods directory, so nothing about the boot path is bounded by a
 * constant. */
typedef struct { char id[MOD_ID_MAX]; } mod_id_row_t;
typedef struct { char k[65]; } mod_key_row_t;

/// @brief Return the id text of row i of an id list, which must be in range.
///
/// The list holds mod_id_row_t rows. An out-of-range i dereferences NULL, so
/// every caller bounds i by the list count first.
static char* id_row(const mod_fvec* v, int i) {
    return ((mod_id_row_t*)mod_fvec_at(v, (size_t)i))->id;
}
/// @brief Return row i of an int list, or 0 when i is out of range.
static int int_row(const mod_fvec* v, int i) {
    const int* p = (const int*)mod_fvec_at(v, (size_t)i);
    return p ? *p : 0;
}
/// @brief Store x in row i of an int list; an out-of-range i is ignored.
static void int_row_set(mod_fvec* v, int i, int x) {
    int* p = (int*)mod_fvec_at(v, (size_t)i);
    if (p) *p = x;
}
/** @brief Return row i of the pending-mod table, or NULL at or past the count.
 *
 * The load-order callers index only below their own row count and
 * dereference the result without a check. */
static struct openpete_mod* pend_at(const mod_fvec* v, int i) {
    return (struct openpete_mod*)mod_fvec_at(v, (size_t)i);
}
static unsigned            s_toggle_epoch; /* defined with the queue below */

/* Where the enabled set came from, so "fix your load order" messages
 * name the list the user actually controls: the mods dir's enabled.txt,
 * or the --mods override that replaced it. Set by mods_discover. */
static const char* s_order_src = "enabled.txt";

/* First api whose struct layout every later api preserves. */
#define MOD_ABI_LAYOUT_FLOOR 11u

/** @brief Read a loaded object's ABI descriptor and refuse one the engine cannot host.
 *
 * Refused: no descriptor (an object from before the layout freeze), an api
 * older than MOD_ABI_LAYOUT_FLOOR (entries before it moved, so its calls
 * would land on the wrong slots), a newer api than the engine's, and a
 * larger api struct (calls would index past the engine's table). Older
 * descriptored objects load, since the struct is append-only from the
 * floor. It runs on the engine-compiled path, which the SDK stub always
 * satisfies, and on the prebuilt-object path, which compile-on-load cannot
 * rebuild and which is the path it exists for. Each refusal logs an error.
 * @param dl The dlopen handle.
 * @param id Mod id for the log lines.
 * @param path Object path for the log lines.
 * @return 0 when loadable, -1 when refused. */
static int mod_check_abi(void* dl, const char* id, const char* path) {
    const openpete_mod_abi_t* d =
        (const openpete_mod_abi_t*)mod_dlsym(dl, "openpete_mod_abi");
    if (!d || d->magic != OPENPETE_MOD_ABI_MAGIC) {
        OPL_ERROR_F("mods", "%s: %s carries no ABI descriptor - it was "
                    "built without the SDK's openpete_mod_abi.c (add "
                    "<sdk>/openpete_mod_abi.c to the compile line, or let "
                    "the engine compile the mod from src/) - disabled",
                    id, path);
        return -1;
    }
    if (d->api_version < MOD_ABI_LAYOUT_FLOOR) {
        OPL_ERROR_F("mods", "%s: %s was built for api %u, but the api "
                    "struct layout changed at api %u (entries before it "
                    "moved); rebuild the mod against this SDK - disabled",
                    id, path, d->api_version, MOD_ABI_LAYOUT_FLOOR);
        return -1;
    }
    if (d->api_version > OPENPETE_MOD_API_VERSION ||
        d->api_size > (uint32_t)sizeof(openpete_mod_api_t)) {
        OPL_ERROR_F("mods", "%s: %s was built for api %u (struct %u bytes) "
                    "but this engine provides api %u (%u bytes) - a newer "
                    "object cannot load into an older engine; update "
                    "openpete or rebuild the mod against this SDK - "
                    "disabled", id, path, d->api_version, d->api_size,
                    OPENPETE_MOD_API_VERSION,
                    (unsigned)sizeof(openpete_mod_api_t));
        return -1;
    }
    return 0;
}

/** @brief Remove every registration a mod owns and reset its host-side input state.
 *
 * Releases its mouse capture request, clears its mouse markers and pad log
 * latches, stops the rumble slots it drove, removes its chain links,
 * present hooks, registry rows, postfx passes, materials and shaders (postfx
 * before shaders, which retires the pipelines), takes its texture filters out
 * of the choices, and clears its UI body and
 * toggle hook, removes its bus handlers and service exports, increments
 * its retirement count and publishes the membership snapshot (buses and
 * services), and records a STRIP
 * override-order event. Runs before a
 * reload re-enters the mod, and after a failed entry: an entry that
 * registered and then returned nonzero must not leave its registrations
 * live under an id the loader has declared disabled. */
static void mod_strip_registrations(struct openpete_mod* mod) {
    mod_order_note(mod, OPENPETE_MODSET_EV_STRIP, 0, 0);
    openpete_host_mouse_request_capture(
        OPENPETE_MOUSE_CAP_MOD0 + mod->load_index, 0);
    memset(mod->mouse_mark, 0, sizeof mod->mouse_mark);
    mod->pad_absent_logged  = 0;
    mod->pad_present_logged = 0;
    openpete_rumble_mod_release(mod);
    mod->pad_rumble_slot0_logged = 0;
    openpete_mods_chain_remove_owner(mod->id);
    openpete_mods_draw_remove_owner(mod->id);
    openpete_mods_registry_remove_owner(mod->id);
    openpete_mods_postfx_remove_owner(mod->id);  /* before shaders: retires pipelines */
    openpete_mods_material_remove_owner(mod->id);
    openpete_mods_shader_remove_owner(mod->id);
    openpete_mods_filters_strip(&mod->filters);
    mod->ui_body   = NULL;
    mod->ui_always = 0;
    mod->toggle_fn = NULL;
    mod->shutdown_fn = NULL;
    openpete_modsave_remove_owner(mod->id);
    openpete_mods_bus_remove_owner(mod);
    openpete_mods_svc_remove_owner(mod);
    openpete_mods_hc_remove_owner(mod);
    atomic_fetch_add(&mod->retired, 1u);
    openpete_mods_bus_publish();
}

/* Reads the bus table and the walker make of a mod (mod_bus.h). */
int mod_owner_enabled(const openpete_mod_t* m) { return atomic_load(&m->enabled) != 0; }
uint32_t mod_owner_retired(const openpete_mod_t* m) { return atomic_load(&m->retired); }
uint32_t mod_owner_key(const openpete_mod_t* m) { return m->bus_key; }
int mod_owner_sim_neutral(const openpete_mod_t* m) { return m->sim_mutative == 0; }
const char* mod_owner_tag(const openpete_mod_t* m) { return m->log_tag; }
const char* mod_owner_id(const openpete_mod_t* m) { return m->id; }
int mod_owner_posture(const openpete_mod_t* m) { return m->ra_decl; }

/** @brief Resolve a mod object's UI section descriptor into its ui_body and ui_always fields.
 *
 * See openpete_mod_ui.h. Clears both fields first; an object without the
 * descriptor leaves them clear. The magic and abi check runs at load so a
 * prebuilt object, which compile-on-load cannot rebuild, fails loudly
 * instead of calling through a stale vtable shape: on a mismatch or a NULL
 * body the section is refused with an error line and the mod itself keeps
 * running. */
static void mod_resolve_ui_section(struct openpete_mod* mod, void* dl) {
    mod->ui_body = NULL;
    mod->ui_always = 0;
    const openpete_mod_ui_section_t* d = (const openpete_mod_ui_section_t*)
        mod_dlsym(dl, "openpete_mod_ui_section");
    if (!d) return;
    if (d->magic != 0x4F505549u || d->abi != OPENPETE_MOD_UI_ABI ||
        !d->body) {
        OPL_ERROR_F("mods", "%s: UI section ABI mismatch (mod built for "
                    "abi %u, engine has %u) - section refused; the mod "
                    "itself still runs. Rebuild the mod against the "
                    "current SDK.", mod->id,
                    d->magic == 0x4F505549u ? d->abi : 0u,
                    (unsigned)OPENPETE_MOD_UI_ABI);
        return;
    }
    mod->ui_body = d->body;
    mod->ui_always = (d->flags & OPENPETE_MOD_UI_ALWAYS) ? 1 : 0;
}

/** @brief Bind a mod object's ImGui table (openpete_imgui.h) before any of its code runs.
 *
 * No descriptor: the mod did not opt in and nothing is bound. A descriptor
 * that openpete_imgui_bind rejects disables the mod the way a failed abi
 * check does; a section-only refusal would leave a live mod holding a null
 * table, and its first ImGui_* call from any hook would dereference it.
 * Each hot-reload object binds its own copy, since the pointer lives in
 * the object.
 * @return 0 when bound or not opted in, -1 when the descriptor is refused. */
static int mod_resolve_imgui(struct openpete_mod* mod, void* dl,
                                   const char* path) {
    const void* d = mod_dlsym(dl, "openpete_imgui_desc");
    if (!d) return 0;
    return openpete_imgui_bind(d, mod->id, path) ? 0 : -1;
}

/* The registered game descriptor; s_desc_none (every member NULL) stands
 * in until one is registered. s_mods_init_ran closes registration once the
 * loader has compiled or loaded anything. */
static const game_mod_desc_t  s_desc_none;
static const game_mod_desc_t* s_desc = NULL;
static int                    s_mods_init_ran = 0;

int openpete_mods_set_game_desc(const game_mod_desc_t* desc) {
    if (!desc) {
        OPL_ERROR_F("mods", "game descriptor for %s: NULL - refused",
                    game_get_id());
        return -1;
    }
    if (s_desc) {
        OPL_ERROR_F("mods", "game descriptor for %s: already registered - "
                    "second registration refused", game_get_id());
        return -1;
    }
    if (s_mods_init_ran) {
        OPL_ERROR_F("mods", "game descriptor for %s: registered after mod "
                    "init - refused", game_get_id());
        return -1;
    }
    s_desc = desc;
    return 0;
}

const game_mod_desc_t* openpete_mods_game_desc(void) {
    return s_desc ? s_desc : &s_desc_none;
}

/* The game id --compile-mods is compiling for; empty outside that mode. */
static char s_build_game[32];

/** @brief Return the game mods are discovered and compiled for.
 *
 * The staged game --compile-mods is working through, else the running
 * game. Object, stamp and compile-log paths, the SDK resolution and build
 * key, and the [mod] game filter all read it; loading an object checks it
 * against the running game (mod_check_game).
 * @return The game id. */
static const char* mods_build_game(void) {
    return s_build_game[0] ? s_build_game : game_get_id();
}

/* Bound on addr minus the symbol openpete_mods_symbol_for_addr names. */
#define SYM_ADDR_SPAN_MAX 0x10000u

const char* openpete_mods_symbol_for_addr(uint32_t addr, uint32_t* off_out) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    const openpete_sdk_symbol_t* best = NULL;
    if (!addr || !gd->symbols) return NULL;
    for (size_t i = 0; i < gd->symbol_count; i++) {
        const openpete_sdk_symbol_t* c = &gd->symbols[i];
        if (c->addr > addr) continue;
        if (!best || c->addr > best->addr ||
            (c->addr == best->addr && !c->legacy && best->legacy))
            best = c;
    }
    if (!best || addr - best->addr >= SYM_ADDR_SPAN_MAX) return NULL;
    if (off_out) *off_out = addr - best->addr;
    return best->name;
}

/* ---- mod-facing API impl ------------------------------------------- */

/** @brief Find the SDK symbol rows of an exact name with a binary search.
 *
 * The generator sorts the table by strcmp on name, then overlay id, and
 * keeps one row per (name, overlay), so a name whose rows lie in several
 * overlays occupies adjacent rows; the search finds the first.
 * @param name Symbol name; NULL returns NULL.
 * @param count Receives the number of rows; may be NULL.
 * @return The first row, or NULL (count 0) when absent or no table is
 *         registered. */
static const openpete_sdk_symbol_t* sym_find_range(const char* name,
                                                   size_t* count) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    if (count) *count = 0;
    if (!name || !gd->symbols) return NULL;
    size_t lo = 0, hi = gd->symbol_count;
    while (lo < hi) { /* lower bound: first row not below name */
        size_t mid = lo + (hi - lo) / 2;
        if (strcmp(gd->symbols[mid].name, name) < 0) lo = mid + 1;
        else hi = mid;
    }
    size_t n = 0;
    while (lo + n < gd->symbol_count && strcmp(gd->symbols[lo + n].name, name) == 0)
        n++;
    if (!n) return NULL;
    if (count) *count = n;
    return &gd->symbols[lo];
}

/** @brief Find an SDK symbol by exact name: the first of its rows (sym_find_range).
 *
 * @param name Symbol name; NULL returns NULL.
 * @return The table row, or NULL when absent or no table is registered. */
static const openpete_sdk_symbol_t* sym_find(const char* name) {
    return sym_find_range(name, NULL);
}

/* ---- overlay-scoped overrides ----------------------------------------
 * Every overlay of a game loads at one vaddr window, so an address inside
 * it names one function per overlay that has an entry there. A link binds
 * (address, overlay): override_ovl names the overlay, a name resolves to
 * its row's overlay, and only a mod pinned below MOD_API_SCOPED on a game
 * that allows it (game_mod_desc_t.legacy_window_links) binds an unscoped
 * link that fires in every overlay. */

/** @brief Return 1 when addr lies in the registered game's overlay window. */
static int in_overlay_window(uint32_t addr) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    return addr >= gd->window_lo && addr < gd->window_hi;
}

/** @brief Find an overlay of the registered game by its overlay table id.
 *
 * @param id The overlay id.
 * @return The overlay, or NULL when the game has none with that id. */
static const game_mod_overlay_t* overlay_by_id(uint32_t id) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    for (size_t i = 0; i < gd->overlay_count; i++)
        if (gd->overlays[i].id == id) return &gd->overlays[i];
    return NULL;
}

/** @brief Report whether addr is a function entry of an overlay, by binary search of its sorted entry array.
 *
 * @param o The overlay.
 * @param addr The guest vaddr.
 * @return 1 when addr is an entry, else 0. */
static int overlay_has_entry(const game_mod_overlay_t* o, uint32_t addr) {
    size_t lo = 0, hi = o->entry_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (o->entries[mid] == addr) return 1;
        if (o->entries[mid] < addr) lo = mid + 1; else hi = mid;
    }
    return 0;
}

/** @brief Rank a symbol row for listing: the stable name, then func_<overlay>_<addr>, then legacy raw aliases. */
static int sym_rank(const openpete_sdk_symbol_t* r) {
    if (r->legacy) return 2;
    return strncmp(r->name, "func_", 5) == 0 ? 1 : 0;
}

/** @brief Append to buf every SDK name of (addr, overlay), stable name first.
 *
 * @param buf The text being built.
 * @param cap Size of buf.
 * @param used Bytes already in buf.
 * @param addr The guest vaddr.
 * @param overlay The overlay id.
 * @return The new length, at most cap - 1. */
static size_t append_names_at(char* buf, size_t cap, size_t used,
                              uint32_t addr, uint32_t overlay) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    int first = 1;
    for (int rank = 0; rank < 3; rank++)
        for (size_t i = 0; gd->symbols && i < gd->symbol_count; i++) {
            const openpete_sdk_symbol_t* r = &gd->symbols[i];
            if (r->addr != addr || r->overlay != overlay || sym_rank(r) != rank)
                continue;
            int w = snprintf(buf + used, cap - used, "%s%s",
                             first ? " (" : ", ", r->name);
            if (w < 0 || (size_t)w >= cap - used) return cap - 1;
            used += (size_t)w;
            first = 0;
        }
    if (!first) {
        int w = snprintf(buf + used, cap - used, ")");
        if (w < 0 || (size_t)w >= cap - used) return cap - 1;
        used += (size_t)w;
    }
    return used;
}

/** @brief List every overlay where addr is a function entry or holds an SDK row, with that overlay's names for it.
 *
 * Form: "level_15 (Flight1_level_15, func_level_15_8007AE08); level_25
 * (...)", in overlay table order, truncated to the buffer.
 * @param buf Receives the text.
 * @param cap Size of buf.
 * @param addr The guest vaddr. */
static void list_overlays_at(char* buf, size_t cap, uint32_t addr) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    size_t used = 0;
    buf[0] = 0;
    for (size_t k = 0; k < gd->overlay_count && used < cap - 1; k++) {
        const game_mod_overlay_t* o = &gd->overlays[k];
        int has = overlay_has_entry(o, addr);
        for (size_t i = 0; !has && gd->symbols && i < gd->symbol_count; i++)
            has = gd->symbols[i].addr == addr && gd->symbols[i].overlay == o->id;
        if (!has) continue;
        int w = snprintf(buf + used, cap - used, "%s%s", used ? "; " : "",
                         o->name);
        if (w < 0 || (size_t)w >= cap - used) { used = cap - 1; break; }
        used = append_names_at(buf, cap, used + (size_t)w, addr, o->id);
    }
    if (!buf[0]) snprintf(buf, cap, "no overlay");
}

/** @brief Refuse an overlay-window binding that names no single overlay, logging every overlay it occurs in.
 *
 * Names the mod (log tag), the call and target, the game and the reason:
 * the pin at or above MOD_API_SCOPED, or a game that binds such targets
 * scoped only. Points to override_ovl and OP_OVLID_<name>.
 * @param self The calling mod.
 * @param call "override_addr" or "override_name".
 * @param target The address or name as the mod passed it.
 * @param addr The guest vaddr the target resolves to.
 * @return -1, the api's refusal value. */
static int refuse_unscoped(const openpete_mod_t* self, const char* call,
                           const char* target, uint32_t addr) {
    char where[2048];
    list_overlays_at(where, sizeof where, addr);
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    char why[96];
    if (!gd->legacy_window_links)
        snprintf(why, sizeof why, "%s binds overlay-window overrides to one "
                 "overlay at every api pin", game_get_id());
    else
        snprintf(why, sizeof why, "the mod pins api %u (overlay-scoped from "
                 "api %d)", self->api_pin, MOD_API_SCOPED);
    OPL_ERROR_F(self->log_tag,
                "%s(%s) refused on %s: 0x%08X lies in the overlay window, "
                "where it occurs in %s; %s. Bind one overlay with "
                "override_ovl(self, OP_OVLID_<name>, OP_FNADDR_<name>, fn) or "
                "override_name on a name of one overlay",
                call, target, game_get_id(), addr, where, why);
    return -1;
}

/** @brief Report whether a mod may bind an unscoped overlay-window link: a pin below MOD_API_SCOPED (or none) on a game with legacy_window_links. */
static int unscoped_allowed(const openpete_mod_t* self) {
    return self->api_pin < MOD_API_SCOPED &&
           openpete_mods_game_desc()->legacy_window_links;
}

/** @brief Log the unscoped overlay-window deprecation once per mod.
 *
 * Its own flag (unscoped_warned), apart from the raw-tier warning's, so a
 * mod whose first raw call targets the EXE still gets it.
 * @param self The calling mod.
 * @param addr The guest vaddr bound unscoped. */
static void warn_unscoped(openpete_mod_t* self, uint32_t addr) {
    if (self->unscoped_warned) return;
    self->unscoped_warned = 1;
    OPL_WARN_F(self->log_tag,
               "override at 0x%08X in the overlay window binds every overlay "
               "with a function there (api pin %u, below %d): deprecated; "
               "bind one overlay with override_ovl", addr, self->api_pin,
               MOD_API_SCOPED);
}

/** @brief Report whether the calling thread runs a present hook, a UI section or a host hook: a site whose timing follows presents or pacing, not ticks.
 *
 * One thread-local read of the open dispatch site.
 * @return 1 for those three sites, else 0. */
static int site_untimed(void) {
    const openpete_mods_ctx c = openpete_mods_site_now().ctx;
    return c == OPENPETE_MODS_CTX_PRESENT || c == OPENPETE_MODS_CTX_UI ||
           c == OPENPETE_MODS_CTX_HOST;
}

/** @brief Refuse a sim-affecting mod API call made from a present hook, a UI section or a host hook.
 *
 * Those sites may only draw or drive host controls. Presents and host-loop
 * iterations vary in count and timing between runs, so guest access, game
 * calls, overrides, hook registration, rumble or guest allocation from one
 * would desync replay. Each such API entry calls this first and returns
 * its failure value on 1.
 * @param what API name for the error line.
 * @return 1 (after logging an error) inside those sites, 0 otherwise. */
static int purity_violation(const char* what) {
    if (!site_untimed()) return 0;
    OPL_ERROR_F("mods", "%s refused inside a present hook, UI section or host hook "
                "(render-pure context) - move sim-affecting work to a tick hook", what);
    return 1;
}

/* ---- the api gate: refusal after the exit pass ---------------------------
 * The exit pass (openpete_mods_shutdown) closes each mod when its shutdown
 * hook returns and then closes the whole api. Every entry but the six
 * named below brackets its work in mod_api_enter/mod_api_leave, which
 * counts the call in s_api_inflight; the close stores the flag and then waits
 * for the count to drain, so with sequentially consistent atomics a call
 * either sees the flag and is refused or is counted before the wait reads
 * the count, and no call is inside the engine when teardown starts. base()
 * and call() run guest code, which may park the fiber mid-call, and so do
 * bus_call() and bus_call_to() through a handler's api->call, so those
 * four test the flags without being counted; nothing runs guest code once the
 * loop has ended. guest() and guest_addr() translate addresses into
 * memory that outlives teardown and are uncounted for their per-access
 * cost. */
static _Atomic int s_api_closed;    /* every mod closed: entries refuse */
static _Atomic int s_api_inflight;  /* counted entries between enter and leave */
static _Atomic int s_api_anon_refuse_logged; /* first refusal of a self-less entry */

/** @brief Log the first api refusal of a mod after its shutdown hook returned.
 *
 * @param self The calling mod, or NULL for an entry that takes none.
 * @param what The entry name. */
static void mod_api_refused(openpete_mod_t* self, const char* what) {
    _Atomic int* logged = self ? &self->api_refuse_logged
                               : &s_api_anon_refuse_logged;
    if (atomic_exchange(logged, 1)) return;
    OPL_WARN_F(self ? self->log_tag : "mods",
               "%s refused: the exit pass has closed %s; later refusals "
               "are not logged", what, self ? "this mod" : "the mod api");
}

/** @brief Report whether an api entry is closed for a mod.
 *
 * @param self The calling mod, or NULL.
 * @return 1 once the mod or the whole api is closed, else 0. */
static int mod_api_is_closed(openpete_mod_t* self) {
    return atomic_load(&s_api_closed) ||
           (self && atomic_load(&self->api_closed));
}

/** @brief Enter a counted api entry, or refuse it once the mod is closed.
 *
 * A 1 return obliges the caller to call mod_api_leave on every path out.
 * @param self The calling mod, or NULL for an entry that takes none.
 * @param what The entry name for the refusal line.
 * @return 1 to proceed, 0 refused (logged once per mod). */
static int mod_api_enter(openpete_mod_t* self, const char* what) {
    atomic_fetch_add(&s_api_inflight, 1);
    if (!mod_api_is_closed(self)) return 1;
    atomic_fetch_sub(&s_api_inflight, 1);
    mod_api_refused(self, what);
    return 0;
}

/** @brief Leave a counted api entry that mod_api_enter admitted. */
static void mod_api_leave(void) {
    atomic_fetch_sub(&s_api_inflight, 1);
}

int openpete_mods_api_closed(void) {
    return atomic_load(&s_api_closed);
}

/* The walker's api-closed re-check (mod_bus.h). */
int mod_owner_closed(const openpete_mod_t* m) {
    return mod_api_is_closed((openpete_mod_t*)m);
}

/* ---- native-renderer visual-bypass advisory ------------------------------
 * The default --renderer vk draws the 3D world from gamestate and does NOT
 * rasterize the PSX ordering table, so overriding one of the original PSX
 * render / GPU-submission functions to change the picture has NO visible effect
 * under vk (it shows only under --renderer psycross). Warn so the author isn't
 * left wondering. True only when native is the sole display (pure vk, windowed);
 * under psycross / ab / diff / headless the PSX path still rasterizes.
 *
 * Scope: the *visual* no-op only. Freezing these can also drop the render->
 * gameplay channel writes (m_WasDrawn etc.) and desync - a separate, sharper
 * concern this advisory deliberately does not cover. */
static int s_native_hides_psx = 0;   /* set in openpete_mods_init from opts */

/* --scan-guard: 0 turns the guest-byte guard's compares off; set in
 * openpete_mods_init from opts. */
static int s_guest_guard_compares = 1;

int openpete_mods_guest_guard_compares(void) { return s_guest_guard_compares; }

/** @brief Install the game's guest-byte guard and latch whether it compares.
 *
 * --scan-guard 0 keeps the guard's brackets and turns its compares off.
 * @param opts Parsed options, or NULL for the defaults. */
static void mods_guard_install(const openpete_options_t* opts) {
    s_guest_guard_compares = !(opts && opts->scan_guard == 0);
    openpete_mods_set_guest_guard(openpete_mods_game_desc()->guest_guard);
}

/** @brief Name the native-bypassed PSX render function at a guest address.
 *
 * Resolves each name of the game descriptor's psx_render_fns list (the
 * original PSX render and GPU-submission functions whose rasterized
 * output the native renderer replaces) against the SDK symbol table and
 * compares addresses, so override_addr and override_name are both
 * covered. warn_render_bypassed uses it to warn a mod whose override
 * targets a function the native renderer does not rasterize.
 * @param addr Guest address; 0 returns NULL.
 * @return The function name, or NULL when addr is none of them, or the
 *         game registers no list or no symbol table. */
static const char* psx_render_fn_name(uint32_t addr) {
    const game_mod_desc_t* gd = openpete_mods_game_desc();
    if (!addr || !gd->symbols || !gd->psx_render_fns) return NULL;
    for (const char* const* n = gd->psx_render_fns; *n; n++) {
        const openpete_sdk_symbol_t* s = sym_find(*n);
        if (s && s->addr == addr) return *n;
    }
    return NULL;
}

/** @brief Warn that an override targets a PSX render function the native renderer never rasterizes.
 *
 * Fires on every registration at such an address, and only when
 * s_native_hides_psx is set (pure vk windowed). The warning names the
 * function and the alternatives; the registration itself is not refused.
 * @param self The registering mod; its log tag labels the line.
 * @param addr Guest address of the override target. */
static void warn_render_bypassed(openpete_mod_t* self, uint32_t addr) {
    if (!s_native_hides_psx) return;
    const char* rn = psx_render_fn_name(addr);
    if (!rn) return;
    OPL_WARN_F(self->log_tag,
               "override targets PSX render function %s (0x%08X): the native "
               "renderer (--renderer vk) draws the world from gamestate and does "
               "not rasterize the PSX ordering table, so visual changes here "
               "won't appear under vk. Draw via the mod draw API for native "
               "visuals, or run --renderer psycross to see this path.", rn, addr);
}

/** @brief Warn that an object built for every game binds an override by a raw address or a func_ name.
 *
 * A "*" object (mod->game_any) runs on every game, and such a target
 * resolves through the running game's address space or symbol table: on
 * another game it names a different function. Fires on every call.
 * @param self The registering mod.
 * @param call The api entry, for the log line.
 * @param target The address or name as the mod passed it. */
static void warn_any_game_target(const openpete_mod_t* self,
                                 const char* call, const char* target) {
    if (!self->game_any) return;
    OPL_WARN_F(self->log_tag,
               "%s(%s) from a mod built for every game (openpete_mod_game "
               "\"*\"): on %s it binds what this game has there, a "
               "different function on another game", call, target,
               game_get_id());
}

/** @brief Register a mod's override at a raw guest address on the chain.
 *
 * Refused inside a present hook. An address outside the overlay window
 * binds an EXE link. One inside it names a function per overlay, so it is
 * refused (refuse_unscoped) unless unscoped_allowed, where it binds an
 * unscoped link with a once-per-mod deprecation warning. A first success
 * also warns once per mod that raw addresses are unstable across engine
 * and decomp updates, and warns when the address is a PSX render function
 * the native renderer does not rasterize. Every call from a "*" object
 * warns (warn_any_game_target).
 * @param self The calling mod; NULL returns -1.
 * @param addr Guest function address; 0 fails in the chain.
 * @param fn The override; NULL fails in the chain.
 * @return 0, or -1 for a NULL self, a present-hook call, a refused
 *         window address or a chain failure. */
static int api_override_addr(openpete_mod_t* self, uint32_t addr,
                             openpete_mod_override_fn fn) {
    if (!self) return -1;
    if (purity_violation("override_addr")) return -1;
    uint32_t overlay = 0;
    {
        char a[16];
        snprintf(a, sizeof a, "0x%08X", addr);
        warn_any_game_target(self, "override_addr", a);
        if (in_overlay_window(addr)) {
            if (!unscoped_allowed(self))
                return refuse_unscoped(self, "override_addr", a, addr);
            overlay = OPENPETE_MODS_OVERLAY_ANY;
        }
    }
    int rc = openpete_mods_chain_add_ovl(addr, overlay, fn, self->id);
    if (rc == 0) {
        if (overlay == OPENPETE_MODS_OVERLAY_ANY) warn_unscoped(self, addr);
        OPL_INFO_F(self->log_tag, "override registered at 0x%08X", addr);
        /* Raw addresses are region-pinned and drift across decomp
         * progress - warn from the actual use, once per mod (the old
         * manifest tier="raw" declaration said the same thing but could
         * lie in either direction). */
        if (!self->raw_warned) {
            self->raw_warned = 1;
            OPL_WARN_F("mods", "%s uses raw-tier addresses: unstable "
                       "across engine/decomp updates and region-pinned",
                       self->id);
        }
        warn_render_bypassed(self, addr);
    }
    return rc;
}

/** @brief Register a mod's override on a function named in the SDK symbol table.
 *
 * Refused inside a present hook. A name with one row binds that row's
 * (address, overlay), so an overlay function fires in its own overlay
 * only. A name with rows in several overlays (a raw func_XXXXXXXX alias)
 * is refused (refuse_unscoped) unless unscoped_allowed, where it binds an
 * unscoped link with the once-per-mod deprecation warning. A legacy alias
 * resolves to its address with a warning naming the stable spelling; a
 * name absent from the table is an error. Warns when the target is a PSX render function the native
 * renderer does not rasterize, and on every func_ name from a "*" object
 * (warn_any_game_target).
 * @param self The calling mod; NULL returns -1.
 * @param name Symbol name; NULL is treated as absent.
 * @param fn The override.
 * @return 0, or -1 for a NULL self, a present-hook call, an unknown or
 *         refused name or a chain failure. */
static int api_override_name(openpete_mod_t* self, const char* name,
                             openpete_mod_override_fn fn) {
    if (!self) return -1;
    if (purity_violation("override_name")) return -1;
    if (name && strncmp(name, "func_", 5) == 0)
        warn_any_game_target(self, "override_name", name);
    size_t nrows = 0;
    const openpete_sdk_symbol_t* sym = sym_find_range(name, &nrows);
    if (!sym) {
        OPL_ERROR_F(self->log_tag,
                    "override target \"%s\" not in the %s SDK symbol table",
                    name ? name : "(null)", game_get_id());
        return -1;
    }
    /* One row per (name, overlay): one row binds (address, overlay) from
     * the row; several rows are a raw name shared by several overlays. */
    uint32_t overlay = sym->overlay;
    if (nrows > 1) {
        if (!unscoped_allowed(self))
            return refuse_unscoped(self, "override_name", name, sym->addr);
        overlay = OPENPETE_MODS_OVERLAY_ANY;
    }
    if (sym->legacy) {
        /* Decomp promotion contract: historical raw names resolve
         * forever, but say so - the stable name is the durable one. */
        OPL_WARN_F(self->log_tag,
                   "\"%s\" is a legacy raw alias (function has been "
                   "renamed) - resolved to 0x%08X; update the mod to the "
                   "stable name", name, sym->addr);
    }
    int rc = openpete_mods_chain_add_ovl(sym->addr, overlay, fn, self->id);
    if (rc == 0) {
        if (overlay == OPENPETE_MODS_OVERLAY_ANY) warn_unscoped(self, sym->addr);
        OPL_INFO_F(self->log_tag, "override registered: %s (0x%08X)",
                   name, sym->addr);
        warn_render_bypassed(self, sym->addr);
    }
    return rc;
}

/** @brief Register a mod's override on the function at an address in one overlay, or in the EXE for id 0.
 *
 * Refused inside a present hook. Refused with an error naming the mod, the
 * id, the address and the game, binding nothing: an id that is neither 0
 * nor in the game's overlay table; id 0 with an address inside the overlay
 * window; a nonzero id with an address outside it; an address that is not
 * a function entry of that overlay (its generated dispatch). The link fires
 * only while that overlay is resident. Warns when the target is a PSX
 * render function the native renderer does not rasterize.
 * @param self The calling mod; NULL returns -1.
 * @param overlay_id The overlay table id, or 0 for the EXE.
 * @param addr Guest function address; 0 fails in the chain.
 * @param fn The override; NULL fails in the chain.
 * @return 0, or -1 for a NULL self, a present-hook call, a refused
 *         argument or a chain failure. */
static int api_override_ovl(openpete_mod_t* self, uint32_t overlay_id,
                            uint32_t addr, openpete_mod_override_fn fn) {
    if (!self) return -1;
    if (purity_violation("override_ovl")) return -1;
    const game_mod_overlay_t* o = overlay_id ? overlay_by_id(overlay_id) : NULL;
    const char* why = NULL;
    if (overlay_id && !o)
        why = "the id is not in this game's overlay table";
    else if (!overlay_id && in_overlay_window(addr))
        why = "id 0 is the EXE and the address lies in the overlay window";
    else if (overlay_id && !in_overlay_window(addr))
        why = "the address lies outside the overlay window";
    else if (o && !overlay_has_entry(o, addr))
        why = "the address is not a function entry of that overlay";
    if (why) {
        OPL_ERROR_F(self->log_tag,
                    "override_ovl(%u%s%s, 0x%08X) refused on %s: %s",
                    overlay_id, o ? " = " : "", o ? o->name : "", addr,
                    game_get_id(), why);
        return -1;
    }
    int rc = openpete_mods_chain_add_ovl(addr, overlay_id, fn, self->id);
    if (rc == 0) {
        if (o)
            OPL_INFO_F(self->log_tag, "override registered at 0x%08X in "
                       "overlay %s (id %u)", addr, o->name, overlay_id);
        else
            OPL_INFO_F(self->log_tag, "override registered at 0x%08X", addr);
        warn_render_bypassed(self, addr);
    }
    return rc;
}

/** @brief Format a printf-style message and log it under the mod's tag.
 *
 * The text is formatted into a 512-byte buffer and truncated to fit. A
 * level outside OPL_TRACE..OPL_ERROR logs as OPL_INFO, a NULL fmt logs an
 * empty message and a NULL self logs under the tag "mod:?". Refused, with
 * nothing logged, once the mod's shutdown hook has returned.
 * @param self The calling mod, or NULL.
 * @param level An OPL_* level. */
static void api_log(openpete_mod_t* self, int level, const char* fmt, ...) {
    if (!mod_api_enter(self, "log")) return;
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt ? fmt : "", ap);
    va_end(ap);
    if (level < OPL_TRACE || level > OPL_ERROR) level = OPL_INFO;
    openpete_logf((openpete_log_level_t)level,
                  self ? self->log_tag : "mod:?", "%s", msg);
    mod_api_leave();
}

/* Region-table inverse (psx_runtime_host.h; declared here for the same
 * reason call_by_address is - this file does not pull the runner header in). */
int psx_runtime_region_host_to_vaddr(const void* host, uint32_t* out_vaddr);

/** @brief Translate a guest vaddr to a host pointer for a mod.
 *
 * Delegates to openpete_psx_to_host_ptr so the two never disagree: it
 * strips the segment bits with the full 0x1FFFFFFF mask (no 16 MB ceiling
 * from a 24-bit offset), covers the scratchpad, and consults the region
 * table for anything above canonical RAM, the arena included at any size.
 *
 * Returns NULL inside a present hook, for a segment other than kuseg (0x0,
 * and 0x1 with the scratchpad at 0x1F800000), kseg0 (0x8, 0x9) or kseg1
 * (0xA, 0xB), and for a nonzero address in the
 * kernel area (physical below 0x10000, warned once). Guest address 0 is
 * PSX NULL and resolves to NULL, not to the base of RAM: a mod that missed
 * a failed allocation and writes through the returned pointer faults in
 * its own code rather than overwriting the kernel area (which is also
 * where the low park lives). */
static void* api_guest(uint32_t vaddr) {
    if (purity_violation("guest")) return NULL;
    if (!op_guest_segment_ok(vaddr)) return NULL;
    /* The kernel area (physical [0, 0x10000)) is the stream-handle range:
     * a frame word whose 21-bit field addresses it decodes as a handle,
     * never as bytes. No allocator lands there, so this raw translation
     * is the one route left for a mod to park data under the bound; it
     * is refused (NULL), loudly once. Not fatal: a mod chasing a null
     * model row lands here on a READ, which is harmless. */
    if (vaddr != 0u && (vaddr & 0x1FFFFFFFu) < 0x10000u) {
        static int s_warned = 0;
        if (!s_warned) {
            s_warned = 1;
            OPL_WARN_F("mods", "guest(0x%08X): the kernel area is the "
                       "stream-handle range - no mod data may live below "
                       "0x10000; refused (NULL)", vaddr);
        }
        return NULL;
    }
    return openpete_psx_to_host_ptr(vaddr);
}

/* MIPS kseg0 base - architectural, not a game address (the purity check
 * permits #define'd constants). */
#define OP_KSEG0_BASE 0x80000000u
#define OP_KSEG0_SCRATCH 0x9F800000u /* scratchpad's KSEG0 spelling */

/** @brief Translate a host pointer back to a guest vaddr, the inverse of api_guest.
 *
 * Covers every address api_guest can hand out: canonical RAM (returned in
 * kseg0), the scratchpad (0x9F800000 base) and any registered region,
 * guest_alloc's arena included; a mod that walks a host_view and needs the
 * vaddr of an interior byte relies on the last case.
 * @return the vaddr, or 0 for NULL or a pointer outside all three. */
static uint32_t api_guest_addr(const void* host) {
    if (!host) return 0;
    const uint8_t* p = (const uint8_t*)host;
    uint8_t* ram = openpete_psx_get_ram();
    if (ram && p >= ram && p < ram + 2u * 1024u * 1024u)
        return OP_KSEG0_BASE | (uint32_t)(p - ram);
    uint8_t* scratch = openpete_psx_get_scratch();
    if (scratch && p >= scratch &&
        p < scratch + OPENPETE_PSX_SCRATCH_SIZE)
        return OP_KSEG0_SCRATCH | (uint32_t)(p - scratch);
    uint32_t va = 0;
    if (psx_runtime_region_host_to_vaddr(host, &va)) return va;
    return 0;
}

void call_by_address(CPUState* cpu, uint32_t addr); /* psx_runtime_internal.h */

/** @brief Run the guest function at an address on the given CPU state.
 *
 * Refused inside a present hook, where it returns without running.
 * @param cpu The guest CPU state the call runs on.
 * @param addr Guest function address. */
static void api_call_addr(CPUState* cpu, uint32_t addr) {
    if (purity_violation("call_addr")) return;
    openpete_psxtrace_gate_host_enter();
    openpete_mods_guard_suspend();
    call_by_address(cpu, addr);
    openpete_mods_guard_resume();
    openpete_psxtrace_gate_host_leave();
}

/** @brief Register the mod's per-present hook.
 *
 * Refused inside a present hook.
 * @param self The calling mod; NULL returns -1.
 * @param fn The hook.
 * @return 0, or -1 for a NULL self, a present-hook call or a registry
 *         failure. */
static int api_register_present_hook(openpete_mod_t* self,
                                     openpete_mod_present_fn fn) {
    if (!self) return -1;
    if (purity_violation("register_present_hook")) return -1;
    int rc = openpete_mods_register_present_hook(fn, self->id);
    if (rc == 0)
        OPL_INFO_F(self->log_tag, "present hook registered");
    return rc;
}

/* Per-mod UI section (api v3): the callback is stored on the mod and
 * invoked by the dev overlay's Mods panel while the mod is enabled.
 * Registration is entry/tick context (the callback itself runs under
 * the render-purity guard - see openpete_mods_ui_draw). */

/* Canonical tick counter mirror for the ui_status lazy reset; advanced
 * by openpete_mods_tick_boundary. */
static unsigned s_current_tick;

/** @brief Append one printf-style status line to the mod's Mods-panel section.
 *
 * The line list resets on the first call of each tick, holds 24 lines of
 * 120 bytes, and truncates a longer line; lines past the 24th are dropped
 * and status_trunc is set. A NULL self or fmt does nothing, and so does a
 * call after the mod's shutdown hook returned.
 * @param self The calling mod. */
static void api_ui_status(openpete_mod_t* self, const char* fmt, ...) {
    if (!self || !fmt || !mod_api_enter(self, "ui_status")) return;
    struct openpete_mod* m = self;
    if (m->status_tick != s_current_tick) {
        m->status_n = 0;
        m->status_trunc = 0;
        m->status_tick = s_current_tick;
    }
    if (m->status_n >= (int)(sizeof m->status / sizeof m->status[0])) {
        m->status_trunc = 1;
    } else {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(m->status[m->status_n], sizeof m->status[0], fmt, ap);
        va_end(ap);
        m->status_n++;
    }
    mod_api_leave();
}

/** @brief Post an OSD toast attributed to the calling mod.
 *
 * The toast is attributed to the mod on two axes: a non-empty key is
 * namespaced as `<id>/<key>` so two mods cannot repaint each other's toast,
 * and the mod id is the openpete_osd_notify source, whose rate-limit bucket
 * is per source, so one mod in a tick loop cannot starve another's
 * notifications or the engine's. A NULL or empty key posts an uncoalesced
 * toast. The text is formatted by openpete_osd_vnotify. A timeout over
 * OPENPETE_OSD_TIMEOUT_MAX_MS, OPENPETE_OSD_TIMEOUT_HOLD included, is
 * clamped to it, so a mod cannot pin a toast. Refused once the mod's
 * shutdown hook has returned. */
static void api_notify(openpete_mod_t* self, const char* key,
                       uint32_t timeout_ms, const char* fmt, ...) {
    if (!self || !fmt || !mod_api_enter(self, "notify")) return;
    struct openpete_mod* m = self;
    if (timeout_ms > OPENPETE_OSD_TIMEOUT_MAX_MS) timeout_ms = OPENPETE_OSD_TIMEOUT_MAX_MS;
    /* A namespaced key that does not fit the OSD's key field posts without
     * coalescing rather than sharing a truncated key with another one. */
    char nskey[OPENPETE_OSD_KEY_MAX];
    const int keyed = key && *key &&
                      snprintf(nskey, sizeof nskey, "%s/%s", m->id, key) < (int)sizeof nskey;
    va_list ap;
    va_start(ap, fmt);
    openpete_osd_vnotify(m->id, keyed ? nskey : NULL, timeout_ms, fmt, ap);
    va_end(ap);
    mod_api_leave();
}

/** @brief Set the mod's callback for live enable and disable notifications.
 *
 * Replaces any earlier callback; refused inside a present hook.
 * @param self The calling mod; NULL returns -1.
 * @param fn The callback, or NULL to clear it.
 * @return 0, or -1 for a NULL self or a present-hook call. */
static int api_register_toggle_hook(openpete_mod_t* self,
                                    openpete_mod_toggle_fn fn) {
    if (!self) return -1;
    if (purity_violation("register_toggle_hook")) return -1;
    self->toggle_fn = fn;
    return 0;
}

/** @brief Set the mod's exit callback, run by the exit pass and by a hot reload.
 *
 * Replaces any earlier callback; refused inside a present hook.
 * @param self The calling mod; NULL returns -1.
 * @param fn The callback, or NULL to clear it.
 * @return 0, or -1 for a NULL self or a present-hook call. */
static int api_register_shutdown_hook(openpete_mod_t* self,
                                      openpete_mod_shutdown_fn fn) {
    if (!self) return -1;
    if (purity_violation("register_shutdown_hook")) return -1;
    self->shutdown_fn = fn;
    return 0;
}

/* ---- engine services ------------------------------------------------- */




/** @brief Return the mod's persistent data directory, `<mod dir>/data`.
 *
 * The path is built and the directory created on the first call, then
 * cached in the mod's data_dir field.
 * @return the cached path, or NULL for a NULL self. */
static const char* api_data_dir(openpete_mod_t* self) {
    if (!self) return NULL;
    if (!self->data_dir[0]) {
        snprintf(self->data_dir, sizeof self->data_dir, "%s/data",
                 self->dir);
        mod_mkdir(self->data_dir); /* EEXIST fine */
    }
    return self->data_dir;
}

/* The disc image the engine opened, captured once the library has had its
 * chance to fill opts->disc_path. The sector image behind a cue is resolved
 * on first demand and kept, since the resolver touches the filesystem. */
static char s_disc_path[MOD_PATH_MAX];
static char s_disc_bin[MOD_PATH_MAX];
static int  s_disc_bin_state; /* 0 unresolved, 1 resolved, -1 unresolvable */

/** @brief Record the boot disc path for api_disc_path and mark its sector image unresolved.
 *
 * openpete_mods_init calls it; the library, the splash drop and --ingest
 * have all written opts->disc_path by then, so the boot path is final. A
 * NULL opts or disc path records an empty path, which api_disc_path
 * reports as NULL. */
static void mods_capture_disc_path(const openpete_options_t* opts) {
    const char* p = (opts && opts->disc_path) ? opts->disc_path : "";
    snprintf(s_disc_path, sizeof s_disc_path, "%s", p);
    s_disc_bin_state = 0;
}

/** @brief Return the booted disc's path, or its sector image when asked.
 *
 * A cue sheet resolves to its data image on the first request; the answer,
 * including failure, is cached.
 * @param self The calling mod; NULL returns NULL.
 * @param want_bin Zero for the path the engine opened, nonzero for the
 *        sector image behind it.
 * @return A string owned by the loader, or NULL when no disc path was
 *         recorded or the image cannot be resolved. */
static const char* api_disc_path(openpete_mod_t* self, int want_bin) {
    if (!self || !s_disc_path[0]) return NULL;
    if (!want_bin) return s_disc_path;
    if (s_disc_bin_state == 0)
        s_disc_bin_state = openpete_psx_resolve_disc_bin(
                               s_disc_path, s_disc_bin, sizeof s_disc_bin,
                               NULL, 0) == 0 ? 1 : -1;
    return s_disc_bin_state > 0 ? s_disc_bin : NULL;
}

/* Handles of other games' discs, by installed-disc table slot, opened on
 * first read. Direct mode: the reads go to the image file and never reach
 * the disc cache, which holds only the booted disc. */
static _Atomic(disc_image_t*) s_other_disc[MOD_GAMES_TABLE_MAX];

/** @brief Route a mod's disc call for a game, logging a refusal once per mod.
 *
 * @param self The calling mod.
 * @param game The game id the call names.
 * @param call The api entry's name, for the log line.
 * @return The route. */
static mod_disc_route_t mod_disc_route(openpete_mod_t* self, const char* game,
                                       const char* call) {
    const mod_disc_route_t r = mod_games_route(&self->games, game_get_id(), game);
    if (r == MOD_DISC_UNLISTED && !self->disc_refused_logged) {
        self->disc_refused_logged = 1;
        OPL_ERROR_F(self->log_tag, "%s(\"%s\") refused: the manifest names "
                    "\"%s\" in neither requires_games nor optional_games",
                    call, game, game);
    }
    return r;
}

/** @brief Return the open handle of another game's disc, opening it on first use.
 *
 * Two threads opening at once both open; the first to publish keeps its
 * handle and the other closes its own.
 * @param slot The game's installed-disc table slot.
 * @return The handle, or NULL when the image does not open. */
static disc_image_t* other_disc(int slot) {
    disc_image_t* img = atomic_load(&s_other_disc[slot]);
    if (img) return img;
    disc_image_t* fresh = disc_image_open(mod_games_slot_path(slot, 0),
                                          DISC_READ_DIRECT, OPENPETE_DISC_TAG_NONE);
    if (!fresh) return NULL;
    disc_image_t* expect = NULL;
    if (atomic_compare_exchange_strong(&s_other_disc[slot], &expect, fresh))
        return fresh;
    disc_image_close(fresh);
    return expect;
}

/** @brief Read consecutive raw sectors of a routed disc.
 *
 * The booted disc is read sector by sector, so the disc cache's lock is free
 * between two copies.
 * @param r The route of the call.
 * @param game The game id.
 * @param lba The first sector.
 * @param count Their number.
 * @param buf Receives the sectors.
 * @return 0, or -1 when the route is refused, a sector is past the end or a read fails. */
static int mod_disc_read(mod_disc_route_t r, const char* game, uint32_t lba, uint32_t count, uint8_t* buf) {
    if (r == MOD_DISC_BOOTED) {
        for (uint32_t i = 0; i < count; i++)
            if (disc_image_game_read_sector(lba + i, buf + (size_t)i * DISC_IMAGE_RAW_SECTOR) != 0) return -1;
        return 0;
    }
    disc_image_t* img = r == MOD_DISC_OTHER ? other_disc(mod_games_slot(game)) : NULL;
    if (!img) return -1;
    const uint64_t off = (uint64_t)lba * DISC_IMAGE_RAW_SECTOR, len = (uint64_t)count * DISC_IMAGE_RAW_SECTOR;
    if (off + len > disc_image_size(img)) return -1;
    return disc_image_read_bytes(img, off, buf, (size_t)len, OPENPETE_DISC_TAG_NONE) < 0 ? -1 : 0;
}

/** @brief Read one raw sector of a game's disc: the booted disc through disc_image's game reader, another game's through its own direct handle.
 *
 * @param self The calling mod; NULL fails.
 * @param game The game id.
 * @param lba The sector.
 * @param buf Receives 2352 bytes.
 * @return 0, or -1 when there is no caller, no buffer, no disc, a refused
 *         game, a sector past the end, or a failed read. */
static int api_read_sector(openpete_mod_t* self, const char* game, uint32_t lba,
                           uint8_t* buf) {
    if (!self || !buf) return -1;
    return mod_disc_read(mod_disc_route(self, game, "read_sector"), game, lba, 1, buf);
}

/** @brief Read consecutive raw sectors of a game's disc as api_read_sector reads one.
 *
 * @param self The calling mod; NULL fails.
 * @param game The game id.
 * @param lba The first sector.
 * @param count Their number.
 * @param buf Receives count * 2352 bytes.
 * @return 0, or -1 as api_read_sector for any of them. */
static int api_read_sectors(openpete_mod_t* self, const char* game, uint32_t lba, uint32_t count,
                            uint8_t* buf) {
    if (!self || !buf) return -1;
    return mod_disc_read(mod_disc_route(self, game, "read_sectors"), game, lba, count, buf);
}

/** @brief Return a game's disc path: api_disc_path for the running game, the library entry's for another.
 *
 * @param self The calling mod; NULL returns NULL.
 * @param game The game id.
 * @param want_bin Nonzero for the sector image.
 * @return The path, or NULL for a refused game, no disc or an unresolved image. */
static const char* api_game_disc_path(openpete_mod_t* self, const char* game,
                                      int want_bin) {
    if (!self) return NULL;
    const mod_disc_route_t r = mod_disc_route(self, game, "game_disc_path");
    if (r == MOD_DISC_BOOTED) return api_disc_path(self, want_bin);
    if (r != MOD_DISC_OTHER) return NULL;
    const char* p = mod_games_slot_path(mod_games_slot(game), want_bin);
    return p && *p ? p : NULL;
}

/** @brief Report whether a game is installed, for the game_installed api entry.
 *
 * @param self The calling mod; unused, since the answer is the session's.
 * @param game The game id.
 * @return 1 for the running game or a game with a library disc, else 0. */
static int api_game_installed(openpete_mod_t* self, const char* game) {
    (void)self;
    return mod_games_installed(game_get_id(), game);
}

/** @brief Library lookup for the installed-disc table: the entry's cue and the sector image behind it.
 *
 * @param game The game id.
 * @param cue Receives the cue path.
 * @param cue_cap Its capacity.
 * @param bin Receives the sector image; "" when it does not resolve.
 * @param bin_cap Its capacity.
 * @return 0 when the library holds a disc of @p game, -1 otherwise. */
static int mods_library_lookup(const char* game, char* cue, size_t cue_cap,
                               char* bin, size_t bin_cap) {
    if (openpete_library_game_disc(game, cue, cue_cap) != 0) return -1;
    if (openpete_psx_resolve_disc_bin(cue, bin, bin_cap, NULL, 0) != 0) bin[0] = 0;
    OPL_INFO_F("mods", "library disc of %s: %s", game, cue);
    return 0;
}

/** @brief Fill the installed-disc table with every registered game but the running one. */
static void mods_games_snapshot(void) {
    const char* ids[MOD_GAMES_TABLE_MAX];
    int n = 0;
    while (n < MOD_GAMES_TABLE_MAX && (ids[n] = openpete_game_id_at(n)) != NULL) n++;
    mod_games_snapshot(game_get_id(), ids, n, mods_library_lookup);
}

/** @brief Return the running game's id for the game_id api entry.
 *
 * @param self The calling mod; unused, since the id is the session's.
 * @return The registered game's id string. */
static const char* api_game_id(openpete_mod_t* self) {
    (void)self;
    return game_get_id();
}

/** @brief Fill the game-neutral state a game-service call reads.
 *
 * A non-NULL @p cpu outside a present hook or UI section reads guest RAM
 * at the call; otherwise the record sampled at the last canonical tick
 * boundary is returned, since off tick context the guest is mid-tick or
 * on another thread.
 * @param cpu The calling tick hook's CPU, or NULL.
 * @param out Receives the state. */
static void api_game_state(CPUState* cpu, openpete_mods_game_state_t* out) {
    if (cpu && !openpete_mods_in_present) openpete_mods_game_state_read(cpu, out);
    else openpete_mods_game_state_sampled(out);
}

/** @brief Report whether gameplay is live, for the gameplay_live api entry.
 *
 * @param self The calling mod; NULL reads as not live.
 * @param cpu The calling tick hook's CPU, or NULL for the sampled record.
 * @return 1 while gameplay is live, else 0. */
static int api_gameplay_live(openpete_mod_t* self, CPUState* cpu) {
    if (!self) return 0;
    openpete_mods_game_state_t st;
    api_game_state(cpu, &st);
    return st.live;
}

/** @brief Fill an openpete_mod_pose_t for the player_pose api entry.
 *
 * @param self The calling mod; NULL fails.
 * @param cpu The calling tick hook's CPU, or NULL for the sampled record.
 * @param out The caller's record; its struct_size must match the engine's.
 * @return 0 when filled; -1, writing nothing, for a NULL argument, a wrong
 *         struct_size or while no level is live. */
static int api_player_pose(openpete_mod_t* self, CPUState* cpu,
                           openpete_mod_pose_t* out) {
    if (!self || !out) return -1;
    if (out->struct_size != (uint32_t)sizeof(openpete_mod_pose_t)) {
        OPL_ERROR_F(self->log_tag, "player_pose: struct_size %u, engine expects %u "
                    "(rebuild against this SDK)", out->struct_size,
                    (unsigned)sizeof(openpete_mod_pose_t));
        return -1;
    }
    openpete_mods_game_state_t st;
    api_game_state(cpu, &st);
    if (st.pose_rc < 0) return -1;
    out->x = st.x; out->y = st.y; out->z = st.z;
    out->yaw = st.yaw;
    out->level = st.level;
    out->placeable = st.pose_rc > 0 ? 1u : 0u;
    out->tick = st.tick;
    return 0;
}

/** @brief Return the level being played, for the level_id api entry.
 *
 * @param self The calling mod; NULL reads as no level.
 * @param cpu The calling tick hook's CPU, or NULL for the sampled record.
 * @return The game's level id, or -1 while no level is live. */
static int api_level_id(openpete_mod_t* self, CPUState* cpu) {
    if (!self) return -1;
    openpete_mods_game_state_t st;
    api_game_state(cpu, &st);
    return st.level;
}

static char s_sdk_dir[MOD_PATH_MAX];

/* ---- per-game object paths and identity ------------------------------ */

/* Where a loaded object was found; decides the openpete_mod_game value it
 * must carry (mod_check_game). */
typedef enum {
    MOD_OBJ_GAME = 0,   /* .build/<game-id>/<id>: compiled for the running game */
    MOD_OBJ_ANY,        /* .build/any/<id>: a prebuilt "*" object */
    MOD_OBJ_LEGACY,     /* .build/<id>: written before per-game objects */
} mod_obj_kind_t;

/** @brief Format <mod_dir>/.build/<game-id>, the running game's object directory.
 *
 * The object, its build-key stamp, the compiler response file, the
 * compile log and the hot-reload copies live there.
 * @param mod_dir Mod directory.
 * @param out Output buffer; the path is truncated to @p cap.
 * @param cap Size of @p out. */
static void mod_game_build_dir(const char* mod_dir, char* out, size_t cap) {
    snprintf(out, cap, "%s/.build/%s", mod_dir, mods_build_game());
}

/** @brief Format the path of a mod's object for the running game, <mod_dir>/.build/<game-id>/<id> plus the platform extension.
 *
 * A path that does not fit is logged; @p out then holds it truncated.
 * @param mod_dir Mod directory.
 * @param id Mod id.
 * @param out Output buffer.
 * @param cap Size of @p out.
 * @return 0 when the whole path fits, else -1. */
static int mod_obj_path(const char* mod_dir, const char* id, char* out,
                        size_t cap) {
    const int n = snprintf(out, cap, "%s/.build/%s/%s" MOD_DL_EXT, mod_dir,
                           mods_build_game(), id);
    if (n >= 0 && (size_t)n < cap) return 0;
    OPL_ERROR_F("mods", "%s: object path under %s exceeds %zu bytes", id,
                mod_dir, cap - 1);
    return -1;
}

/** @brief Create <mod_dir>/.build and the running game's directory below it.
 *
 * An existing directory is not an error.
 * @param mod_dir Mod directory. */
static void mod_make_build_dir(const char* mod_dir) {
    char d[MOD_PATH_MAX + 8];
    snprintf(d, sizeof d, "%s/.build", mod_dir);
    mod_mkdir(d);
    mod_game_build_dir(mod_dir, d, sizeof d);
    mod_mkdir(d);
}

/** @brief Find a prebuilt object of a mod for the running game, in lookup order.
 *
 * Probes .build/<game-id>/<id>, then .build/any/<id>, then the legacy
 * .build/<id>, each with the platform extension; the first existing file
 * is the object, and its kind decides which game identity it must carry.
 * @param mod_dir Mod directory.
 * @param id Mod id.
 * @param out Receives the found path, or the .build/<game-id>/ path when
 *        none exists; truncated to @p cap.
 * @param cap Size of @p out.
 * @return The mod_obj_kind_t of the found object, or -1 when none exists. */
static int mod_find_prebuilt(const char* mod_dir, const char* id, char* out,
                             size_t cap) {
    static const char* const k_dirs[] = { NULL, "any/", "" };
    struct stat st;
    for (int k = MOD_OBJ_GAME; k <= MOD_OBJ_LEGACY; k++) {
        if (k == MOD_OBJ_GAME) {
            if (mod_obj_path(mod_dir, id, out, cap) != 0) return -1;
        } else {
            snprintf(out, cap, "%s/.build/%s%s" MOD_DL_EXT, mod_dir,
                     k_dirs[k], id);
        }
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode)) return k;
    }
    mod_obj_path(mod_dir, id, out, cap);
    return -1;
}

/** @brief Copy a loaded object's openpete_mod_game string into a buffer.
 *
 * Reads at most @p cap - 1 bytes and requires a NUL within them, so an
 * object exporting a malformed symbol reads as "(malformed)".
 * @param dl The dlopen handle.
 * @param out Output buffer, always NUL-terminated.
 * @param cap Size of @p out.
 * @return 1 when the object exports openpete_mod_game, else 0 (@p out
 *         then reads "(none)"). */
static int mod_object_game(void* dl, char* out, size_t cap) {
    const char* g = (const char*)mod_dlsym(dl, "openpete_mod_game");
    if (!g) { snprintf(out, cap, "(none)"); return 0; }
    const char* nul = memchr(g, '\0', cap - 1);
    if (!nul) snprintf(out, cap, "(malformed)");
    else      memcpy(out, g, (size_t)(nul - g) + 1);
    return 1;
}

/** @brief Refuse a loaded object whose recorded game does not fit its lookup path and the running game.
 *
 * An object from .build/<game-id>/ must record the running game; one
 * from .build/any/ must record "*"; a legacy .build/<id> object loads
 * when it records the running game or "*", and when it records nothing
 * only on spyro-1, since every object built before per-game SDKs was
 * built against the Spyro 1 SDK.
 * Each refusal logs an error naming both games.
 * @param id The mod id, for the log line.
 * @param dl The dlopen handle.
 * @param path Object path for the log line.
 * @param kind The mod_obj_kind_t the object was found as.
 * @param any Receives 1 for an object built for every game ("*"), else 0.
 * @return 0 when loadable, -1 when refused. */
static int mod_check_game(const char* id, void* dl, const char* path,
                          int kind, int* any) {
    char g[32];
    const int has = mod_object_game(dl, g, sizeof g);
    const char* run = game_get_id();
    const int is_run = has && strcmp(g, run) == 0;
    const int is_any = has && strcmp(g, "*") == 0;
    int ok;
    if (kind == MOD_OBJ_GAME)     ok = is_run;
    else if (kind == MOD_OBJ_ANY) ok = is_any;
    else ok = has ? (is_run || is_any) : strcmp(run, "spyro-1") == 0;
    *any = ok && is_any;
    if (ok) return 0;
    if (kind == MOD_OBJ_LEGACY && !has)
        OPL_ERROR_F("mods", "%s: %s was built before per-game SDKs (built "
                    "for spyro-1, running %s) - rebuild it against the %s "
                    "SDK - disabled", id, path, run, run);
    else if (kind == MOD_OBJ_ANY)
        OPL_ERROR_F("mods", "%s: %s records game %s, but .build/any/ holds "
                    "objects built for every game (\"*\"; running %s) - "
                    "disabled", id, path, g, run);
    else
        OPL_ERROR_F("mods", "%s: %s records game %s, not the running %s - "
                    "disabled", id, path, g, run);
    return -1;
}

/* The identity a hot reload may not change: the manifest id (as id[]
 * stores it, with whether it was cut) and the api pin. */
typedef struct {
    char     id[MOD_ID_MAX];
    int      id_long;
    uint32_t api_pin;
    int      prepares;   /* manifest_identity: the manifest has a [prepare] block, which may change */
} mod_identity_t;

/* defined later in this file */
static int parse_manifest(const char* mod_dir, struct openpete_mod* mod,
                          const mod_identity_t* expect);
static int manifest_identity(const char* mod_dir, mod_identity_t* out,
                             char* version, size_t version_cap);
static int identity_differs(const mod_identity_t* expect,
                            const mod_identity_t* now, const char* path);
static void mod_register_key_defaults(const struct openpete_mod* mod, int enabled);
static int mod_enter_deferred(struct openpete_mod* mod);
static int mod_check_prepare(const char* id, void* dl, int declared);
static int prep_entry_check(struct openpete_mod* mod);
static int prep_reload_check(struct openpete_mod* mod, int prepares, void* dl, int from_src);
static const char* mod_obj_src(const struct openpete_mod* mod);
static int mod_stage(struct openpete_mod* mod);
static int prep_get(struct openpete_mod* mod, struct toggle_req* req);
static int prep_hold_for(struct openpete_mod* mod, const struct openpete_mod* dep);
/* The most rows of stored results a menu lists. */
#define MODS_STORED_SHOWN 64
static void prep_try_again(struct openpete_mod* mod, int depth);
static void prep_rebuild(struct openpete_mod* mod);
static void task_take(struct openpete_mod* mod, openpete_prep_found_t* f);
static void change_begin(struct openpete_mod* mod, unsigned what, int sync);
static void change_apply(struct openpete_mod* mod, int n, const openpete_mods_cfg_edit_t* e, int sync);
static void change_drop(struct openpete_mod* mod, const char* why);
static void change_poll_inputs(struct openpete_mod* mod, const char* seen, int quiet);
static void prep_pump(void);
static void files_publish(void);
static int stored_delete(struct openpete_mod* mod, const struct toggle_req* req, size_t kept);
static atomic_int s_files_moved; /* the menus show something older than what files_publish would write */
static void prep_tasks_end(void);
static const char* api_prepared_dir(openpete_mod_t* self);
static void prep_report(void);
static void mod_select_assets(struct openpete_mod* mod);
static void mod_replace_assets(struct openpete_mod* mod, const openpete_mod_asset_dirs_t* was);
static void modset_tags_drop(void);

static int build_mod(struct openpete_mod* mod, const char* sdk_dir,
                     char* so_path, size_t so_path_len);
static int mod_compute_key(const char* mod_dir, const char* id,
                           const char* sdk_dir, char key_out[65]);
static void sdk_prefix_recheck(const char* sdk_dir);
static int mods_sdk_present(const char* sdk_dir);
static void mods_sdk_missing_notice(const char* sdk_dir);
static int config_compute_key(const char* mod_dir, char key_out[65]);
static int mod_compile(const char* mod_dir, const char* id,
                       const char* sdk_dir, char key[65],
                       const char* out_path, int stamp);
typedef int (*mod_entry_fn)(const openpete_mod_api_t*, openpete_mod_t*);
static int mod_call_entry(struct openpete_mod* mod, mod_entry_fn entry, openpete_mods_ctx ctx);

/** @brief Open a hot-reload object and run every check a load runs, without touching the running object.
 *
 * dlopens @p path, then checks the abi descriptor, the ImGui descriptor,
 * the entry symbol and the game identity (mod_check_game for @p kind).
 * Each failure logs and leaves the mod's running object, registrations
 * and game_any as they were.
 * @param mod The reloading mod.
 * @param path The fresh object.
 * @param kind The mod_obj_kind_t the object stands for.
 * @param dl_out Receives the dlopen handle on success.
 * @return The entry point, or NULL when the object is refused. */
static mod_entry_fn mod_reload_open(struct openpete_mod* mod,
                                    const char* path, int kind,
                                    void** dl_out) {
    void* dl = mod_dlopen(path);
    if (!dl) {
        OPL_ERROR_F("mods", "%s: reload dlopen failed: %s - keeping the "
                    "running object", mod->id, mod_dlerror());
        return NULL;
    }
    if (mod_check_abi(dl, mod->id, path) != 0) return NULL;
    if (mod_resolve_imgui(mod, dl, path) != 0) return NULL;
    mod_entry_fn entry = (mod_entry_fn)mod_dlsym(dl, "openpete_mod_entry");
    if (!entry) {
        OPL_ERROR_F("mods", "%s: reload object has no openpete_mod_entry "
                    "- keeping the running object", mod->id);
        return NULL;
    }
    int any;
    if (mod_check_game(mod->id, dl, path, kind, &any) != 0) return NULL; /* the running object stays */
    mod->game_any = any;
    *dl_out = dl;
    return entry;
}

/* Per-hook budget of the exit pass, and the bound on the wait for api
 * calls other threads have in progress when the api closes. */
enum { MOD_SHUTDOWN_BUDGET_MS = 500, MOD_SHUTDOWN_DRAIN_MS = 1000 };

/** @brief Run a mod's shutdown hook under the guest guard, timing it against the budget.
 *
 * A no-op for a mod without one or whose entry never ran.
 * @param mod The mod.
 * @param why "exit" or "reload", for the log lines.
 * @return 1 when a hook ran, else 0. */
static int mod_run_shutdown_hook(struct openpete_mod* mod, const char* why) {
    openpete_mod_shutdown_fn fn = mod->shutdown_fn;
    if (!fn || !mod->entered) return 0;
    const Uint64 t0 = SDL_GetTicks(); /* clock-guard: wall */
    const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_SHUTDOWN);
    openpete_mods_guard_enter(mod->id);
    fn();
    openpete_mods_guard_leave();
    openpete_mods_site_close(site);
    const Uint64 ms = SDL_GetTicks() - t0; /* clock-guard: wall */
    if (ms > MOD_SHUTDOWN_BUDGET_MS)
        OPL_WARN_F(mod->log_tag, "shutdown hook (%s) took %llu ms, over the "
                   "%d ms budget: signal the mod's threads and join them "
                   "without waiting on more work", why,
                   (unsigned long long)ms, (int)MOD_SHUTDOWN_BUDGET_MS);
    else
        OPL_INFO_F(mod->log_tag, "shutdown hook (%s) returned in %llu ms",
                   why, (unsigned long long)ms);
    return 1;
}

/** @brief Replace a running mod's object: shut it down, strip it, read its manifest and config again and run the fresh object's entry.
 *
 * The caller has taken the display from the present thread.
 * @param mod The mod.
 * @param entry The fresh object's entry.
 * @param dl The fresh object.
 * @param hot_path Its path.
 * @param obj_kind Where it came from (MOD_OBJ_*).
 * @param ident The identity the manifest has to keep. */
static void mod_reload_swap(struct openpete_mod* mod, mod_entry_fn entry, void* dl, const char* hot_path,
                            int obj_kind, const mod_identity_t* ident) {
    /* A loadable object exists: now retire the running one. From here a
     * failure leaves the mod INERT - the old registrations are gone and
     * the new entry never completed - which the log says in as many
     * words. The outgoing object's shutdown hook runs first, so threads
     * it started stop before its registrations go. */
    (void)mod_run_shutdown_hook(mod, "reload");
    mod_strip_registrations(mod);
    const openpete_mod_asset_dirs_t was = mod->assets;
    const int prepared = mod->prep_declared;
    /* From here the fresh object is the mod's and the mod set has changed,
     * also when the entry fails: a later reload starts from this object, and
     * rewind history and the runahead snapshot are void. */
    char from[MOD_PATH_MAX];
    snprintf(from, sizeof from, "%s", mod->staged[0] ? "" : mod_obj_src(mod));
    snprintf(mod->obj_src, sizeof mod->obj_src, "%s", from);
    snprintf(mod->obj_path, sizeof mod->obj_path, "%s", hot_path);
    mod->staged[0] = 0;
    mod->obj_kind = obj_kind;
    mod->build_again = 0;
    mod->inert = 0;   /* the entry may use the mod's files */
    s_toggle_epoch++;
    /* Drop every manifest row in place, keeping the storage: the rows
     * are re-parsed below, and appending to them would duplicate every
     * binding, config row, material row and level block. */
    mod_rows_clear(mod);
    mod->state_decl = mod->ra_decl = 0;
    char dir_copy[MOD_PATH_MAX];
    snprintf(dir_copy, sizeof dir_copy, "%s", mod->dir);
    if (parse_manifest(dir_copy, mod, ident) != 0) {
        OPL_ERROR_F("mods", "%s: reload manifest parse failed - mod is "
                    "now INERT until the next successful reload", mod->id);
        mod->inert = 1;
        s_toggle_epoch++;
        return;
    }
    mod_register_key_defaults(mod, mod->enabled);   /* bindings re-parsed */
    openpete_mods_config_load(mod, mod->dir, mod->log_tag);
    (void)config_compute_key(mod->dir, mod->cfg_key);
    (void)openpete_mods_shader_watch_key(mod->dir, mod->shader_key);
    mod->prep_sel = mod->prep_next;
    s_files_moved = 1;
    mod->prep_next.state = MOD_PREP_NONE;   /* the next reload needs a change of its own */
    if (prepared || mod->prep_declared) mod_select_assets(mod);
    const int rc = prep_entry_check(mod) != 0 ? -1 : mod_call_entry(mod, entry, OPENPETE_MODS_CTX_RELOAD_ENTRY);
    if (rc != 0) mod->inert = 1;
    if (mod->prep_declared) openpete_mods_shader_prepare_forget(mod->dir);   /* compiled before the swap, and not registered */
    /* Also when the entry failed: the roots, the result and the savestate tag
     * name the same files at every moment, and the next reload starts there. */
    mod_replace_assets(mod, &was);
    if (rc != 0) {
        s_toggle_epoch++;   /* drops what the entry had looked up of its files */
        OPL_ERROR_F("mods", "%s: reload entry failed - mod is now INERT",
                    mod->id);
        return;
    }
    mod->dl = dl; /* old object deliberately stays resident */
    mod->held[0] = 0;
    mod_resolve_ui_section(mod, dl);
    /* Re-entry registered every surface in its default (enabled) state;
     * a live-disabled mod must come back disabled, not resurrected. */
    openpete_mods_chain_set_owner_enabled(mod->id, mod->enabled);
    openpete_mods_draw_set_owner_enabled(mod->id, mod->enabled);
    openpete_mods_registry_set_owner_enabled(mod->id, mod->enabled);
    /* Published here and not after the entry, so a live-disabled mod's
     * handlers are never listed as enabled. */
    openpete_mods_bus_publish();
    OPL_INFO_F("mods", "hot reload: %s live%s", mod->id,
               mod->enabled ? "" : " (still disabled)");
    if (mod->prep_declared) OPL_INFO_F("mods", "prepare: %s runs with its new files from tick %u", mod->id, s_current_tick);
}

/** @brief Return the file whose bytes a mod's object has: the one a reload copied, or the object itself. */
static const char* mod_obj_src(const struct openpete_mod* mod) { return mod->obj_src[0] ? mod->obj_src : mod->obj_path; }

/** @brief Name a reload's object: a path no object of this session has had.
 * @param mod The mod; its build directory is made, since an object from .build/any/ or .build/ has none beside it.
 * @param out Receives the path, MOD_PATH_MAX bytes.
 * @return 0, or -1, logged, when it is too long. */
static int reload_object_name(const struct openpete_mod* mod, char* out) {
    static _Atomic unsigned s_hot_n;
    mod_make_build_dir(mod->dir);
    if (snprintf(out, MOD_PATH_MAX, "%s/.build/%s/%s.hot%u" MOD_DL_EXT, mod->dir, mods_build_game(), mod->id, atomic_fetch_add(&s_hot_n, 1) + 1) <
        MOD_PATH_MAX)
        return 0;
    OPL_ERROR_F("mods", "%s: reload object path exceeds %d bytes - keeping the running object", mod->id, MOD_PATH_MAX - 1);
    return -1;
}

/** @brief Copy an object to a reload's name.
 *
 * No later process reads the copy, so nothing waits until the disk has it.
 * @return 0, or -1, logged. */
static int reload_object_copy(const struct openpete_mod* mod, const char* from, const char* to) {
    if (op_atomic_copy_file_ex(from, to, OP_ATOMIC_NOSYNC) == 0) return 0;
    OPL_ERROR_F("mods", "%s: reload stage copy failed - keeping the running object", mod->id);
    return -1;
}

/** @brief Hash the names, sizes and times of a mod's src/ without reading a file.
 * @param mod The mod.
 * @param out Receives the hash. */
static void src_stamp_now(const struct openpete_mod* mod, char out[65]) {
    const openpete_prep_inputs_t in = { .mod_dir = mod->dir };
    openpete_prep_files_stamp(&in, out);
}

/** @brief Compile a mod whose sources changed to an object of its own, which waits in `staged` until a reload runs it.
 *
 * The running object is not touched. Sources that are those of the waiting
 * object, or of the running one, compile nothing. For a mod with a prepare
 * step, whose change asks several times, files of src/ that nobody touched
 * are not read either.
 * @param mod The mod.
 * @return 0, or -1, logged, when there is no object for the sources. */
static int mod_stage(struct openpete_mod* mod) {
    char key[65], stamp[65];
    if (!mod->build_key[0]) return 0;
    src_stamp_now(mod, stamp);
    if (mod->prep_declared && !mod->build_again && strcmp(stamp, mod->src_stamp) == 0) return 0;
    if (mod_compute_key(mod->dir, mod->id, s_sdk_dir, key) != 0) return 0;
    snprintf(mod->src_stamp, sizeof mod->src_stamp, "%s", stamp);
    if (mod->staged[0] && strcmp(key, mod->staged_key) == 0) return 0;
    mod->staged[0] = 0;
    if (!mod->build_again && strcmp(key, mod->build_key) == 0) return 0;
    if (!mods_sdk_present(s_sdk_dir)) {
        mods_sdk_missing_notice(s_sdk_dir);
        OPL_ERROR_F("mods", "%s: reload needs the SDK - keeping the running object", mod->id);
        return -1;
    }
    char path[MOD_PATH_MAX];
    if (reload_object_name(mod, path) != 0) return -1;
#ifdef _WIN32
    /* The boot-loaded base DLL is file-locked on Windows: compile straight to
     * the new name and skip the stamp - the base DLL goes stale, so the next
     * boot recompiles it once and re-stamps. */
    const int rc = mod_compile(mod->dir, mod->id, s_sdk_dir, key, path, 0);
    snprintf(mod->build_key, sizeof mod->build_key, "%s", key);
#else
    char built[MOD_PATH_MAX];
    const int kind = mod->obj_kind;
    const int rc = build_mod(mod, s_sdk_dir, built, sizeof built);
    mod->obj_kind = kind;   /* of obj_path, until the swap */
#endif
    mod->build_again = rc == 0;
    if (rc != 0) {
        mod->obj_from_src = 0;   /* the running object is not that of the sources any more */
        OPL_ERROR_F("mods", "%s: reload compile failed - keeping the running object", mod->id);
        return -1;
    }
#ifndef _WIN32
    if (reload_object_copy(mod, built, path) != 0) return -1;
#endif
    snprintf(mod->staged, sizeof mod->staged, "%s", path);
    snprintf(mod->staged_key, sizeof mod->staged_key, "%s", key);
    return 0;
}

/** @brief Reload one mod in place at a tick boundary under a fresh object.
 *
 * First produces a loadable object under a unique
 * `.build/<game-id>/<id>.hotN` name and dlopens it, checking the abi, the
 * game identity, the ImGui descriptor and the entry symbol; any failure up to there logs and keeps the running object and
 * its registrations. Only a changed source key compiles (on Windows
 * straight to the .hotN name, since the boot DLL is file-locked); a
 * reload for a config.toml or shader edit copies the object already
 * loaded to the fresh name, so it needs neither the SDK nor a compiler.
 * Then strips every registration, clears and re-parses the manifest,
 * re-registers key defaults, reloads config, recomputes the config and
 * shader keys, and arms the manifest rows and re-runs entry
 * (mod_call_entry); a failure from there leaves the mod
 * inert. The old object stays resident. The mod's own host state does not
 * cross the reload: entry re-derives it. On success the registration
 * surfaces take the mod's enabled state again. The toggle epoch is
 * bumped once the outgoing object is retired, since the reload changes what
 * the active registration set means to rewind and runahead. A compiled
 * object that loads and is not run, since the manifest is refused or the
 * copy fails, is built again by the next reload; sources that do not compile
 * or whose object does not load leave later reloads to the object already
 * loaded until they change. Clears reload_deferred: the request is
 * served, whatever its outcome. Callers test reload_must_defer first. */
static void mod_hot_reload(struct openpete_mod* mod) {
    atomic_store(&mod->reload_deferred, 0); /* the request is served from here */
    if (mod_stage(mod) != 0) return;
    OPL_INFO_F("mods", "hot reload: %s (%s)", mod->id,
               mod->staged[0] ? "source change" : "config or shader change");
    char hot_path[sizeof mod->obj_path];
    const int fresh = mod->staged[0] != 0;
    const int obj_kind = fresh ? MOD_OBJ_GAME : mod->obj_kind;
    if (fresh) snprintf(hot_path, sizeof hot_path, "%s", mod->staged);
    /* copy: a fresh inode (a fresh path on Windows) guarantees the loader
     * opens a fresh object rather than handing back the one already resident */
    else if (reload_object_name(mod, hot_path) != 0 || reload_object_copy(mod, mod_obj_src(mod), hot_path) != 0) return;
    void* dl = NULL;
    mod_entry_fn entry = mod_reload_open(mod, hot_path, obj_kind, &dl);
    if (!entry) {
        mod->build_again = 0;
        mod->staged[0] = 0;
        return;
    }
    /* The id and api pin are fixed for the session: a manifest that
     * changes either keeps the running object, its shutdown hook unrun. */
    mod_identity_t ident, now;
    snprintf(ident.id, sizeof ident.id, "%s", mod->id);
    ident.id_long = mod->id_long;
    ident.api_pin = mod->api_pin;
    if (manifest_identity(mod->dir, &now, NULL, 0) != 0) {
        OPL_ERROR_F("mods", "%s: reload manifest unreadable - keeping the "
                    "running object", mod->id);
        return;
    }
    if (identity_differs(&ident, &now, mod->dir)) return;
    if (prep_reload_check(mod, now.prepares, dl, fresh || mod->obj_from_src) != 0) {
        /* The poll does not try the same content again. */
        (void)config_compute_key(mod->dir, mod->cfg_key);
        (void)openpete_mods_shader_watch_key(mod->dir, mod->shader_key);
        return;
    }

    /* The dev overlay draws on the present thread, which holds the display
     * now: its Mods tab reads the manifest rows, the config values and the
     * section functions the swap frees and writes again. */
    const int pt_was = openpete_present_thread_borrow();
    mod_reload_swap(mod, entry, dl, hot_path, obj_kind, &ident);
    openpete_present_thread_return(pt_was);
}

/** @brief Decide whether a requested hot reload of a mod waits, setting reload_deferred when it does.
 *
 * A reload runs the outgoing object's shutdown hook and strips its
 * registrations, so it waits while the mod's code is on the frame stack (a
 * game fiber parked inside its override or bus handler, whose frames stay
 * on the sim thread's stack across the tick boundary) and while a
 * level-ready hook walk is parked, which may hold the mod's own hook with
 * no frame to show it. Nothing bounds the wait: an override of a function
 * that is on the stack at every park waits until it is toggled off, or for
 * the session. The first deferral of a request is logged, naming the
 * parked override's address. Both callers retry: the config loop at every
 * tick boundary, the hot-reload poll at every poll, which re-detects the
 * key mismatch.
 * @param mod The mod a reload is requested for.
 * @return 1 when the reload waits, 0 when it may run now. */
static int reload_must_defer(struct openpete_mod* mod) {
    uint32_t addr = 0;
    const int frame = openpete_mods_frame_owner_live(mod->id, &addr);
    if (!frame && !openpete_mods_registry_level_walk_active()) return 0;
    if (!atomic_load(&mod->reload_deferred)) {
        if (frame)
            OPL_INFO_F("mods", "hot reload of %s deferred: override of 0x%08X "
                       "on the stack of the parked game fiber; it applies at "
                       "the first tick boundary without it", mod->id, addr);
        else
            OPL_INFO_F("mods", "hot reload of %s deferred: a level-ready hook "
                       "walk is parked; it applies after the walk", mod->id);
    }
    atomic_store(&mod->reload_deferred, frame ? RELOAD_WAIT_FRAME | addr : RELOAD_WAIT_LEVEL);
    return 1;
}

/* --mod-hot-reload (OPENPETE_MOD_HOT_RELOAD): 1 arms hot_reload_poll; set
 * once in openpete_mods_init from opts. */
static int s_hot_reload = 0;

/** @brief Latch --mod-hot-reload into s_hot_reload and log once when it is armed.
 * @param opts Parsed options, or NULL for the default (off). */
static void mods_hot_reload_arm(const openpete_options_t* opts) {
    s_hot_reload = opts && opts->mod_hot_reload > 0;
    if (s_hot_reload) OPL_INFO_F("mods", "hot reload armed (dev mode)");
}

/** @brief Poll the entered source mods for edits every 64th tick boundary and hot-reload the changed ones.
 *
 * Active only under --mod-hot-reload (or OPENPETE_MOD_HOT_RELOAD), which
 * openpete_mods_init latches into s_hot_reload. Each poll rechecks the
 * SDK prefix, then recomputes, for every entered mod with an object, a src/
 * directory and a build key,
 * the source build key (sources and SDK), the config.toml key and the
 * shader key; any change calls mod_hot_reload unless reload_must_defer
 * holds it, in which case the next poll sees the same change. */
static void hot_reload_poll(void) {
    if (!s_hot_reload) return;
    static unsigned s_cnt = 0;
    if (++s_cnt % 64u) return;
    sdk_prefix_recheck(s_sdk_dir); /* an SDK edit must show up in
                                    * this round's keys */
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        /* Deferred-entry rows (never entered) reload nothing: no code
         * of theirs is live; their first enable uses the boot object. */
        if (!mod->dl || !mod->has_src || !mod->entered) continue;
        /* A prebuilt object loaded without the SDK has no build key and
         * no source watch. */
        if (!mod->build_key[0]) continue;
        /* Key-only recompute (pure hashing, ms); the compile happens
         * inside mod_hot_reload on a real change. config.toml is watched
         * too - a config-only edit reloads against the cached object, so
         * entry re-reads the fresh values. */
        char key[65], ckey[65], skey[65];
        if (mod_compute_key(mod->dir, mod->id, s_sdk_dir, key) != 0)
            continue;
        (void)config_compute_key(mod->dir, ckey);
        (void)openpete_mods_shader_watch_key(mod->dir, skey);
        const int differs = strcmp(key, mod->build_key) != 0 || strcmp(ckey, mod->cfg_key) != 0 ||
                            strcmp(skey, mod->shader_key) != 0;
        if (mod->prep_declared) {
            char seen[3 * 65];
            if (strcmp(key, mod->build_key) != 0) mod->src_stamp[0] = 0;   /* also an edit outside src/ compiles */
            snprintf(seen, sizeof seen, "%s%s%s", key, ckey, skey);
            change_poll_inputs(mod, seen, !differs && !mod->staged[0]);
        } else if (differs && !mod->change.active && !reload_must_defer(mod)) {
            mod_hot_reload(mod);
        }
    }
}

/* ── Live modset toggle ──────────────────────────────────────────────
 * enable/disable apply at the NEXT TICK BOUNDARY (the canonical present
 * commit), never mid-tick: requests queue here and the apply flips
 * owner-keyed disabled flags across every registration surface - chain
 * links (skipped transparently, base() nesting preserved), present
 * hooks, and registry rows. Nothing is torn down, so re-enable restores
 * the mod exactly where it was. Asset overlays stay boot-scoped (a toggle
 * takes effect on restart): their consumers scan at init.
 *
 * The save modset tag deliberately does NOT rebuild on toggle: a
 * divergent mod that already ran this session has already diverged it;
 * the session tag is the loaded set, not the instantaneous one.
 *
 * Drivers: the dev overlay's Mods panel and the pause menu's mod row; and
 * OPENPETE_MODS_TOGGLE="tick:id:0|1[,...]" (a canonical-tick schedule)
 * for CI/dev. */


typedef struct toggle_req {
    char id[MOD_ID_MAX];
    int  on;
    int  defer_logged; /* one deferral notice per request, not per tick */
    int  seen;         /* the applying line is logged; once per request */
    int  act;          /* REQ_*; `on` belongs to REQ_TOGGLE */
    int  sync;         /* a schedule's: it lands on its own tick, the sim thread waits for what it needs */
    int  tries;        /* of an enable: how often inputs changed that nobody applied here */
    int  remade;       /* of an enable: files were looked for since its shaders were listed */
    int  behind;       /* of an enable: it gave up waiting behind a step that does not stop */
    char game[32];     /* of REQ_DELETE */
    Uint64 settle_by;  /* of an enable: as mod_change_t's */
    openpete_mod_edits_t edits; /* REQ_APPLY's */
} toggle_req_t;
enum { REQ_TOGGLE = 0, REQ_CANCEL, REQ_REBUILD, REQ_APPLY, REQ_DELETE };
/* Requests the queue allocates up front; it grows past this. */
#define TOGGLE_Q_INIT 16
static mod_fvec s_toggle_q;   /* toggle_req_t, drained per tick boundary; sim thread */
/* Requests since the last drain. The Mods tab adds from the present thread
 * while the sim thread drains, so both sides hold s_toggle_in_lock. */
static const op_lock_cap_t s_toggle_in_lock;
static atomic_int          s_toggle_in_busy;
static mod_fvec s_toggle_in OP_GUARDED_BY_CAP(s_toggle_in_lock);   /* toggle_req_t */

/// @brief Take the request list, spinning over the other side's copy of a few rows.
static void toggle_in_lock(void) OP_ACQUIRE_CAP(s_toggle_in_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    while (atomic_exchange_explicit(&s_toggle_in_busy, 1, memory_order_acquire)) { }
}

/// @brief Release the request list.
static void toggle_in_unlock(void) OP_RELEASE_CAP(s_toggle_in_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    atomic_store_explicit(&s_toggle_in_busy, 0, memory_order_release);
}
static unsigned     s_toggle_epoch = 0; /* bumped per applied change */

unsigned openpete_mods_toggle_epoch(void) { return s_toggle_epoch; }

typedef struct { unsigned tick; char id[MOD_ID_MAX]; int act, on, sync; } toggle_sched_t;
static int request_push(const toggle_req_t* req);
#define TOGGLE_SCHED_INIT 16
static mod_fvec s_toggle_sched;   /* toggle_sched_t, parsed once at boot */
static int mod_is_mutative(const struct openpete_mod* m);

int         openpete_mods_count(void) { return mod_count(); }
const char* openpete_mods_id(int i) {
    return (i >= 0 && i < mod_count()) ? mod_at(i)->id : NULL;
}
int openpete_mods_is_enabled(const char* id) {
    for (int i = 0; i < mod_count(); i++)
        if (strcmp(mod_at(i)->id, id) == 0) return mod_at(i)->enabled && !mod_at(i)->inert;
    return 0;
}

int openpete_mods_menu_info(int i, openpete_mods_menu_info_t* out) {
    if (i < 0 || i >= mod_count() || !out) return 0;
    const struct openpete_mod* m = mod_at(i);
    out->id          = m->id;
    out->name        = m->name[0] ? m->name : m->id;
    out->version     = m->version;
    out->enabled     = m->enabled;
    out->entered     = m->entered;
    out->boot_on     = m->boot_on;
    out->toggles     = m->toggles;
    out->last_toggle_tick = m->last_toggle_tick;
    out->sim_mutative = mod_is_mutative(m);
    out->has_ui      = m->ui_body != NULL || m->status_n > 0;
    out->ui_always   = m->ui_always;
    out->has_assets  = m->assets.n > 0;
    out->has_src     = m->has_src;
    out->has_cfg     = mod_cfg_count(m);
    out->imgui_calls = m->imgui_calls;
    const uint64_t wait = atomic_load(&m->reload_deferred);
    out->reload_deferred = (wait & RELOAD_WAIT_FRAME) ? 1 : (wait & RELOAD_WAIT_LEVEL) ? 2 : 0;
    out->reload_addr     = (uint32_t)wait;
    out->held            = m->held;
    out->without         = m->prep_sel.why;
    return 1;
}

void openpete_mods_prepared(int i, const char** key, const char** digest, int* overridden) {
    const mod_prep_sel_t* sel = &mod_at(i)->prep_sel;
    *key = sel->key;
    *digest = sel->digest;
    *overridden = sel->overridden;
}

int openpete_mods_bundle_paths(int i, const char** dir, const char** obj) {
    if (i < 0 || i >= mod_count()) return 0;
    const struct openpete_mod* m = mod_at(i);
    if (dir) *dir = m->dir;
    if (obj) *obj = m->obj_path;
    return 1;
}

/* ── Config-schema accessors (the Mods panel's data source) ────────── */

int openpete_mods_cfg_row_count(int mod_index) {
    if (mod_index < 0 || mod_index >= mod_count()) return 0;
    return mod_cfg_count(mod_at(mod_index));
}

int openpete_mods_cfg_row(int mod_index, int row,
                          openpete_mods_cfg_row_t* out) {
    if (mod_index < 0 || mod_index >= mod_count() || !out) return 0;
    struct openpete_mod* m = mod_at(mod_index);
    if (row < 0 || row >= mod_cfg_count(m)) return 0;
    const mod_cfg_row_t* r = mod_cfg_at(m, row);
    out->key     = r->key;
    out->type    = r->type;
    out->label   = r->label[0] ? r->label : r->key;
    out->group   = r->group;
    out->help    = r->help;
    out->min     = r->min;
    out->max     = r->max;
    out->secret  = r->secret;
    /* The combo view. A row stores its choices as fixed-width elements,
     * so a pointer into one would move with the row's storage; the
     * pointers are rebuilt here instead, and like `sbuf` below they are
     * valid until the next call. */
    static mod_fvec view;   /* const char* */
    int n_items = mod_cfg_item_count(r);
    if (!view.elem_size)
        mod_fvec_init(&view, sizeof(const char*), MOD_CFG_ITEMS_INIT,
                      NULL, 0);
    if (mod_fvec_resize(&view, (size_t)n_items) != 0) n_items = 0;
    for (int i = 0; i < n_items; i++)
        *(const char**)mod_fvec_at(&view, (size_t)i) = mod_cfg_item_at(r, i);
    out->items   = n_items ? (const char**)mod_fvec_data(&view) : NULL;
    out->n_items = n_items;
    out->ival    = 0;
    out->fval    = 0.0;
    out->sval    = "";
    static char sbuf[128];
    switch (r->type) {
    case 'b':
        out->ival = openpete_mods_config_bool(m, r->key, r->def_i != 0);
        break;
    case 'i':
        out->ival = openpete_mods_config_int(m, r->key, r->def_i);
        break;
    case 'd':
        out->fval = openpete_mods_config_float(m, r->key, r->def_d);
        break;
    case 's':
        (void)openpete_mods_config_str(m, r->key, r->def_s, sbuf,
                                       (int)sizeof sbuf);
        out->sval = sbuf;
        break;
    }
    double live = 0.0;
    out->live = openpete_mod_filter_numbers_get(m->id, r->key, &live);
    if (out->live && r->type == 'd') out->fval = live;
    else if (out->live) out->ival = (int64_t)live;
    return 1;
}

int openpete_mods_cfg_live(int mod_index, const char* key, double value, int save) {
    if (mod_index < 0 || mod_index >= mod_count() || !key) return 0;
    const char* const id = mod_at(mod_index)->id;
    const int read = openpete_mod_filter_numbers_set(id, key, value);
    if (save) openpete_mod_filter_numbers_let_go(id, key);   /* also where the mod is just being loaded: its new filters take the value over */
    return read > 0;
}

void openpete_mods_cfg_live_end(void) { openpete_mod_filter_numbers_let_go_all(); }

/** @brief Write the settings of a mod's texture filters that were let go in the menu into its config.toml.
 *
 * The filter has the values already, so the file they make is one the watch
 * for changed files knows, unless it had not seen the one that is replaced:
 * then an edit by hand is in there too, which the watch has to find. A mod
 * without running C code reads the file again, since no reload does that for it;
 * one with it goes on with the settings it was loaded with.
 * @param mod The mod.
 * @param all Also what is still held, as at the end of the game. */
static void numbers_save_mod(struct openpete_mod* mod, int all) {
    openpete_mod_edits_t edits = { 0 };
    char was[65];
    for (int r = 0; r < mod_cfg_count(mod); r++) {
        const mod_cfg_row_t* const row = mod_cfg_at(mod, r);
        double v = 0.0;
        if (!openpete_mod_filter_numbers_take(mod->id, row->key, all, &v)) continue;
        const openpete_mods_cfg_edit_t e = { row->key, row->type, (int64_t)v, v, "" };
        (void)openpete_mod_edits_set(&edits, &e);
    }
    if (edits.n) {
        (void)config_compute_key(mod->dir, was);
        const int rc = openpete_mods_config_write(mod->dir, mod->log_tag, edits.n, edits.rows);
        if (rc != 0) openpete_osd_notify("host", "mods.config", 0, "%s: SAVE FAILED", mod->id);
        for (int i = 0; rc != 0 && i < edits.n; i++) openpete_mod_filter_numbers_unsaved(mod->id, edits.rows[i].key);
        if (rc == 0 && strcmp(was, mod->cfg_key) == 0) (void)config_compute_key(mod->dir, mod->cfg_key);
        if (rc == 0 && !(mod->dl && mod->entered)) mod->cfg_reload_pending = 1;
        if (rc == 0) openpete_bugrec_taint(BUGREC_TAINT_MOD_CONFIG);
    }
    openpete_mod_edits_clear(&edits);
}

/** @brief Save what was let go since the last boundary; ahead of every reload, which reads the file.
 *
 * @param all As numbers_save_mod has it. */
static void numbers_save(int all) {
    if (!openpete_mod_filter_numbers_any_let_go() && !all) return;
    for (int i = 0; i < mod_count(); i++) numbers_save_mod(mod_at(i), all);
}

int openpete_mods_cfg_apply(int mod_index, int n,
                            const openpete_mods_cfg_edit_t* edits) {
    if (mod_index < 0 || mod_index >= mod_count() || n <= 0 || !edits)
        return -1;
    struct openpete_mod* m = mod_at(mod_index);
    if (m->entered && m->prep_declared) {   /* it keeps its settings until their files are there */
        toggle_req_t req = { .act = REQ_APPLY };
        snprintf(req.id, sizeof req.id, "%s", m->id);
        for (int i = 0; i < n; i++)
            if (openpete_mod_edits_set(&req.edits, &edits[i]) < 0) {
                openpete_mod_edits_clear(&req.edits);
                return -1;
            }
        return request_push(&req) == 0 ? 1 : -1;
    }
    if (openpete_mods_config_write(m->dir, m->log_tag, n, edits) != 0) {
        openpete_osd_notify("host", "mods.config", 0, "%s: SAVE FAILED", m->id);
        return -1;
    }
    atomic_fetch_add(&m->applied, 1);
    m->cfg_reload_pending = 1;
    openpete_bugrec_taint(BUGREC_TAINT_MOD_CONFIG);
    return 0;
}

/** @brief Run a mod's UI section body from the overlay under the render-purity guard.
 *
 * Sets openpete_mods_in_present around the call, so guest access, game
 * calls and registration refuse inside it as in present hooks: widgets
 * mutate host-side mod state, tick hooks consume it. The ImGui body depth
 * is entered for mod index i, which makes the mod's ImGui calls legal.
 * Afterwards the call count is stored in imgui_calls and the first
 * non-zero count is logged once.
 * @param no_input nonzero marks a body the always pass runs with the dev
 *        overlay closed. */
static void mod_ui_run_body(struct openpete_mod* m, int i,
                            openpete_mod_ui_body_fn body,
                            const struct openpete_mod_ui* ui,
                            int no_input) {
    openpete_mods_in_present = 1;
    const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_UI);
    /* The body depth is what makes an ImGui call legal: the guard
     * wrappers drop a call from anywhere else. */
    openpete_imgui_body_enter_always(i, no_input);
    body(ui);
    openpete_imgui_body_leave();
    openpete_mods_site_close(site);
    openpete_mods_in_present = 0;
    m->imgui_calls = openpete_imgui_calls_take();
    if (m->imgui_calls && !m->imgui_engaged) {
        m->imgui_engaged = 1;
        OPL_INFO_F("mods", "%s: ImGui engaged (%llu calls)",
                   m->id, (unsigned long long)m->imgui_calls);
    }
}

void openpete_mods_ui_draw(int i, const struct openpete_mod_ui* ui) {
    if (i < 0 || i >= mod_count() || !ui || atomic_load(&s_api_closed)) return;
    struct openpete_mod* m = mod_at(i);
    if (!m->enabled) return;
    for (int l = 0; l < m->status_n; l++)
        ui->text("%s", m->status[l]);
    if (m->status_trunc)
        ui->text_disabled("... (ui_status block truncated)");
    /* An always section draws from the top-level pass instead: a body
     * inside the mod's tree node would vanish when the node is collapsed,
     * and drawing it in both places would run it twice per present. */
    openpete_mod_ui_body_fn body = m->ui_body;
    if (!body || m->ui_always) return;
    mod_ui_run_body(m, i, body, ui, 0);
}

void openpete_mods_ui_draw_always(int i, const struct openpete_mod_ui* ui,
                                  int no_input) {
    if (i < 0 || i >= mod_count() || !ui || atomic_load(&s_api_closed)) return;
    struct openpete_mod* m = mod_at(i);
    if (!m->enabled || !m->ui_always) return;
    openpete_mod_ui_body_fn body = m->ui_body;
    if (!body) return;
    mod_ui_run_body(m, i, body, ui, no_input);
}

int openpete_mods_ui_always_count(void) {
    int n = 0;
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* m = mod_at(i);
        if (m->ui_always && m->enabled && m->ui_body) n++;
    }
    return n;
}

int openpete_mods_ui_refuse_section(int i, const char* why) {
    if (i < 0 || i >= mod_count()) return -1;
    struct openpete_mod* m = mod_at(i);
    if (!m->ui_body) return 0;
    m->ui_body = NULL;
    m->imgui_calls = 0;  /* the panel's "last present" count is gone too */
    OPL_ERROR_F("mods", "%s: UI section refused for this session - %s",
                m->id, why ? why : "");
    return 0;
}

/** @brief Add a request to the list the next drain takes, from any thread.
 * @param req The request, copied; its edits are taken over.
 * @return 0, or -1 when out of memory. */
static int request_push(const toggle_req_t* req) {
    toggle_in_lock();
    if (!s_toggle_in.elem_size)
        mod_fvec_init(&s_toggle_in, sizeof(toggle_req_t), TOGGLE_Q_INIT, NULL, 0);
    toggle_req_t* r = (toggle_req_t*)mod_fvec_push(&s_toggle_in);
    if (r) *r = *req;
    toggle_in_unlock();
    if (r) return 0;
    OPL_ERROR_F("mods", "live toggle: request queue allocation failed - \"%s\" not queued", req->id);
    openpete_mod_edits_t edits = req->edits;
    openpete_mod_edits_clear(&edits);
    return -1;
}

/** @brief Add a request without edits.
 * @param id The mod.
 * @param act REQ_*.
 * @param on For REQ_TOGGLE.
 * @param sync The sim thread waits for what it needs.
 * @return 0, or -1. */
static int request_ask(const char* id, int act, int on, int sync) {
    if (!id || !id[0]) return -1;
    toggle_req_t req = { .act = act, .on = on ? 1 : 0, .sync = sync };
    snprintf(req.id, sizeof req.id, "%s", id);
    return request_push(&req);
}

int openpete_mods_set_mod_enabled(const char* id, int on) { return request_ask(id, REQ_TOGGLE, on, 0); }

int openpete_mods_prepare_cancel(const char* id) { return request_ask(id, REQ_CANCEL, 0, 0); }

int openpete_mods_prepare_rebuild(const char* id) { return request_ask(id, REQ_REBUILD, 0, 0); }

int openpete_mods_stored_delete(const char* id, const char* game) {
    if (!id || !id[0] || !game) return -1;
    toggle_req_t req = { .act = REQ_DELETE };
    snprintf(req.id, sizeof req.id, "%s", id);
    snprintf(req.game, sizeof req.game, "%s", game);
    return request_push(&req);
}

/** @brief Move the requests made since the last call to the end of the toggle queue.
 *
 * A request the queue cannot grow for stays for the next call.
 * @return The queue's length. */
static size_t toggle_take_requests(void) {
    if (!s_toggle_q.elem_size)
        mod_fvec_init(&s_toggle_q, sizeof(toggle_req_t), TOGGLE_Q_INIT,
                      "toggle_queue", TOGGLE_Q_INIT);
    toggle_in_lock();
    const size_t have = mod_fvec_count(&s_toggle_q), n = mod_fvec_count(&s_toggle_in);
    if (n && mod_fvec_resize(&s_toggle_q, have + n) == 0) {
        memcpy(mod_fvec_at(&s_toggle_q, have), mod_fvec_data(&s_toggle_in), n * sizeof(toggle_req_t));
        mod_fvec_clear(&s_toggle_in);
    }
    toggle_in_unlock();
    return mod_fvec_count(&s_toggle_q);
}

/** @brief Return a malloc'd mutable copy of an environment variable.
 *
 * The callers tokenize it with strtok_r, which writes into its subject; a
 * fixed stack buffer would drop the tail of a long schedule. The caller
 * frees the copy.
 * @return the copy, or NULL when the variable is unset, empty, or the
 *         allocation fails. */
static char* env_dup(const char* name) {
    const char* e = op_envrow_get(name);
    if (!e || !*e) return NULL;
    size_t n = strlen(e) + 1;
    char* d = (char*)malloc(n);
    if (d) memcpy(d, e, n);
    return d;
}

/** @brief Read a schedule from an environment variable: comma-separated tokens, each parsed and stored by @p row.
 *
 * A token that does not parse, or whose row cannot be allocated, logs one
 * error naming it and is skipped. An unset or empty variable does nothing.
 * @param env The variable.
 * @param want The form of a token, for the error.
 * @param what What the armed line calls the schedule.
 * @param row Stores one token; returns 0 when it does not. */
static void schedule_parse(const char* env, const char* want, const char* what, int (*row)(const char* tok)) {
    char* buf = env_dup(env);
    if (!buf) return;
    char* save = NULL;
    int n = 0;
    for (char* tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        if (row(tok)) n++;
        else OPL_ERROR_F("mods", "%s: bad token \"%s\" (want %s)", env, tok, want);
    }
    free(buf);
    if (n) OPL_INFO_F("mods", "%s schedule armed (%d entr%s)", what, n, n == 1 ? "y" : "ies");
}

/** @brief Store one tick:id:0|1|p|r|c token of OPENPETE_MODS_TOGGLE.
 *
 * 0 and 1 (any other number counts as 1) land on their tick, whatever they
 * need. The letters are the Mods tab's enable, Rebuild and Cancel, which
 * wait in the background.
 * @param tok The token; its id is read up to 63 characters.
 * @return 1 when it was stored. */
static int toggle_sched_row(const char* tok) {
    static const struct { char letter; int act, on; } k_forms[] = {
        { 'p', REQ_TOGGLE, 1 }, { 'r', REQ_REBUILD, 0 }, { 'c', REQ_CANCEL, 0 },
    };
    toggle_sched_t t = { .act = REQ_TOGGLE, .sync = 1 };
    char what[8];
    if (sscanf(tok, "%u:%63[^:]:%7s", &t.tick, t.id, what) != 3) return 0;
    for (size_t i = 0; t.sync && i < sizeof k_forms / sizeof k_forms[0]; i++)
        if (what[0] == k_forms[i].letter && !what[1]) {
            t.act = k_forms[i].act;
            t.on = k_forms[i].on;
            t.sync = 0;
        }
    if (t.sync && sscanf(what, "%d", &t.on) != 1) return 0;
    if (!s_toggle_sched.elem_size)
        mod_fvec_init(&s_toggle_sched, sizeof(toggle_sched_t), TOGGLE_SCHED_INIT, "toggle_sched", TOGGLE_SCHED_INIT);
    toggle_sched_t* slot = (toggle_sched_t*)mod_fvec_push(&s_toggle_sched);
    if (slot) *slot = t;
    return slot != NULL;
}

/* Scheduled config edits (harness): OPENPETE_MODS_CFG_APPLY=
 * "tick:id:key=int[,...]" commits an integer config edit through the
 * same path the Mods panel's Apply uses - config.toml rewritten, reload
 * queued, entry re-run at the next tick boundary - so a headless run can
 * exercise re-entry deterministically. "key=number:l" is a step of a drag of
 * a setting that a texture filter reads, "key=number:s" its end, which saves
 * it; led by "p<n>" in place of the tick it falls on the n-th repaint of a
 * paused run. */
typedef struct {
    unsigned tick;     /* or, of CFG_PAUSED, the count of paused repaints */
    char     id[MOD_ID_MAX];
    char     key[64];
    int64_t  val;
    double   number;   /* the value of a drag */
    char     drag;     /* 'l' a step, 's' the end, else 0 */
    int      when;     /* CFG_* */
} cfg_apply_sched_t;
enum {
    CFG_TICK,     /* at the start of its tick */
    CFG_TAB,      /* late in it, as the Mods tab's Apply: every row is sent, and the files are made in the background */
    CFG_PAUSED,   /* at a repaint of a paused run */
};
#define CFG_SCHED_INIT 8
static mod_fvec s_cfg_sched;   /* cfg_apply_sched_t, parsed once at boot */

/** @brief Store one tick:id:key=int[:p] or [p]tick:id:key=number:l|s token of OPENPETE_MODS_CFG_APPLY.
 * @param tok The token.
 * @return 1 when it was stored. */
static int cfg_sched_row(const char* tok) {
    cfg_apply_sched_t t = { 0 };
    int at = 0;
    char* end = NULL;
    const int paused = *tok == 'p';
    tok += paused;
    if (sscanf(tok, "%u:%63[^:]:%63[^=]=%n", &t.tick, t.id, t.key, &at) != 3 || !at) return 0;
    t.number = strtod(tok + at, &end);
    if (end != tok + at && (strcmp(end, ":l") == 0 || strcmp(end, ":s") == 0)) {
        t.drag = end[1];
        t.when = paused ? CFG_PAUSED : CFG_TICK;
    } else {
        t.val = (int64_t)strtoll(tok + at, &end, 10);
        if (paused || end == tok + at || (*end && strcmp(end, ":p") != 0)) return 0;
        t.when = *end ? CFG_TAB : CFG_TICK;
    }
    if (!s_cfg_sched.elem_size)
        mod_fvec_init(&s_cfg_sched, sizeof(cfg_apply_sched_t), CFG_SCHED_INIT, "cfg_sched", CFG_SCHED_INIT);
    cfg_apply_sched_t* slot = (cfg_apply_sched_t*)mod_fvec_push(&s_cfg_sched);
    if (slot) *slot = t;
    return slot != NULL;
}

/** @brief Apply one edit as the Mods tab does: with the value of every other row beside it, the one it waits to get before the running one.
 * @param idx The mod's index.
 * @param e The edit. */
static void cfg_apply_as_tab(int idx, const openpete_mods_cfg_edit_t* e) {
    openpete_mod_edits_t all = { 0 };
    openpete_mods_cfg_row_t row;
    for (int r = 0; openpete_mods_cfg_row(idx, r, &row); r++) {
        const openpete_mods_cfg_edit_t now = { row.key, row.type, row.ival, row.fval, row.sval };
        (void)openpete_mod_edits_set(&all, &now);
    }
    const openpete_mod_edits_t* const waiting = &mod_at(idx)->change.edits;
    for (int i = 0; i < waiting->n; i++) (void)openpete_mod_edits_set(&all, &waiting->rows[i]);
    (void)openpete_mod_edits_set(&all, e);
    (void)openpete_mods_cfg_apply(idx, all.n, all.rows);
    openpete_mod_edits_clear(&all);
}

/** @brief Commit every scheduled integer config edit due at a tick, and make every step of a scheduled drag.
 *
 * Each due entry names a mod by id and goes through openpete_mods_cfg_apply
 * as a one-edit integer set, the path the Mods panel's Apply takes; an
 * unknown id is logged and skipped.
 * @param canonical_tick The tick now starting, or the count of paused repaints.
 * @param when Which of them: CFG_*. */
static void cfg_apply_schedule_run(unsigned canonical_tick, int when) {
    for (size_t i = 0; i < mod_fvec_count(&s_cfg_sched); i++) {
        cfg_apply_sched_t* t = (cfg_apply_sched_t*)mod_fvec_at(&s_cfg_sched, i);
        if (t->tick != canonical_tick || t->when != when) continue;
        int idx = -1;
        for (int m = 0; m < mod_count(); m++)
            if (strcmp(mod_at(m)->id, t->id) == 0) { idx = m; break; }
        if (idx < 0) {
            OPL_ERROR_F("mods", "config-apply schedule: no mod \"%s\"", t->id);
            continue;
        }
        if (t->drag) {
            const int read = openpete_mods_cfg_live(idx, t->key, t->number, t->drag == 's');
            OPL_INFO_F("mods", "config-apply schedule: %s %s=%g %s at %s %u%s", t->id, t->key, t->number,
                       t->drag == 's' ? "let go" : "dragged", when == CFG_PAUSED ? "paused repaint" : "tick", canonical_tick, read ? "" : ", which no texture filter reads");
            continue;
        }
        openpete_mods_cfg_edit_t e;
        memset(&e, 0, sizeof e);
        e.key = t->key; e.type = 'i'; e.ival = t->val;
        OPL_INFO_F("mods", "config-apply schedule: %s %s=%lld at tick %u",
                   t->id, t->key, (long long)t->val, canonical_tick);
        struct openpete_mod* mod = mod_at(idx);
        if (when == CFG_TAB) cfg_apply_as_tab(idx, &e);
        else if (mod->entered && mod->prep_declared) change_apply(mod, 1, &e, 1);
        else (void)openpete_mods_cfg_apply(idx, 1, &e);
    }
}

static double filter_value(void* ud, const openpete_mod_filter_param_t* p);

/** @brief Serve the Apply-committed config changes at a tick boundary.
 *
 * An entered mod with an object is reloaded so its entry re-reads the
 * fresh values, from a copy of the loaded object when the sources are
 * unchanged or not shipped; while reload_must_defer holds the reload, cfg_reload_pending
 * stays set and the next boundary retries. A mod that never entered
 * (deferred row, assets-only) re-parses the file: entry reads it on first
 * enable. */
static void cfg_reload_drain(void) {
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        if (!mod->cfg_reload_pending) continue;
        if (!(mod->dl && mod->entered)) {
            mod->cfg_reload_pending = 0;
            const int pt_was = openpete_present_thread_borrow();   /* as mod_hot_reload's swap */
            openpete_mods_config_load(mod, mod->dir, mod->log_tag);
            openpete_mods_filters_numbers(&mod->filters, filter_value, mod);
            openpete_present_thread_return(pt_was);
        } else if (!reload_must_defer(mod)) {
            mod->cfg_reload_pending = 0;
            mod_hot_reload(mod);
        }
    }
}

/** @brief Run a mod's toggle hook after a flip, in a toggle-hook dispatch site and its guest-guard stretch.
 *
 * Tick context: the mod may undo (or re-stage) its guest-side effects with
 * the surfaces already in the new state.
 * @param mod The flipped mod; one with no hook does nothing.
 * @param cpu Live game CPU.
 * @param on The new enabled state. */
static void toggle_hook_run(struct openpete_mod* mod, CPUState* cpu, int on) {
    if (!mod->toggle_fn) return;
    const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    openpete_mods_guard_enter(mod->id);
    mod->toggle_fn(cpu, on);
    openpete_mods_guard_leave();
    openpete_mods_site_close(site);
}

/** @brief Find a loaded mod by id.
 * @param id The mod id.
 * @return The mod, or NULL. */
static struct openpete_mod* mod_by_id(const char* id) {
    for (int i = 0; i < mod_count(); i++)
        if (strcmp(mod_at(i)->id, id) == 0) return mod_at(i);
    return NULL;
}

/* Dependency depth the prepare walks follow; a deeper chain is entered
 * without a prepare. */
#define MOD_PREP_DEPTH 16

/* One shader the prepare worker warms. */
typedef struct {
    char id[MOD_ID_MAX];          /* its mod, for log lines */
    char dir[MOD_PATH_MAX];       /* its mod's directory */
    char path[160];               /* mod-relative */
    int  pin;                     /* its mod's api pin */
    int  filter;                  /* a texture filter's file, checked with the keys of row */
    openpete_mod_filter_t row;    /* its name unset, its path that of this item */
    char made[OPENPETE_PATH_MAX]; /* the directory of its prepared files, "" for none */
} prep_item_t;

/* The shader prepare job's argument, owned by the job. */
typedef struct {
    int          n, cap;
    prep_item_t* items;
} prep_shaders_t;

/** @brief Append one shader to a prepare list, or with @p once only when it is not listed already.
 *
 * Each listed item parks one built shader for one registration at entry
 * (openpete_mods_shader_prepare), so a path two [[material]] rows register
 * is listed twice.
 * @param ps The list.
 * @param mod The shader's mod.
 * @param path Its mod-relative path.
 * @param once Nonzero to skip a path already listed for this mod.
 * @return 0, or -1 on allocation failure. */
static int prep_add(prep_shaders_t* ps, const struct openpete_mod* mod, const char* path,
                    int once) {
    for (int i = 0; once && i < ps->n; i++)
        if (strcmp(ps->items[i].path, path) == 0 && strcmp(ps->items[i].dir, mod->dir) == 0)
            return 0;
    if (ps->n == ps->cap) {
        const int cap = ps->cap ? ps->cap * 2 : 8;
        prep_item_t* grown = (prep_item_t*)realloc(ps->items, (size_t)cap * sizeof *grown);
        if (!grown) return -1;
        ps->items = grown;
        ps->cap = cap;
    }
    prep_item_t* it = &ps->items[ps->n++];
    snprintf(it->id, sizeof it->id, "%s", mod->id);
    snprintf(it->dir, sizeof it->dir, "%s", mod->dir);
    snprintf(it->made, sizeof it->made, "%s", mod->prep_sel.dir);
    snprintf(it->path, sizeof it->path, "%s", path);
    it->pin = (int)mod->api_pin;
    it->filter = 0;
    return 0;
}

/** @brief Append the files of a mod's texture filters to a prepare list.
 *
 * @param ps The list.
 * @param mod The mod. */
static void prep_add_filters(prep_shaders_t* ps, const struct openpete_mod* mod) {
    for (int i = 0; i < openpete_mods_filters_count(&mod->filters); i++) {
        const openpete_mod_filter_t row = openpete_mods_filters_row(&mod->filters, i);
        if (prep_add(ps, mod, row.shader, 0) != 0) return;
        ps->items[ps->n - 1].filter = 1;
        ps->items[ps->n - 1].row = row;
    }
}

/** @brief List the shaders a mod's deferred entry compiles: its [[material]] rows, its texture filters, every `.vert` and `.frag` in `shaders/` of a mod with a code object, and the same for each dependency not yet entered.
 *
 * A code object registers shaders by path from its entry, which has not
 * run; its `shaders/` directory is where those paths point. A shader
 * registered from elsewhere compiles at entry as before.
 * @param mod The mod.
 * @param ps Receives the shaders.
 * @param depth Dependency depth of @p mod. */
static void prep_collect(const struct openpete_mod* mod, prep_shaders_t* ps, int depth) {
    if (mod->entered || depth > MOD_PREP_DEPTH) return;
    for (int i = 0; i < mod_mat_count(mod); i++) {
        const mod_material_row_t* r = mod_mat_at(mod, i);
        if (r->frag[0]) (void)prep_add(ps, mod, r->frag, 0);
        if (r->vert[0]) (void)prep_add(ps, mod, r->vert, 0);
    }
    prep_add_filters(ps, mod);
    if (mod->dl) {
        char dir[OPENPETE_PATH_MAX + 16], rel[160];
        char names[64][128];
        const char* const from[] = { mod->dir, mod->prep_sel.dir };
        for (int k = 0; k < 2 && from[k][0]; k++) {
            snprintf(dir, sizeof dir, "%s/shaders", from[k]);
            const int n = openpete_mod_shader_list_dir_sorted(dir, ".vert;.frag", names, 64);
            for (int i = 0; i < n; i++) {
                snprintf(rel, sizeof rel, "shaders/%.127s", names[i]);
                (void)prep_add(ps, mod, rel, 1);
            }
        }
    }
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep) prep_collect(dep, ps, depth + 1);
    }
}

/** @brief Return whether entering a mod and its dependencies not yet entered can change no gameplay state: none is mutative (mod_is_mutative) and none claims a level.
 *
 * Only such an entry may land on a later tick than the one its enable was
 * drained on, since the delay is wall-clock time.
 * @param mod The mod.
 * @param depth Dependency depth of @p mod.
 * @return 1 when neutral, else 0. */
static int mod_entry_neutral(const struct openpete_mod* mod, int depth) {
    if (mod->entered) return 1;
    if (depth > MOD_PREP_DEPTH || mod_is_mutative(mod) || mod_level_count(mod) > 0) return 0;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep && !mod_entry_neutral(dep, depth + 1)) return 0;
    }
    return 1;
}

/** @brief Prepare one item of the list: check a texture filter's file, whose result is kept for the entry, or build and park a shader.
 *
 * @param it The item.
 * @return 0, or -1 when it failed; the entry logs why. */
static int prep_item_run(const prep_item_t* it) {
    const openpete_mod_files_t at = { it->dir, it->made, it->made[0] != '\0' };
    if (!it->filter) return openpete_mods_shader_prepare(it->id, &at, it->path, it->pin) == 0 ? 0 : -1;
    openpete_mod_filter_t row = it->row;
    char path[sizeof it->path];
    openpete_mod_filter_report_t said;
    snprintf(path, sizeof path, "%s", it->path);
    row.name = NULL;
    row.shader = path;
    const unsigned before = openpete_mod_filter_checks();
    const int rc = openpete_mod_filter_load(&at, &row, &said) ? 0 : -1;
    openpete_mods_shader_count_runs(openpete_mod_filter_checks() - before, 1);
    return rc;
}

/** @brief Prepare-worker step: prepare every listed item for the entry (prep_item_run), until the workers are to stop.
 *
 * @param arg The prep_shaders_t.
 * @return The number of shaders that failed to build. */
static int prep_shaders_run(void* arg) {
    const prep_shaders_t* ps = (const prep_shaders_t*)arg;
    int failed = 0;
    for (int i = 0; i < ps->n && !mod_prep_ending(); i++)
        if (prep_item_run(&ps->items[i]) != 0) failed++;
    return failed;
}

/** @brief Free a shader prepare list.
 *
 * @param arg The prep_shaders_t, or NULL. */
static void prep_shaders_free(void* arg) {
    prep_shaders_t* ps = (prep_shaders_t*)arg;
    if (!ps) return;
    free(ps->items);
    free(ps);
}

/** @brief Drop the prepare worker's remembered compile failures of a mod and its dependencies after their entry.
 *
 * @param mod The mod.
 * @param depth Dependency depth of @p mod. */
static void prep_forget(const struct openpete_mod* mod, int depth) {
    if (depth > MOD_PREP_DEPTH) return;
    openpete_mods_shader_prepare_forget(mod->dir);
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep) prep_forget(dep, depth + 1);
    }
}

/** @brief Choose the prepared files a live enable of a mod reads, those of the dependencies it enters first included.
 *
 * It stands before everything that asks what the mod is made of: the shaders
 * to compile, and whether the entry can change gameplay state, which made
 * level data does. It is also the last test before the entry: a result that
 * was chosen earlier holds only while its key is that of the inputs now.
 * @param mod The mod.
 * @param depth Dependency depth of @p mod.
 * @param req The enable.
 * @return 0, 1 while files are looked for or made, or -1 at the first mod of the entry's order that may not enter. */
static int prep_choose(struct openpete_mod* mod, int depth, toggle_req_t* req) {
    if (mod->entered) return 0;
    if (depth > MOD_PREP_DEPTH) return -1;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        const int rc = dep ? prep_choose(dep, depth + 1, req) : -1;
        if (rc < 0) (void)prep_hold_for(mod, dep);
        if (rc != 0) return rc;
    }
    if (mod->prep_declared) {
        const int rc = prep_get(mod, req);
        if (rc != 0) return rc;
    } else if (mod->held[0]) {   /* for a mod it depends on, and each of them may enter */
        const int pt_was = openpete_present_thread_borrow();
        mod->held[0] = 0;
        openpete_present_thread_return(pt_was);
    }
    mod_select_assets(mod);
    return 0;
}

/** @brief Report whether a mod's live enable enters a mod with a prepare step, itself or one it depends on. */
static int enters_prepared(const struct openpete_mod* mod, int depth) {
    if (mod->entered || depth > MOD_PREP_DEPTH) return 0;
    if (mod->prep_declared) return 1;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep && enters_prepared(dep, depth + 1)) return 1;
    }
    return 0;
}

/** @brief Start the off-thread compile of the shaders a live enable needs, when it may land on a later tick.
 *
 * A neutral entry may, except a scheduled one with a prepare step; so may a
 * player's enable of a mod with a prepare step, which has waited already.
 * @param mod The mod; its prep is set when a job was queued.
 * @param sync The enable is a schedule's. */
static void prep_start(struct openpete_mod* mod, int sync) {
    const int prepared = enters_prepared(mod, 0);
    if (mod->prep || (prepared ? sync : !mod_entry_neutral(mod, 0))) return;
    prep_shaders_t* ps = (prep_shaders_t*)calloc(1, sizeof *ps);
    if (!ps) return;
    prep_collect(mod, ps, 0);
    if (ps->n == 0) {
        prep_shaders_free(ps);
        return;
    }
    mod->prep = mod_prep_submit(mod->id, prep_shaders_run, ps, prep_shaders_free);
}

/** @brief Enter a mod for a live enable, preparing it off the sim thread first when its entry cannot change gameplay state.
 *
 * A neutral entry (mod_entry_neutral) with shaders to compile queues a
 * prepare job on the mod prepare worker and the request stays queued until
 * the job is done; the entry then installs the shaders the worker built
 * and parked (openpete_mods_shader_prepare) and compiles nothing on this
 * thread, and a compile the worker failed fails again from its memo with
 * the same log lines. A mutative entry runs at once and compiles here, so
 * it lands on the tick its enable was drained on. A mod with a prepare step
 * first waits for its files (prep_choose), whatever its entry does, unless
 * the enable is a schedule's: then this thread waits for them.
 * @param mod The mod, not yet entered.
 * @param req The enable.
 * @return 1 while something runs for it, 0 when entered, -1 when entry failed. */
static int toggle_enter(struct openpete_mod* mod, toggle_req_t* req) {
    while (mod->prep && req->sync && !mod_prep_done(mod->prep)) SDL_Delay(1);
    if (mod->prep && !mod_prep_done(mod->prep)) return 1;
    const int chosen = prep_choose(mod, 0, req);
    if (chosen > 0) return 1;
    if (mod->prep && req->remade) {   /* its shaders were those of other files */
        mod_prep_release(mod->prep);
        mod->prep = NULL;
    }
    req->remade = 0;
    if (chosen < 0) return -1;
    if (!mod->prep) {
        prep_start(mod, req->sync);
        if (mod->prep) {
            OPL_INFO_F("mods", "live toggle: \"%s\" waits for its shader compile on the "
                       "prepare worker", mod->id);
            return 1;
        }
    }
    unsigned sim0 = 0, sim1 = 0;
    openpete_mods_shader_compile_counts(&sim0, NULL);
    /* The entry fills the rows the Mods tab lists, the mod's and those of its
     * dependencies, and a failed one empties them: as mod_hot_reload's swap. */
    const int pt_was = openpete_present_thread_borrow();
    const int rc = mod_enter_deferred(mod);
    openpete_present_thread_return(pt_was);
    if (mod->prep) {
        openpete_mods_shader_compile_counts(&sim1, NULL);
        OPL_INFO_F("mods", "live toggle: %s entered after its off-thread prepare "
                   "(%u glslang run(s) on the sim thread during entry)", mod->id, sim1 - sim0);
        mod_prep_release(mod->prep);
        mod->prep = NULL;
        prep_forget(mod, 0);
    }
    return rc == 0 ? 0 : -1;
}

/** @brief Drop a queued, still-pending enable of a mod, the effect of a disable that arrives before the enable applied.
 *
 * @param kept The count of requests kept so far, all at the queue's head.
 * @param id The mod id.
 * @param why What became of it, for the log line.
 * @return The new kept count. */
static size_t toggle_cancel_pending(size_t kept, const char* id, const char* why) {
    size_t w = 0;
    for (size_t r = 0; r < kept; r++) {
        toggle_req_t* q = (toggle_req_t*)mod_fvec_at(&s_toggle_q, r);
        if (q->on && strcmp(q->id, id) == 0) {
            OPL_INFO_F("mods", "live toggle: \"%s\" pending enable %s", id, why);
            continue;
        }
        if (w != r) *(toggle_req_t*)mod_fvec_at(&s_toggle_q, w) = *q;
        w++;
    }
    return w;
}

/** @brief Settle a new enable against one of the same mod that waits: the mod has one.
 *
 * Two would make the files twice when the first fails. A schedule's replaces
 * a player's, since it has to land on this tick.
 * @param kept The count of requests kept so far; receives the new one.
 * @param cur The new request, whose first pass this is.
 * @return 1 when it goes on, 0 when it is dropped. */
static int toggle_enable_first(size_t* kept, const toggle_req_t* cur) {
    for (size_t r = 0; r < *kept; r++) {
        const toggle_req_t* q = (const toggle_req_t*)mod_fvec_at(&s_toggle_q, r);
        if (q->act != REQ_TOGGLE || !q->on || strcmp(q->id, cur->id) != 0) continue;
        if (!cur->sync) return 0;
        *kept = toggle_cancel_pending(*kept, cur->id, "taken over by a scheduled one");
        break;
    }
    struct openpete_mod* mod = mod_by_id(cur->id);
    if (mod && !mod->entered) prep_try_again(mod, 0);
    return 1;
}

/** @brief Serve a Cancel, a Rebuild, an Apply or a deletion.
 * @param req The request; its edits are freed.
 * @param kept The count of toggles kept so far.
 * @return The new count. */
static size_t request_serve(toggle_req_t* req, size_t kept) {
    struct openpete_mod* mod = mod_by_id(req->id);
    if (req->act == REQ_DELETE) {
        if (stored_delete(mod, req, kept)) *(toggle_req_t*)mod_fvec_at(&s_toggle_q, kept++) = *req;
    } else if (!mod) {
        OPL_ERROR_F("mods", "live toggle: no loaded mod \"%s\"", req->id);
    } else if (req->act == REQ_CANCEL) {
        if (!mod->entered) kept = toggle_cancel_pending(kept, req->id, "cancelled by the player");
        if (mod->task && mod->task_for == MOD_TASK_STORE) openpete_prep_task_cancel(mod->task);
        change_drop(mod, "cancelled");
    } else if (req->act == REQ_REBUILD) {
        if (mod->prep_declared) prep_rebuild(mod);
    } else if (mod->entered) {
        change_apply(mod, req->edits.n, req->edits.rows, 0);
    }
    openpete_mod_edits_clear(&req->edits);
    return kept;
}

/** @brief Report whether entering a mod enters another one with it. */
static int enters_with(const struct openpete_mod* mod, const struct openpete_mod* what, int depth) {
    if (mod == what) return 1;
    if (mod->entered || depth > MOD_PREP_DEPTH) return 0;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep && enters_with(dep, what, depth + 1)) return 1;
    }
    return 0;
}

/** @brief Serve the deletion of what a mod has stored for a game, unless this process uses it or is about to.
 *
 * A mod that was started keeps its files until the process ends, also when it
 * is off by now: switching it on again does not start it anew.
 * @param mod The loaded mod of that id, or NULL.
 * @param req The request.
 * @param kept The count of toggles kept so far, at the queue's head.
 * @return 1 while the files are being counted or others deleted: it stays in the queue for the next boundary. */
static int stored_delete(struct openpete_mod* mod, const toggle_req_t* req, size_t kept) {
    if (mod && strcmp(req->game, game_get_id()) == 0) {
        int used = mod->entered || mod->task;
        for (size_t r = 0; !used && r < kept; r++) {
            const toggle_req_t* q = (const toggle_req_t*)mod_fvec_at(&s_toggle_q, r);
            const struct openpete_mod* top = q->on ? mod_by_id(q->id) : NULL;
            used = top && enters_with(top, mod, 0);
        }
        if (used) {
            OPL_WARN_F("mods", "%s: its files are in use and stay", mod->id);
            return 0;
        }
        const int pt_was = openpete_present_thread_borrow();   /* the Mods tab reads it */
        memset(&mod->prep_sel, 0, sizeof mod->prep_sel);
        mod_select_assets(mod);
        openpete_present_thread_return(pt_was);
        s_files_moved = 1;
    }
    const int rc = openpete_prep_shelf_delete(req->id, req->game);
    if (rc < 0) OPL_WARN_F("mods", "%s: the stored files could not be deleted", req->id);
    return rc > 0;
}

/** @brief Cancel the task of every mod that no waiting enable needs any more, and free those that have ended. */
static void enable_tasks_sweep(void) {
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        if (!mod->task || mod->task_for != MOD_TASK_ENABLE) continue;
        int needed = 0;
        for (size_t r = 0; !needed && r < mod_fvec_count(&s_toggle_q); r++) {
            const toggle_req_t* q = (const toggle_req_t*)mod_fvec_at(&s_toggle_q, r);
            const struct openpete_mod* top = q->act == REQ_TOGGLE && q->on ? mod_by_id(q->id) : NULL;
            needed = top && !top->entered && enters_with(top, mod, 0);
        }
        if (needed) continue;
        openpete_prep_task_cancel(mod->task);
        if (!openpete_prep_task_poll(mod->task)) continue;
        openpete_prep_found_t f;
        task_take(mod, &f);
        openpete_prep_found_free(&f);
    }
}

/** @brief Apply one live toggle: flip the mod's owner flags on every surface, publish, bump the toggle epoch and run its toggle hook.
 *
 * @param mod The mod, entered when @p on.
 * @param cpu Live game CPU.
 * @param on The new enabled state.
 * @param sync The toggle is a schedule's.
 * @param entered_now This enable has just entered the mod; one that ran without prepared files before asks for them again.
 * @param canonical_tick The tick now starting, for the log line. */
static void toggle_apply(struct openpete_mod* mod, CPUState* cpu, int on, int sync, int entered_now,
                         unsigned canonical_tick) {
    const char* id = mod->id;
    openpete_mods_chain_set_owner_enabled(id, on);
    openpete_mods_draw_set_owner_enabled(id, on);
    openpete_mods_registry_set_owner_enabled(id, on);
    openpete_keymap_set_mod_enabled(id, on);
    if (!on) openpete_host_mouse_request_capture(
                 OPENPETE_MOUSE_CAP_MOD0 + mod->load_index, 0);
    if (on && mod->prep_sel.state == MOD_PREP_WITHOUT && !entered_now)
        change_begin(mod, CHANGE_MOVED | CHANGE_RETRY, sync);
    if (on) mod->poll_tried[0] = 0;   /* an edit that switching it off dropped is looked at again */
    if (!on) change_drop(mod, "the mod was switched off");
    mod->enabled = on;
    openpete_texture_filter_touch();
    mod->toggles++;
    mod->last_toggle_tick = canonical_tick;
    /* Before the hook: a toggle-off hook's send reaches the membership
     * without its own handler. */
    openpete_mods_bus_publish();
    s_toggle_epoch++;
    OPL_INFO_F("mods", "live toggle: %s %s (tick %u)",
               id, on ? "ENABLED" : "DISABLED", canonical_tick);
    /* Notify AFTER the flip. */
    toggle_hook_run(mod, cpu, on);
    if (!on) openpete_rumble_mod_release(mod);
    /* The restore of the mod's host-control writes is queued after the
     * requests its toggle-off hook made, so it sees their result. */
    if (!on) openpete_mods_hc_on_disable(mod);
}

/** @brief Serve one enable or disable as far as it goes on this tick.
 *
 * A disable that would strand the player, whose level the mod owns, waits
 * until they have left it; the epoch does not move before it applies.
 * @param cur The request; what it has to remember is stored in it.
 * @param kept The count of requests kept so far; receives the new one.
 * @param cpu Live game CPU.
 * @param canonical_tick The tick now starting, for the log line.
 * @return 1 when the request waits, 0 when it is done with. */
static int toggle_serve(toggle_req_t* cur, size_t* kept, CPUState* cpu, unsigned canonical_tick) {
    const char* const id = cur->id;
    const int on = cur->on;
    if (!cur->seen) {
        if (on && !toggle_enable_first(kept, cur)) return 0;
        OPL_INFO_F("mods", "live toggle: applying %s %s (tick %u)", id, on ? "enable" : "disable", canonical_tick);
        cur->seen = 1;
    }
    struct openpete_mod* mod = mod_by_id(id);
    if (!mod) {
        OPL_ERROR_F("mods", "live toggle: no loaded mod \"%s\"", id);
        return 0;
    }
    if (on && mod->inert) mod->cfg_reload_pending = 1;
    if (mod->enabled == on) { /* no-op: don't bump the epoch */
        if (!on) *kept = toggle_cancel_pending(*kept, id, "cancelled by a disable");
        return 0;
    }
    if (!on && openpete_mods_registry_owner_busy(id)) {
        if (!cur->defer_logged)
            OPL_INFO_F("mods", "live toggle: \"%s\" deferred - can't be turned off while inside its level", id);
        cur->defer_logged = 1;
        return 1;
    }
    const int enters = on && !mod->entered;
    const int entry = enters ? toggle_enter(mod, cur) : 0;
    if (entry > 0) return 1;
    if (entry < 0) {
        OPL_ERROR_F("mods", "live toggle: \"%s\" failed to start - staying disabled", id);
        return 0;
    }
    toggle_apply(mod, cpu, on, cur->sync, enters, canonical_tick);
    return 0;
}

/** @brief Drain the live-toggle queue at a tick boundary, one request flipped and its hook run before the next.
 *
 * The queue is drained in place: a deferred request (a disable of the mod
 * that owns the level the player is in, or an enable whose off-thread
 * prepare is running) is compacted down to `kept` and the tail is dropped
 * at the end; a disable of a mod that is off cancels its kept enable. New
 * requests are taken in before each iteration, so a request queued from a toggle body
 * is drained by this same pass. The request is copied out first: that
 * body's queue push may move the run under a held element pointer. An
 * applied flip bumps the toggle epoch.
 * @param cpu Live game CPU.
 * @param canonical_tick The tick now starting, for the log line. */
static void toggle_queue_drain(CPUState* cpu, unsigned canonical_tick) {
    size_t kept = 0;
    for (size_t q = 0; q < toggle_take_requests(); q++) {
        toggle_req_t cur = *(toggle_req_t*)mod_fvec_at(&s_toggle_q, q);
        if (cur.act != REQ_TOGGLE) kept = request_serve(&cur, kept);
        else if (toggle_serve(&cur, &kept, cpu, canonical_tick)) *(toggle_req_t*)mod_fvec_at(&s_toggle_q, kept++) = cur;
    }
    mod_fvec_truncate(&s_toggle_q, kept);
    enable_tasks_sweep();
}

/** @brief Return how many mods are loaded, for the texture filters' sync. */
static int filters_mod_count(void) { return mod_count(); }

/** @brief Name one loaded mod to the texture filters' sync. */
static openpete_mod_filter_mod_t filters_mod_at(int i) {
    struct openpete_mod* m = mod_at(i);
    return (openpete_mod_filter_mod_t){ m, m->id, m->enabled, &m->filters, m->dir };
}

void openpete_mods_filters_boundary(void) {
    static const openpete_mod_filter_loader_t loader = { filters_mod_count, filters_mod_at };
    if (!openpete_sim_paused()) openpete_mod_filter_mark_ticked();   /* a paused game drains here in each pass of the host loop */
    openpete_mods_filters_sync(&loader);
}

void openpete_mods_toggle_drain_paused(CPUState* cpu) OP_REQUIRES(sim) {
    static unsigned s_repaints OP_GUARDED_BY(sim);
    numbers_save(0);
    prep_pump();
    toggle_queue_drain(cpu, s_current_tick);
    files_publish();
    openpete_mods_filters_boundary();
    cfg_apply_schedule_run(++s_repaints, CFG_PAUSED);   /* the menu is drawn after this, so its slider moves between two drains */
}

void openpete_mods_tick_boundary(CPUState* cpu, unsigned canonical_tick) {
    s_current_tick = canonical_tick;
    openpete_mods_shader_note_sim_thread();
    openpete_mods_bus_note_boundary(canonical_tick);
    openpete_mods_game_state_sample(cpu, canonical_tick);
    for (size_t i = 0; i < mod_fvec_count(&s_toggle_sched); i++) {
        const toggle_sched_t* t =
            (const toggle_sched_t*)mod_fvec_at(&s_toggle_sched, i);
        if (t->tick == canonical_tick)
            (void)request_ask(t->id, t->act, t->on, t->sync);
    }
    cfg_apply_schedule_run(canonical_tick, CFG_TICK);
    numbers_save(0);
    hot_reload_poll();
    prep_pump();

    /* Both of these are things a UI section may have asked for from inside a
     * present, where they could not be honoured: a retuned selector would
     * have split the frame between two keys, and the class census reads
     * guest RAM. The tick boundary is where they become legal. */
    openpete_mods_material_apply_pending();
    openpete_mods_material_overlap_tick();
    if (mod_count()) openpete_mods_moby_class_census(cpu);

    cfg_reload_drain();
    toggle_queue_drain(cpu, canonical_tick);
    cfg_reload_drain();   /* a toggle whose files are there by now swaps on its own tick */
    cfg_apply_schedule_run(canonical_tick, CFG_TAB);   /* a click comes between two boundaries */
    files_publish();
    /* A registration, toggle or hot reload above can change the member
     * set of the combined material modules; unchanged, this returns at once. */
    openpete_mods_material_chain_sync();
}

void openpete_mods_shutdown(void (*progress)(void)) OP_REQUIRES(sim) {
    static int s_ran OP_GUARDED_BY(sim);
    if (s_ran) return;
    s_ran = 1;
    prep_tasks_end();
    mod_prep_shutdown();
    if (mod_count() > 0) {
        unsigned sim = 0, prep = 0;
        openpete_mods_shader_compile_counts(&sim, &prep);
        OPL_INFO_F("mods", "glslang runs after the first tick: %u on the sim thread, %u on "
                   "the prepare worker", sim, prep);
    }
    if (mod_count() > 0) prep_report();
    openpete_mods_bus_report();
    openpete_mods_svc_report();
    openpete_mods_hc_report();
    int hooks = 0;
    for (int i = mod_count() - 1; i >= 0; i--) {
        struct openpete_mod* mod = mod_at(i);
        hooks += mod_run_shutdown_hook(mod, "exit");
        atomic_store(&mod->api_closed, 1);
        if (progress) progress();
    }
    atomic_store(&s_api_closed, 1);
    const Uint64 t0 = SDL_GetTicks(); /* clock-guard: wall */
    int left;
    while ((left = atomic_load(&s_api_inflight)) > 0 &&
           SDL_GetTicks() - t0 < MOD_SHUTDOWN_DRAIN_MS) /* clock-guard: wall */
        SDL_Delay(1);
    if (left > 0)
        OPL_WARN_F("mods", "shutdown: %d api call(s) still in progress "
                   "after %d ms; tearing down anyway", left,
                   (int)MOD_SHUTDOWN_DRAIN_MS);
    if (mod_count() > 0)
        OPL_INFO_F("mods", "shutdown: %d hook(s) ran over %d mod(s); the api "
                   "is closed", hooks, mod_count());
}

const char* openpete_mods_build_key(const char* id) {
    if (!id) return NULL;
    for (int i = 0; i < mod_count(); i++)
        if (strcmp(mod_at(i)->id, id) == 0) return mod_at(i)->build_key;
    return NULL;
}

/* A code mod is one with a loaded object (mod->dl), source or prebuilt. */
int openpete_mods_runahead_capable(const char** offender) {
    for (int i = 0; i < mod_count(); i++) {
        if (!mod_at(i)->enabled || !mod_at(i)->dl) continue;
        if (!mod_at(i)->ra_decl) {
            if (offender) *offender = mod_at(i)->id;
            return 0;
        }
    }
    if (offender) *offender = NULL;
    return 1;
}

/* Same scan as openpete_mods_runahead_capable over state_decl. */
int openpete_mods_state_safe(const char** offender) {
    for (int i = 0; i < mod_count(); i++) {
        if (!mod_at(i)->enabled || !mod_at(i)->dl) continue;
        if (!mod_at(i)->state_decl) {
            if (offender) *offender = mod_at(i)->id;
            return 0;
        }
    }
    if (offender) *offender = NULL;
    return 1;
}

/** @brief Decide whether a mod changes gameplay state by what it declares, its code or its levels, its level data files aside.
 *
 * An explicit
 * sim_mutative (0 or 1) wins. With none, a mod that claims a
 * level slot is mutative, since it changes what the player progresses
 * through; a mod that loads no code object and claims no level has no
 * path to guest RAM and is not; every other mod with an object is assumed
 * to mutate, so a forgotten declaration produces a spurious save warning
 * rather than a mistagged card.
 * @return 1 when it does, 0 otherwise. */
static int mod_mutates_by_code(const struct openpete_mod* m) {
    if (m->sim_mutative >= 0) return m->sim_mutative;
    return (m->dl != NULL) || (mod_level_count(m) > 0);
}

/** @brief Decide whether a mod changes gameplay state.
 *
 * A mod with level data among its assets (mod_note_level_files) is mutative
 * whatever it declares: the game reads those bytes.
 * @return 1 when mutative, 0 otherwise. */
static int mod_is_mutative(const struct openpete_mod* m) {
    return m->level_files || mod_mutates_by_code(m);
}

/* The cached modset tags: one heap block holding the set tag, its NUL,
 * the ordered tag and its NUL; NULL when unbuilt or when the allocation
 * failed. mod_enter_deferred clears s_tag_built. */
static char* s_tag;
static int   s_tag_built = 0;

/** @brief Drop the cached modset tags; the next reader builds them again. */
static void modset_tags_drop(void) { s_tag_built = 0; }

/* Returned by both accessors when the tag block cannot be allocated: no
 * stored tag equals it, so a load is refused rather than admitted under
 * the empty (vanilla) tag. */
#define MODSET_TAG_FAILED "(modset tag allocation failed)"

/** @brief Return a mod's override-order event @p i, or NULL past the end. */
static const mod_order_ev_t* mod_order_at(const struct openpete_mod* m,
                                          size_t i) {
    return (const mod_order_ev_t*)mod_fvec_at(&m->order_ev, i);
}

/** @brief Record an override-order event of @p mod with the session's next sequence number, and drop the cached modset tags.
 *
 * The next number is one above the newest any mod holds, so the sequence
 * needs no counter beside the mod table.
 * @param mod The mod.
 * @param kind An openpete_modset_event_kind_t.
 * @param addr LINK: the chain's guest vaddr; else 0.
 * @param overlay LINK: the link's overlay binding; else 0. */
static void mod_order_note(struct openpete_mod* mod, int kind, uint32_t addr,
                           uint32_t overlay) {
    int seq = 0;
    for (int i = 0; i < mod_count(); i++) {
        const size_t n = mod_fvec_count(&mod_at(i)->order_ev);
        if (n && mod_order_at(mod_at(i), n - 1)->seq > seq)
            seq = mod_order_at(mod_at(i), n - 1)->seq;
    }
    if (!mod->order_ev.elem_size)
        mod_fvec_init(&mod->order_ev, sizeof(mod_order_ev_t), 8, NULL, 0);
    mod_order_ev_t* e = (mod_order_ev_t*)mod_fvec_push(&mod->order_ev);
    if (!e) {
        OPL_ERROR_F("mods", "%s: override-order event allocation failed",
                    mod->id);
    } else {
        e->seq = seq + 1;
        e->kind = kind;
        e->addr = addr;
        e->overlay = overlay;
    }
    s_tag_built = 0;
}

void openpete_mods_link_registered(const char* owner_id, uint32_t addr,
                                   uint32_t overlay) {
    if (!owner_id) return;
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* m = mod_at(i);
        if (strcmp(m->id, owner_id) != 0) continue;
        if (!m->in_entry)
            mod_order_note(m, OPENPETE_MODSET_EV_LINK, addr, overlay);
        return;
    }
}

/** @brief Collect the override-order events of the entered mutative mods, merged in session order.
 * @param ev Receives openpete_modset_event_t rows; initialized here, freed by the caller. */
static void modset_events(mod_fvec* ev) {
    mod_fvec_init(ev, sizeof(openpete_modset_event_t), 64, NULL, 0);
    mod_fvec seqs;
    mod_fvec_init(&seqs, sizeof(int), 64, NULL, 0);
    for (int i = 0; i < mod_count(); i++) {
        const struct openpete_mod* m = mod_at(i);
        if (!m->entered || !mod_is_mutative(m)) continue;
        for (size_t k = 0; k < mod_fvec_count(&m->order_ev); k++) {
            const mod_order_ev_t* o = mod_order_at(m, k);
            openpete_modset_event_t* e =
                (openpete_modset_event_t*)mod_fvec_push(ev);
            int* sq = (int*)mod_fvec_push(&seqs);
            if (!e || !sq) break;
            e->kind = (openpete_modset_event_kind_t)o->kind;
            e->id = m->id;
            e->addr = o->addr;
            e->overlay = o->overlay;
            *sq = o->seq;
        }
    }
    /* Insertion sort by sequence number: each mod's run is already in
     * order, and the merged count is the session's event count. */
    openpete_modset_event_t* e = (openpete_modset_event_t*)mod_fvec_data(ev);
    int* sq = (int*)mod_fvec_data(&seqs);
    const int n = (int)mod_fvec_count(&seqs);
    mod_fvec_truncate(ev, (size_t)n);
    for (int i = 1; i < n; i++) {
        const openpete_modset_event_t ke = e[i];
        const int ks = sq[i];
        int j = i - 1;
        while (j >= 0 && sq[j] > ks) {
            e[j + 1] = e[j];
            sq[j + 1] = sq[j];
            j--;
        }
        e[j + 1] = ke;
        sq[j + 1] = ks;
    }
    mod_fvec_free(&seqs);
}

/** @brief Collect the entered mutative mods as modset members, in load order.
 * @param pick Receives openpete_modset_member_t rows; initialized here, freed by the caller. */
static void modset_members(mod_fvec* pick) {
    mod_fvec_init(pick, sizeof(openpete_modset_member_t), 64, NULL, 0);
    for (int i = 0; i < mod_count(); i++) {
        const struct openpete_mod* m = mod_at(i);
        if (!m->entered || !mod_is_mutative(m)) continue;
        openpete_modset_member_t* slot =
            (openpete_modset_member_t*)mod_fvec_push(pick);
        if (!slot) break;
        slot->id = m->id;
        slot->version = m->version;
        slot->level_data_only = !mod_mutates_by_code(m);
        slot->files = m->files_digest;
    }
}

/** @brief Build the cached tag block from the entered mutative mods and their order events. */
static void modset_tags_build(void) {
    mod_fvec pick, ev;
    s_tag_built = 1;
    free(s_tag);
    s_tag = NULL;
    modset_members(&pick);
    modset_events(&ev);
    const openpete_modset_member_t* ms =
        (const openpete_modset_member_t*)mod_fvec_data(&pick);
    const int n = (int)mod_fvec_count(&pick);
    const size_t set_len = openpete_modset_format_set(NULL, 0, ms, n);
    const uint64_t oh = openpete_modset_order_hash(
        (const openpete_modset_event_t*)mod_fvec_data(&ev), (int)mod_fvec_count(&ev));
    const size_t ord_len = openpete_modset_format_order(NULL, 0, ms, n, oh);
    char files[OPENPETE_MODSET_FILES_CAP];
    openpete_modset_format_files(files, ms, n);
    s_tag = (char*)malloc(set_len + ord_len + sizeof files + 1);
    if (s_tag) {
        openpete_modset_format_set(s_tag, set_len + 1, ms, n);
        openpete_modset_format_order(s_tag + set_len + 1, ord_len + 1, ms, n,
                                     oh);
        memcpy(s_tag + set_len + 1 + ord_len, files, strlen(files) + 1);
    } else {
        OPL_ERROR_F("mods", "modset tag: allocation of %zu bytes failed",
                    set_len + ord_len + sizeof files + 1);
    }
    mod_fvec_free(&pick);
    mod_fvec_free(&ev);
}

/* Documented at the declaration in openpete_mods.h. */
openpete_modset_verdict_t openpete_mods_modset_judge(const char* saved, int may_lack, char* left_out, size_t cap) {
    mod_fvec pick, ev;
    modset_members(&pick);
    modset_events(&ev);
    const openpete_modset_verdict_t v = openpete_modset_judge(
        saved, (const openpete_modset_member_t*)mod_fvec_data(&pick), (int)mod_fvec_count(&pick),
        (const openpete_modset_event_t*)mod_fvec_data(&ev), (int)mod_fvec_count(&ev), may_lack, left_out, cap);
    mod_fvec_free(&pick);
    mod_fvec_free(&ev);
    return v;
}

/* Only mods whose entry has run can have diverged the session; a
 * deferred-entry row joins at its first enable, which clears s_tag_built,
 * and memcard reads the tag per check and write, so later writes carry the
 * grown tag. */
const char* openpete_mods_modset_tag(void) {
    if (!s_tag_built) modset_tags_build();
    return s_tag ? s_tag : MODSET_TAG_FAILED;
}

const char* openpete_mods_modset_order_tag(void) {
    if (!s_tag_built) modset_tags_build();
    return s_tag ? s_tag + strlen(s_tag) + 1 : MODSET_TAG_FAILED;
}







/** @brief Report whether any source of a mod's declared binding is down.
 *
 * The sources come from openpete_keymap_mod_binding: the mod's own
 * [[binding]] key at rank 0 and a [keys.mod.<id>] config row above it.
 * The config override lets a user resolve a clash between two mods, or
 * between a mod and a host hotkey, without editing either mod, and it
 * reaches gamepad sources, which the mod.toml `key` spelling cannot.
 * An undeclared name logs an error and reads 0.
 * @return 1 when a source is down, 0 otherwise. */
static int api_binding_down(openpete_mod_t* self, const char* name) {
    if (!self || !name) return 0;
    if (!site_untimed()) openpete_bugrec_taint(BUGREC_TAINT_MOD_INPUT);

    /* Every declared [[binding]] is registered with the keymap at load
     * (the mod's own key at rank 0, a [keys.mod.<id>] row above it), so
     * the read is a keymap source read: it honours the keyboard suspend
     * and the consumed-key latch like every host action, and a key that
     * did not parse reads 0. */
    km_source_t src[KM_MAX_SOURCES];
    int n = 0;
    if (openpete_keymap_mod_binding(self->id, name, src, KM_MAX_SOURCES, &n)) {
        for (int i = 0; i < n; i++)
            if (openpete_keymap_source_down(&src[i]))
                return 1;
        return 0;
    }
    OPL_ERROR_F(self->log_tag, "binding \"%s\" not declared in mod.toml",
                name);
    return 0;
}

/** @brief Fill a mod's mouse snapshot: position, buttons and the motion and wheel since its last read.
 *
 * Deltas are measured against a marker per hook kind: tick hooks run on
 * the sim worker and present hooks on the present thread, so one marker
 * would split the deltas between the two. The first read of a kind
 * reports zero deltas. A tick hook under speculation or rewind replay
 * reads without advancing its marker, so the committed tick that follows
 * sees the whole motion. While the overlay owns the mouse, deltas, wheel
 * and buttons read zero and owned_by_overlay is set.
 * @return 0, or -1 for a struct_size mismatch (logged) or no host mouse. */
static int api_mouse_read(openpete_mod_t* self, openpete_mod_mouse_t* out) {
    if (!self || !out) return -1;
    if (out->struct_size != (uint32_t)sizeof(openpete_mod_mouse_t)) {
        OPL_ERROR_F(self->log_tag, "mouse_read: struct_size %u, engine expects %u "
                    "(rebuild against this SDK)", out->struct_size,
                    (unsigned)sizeof(openpete_mod_mouse_t));
        return -1;
    }
    if (!openpete_host_mouse_initialised()) return -1;
    const int kind = site_untimed() ? 1 : 0;
    if (kind == 0) openpete_bugrec_taint(BUGREC_TAINT_MOD_INPUT);
    /* A tick hook under speculation or rewind replay reads the deltas
     * without consuming them: the committed tick that follows sees the
     * whole motion. */
    const int advance = kind == 1 || (!openpete_speculative && !openpete_replaying);

    openpete_mouse_state_t st;
    openpete_host_input_mouse(&st);
    uint64_t press[OPENPETE_MOUSE_BUTTONS];
    for (int b = 0; b < OPENPETE_MOUSE_BUTTONS; b++)
        press[b] = openpete_host_mouse_press_total(b);
    const int64_t mx = openpete_host_mouse_motion_total(0);
    const int64_t my = openpete_host_mouse_motion_total(1);
    const int64_t wh = openpete_host_mouse_wheel_total();
    const int owned = openpete_host_mouse_owned() != OPENPETE_MOUSE_OWNED_NONE;

    struct openpete_mod* m = self;
    if (!m->mouse_mark[kind].valid) {
        /* First read from this cadence: nothing before it is a delta. */
        memcpy(m->mouse_mark[kind].press, press, sizeof press);
        m->mouse_mark[kind].mx = mx; m->mouse_mark[kind].my = my;
        m->mouse_mark[kind].wheel = wh;
        m->mouse_mark[kind].valid = 1;
    }
    const int64_t dx = mx - m->mouse_mark[kind].mx;
    const int64_t dy = my - m->mouse_mark[kind].my;
    const int64_t dw = wh - m->mouse_mark[kind].wheel;
    if (advance) {
        memcpy(m->mouse_mark[kind].press, press, sizeof press);
        m->mouse_mark[kind].mx = mx; m->mouse_mark[kind].my = my;
        m->mouse_mark[kind].wheel = wh;
    }

    memset(out, 0, sizeof *out);
    out->struct_size = (uint32_t)sizeof(openpete_mod_mouse_t);
    out->px = st.px; out->py = st.py;
    out->x  = st.win_h > 0.0f ? st.px / st.win_h : 0.0f;
    out->y  = st.win_h > 0.0f ? st.py / st.win_h : 0.0f;
    out->in_window = st.in_window;
    out->captured  = (uint8_t)openpete_host_mouse_captured();
    out->owned_by_overlay = (uint8_t)owned;
    if (!owned) {
        out->dx = (float)dx; out->dy = (float)dy;
        out->wheel = (float)dw / (float)OPENPETE_MOUSE_WHEEL_UNIT;
        out->buttons = st.buttons;
    }
    return 0;
}

/** @brief Request or release the host mouse capture on the mod's behalf.
 *
 * The request is keyed to the mod's load index, so it does not disturb the
 * camera, the harness or another mod, and mod_strip_registrations releases
 * it.
 * @param self The calling mod; NULL returns -1.
 * @param on Nonzero to request capture, zero to release.
 * @return 0, or -1 for a NULL self. */
static int api_mouse_capture(openpete_mod_t* self, int on) {
    if (!self) return -1;
    openpete_host_mouse_request_capture(
        OPENPETE_MOUSE_CAP_MOD0 + self->load_index, on);
    return 0;
}

/** @brief Fill a mod's pad snapshot for one slot from the input-log record staged for the running tick.
 *
 * The bytes are the ones the log stores for that tick, so the read
 * reproduces wherever the record does. Slots 1-3 never reach guest RAM.
 * libpad holds the PADRAW form: status 0x00, type 0x73, the button word
 * low byte first, then the right and left stick axes; an absent port reads
 * status 0xFF and logs once per slot.
 * @return 0, or -1 for a struct_size mismatch or an out-of-range slot
 *         (logged), or a call from a present hook (logged once). */
static int api_pad_read(openpete_mod_t* self, uint32_t slot,
                        openpete_mod_pad_t* out) {
    if (!self || !out) return -1;
    if (out->struct_size != (uint32_t)sizeof(openpete_mod_pad_t)) {
        OPL_ERROR_F(self->log_tag, "pad_read: struct_size %u, engine expects %u "
                    "(rebuild against this SDK)", out->struct_size,
                    (unsigned)sizeof(openpete_mod_pad_t));
        return -1;
    }
    if (slot >= (uint32_t)OPENPETE_MOD_PAD_SLOTS) {
        OPL_ERROR_F(self->log_tag, "pad_read: slot %u out of range (0..%d)",
                    slot, OPENPETE_MOD_PAD_SLOTS - 1);
        return -1;
    }
    if (openpete_mods_in_present) {
        if (!self->pad_present_logged) {
            self->pad_present_logged = 1;
            OPL_ERROR_F(self->log_tag, "pad_read refused inside a present hook: "
                        "the staged pad record belongs to the tick - read it in "
                        "a tick hook and display from your own copy");
        }
        return -1;
    }

    openpete_input_port_t p;
    input_log_read_slot((int)slot, &p);
    memset(out, 0, sizeof *out);
    out->struct_size = (uint32_t)sizeof(openpete_mod_pad_t);
    out->slot    = slot;
    out->vbl     = input_log_staged_vbl();
    out->present = p.present ? 1u : 0u;
    out->buttons = p.bits;
    memcpy(out->axes, p.axes, sizeof out->axes);
    if (p.present) {
        /* PADRAW: no error, type 7 length 3 (digital+analog), the button
         * word low byte first, then right stick, then left. */
        out->libpad[0] = 0x00;
        out->libpad[1] = 0x73;
        out->libpad[2] = (uint8_t)(p.bits & 0xFFu);
        out->libpad[3] = (uint8_t)(p.bits >> 8);
        out->libpad[4] = p.axes[2];
        out->libpad[5] = p.axes[3];
        out->libpad[6] = p.axes[0];
        out->libpad[7] = p.axes[1];
    } else {
        /* A port with nothing in it: status FF, the rest zero. */
        out->libpad[0] = 0xFF;
        if (!(self->pad_absent_logged & (1u << slot))) {
            self->pad_absent_logged |= (1u << slot);
            OPL_INFO_F(self->log_tag,
                       "pad_read: slot %u absent - no device assigned", slot);
        }
    }
    return 0;
}

/// @brief Report whether a mod was switched off this session; a dependency that entered at boot without being enabled is not.
static int switched_off(const struct openpete_mod* mod) { return mod->toggles && !mod->enabled; }

/** @brief Drive the rumble motors of pad slot 1 to 3 for the mod.
 *
 * Slot 0 is the game's own actuator table and is refused, with an error
 * logged once; a slot at or above OPENPETE_MOD_PAD_SLOTS is refused with an
 * error each call. Inside a present hook it is refused; during speculative
 * or replayed ticks it is accepted and does nothing, and so it is for a mod
 * switched off this session, whose code still runs in a reload's entry, its
 * toggle hook, a thread or an export. The slot becomes this mod's, whichever
 * drove it before. A disable that comes in on another thread after the first
 * test is seen by the second, so no pair outlives it.
 * @param self The calling mod; NULL returns -1.
 * @param slot Pad slot.
 * @param small_byte Small motor strength; only the low 8 bits are used.
 * @param large_byte Large motor strength; only the low 8 bits are used.
 * @return 0, or -1 for a NULL self, a refused slot or a present-hook
 *         call. */
static int api_pad_rumble(openpete_mod_t* self, uint32_t slot,
                          uint32_t small_byte, uint32_t large_byte) {
    if (!self) return -1;
    if (slot == 0) {
        if (!self->pad_rumble_slot0_logged) {
            self->pad_rumble_slot0_logged = 1;
            OPL_ERROR_F(self->log_tag, "pad_rumble: slot 0 is the game's own "
                        "actuator table - a second writer would fight it; "
                        "drive slots 1..%d", OPENPETE_MOD_PAD_SLOTS - 1);
        }
        return -1;
    }
    if (slot >= (uint32_t)OPENPETE_MOD_PAD_SLOTS) {
        OPL_ERROR_F(self->log_tag, "pad_rumble: slot %u out of range (1..%d)",
                    slot, OPENPETE_MOD_PAD_SLOTS - 1);
        return -1;
    }
    if (purity_violation("pad_rumble")) return -1;
    /* A speculative tick's timeline is one the player never lived, and a
     * rewind burst re-executes tens of ticks at burst speed: replaying the
     * motors for either is a side effect escaping the re-execution, exactly
     * like audio. The call is accepted and does nothing, so a mod driving
     * rumble from a tick hook needs no speculation test of its own. */
    if (openpete_speculative || openpete_replaying) return 0;
    if (switched_off(self)) return 0;

    openpete_rumble_mod_set((int)slot, self, (int)(small_byte & 0xFFu),
                            (int)(large_byte & 0xFFu));
    if (switched_off(self)) openpete_rumble_mod_release(self);
    return 0;
}

/** @brief Register a parsed manifest's [[binding]] keys with the keymap under the mod.<id> domain.
 *
 * Runs for every discovered mod at init, for the --keys-report path (which
 * prints before any mod loads), and after a reload re-parses a manifest.
 * @param mod Mod whose manifest rows are parsed.
 * @param enabled Whether the mod's bindings take part in the keymap scans. */
static void mod_register_key_defaults(const struct openpete_mod* mod, int enabled) {
    char where[MOD_PATH_MAX + 16];
    snprintf(where, sizeof where, "%s/mod.toml", mod->dir);
    for (int i = 0; i < mod_binding_count(mod); i++)
        (void)openpete_keymap_set_mod_default(mod->id,
                                              mod_binding_at(mod, i)->name,
                                              mod_binding_at(mod, i)->key,
                                              where);
    openpete_keymap_set_mod_enabled(mod->id, enabled);
}

/** @brief Allocate from the guest scratch arena for a mod; tick context only.
 *
 * The arena is sim-visible state, so a present-hook call is refused.
 * Flags other than OP_GALLOC_IMMUTABLE and OP_GALLOC_NO_DMA are refused
 * with an error.
 * @return the guest vaddr from openpete_mods_guest_alloc, or 0 on refusal;
 *         *host_view is NULL on refusal. */
static uint32_t api_guest_alloc(openpete_mod_t* self, uint32_t size,
                                uint32_t align, uint32_t flags,
                                void** host_view) {
    if (host_view) *host_view = NULL;
    if (!self) return 0;
    if (purity_violation("guest_alloc")) return 0;
    if (flags & ~(uint32_t)(OP_GALLOC_IMMUTABLE | OP_GALLOC_NO_DMA)) {
        OPL_ERROR_F("mods", "%s: guest_alloc: unknown flags %#x", self->id,
                    flags);
        return 0;
    }
    return openpete_mods_guest_alloc(size, align, flags, host_view,
                                     self->id);
}


/** @brief Play `sfx/own/<name>.wav` of the mod's asset directories (openpete_mod_files_asset_find) once through openpete_mod_sound_play.
 *
 * Host-side and additive, so it carries no purity gate and is legal from
 * present hooks. A name containing ".." is refused.
 * @return 0 when played or muted, -1 on refusal or failure. */
static int api_sfx_play(openpete_mod_t* self, const char* name,
                          float gain) {
    if (!self || !name || strstr(name, "..")) return -1;
    char path[OPENPETE_PATH_MAX + 96], rel[MOD_PATH_MAX];
    snprintf(rel, sizeof rel, "sfx/own/%s.wav", name);
    (void)openpete_mod_files_asset_find(&self->assets, rel, path, sizeof path);
    return openpete_mod_sound_play(path, gain);
}

const char* openpete_mods_id_of(openpete_mod_t* self) {
    return self ? self->id : NULL;
}

const char* openpete_mods_dir_of(openpete_mod_t* self) {
    return self ? self->dir : NULL;
}

void openpete_mods_files_of(openpete_mod_t* self, openpete_mod_files_t* out) {
    *out = (openpete_mod_files_t){ 0 };
    if (self) *out = (openpete_mod_files_t){ self->dir, self->prep_sel.dir, self->prep_declared };
}

int openpete_mods_load_index_of(openpete_mod_t* self) {
    if (!self) return -1;
    return self->load_index;
}

int openpete_mods_api_pin_of(openpete_mod_t* self) {
    return self ? (int)self->api_pin : 0;
}

const char* openpete_mods_sdk_dir(void) {
    return s_sdk_dir;
}

/* ---- pillar 9: game data + texture packs (api 2) ----------------------- */

/* api entries whose surface a game's descriptor may leave out; each logs
 * that once per mod. */
enum { UNSUP_READ_LEVEL_DATA, UNSUP_MOBY_CLASSES, UNSUP_VSTREAM_HANDLE,
       UNSUP_ANTIPIRACY_SCAN, UNSUP_ENTRIES };

/** @brief Log once per mod that the running game does not serve an api entry, and return the entry's refusal value.
 *
 * Mods are remembered by id, so a reloaded mod stays silent; the first 64
 * ids are remembered per entry and a mod past that logs on every call. A
 * NULL self logs under "mods" on every call.
 * @param self The calling mod, or NULL.
 * @param entry The UNSUP_* index of the entry.
 * @param call The entry's api member name.
 * @param what The surface the game leaves out, for the log line.
 * @param ret The value the entry returns, printed in the log line.
 * @return @p ret. */
static int api_unsupported_ret(const openpete_mod_t* self, int entry,
                               const char* call, const char* what, int ret) {
    static char s_noted[UNSUP_ENTRIES][64][MOD_ID_MAX];
    static int  s_noted_n[UNSUP_ENTRIES];
    if (self) {
        for (int i = 0; i < s_noted_n[entry]; i++)
            if (strcmp(s_noted[entry][i], self->id) == 0)
                return ret;
        if (s_noted_n[entry] < 64)
            snprintf(s_noted[entry][s_noted_n[entry]++], MOD_ID_MAX, "%s",
                     self->id);
    }
    OPL_WARN_F(self ? self->log_tag : "mods", "%s: %s serves no %s - "
               "unsupported (%d)", call, game_get_id(), what, ret);
    return ret;
}

/** @brief Log once per mod that the running game does not serve an api entry, and return OPENPETE_MOD_ERR_UNSUPPORTED.
 *
 * @param self The calling mod, or NULL.
 * @param entry The UNSUP_* index of the entry.
 * @param call The entry's api member name.
 * @param what The surface the game leaves out, for the log line.
 * @return OPENPETE_MOD_ERR_UNSUPPORTED. */
static int api_unsupported(const openpete_mod_t* self, int entry,
                           const char* call, const char* what) {
    return api_unsupported_ret(self, entry, call, what,
                               OPENPETE_MOD_ERR_UNSUPPORTED);
}

/** @brief Return the stream handle for a guest stream address; tick context only.
 *
 * Handle numbering is sim-visible, so a present-hook call is refused. On a
 * game whose descriptor clears vstream_handles, whose frame words carry no
 * vertex-stream field, the call returns 0 and logs once per mod: a mod
 * built for that game is refused at compile time by the member's
 * attribute, so only an any-game object reaches this.
 * @return the handle from openpete_mods_vstream_handle, or 0 on refusal. */
static uint32_t api_vstream_handle(openpete_mod_t* self,
                                   uint32_t stream_vaddr) {
    if (!self) return 0;
    if (!openpete_mods_game_desc()->vstream_handles)
        return (uint32_t)api_unsupported_ret(self, UNSUP_VSTREAM_HANDLE,
                                             "vstream_handle",
                                             "vertex-stream field", 0);
    if (purity_violation("vstream_handle")) return 0;
    return openpete_mods_vstream_handle(stream_vaddr, self->id);
}

/** @brief Copy a level's data blob through openpete_mods_read_level_data.
 *
 * @param self The calling mod; names it in the unsupported log line.
 * @param level_id The level id.
 * @param buf Destination of cap bytes.
 * @param cap Capacity of buf.
 * @return the game layer's result; OPENPETE_MOD_ERR_UNSUPPORTED when the
 *         game descriptor provides no level-data reader; -1 when level_id
 *         is not positive. */
static int api_read_level_data(openpete_mod_t* self, int level_id,
                               void* buf, uint32_t cap) {
    const openpete_level_ops_t* lo = openpete_mods_game_desc()->level_ops;
    if (!lo || !lo->read_level_data)
        return api_unsupported(self, UNSUP_READ_LEVEL_DATA,
                               "read_level_data", "level data");
    return openpete_mods_read_level_data(level_id, buf, cap);
}

/** @brief Set the host's texture-pack fog re-grade.
 *
 * Forwards to texture_pack_fog_shift_set; NULL scale or offset restores the
 * stock fog ladder. The setting is global to the host, not per mod.
 * @param self Unused.
 * @param scale_rgb Per-channel multiplier of the stock colour.
 * @param offset_rgb Per-channel offset in 0..255 units.
 * @return 0. */
static int api_texpack_fog_shift(openpete_mod_t* self, const float scale_rgb[3],
                                 const float offset_rgb[3]) {
    (void)self;
    texture_pack_fog_shift_set(scale_rgb, offset_rgb);
    return 0;
}

/** @brief Test whether the running game's material channel mask serves a selector channel.
 *
 * A named channel needs its bit in game_mod_desc_t.channel_mask; channel
 * -1 ("any") needs a nonempty mask. Declarative [[material]] rows and the
 * C registration entries share this one test. The harness variable
 * OPENPETE_MOD_CHANNEL_MASK (a number, base prefix honoured) is ANDed
 * into the mask, so a test can withhold a channel on a game that serves
 * every one.
 * @param channel An OP_CHAN_* value, or -1 for any channel.
 * @return 1 when served, 0 otherwise. */
static int material_channel_served(int channel) {
    uint32_t mask = openpete_mods_game_desc()->channel_mask;
    const char* env = op_envrow_get("OPENPETE_MOD_CHANNEL_MASK");
    if (env && *env) mask &= (uint32_t)strtoul(env, NULL, 0);
    if (channel < 0) return mask != 0;
    return channel < 32 && ((mask >> channel) & 1u);
}

/** @brief Refuse a C material selector whose channel the running game does not serve.
 *
 * Serves material_register, material_register_refine and
 * material_set_selector. Logs one line naming the mod, the entry, the
 * channel and the game.
 * @param self The calling mod.
 * @param call The api entry name, for the log line.
 * @param sel The selector; non-NULL.
 * @return 1 when the channel is served, 0 when the registration is refused. */
static int material_sel_channel_served(const openpete_mod_t* self,
                                       const char* call,
                                       const openpete_mod_material_selector_t* sel) {
    if (material_channel_served(sel->channel)) return 1;
    OPL_WARN_F(self ? self->log_tag : "mods", "%s: channel %d unsupported on "
               "%s - refused", call, sel->channel, game_get_id());
    return 0;
}

/** @brief Register a fragment-only material for a mod.
 *
 * The mod-facing form takes a frag shader only; vertex-stage overrides
 * stay engine-internal, so a material can reshade geometry but never move
 * it. A selector channel the game's channel mask does not serve is
 * refused, as a declarative [[material]] row on it is skipped.
 * @return the material handle, or -1 for a NULL selector, an unserved
 *         channel or a failed registration. */
static int api_material_register(openpete_mod_t* self,
                                 const openpete_mod_material_selector_t* sel,
                                 int shader) {
    if (!sel || !material_sel_channel_served(self, "material_register", sel))
        return -1;
    return openpete_mods_material_register(self, sel, -1, shader, NULL);
}

/** @brief Copy the ids of the moby classes loaded for the current level.
 *
 * Forwards to openpete_mods_moby_classes, which reports the set the last
 * tick-boundary census found and keeps the previous answer while a level is
 * loading.
 * @param self The calling mod; names it in the unsupported log line.
 * @param out Receives up to cap ids; NULL, or a cap of 0 or less, copies
 *        nothing.
 * @param cap Capacity of out in entries.
 * @return The number of ids copied, or the full class count when nothing
 *         is copied; OPENPETE_MOD_ERR_UNSUPPORTED when the game descriptor
 *         provides no moby class census. */
static int api_moby_classes(openpete_mod_t* self, uint16_t* out, int cap) {
    const openpete_moby_ops_t* mo = openpete_mods_game_desc()->moby_ops;
    if (!mo || !mo->classes_loaded)
        return api_unsupported(self, UNSUP_MOBY_CLASSES, "moby_classes",
                               "moby class census");
    return openpete_mods_moby_classes(out, cap);
}

/** @brief Read one of the game's anti-piracy scans through the descriptor's observer.
 *
 * @param self The calling mod.
 * @param key A walk key or a scanner moby's data block.
 * @param out Receives the state; its struct_size must match.
 * @return 0 when filled, -1 for a NULL or wrong-size @p out or an unseen
 *         scanner, OPENPETE_MOD_ERR_UNSUPPORTED on a game with no
 *         observer. */
static int api_antipiracy_scan(openpete_mod_t* self, uint32_t key,
                               openpete_mod_scan_t* out) {
    const game_mod_desc_t* d = openpete_mods_game_desc();
    if (!d->antipiracy_scan)
        return api_unsupported(self, UNSUP_ANTIPIRACY_SCAN, "antipiracy_scan",
                               "anti-piracy scan observer");
    if (!out || out->struct_size != (uint32_t)sizeof(openpete_mod_scan_t)) return -1;
    return d->antipiracy_scan(key, out);
}

/** @brief Register a fragment material for a mod with a per-instance refine callback.
 *
 * Like api_material_register, with the mod's refine callback attached as the
 * material's per-instance hook.
 * @param self The calling mod.
 * @param sel Face selector; NULL returns -1.
 * @param shader Fragment shader handle.
 * @param refine Per-instance callback, or NULL.
 * @return The material handle, or -1 for a NULL selector, a channel the
 *         game's channel mask does not serve, or a failed registration. */
static int api_material_register_refine(openpete_mod_t* self,
                                        const openpete_mod_material_selector_t* sel,
                                        int shader,
                                        openpete_mod_refine_fn refine) {
    if (!sel ||
        !material_sel_channel_served(self, "material_register_refine", sel))
        return -1;
    return openpete_mods_material_register(self, sel, -1, shader, refine);
}

/** @brief Retune a mod's material selector, refusing a channel the running game does not serve.
 *
 * Applies the channel test of the registration entries, so a retune can
 * no more move a material onto an unserved channel than a registration
 * can place one there; a refusal leaves the old selector in force.
 * @param self The calling mod.
 * @param material The material handle.
 * @param sel The new selector; NULL returns -1.
 * @return 0, or -1 for a NULL selector, an unserved channel, or a refusal
 *         by openpete_mods_material_set_selector. */
static int api_material_set_selector(openpete_mod_t* self, int material,
                                     const openpete_mod_material_selector_t* sel) {
    if (!sel || !material_sel_channel_served(self, "material_set_selector", sel))
        return -1;
    return openpete_mods_material_set_selector(self, material, sel);
}

/** @brief Set what a channel is drawn with (openpete_mod_api::texture_filter_set). */
static int api_texture_filter_set(openpete_mod_t* self, int channel, const char* name) {
    return openpete_mods_filters_set(&self->filters, self->log_tag, openpete_mods_hc_effect_gate(self), channel, name);
}

/* Every counted api entry that takes the calling mod, as
 * X(return type, member, implementation, refused value, parameters,
 * arguments). MOD_API_GATED below defines gate_<member> from each row: the
 * implementation runs between mod_api_enter and mod_api_leave, and a
 * refusal returns the entry's failure value (a config read its default).
 * log, ui_status and notify are variadic and gate inside their bodies;
 * guest_alloc and config_str write an out parameter on refusal and are
 * written out below; guest, guest_addr and draw_text take no mod; base,
 * call, bus_call, bus_call_to, guest and guest_addr are not counted (see
 * mod_api_enter). */
#define MOD_API_GATED_ENTRIES(X) \
    X(int, override_addr, api_override_addr, -1, (openpete_mod_t* self, uint32_t addr, openpete_mod_override_fn fn), (self, addr, fn)) \
    X(int, override_name, api_override_name, -1, (openpete_mod_t* self, const char* name, openpete_mod_override_fn fn), (self, name, fn)) \
    X(const char*, data_dir, api_data_dir, NULL, (openpete_mod_t* self), (self)) \
    X(int, register_toggle_hook, api_register_toggle_hook, -1, (openpete_mod_t* self, openpete_mod_toggle_fn fn), (self, fn)) \
    X(int, config_bool, openpete_mods_config_bool, def, (openpete_mod_t* self, const char* key, int def), (self, key, def)) \
    X(int64_t, config_int, openpete_mods_config_int, def, (openpete_mod_t* self, const char* key, int64_t def), (self, key, def)) \
    X(double, config_float, openpete_mods_config_float, def, (openpete_mod_t* self, const char* key, double def), (self, key, def)) \
    X(uint32_t, vstream_handle, api_vstream_handle, 0, (openpete_mod_t* self, uint32_t stream_vaddr), (self, stream_vaddr)) \
    X(int, register_present_hook, api_register_present_hook, -1, (openpete_mod_t* self, openpete_mod_present_fn fn), (self, fn)) \
    X(int, shader_register, openpete_mods_shader_register, -1, (openpete_mod_t* self, const char* path), (self, path)) \
    X(int, postfx_register, openpete_mods_postfx_register, -1, (openpete_mod_t* self, int frag_shader, int point, int order), (self, frag_shader, point, order)) \
    X(int, postfx_enable, openpete_mods_postfx_enable, -1, (openpete_mod_t* self, int fx, int enabled), (self, fx, enabled)) \
    X(int, postfx_set_uniforms, openpete_mods_postfx_set_uniforms, -1, (openpete_mod_t* self, int fx, const void* data, uint32_t size), (self, fx, data, size)) \
    X(int, sfx_replace, openpete_mods_sfx_replace, -1, (openpete_mod_t* self, const char* name, const void* adpcm_body, uint32_t len, uint16_t pitch), (self, name, adpcm_body, len, pitch)) \
    X(int, sfx_play, api_sfx_play, -1, (openpete_mod_t* self, const char* name, float gain), (self, name, gain)) \
    X(int, mouse_read, api_mouse_read, -1, (openpete_mod_t* self, openpete_mod_mouse_t* out), (self, out)) \
    X(int, mouse_capture, api_mouse_capture, -1, (openpete_mod_t* self, int on), (self, on)) \
    X(int, pad_read, api_pad_read, -1, (openpete_mod_t* self, uint32_t slot, openpete_mod_pad_t* out), (self, slot, out)) \
    X(int, pad_rumble, api_pad_rumble, -1, (openpete_mod_t* self, uint32_t slot, uint32_t small_byte, uint32_t large_byte), (self, slot, small_byte, large_byte)) \
    X(const char*, disc_path, api_disc_path, NULL, (openpete_mod_t* self, int want_bin), (self, want_bin)) \
    X(int, read_sector, api_read_sector, -1, (openpete_mod_t* self, const char* game, uint32_t lba, uint8_t* buf), (self, game, lba, buf)) \
    X(int, override_ovl, api_override_ovl, -1, (openpete_mod_t* self, uint32_t overlay_id, uint32_t addr, openpete_mod_override_fn fn), (self, overlay_id, addr, fn)) \
    X(const char*, game_disc_path, api_game_disc_path, NULL, (openpete_mod_t* self, const char* game, int want_bin), (self, game, want_bin)) \
    X(int, game_installed, api_game_installed, 0, (openpete_mod_t* self, const char* game), (self, game)) \
    X(int, texture_register, openpete_mods_texture_register, -1, (openpete_mod_t* self, uint16_t id, const void* rgba, int w, int h), (self, id, rgba, w, h)) \
    X(const char*, game_id, api_game_id, NULL, (openpete_mod_t* self), (self)) \
    X(int, gameplay_live, api_gameplay_live, 0, (openpete_mod_t* self, CPUState* cpu), (self, cpu)) \
    X(int, player_pose, api_player_pose, -1, (openpete_mod_t* self, CPUState* cpu, openpete_mod_pose_t* out), (self, cpu, out)) \
    X(int, level_id, api_level_id, -1, (openpete_mod_t* self, CPUState* cpu), (self, cpu)) \
    X(int, binding_down, api_binding_down, 0, (openpete_mod_t* self, const char* name), (self, name)) \
    X(int, read_level_data, api_read_level_data, -1, (openpete_mod_t* self, int level_id, void* buf, uint32_t cap), (self, level_id, buf, cap)) \
    X(int, texpack_fog_shift, api_texpack_fog_shift, -1, (openpete_mod_t* self, const float scale_rgb[3], const float offset_rgb[3]), (self, scale_rgb, offset_rgb)) \
    X(int, material_register, api_material_register, -1, (openpete_mod_t* self, const openpete_mod_material_selector_t* sel, int shader), (self, sel, shader)) \
    X(int, material_register_refine, api_material_register_refine, -1, (openpete_mod_t* self, const openpete_mod_material_selector_t* sel, int shader, openpete_mod_refine_fn refine), (self, sel, shader, refine)) \
    X(int, material_enable, openpete_mods_material_enable, -1, (openpete_mod_t* self, int material, int on), (self, material, on)) \
    X(int, material_set_params, openpete_mods_material_set_params, -1, (openpete_mod_t* self, int material, const void* block, uint32_t len), (self, material, block, len)) \
    X(int, material_set_selector, api_material_set_selector, -1, (openpete_mod_t* self, int material, const openpete_mod_material_selector_t* sel), (self, material, sel)) \
    X(int, moby_classes, api_moby_classes, -1, (openpete_mod_t* self, uint16_t* out, int cap), (self, out, cap)) \
    X(int, register_shutdown_hook, api_register_shutdown_hook, -1, (openpete_mod_t* self, openpete_mod_shutdown_fn fn), (self, fn)) \
    X(int, save_register, openpete_modsave_register, -1, (openpete_mod_t* self, uint32_t schema, openpete_mod_save_write_fn write, openpete_mod_save_read_fn read), (self, schema, write, read)) \
    X(int, antipiracy_scan, api_antipiracy_scan, -1, (openpete_mod_t* self, uint32_t key, openpete_mod_scan_t* out), (self, key, out)) \
    X(int, bus_attach, openpete_mods_bus_attach, -1, (openpete_mod_t* self, const char* bus, openpete_mod_bus_fn fn, void* user), (self, bus, fn, user)) \
    X(int, bus_members, openpete_mods_bus_members, -1, (openpete_mod_t* self, const char* bus, openpete_mod_bus_sender_t* out, int cap), (self, bus, out, cap)) \
    X(uint32_t, mod_key, openpete_mods_bus_mod_key, 0, (openpete_mod_t* self), (self)) \
    X(int, mod_info, openpete_mods_bus_mod_info, -1, (openpete_mod_t* self, uint32_t key, openpete_mod_bus_sender_t* out), (self, key, out)) \
    X(int, svc_export, openpete_mods_svc_export, -1, (openpete_mod_t* self, const char* name, uint32_t major, const void* table, uint32_t size), (self, name, major, table, size)) \
    X(const void*, svc_get, openpete_mods_svc_get, NULL, (openpete_mod_t* self, uint32_t provider_key, const char* name, uint32_t major, uint32_t min_size), (self, provider_key, name, major, min_size)) \
    X(int, svc_list, openpete_mods_svc_list, -1, (openpete_mod_t* self, const char* name, uint32_t major, uint32_t* keys_out, int cap), (self, name, major, keys_out, cap)) \
    X(int, host_control_count, openpete_mods_hc_count, -1, (openpete_mod_t* self), (self)) \
    X(int, host_control_info_at, openpete_mods_hc_info_at, -1, (openpete_mod_t* self, int i, openpete_mod_host_control_t* out), (self, i, out)) \
    X(openpete_mod_hc_t, host_control_find, openpete_mods_hc_find, -1, (openpete_mod_t* self, const char* id), (self, id)) \
    X(int, host_control_get_num, openpete_mods_hc_get_num, -1, (openpete_mod_t* self, openpete_mod_hc_t h, double* out), (self, h, out)) \
    X(int, host_control_get_str, openpete_mods_hc_get_str, -1, (openpete_mod_t* self, openpete_mod_hc_t h, char* buf, uint32_t cap), (self, h, buf, cap)) \
    X(int, host_control_set_num, openpete_mods_hc_set_num, -1, (openpete_mod_t* self, openpete_mod_hc_t h, double v), (self, h, v)) \
    X(int, host_control_set_str, openpete_mods_hc_set_str, -1, (openpete_mod_t* self, openpete_mod_hc_t h, const char* v), (self, h, v)) \
    X(int, host_control_fire, openpete_mods_hc_fire, -1, (openpete_mod_t* self, openpete_mod_hc_t h), (self, h)) \
    X(int, host_control_ready, openpete_mods_hc_ready, -1, (openpete_mod_t* self, openpete_mod_hc_t h), (self, h)) \
    X(int, host_control_token, openpete_mods_hc_token, -1, (openpete_mod_t* self, openpete_mod_hc_t h, int i, char* buf, uint32_t cap), (self, h, i, buf, cap)) \
    X(int, camlock_pose_get, openpete_mods_hc_camlock_pose_get, -1, (openpete_mod_t* self, openpete_mod_cam_pose_t* out), (self, out)) \
    X(int, camlock_pose_set, openpete_mods_hc_camlock_pose_set, -1, (openpete_mod_t* self, const openpete_mod_cam_pose_t* p), (self, p)) \
    X(int, freecam_pose_get, openpete_mods_hc_freecam_pose_get, -1, (openpete_mod_t* self, CPUState* cpu, openpete_mod_cam_pose_t* out), (self, cpu, out)) \
    X(int, freecam_pose_set, openpete_mods_hc_freecam_pose_set, -1, (openpete_mod_t* self, const openpete_mod_cam_pose_t* p), (self, p)) \
    X(int, register_host_hook, openpete_mods_hc_register_host_hook, -1, (openpete_mod_t* self, openpete_mod_host_fn fn), (self, fn)) \
    X(int, texture_filter_set, api_texture_filter_set, -1, (openpete_mod_t* self, int channel, const char* name), (self, channel, name)) \
    X(int, read_sectors, api_read_sectors, -1, (openpete_mod_t* self, const char* game, uint32_t lba, uint32_t count, uint8_t* buf), (self, game, lba, count, buf)) \
    X(const char*, prepared_dir, api_prepared_dir, NULL, (openpete_mod_t* self), (self))

/* One gate_<member> per MOD_API_GATED_ENTRIES row. */
#define MOD_API_GATED(ret, name, impl, refused, params, args)             \
    static ret gate_##name params {                                       \
        if (!mod_api_enter(self, #name)) return refused;                  \
        ret gate_rc_ = impl args;                                         \
        mod_api_leave();                                                  \
        return gate_rc_;                                                  \
    }
MOD_API_GATED_ENTRIES(MOD_API_GATED)
#undef MOD_API_GATED

/** @brief Gate guest_alloc: a refused call returns 0 and clears @p host_view.
 *
 * @param self The calling mod.
 * @param size Bytes.
 * @param align Alignment.
 * @param flags `OP_GALLOC_*`.
 * @param host_view Receives the host alias, NULL on refusal.
 * @return The guest vaddr, or 0. */
static uint32_t gate_guest_alloc(openpete_mod_t* self, uint32_t size,
                                 uint32_t align, uint32_t flags,
                                 void** host_view) {
    if (!mod_api_enter(self, "guest_alloc")) {
        if (host_view) *host_view = NULL;
        return 0;
    }
    const uint32_t va = api_guest_alloc(self, size, align, flags, host_view);
    mod_api_leave();
    return va;
}

/** @brief Gate config_str: a refused call copies the default into @p buf.
 *
 * @param self The calling mod.
 * @param key Dotted key.
 * @param def Default string.
 * @param buf Output buffer.
 * @param cap Capacity of @p buf.
 * @return 1 when the key was present, 0 when the default was copied. */
static int gate_config_str(openpete_mod_t* self, const char* key,
                           const char* def, char* buf, int cap) {
    if (!mod_api_enter(self, "config_str")) {
        if (buf && cap > 0) snprintf(buf, (size_t)cap, "%s", def ? def : "");
        return 0;
    }
    const int rc = openpete_mods_config_str(self, key, def, buf, cap);
    mod_api_leave();
    return rc;
}

/** @brief Gate guest, which takes no mod: uncounted, refused once every mod is closed.
 *
 * Every typed guest accessor calls it, so it pays one flag load instead
 * of the counted bracket. It only translates an address into guest RAM,
 * the scratchpad or the arena, which live until the process ends, so no
 * teardown can overlap a call in progress.
 * @param vaddr Guest vaddr.
 * @return The host pointer, or NULL. */
static void* gate_guest(uint32_t vaddr) {
    if (mod_api_is_closed(NULL)) { mod_api_refused(NULL, "guest"); return NULL; }
    return api_guest(vaddr);
}

/** @brief Gate guest_addr, which takes no mod: uncounted like gate_guest, refused once every mod is closed.
 *
 * @param host Host pointer.
 * @return The guest vaddr, or 0. */
static uint32_t gate_guest_addr(const void* host) {
    if (mod_api_is_closed(NULL)) { mod_api_refused(NULL, "guest_addr"); return 0; }
    return api_guest_addr(host);
}

/** @brief Gate draw_text, which takes no mod: refused once every mod is closed.
 *
 * @param x Overlay x.
 * @param y Overlay y.
 * @param cap_h Cap height.
 * @param rgb Tint.
 * @param str Text. */
static void gate_draw_text(float x, float y, float cap_h, uint32_t rgb,
                           const char* str) {
    if (!mod_api_enter(NULL, "draw_text")) return;
    openpete_mods_draw_text(x, y, cap_h, rgb, str);
    mod_api_leave();
}

/** @brief Gate base: uncounted, since the continuation may park the fiber; refused once every mod is closed.
 *
 * @param cpu Guest CPU. */
static void gate_base(CPUState* cpu) {
    if (mod_api_is_closed(NULL)) { mod_api_refused(NULL, "base"); return; }
    openpete_mods_base(cpu);
}

/** @brief Gate call: uncounted, since the callee may park the fiber; refused once every mod is closed.
 *
 * @param cpu Guest CPU.
 * @param addr Guest function address. */
static void gate_call(CPUState* cpu, uint32_t addr) {
    if (mod_api_is_closed(NULL)) { mod_api_refused(NULL, "call"); return; }
    api_call_addr(cpu, addr);
}

/** @brief Gate bus_call: uncounted, since a handler's api->call may park the fiber; refused once the caller's api is closed.
 *
 * @param self The calling mod.
 * @param cpu Guest CPU.
 * @param bus Bus name.
 * @param msg_addr Message address.
 * @param size Message length.
 * @return The walk's result, or -1 when closed. */
static int gate_bus_call(openpete_mod_t* self, CPUState* cpu, const char* bus,
                         uint32_t msg_addr, uint32_t size) {
    if (mod_api_is_closed(self)) { mod_api_refused(self, "bus_call"); return -1; }
    return openpete_mods_bus_call(self, cpu, bus, msg_addr, size);
}

/** @brief Gate bus_call_to: uncounted like gate_bus_call, refused once the caller's api is closed.
 *
 * @param self The calling mod.
 * @param cpu Guest CPU.
 * @param bus Bus name.
 * @param mod_key The target's key.
 * @param msg_addr Message address.
 * @param size Message length.
 * @return The handler's result, or -1 when closed. */
static int gate_bus_call_to(openpete_mod_t* self, CPUState* cpu, const char* bus,
                            uint32_t mod_key, uint32_t msg_addr, uint32_t size) {
    if (mod_api_is_closed(self)) { mod_api_refused(self, "bus_call_to"); return -1; }
    return openpete_mods_bus_call_to(self, cpu, bus, mod_key, msg_addr, size);
}

/* Every entry routes through a gate, so a refusal after the exit pass
 * holds for each one. */
#define MOD_API_ROW(ret, name, impl, refused, params, args) .name = gate_##name,
static const openpete_mod_api_t s_api = {
    .api_version   = OPENPETE_MOD_API_VERSION,
    .base          = gate_base,
    .call          = gate_call,
    .guest         = gate_guest,
    .guest_addr    = gate_guest_addr,
    .guest_alloc   = gate_guest_alloc,
    .log           = api_log,
    .ui_status     = api_ui_status,
    .notify        = api_notify,
    .config_str    = gate_config_str,
    .draw_text     = gate_draw_text,
    .bus_call      = gate_bus_call,
    .bus_call_to   = gate_bus_call_to,
    MOD_API_GATED_ENTRIES(MOD_API_ROW)
};
#undef MOD_API_ROW

/* ---- discovery / manifest / build / load --------------------------- */

/** @brief Return a path's modification time, the loader's existence probe.
 *
 * @return st_mtime, or (time_t)-1 when stat fails. */
static time_t file_mtime(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return (time_t)-1;
    return st.st_mtime;
}

/** @brief Read an optional [[level]] count key in 0..max.
 *
 * Absent returns -1, which keeps that table on its stock row. A value
 * outside 0..max is refused with an error naming the key and returns -1
 * rather than truncating: a wrapped write would show a number the author
 * never typed.
 * @return the value, or -1 when absent or out of range. */
static int level_count_key(toml_table_t* lt, const char* key, int max,
                           const char* path, const char* name) {
    toml_datum_t d = toml_int_in(lt, key);
    if (!d.ok) return -1;
    if (d.u.i < 0 || d.u.i > max) {
        OPL_ERROR_F("mods", "%s: [[level]] \"%s\": %s = %lld is outside "
                    "0..%d - ignored", path, name, key,
                    (long long)d.u.i, max);
        return -1;
    }
    return (int)d.u.i;
}

/** @brief Fill an identity from a manifest id string and api datum, as parse_mod_header stores them.
 *
 * @param out The identity.
 * @param id The manifest id.
 * @param api The [mod] api datum. */
static void identity_of(mod_identity_t* out, const char* id, toml_datum_t api) {
    snprintf(out->id, sizeof out->id, "%s", id);
    out->id_long = strlen(id) >= sizeof out->id;
    out->api_pin = (api.ok && api.u.i > 0) ? (uint32_t)api.u.i : 0u;
}

/** @brief Report, with an error line, a manifest identity that differs from a running mod's.
 *
 * The id names the mod's key, its interned id and every registration's
 * owner, and the api pin decides a keyless mod's load verdict, so neither
 * may change within a session.
 * @param expect The running mod's identity.
 * @param now The manifest's identity.
 * @param path Manifest path for the log line.
 * @return 1 when it differs, else 0. */
static int identity_differs(const mod_identity_t* expect,
                            const mod_identity_t* now, const char* path) {
    if (strcmp(now->id, expect->id) != 0 || now->id_long != expect->id_long) {
        OPL_ERROR_F("mods", "%s: reload refused - the manifest id changed from "
                    "\"%s\" to \"%s\"; a mod's id is fixed for the session, "
                    "restart to apply it", path, expect->id, now->id);
        return 1;
    }
    if (now->api_pin != expect->api_pin) {
        OPL_ERROR_F("mods", "%s: reload refused - the manifest api pin changed "
                    "from %u to %u; restart to apply it", path,
                    expect->api_pin, now->api_pin);
        return 1;
    }
    return 0;
}

/** @brief Read only a manifest's identity ([mod] id and api), version and whether it has a [prepare] block, for a hot reload's pre-check and the search for copies.
 *
 * @param mod_dir Mod directory.
 * @param out The identity.
 * @param version Receives the version; may be NULL.
 * @param version_cap Size of @p version.
 * @return 0, or -1 when mod.toml does not open or parse or has no id, or no
 *         version when @p version is given: parse_mod_header refuses it. */
static int manifest_identity(const char* mod_dir, mod_identity_t* out,
                             char* version, size_t version_cap) {
    char path[MOD_PATH_MAX + 16];
    snprintf(path, sizeof path, "%s/mod.toml", mod_dir);
    FILE* fp = fopen(path, "r");
    if (!fp) return -1;
    char errbuf[256];
    toml_table_t* root = toml_parse_file(fp, errbuf, sizeof errbuf);
    fclose(fp);
    if (!root) return -1;
    int rc = -1;
    toml_table_t* t = toml_table_in(root, "mod");
    toml_datum_t id = t ? toml_string_in(t, "id") : (toml_datum_t){0};
    if (id.ok) {
        identity_of(out, id.u.s, toml_int_in(t, "api"));
        out->prepares = toml_key_exists(root, "prepare");
        free(id.u.s);
        toml_datum_t ver = toml_string_in(t, "version");
        if (version && ver.ok) snprintf(version, version_cap, "%s", ver.u.s);
        rc = version && !ver.ok ? -1 : 0;
        if (ver.ok) free(ver.u.s);
    }
    toml_free(root);
    return rc;
}

/** @brief Refuse a hot reload's manifest header whose identity differs from the running mod's, freeing the id and version strings.
 *
 * @param expect The running mod's identity, or NULL (not a reload).
 * @param id The [mod] id datum.
 * @param ver The [mod] version datum.
 * @param api The [mod] api datum.
 * @param path Manifest path for the log line.
 * @return 1 when refused (both strings freed), else 0. */
static int header_identity_refused(const mod_identity_t* expect, toml_datum_t id,
                                   toml_datum_t ver, toml_datum_t api,
                                   const char* path) {
    if (!expect || !id.ok || !ver.ok) return 0;
    mod_identity_t now;
    identity_of(&now, id.u.s, api);
    if (!identity_differs(expect, &now, path)) return 0;
    free(id.u.s);
    free(ver.u.s);
    return 1;
}

/** @brief Read a two-valued [mod] declaration (state, runahead) into its one-letter code.
 *
 * An absent key leaves @p out unchanged; an unknown value logs an error
 * naming the two accepted values and leaves it unchanged, since a wrong
 * claim corrupts timelines and must not parse quietly.
 * @param t The [mod] table.
 * @param key The key.
 * @param a The first accepted value.
 * @param ca Its code.
 * @param b The second accepted value.
 * @param cb Its code.
 * @param id Mod id for the log line.
 * @param out The declaration field. */
static void parse_decl(toml_table_t* t, const char* key, const char* a, char ca,
                       const char* b, char cb, const char* id, char* out) {
    toml_datum_t d = toml_string_in(t, key);
    if (!d.ok) return;
    if (strcmp(d.u.s, a) == 0) *out = ca;
    else if (strcmp(d.u.s, b) == 0) *out = cb;
    else OPL_ERROR_F("mods", "%s: unknown %s = \"%s\" (want \"%s\" or \"%s\") - ignored",
                     id, key, d.u.s, a, b);
    free(d.u.s);
}

/** @brief Parse the [mod] table: identity, the api floor, and the declarations that gate savestate, rewind and runahead.
 *
 * id and version are required; name defaults to the id; dir and log_tag
 * are filled. api is the minimum mod API the mod needs: source mods
 * recompile against the current SDK and the api struct is append-only, so
 * only an api above OPENPETE_MOD_API_VERSION refuses. It is stored as
 * api_pin, which selects the overlay-window override rules (MOD_API_SCOPED). sim_mutative stays
 * -1 when absent so mod_is_mutative decides; the obsolete sim_neutral key,
 * of inverted sense, is honoured with a warning when sim_mutative is
 * absent. state ("none" or "rebuildable") and runahead ("pure" or
 * "host-fx") set state_decl and ra_decl; an unknown value logs an error
 * and leaves the declaration unset.
 * id_long records an id of MOD_ID_MAX bytes or more, which id[] cuts.
 * With @p expect (a hot reload), an id or api pin other than the running
 * mod's is refused before anything is written.
 * @param t The [mod] table.
 * @param mod The mod being parsed.
 * @param mod_dir The mod directory.
 * @param path Manifest path for log lines.
 * @param expect The identity a hot reload keeps, or NULL.
 * @return 0, or -1 when id or version is missing, the id cannot be a
 *         file name (openpete_mod_id_valid), the api is newer than the engine's, or
 *         the identity differs from @p expect. */
static int parse_mod_header(toml_table_t* t, struct openpete_mod* mod,
                            const char* mod_dir, const char* path,
                            const mod_identity_t* expect) {
    toml_datum_t id = toml_string_in(t, "id");
    toml_datum_t ver = toml_string_in(t, "version");
    toml_datum_t api = toml_int_in(t, "api");
    if (header_identity_refused(expect, id, ver, api, path)) return -1;
    if (!id.ok || !ver.ok || !openpete_mod_id_valid(id.u.s)) {
        if (id.ok && ver.ok)
            OPL_ERROR_F("mods", "%s: [mod] id \"%s\" cannot be a file name "
                        "(no / \\ < > : \" | ? *, control bytes, \"..\", leading "
                        "dot, trailing dot or space, or device name) - disabled",
                        path, id.u.s);
        else
            OPL_ERROR_F("mods", "%s: [mod] requires id and version", path);
        if (id.ok) free(id.u.s);
        if (ver.ok) free(ver.u.s);
        return -1;
    }
    /* The api struct is append-only, and source mods recompile against
     * the CURRENT staged SDK regardless - so the manifest pin is the
     * MINIMUM api the mod's calls need, not an exact build match. Only
     * a mod needing a newer engine refuses. */
    if (api.ok && api.u.i > (int64_t)OPENPETE_MOD_API_VERSION) {
        OPL_ERROR_F("mods", "%s: mod \"%s\" needs api %lld, engine has %u - "
                    "disabled", path, id.u.s, (long long)api.u.i,
                    OPENPETE_MOD_API_VERSION);
        free(id.u.s);
        free(ver.u.s);
        return -1;
    }
    snprintf(mod->id, sizeof mod->id, "%s", id.u.s);
    mod->id_long = strlen(id.u.s) >= sizeof mod->id;
    snprintf(mod->version, sizeof mod->version, "%s", ver.u.s);
    mod->api_pin = (api.ok && api.u.i > 0) ? (uint32_t)api.u.i : 0u;
    snprintf(mod->dir, sizeof mod->dir, "%s", mod_dir);
    snprintf(mod->log_tag, sizeof mod->log_tag, "mod:%s", mod->id);
    free(id.u.s);
    free(ver.u.s);
    {   /* Display name for menus; ids stay the stable identity. */
        toml_datum_t nm = toml_string_in(t, "name");
        if (nm.ok) {
            snprintf(mod->name, sizeof mod->name, "%s", nm.u.s);
            free(nm.u.s);
        }
        if (!mod->name[0])
            snprintf(mod->name, sizeof mod->name, "%s", mod->id);
    }
    /* sim_mutative: does this mod write guest RAM? Undeclared leaves it
     * to mod_is_mutative(), which can prove the answer for a mod that
     * ships no code and claims no level. */
    toml_datum_t sm = toml_bool_in(t, "sim_mutative");
    mod->sim_mutative = sm.ok ? (sm.u.b ? 1 : 0) : -1;
    /* The key was once spelled sim_neutral, with the opposite sense.
     * Honour it with a warning rather than ignoring it: silently
     * dropping the old spelling would move a mod into the save modset
     * tag without anyone noticing. */
    toml_datum_t sn = toml_bool_in(t, "sim_neutral");
    if (sn.ok) {
        OPL_WARN_F("mods", "%s: sim_neutral is obsolete - write "
                   "sim_mutative = %s instead (the sense is inverted)",
                   mod->id, sn.u.b ? "false" : "true");
        if (!sm.ok) mod->sim_mutative = sn.u.b ? 0 : 1;
    }
    /* State + runahead declarations (savestate/rewind/runahead gates).
     * state: "none" (no host state derived from guest history) or
     * "rebuildable" (host state re-derives from guest RAM within a
     * tick). runahead: "pure" (tick hooks touch guest state only) or
     * "host-fx" (host side effects the engine suppresses during
     * speculative ticks). Unknown values are an error: a wrong claim
     * here corrupts timelines, so it must not parse quietly. */
    parse_decl(t, "state", "none", 'n', "rebuildable", 'r', mod->id, &mod->state_decl);
    parse_decl(t, "runahead", "pure", 'p', "host-fx", 'h', mod->id, &mod->ra_decl);
    return 0;
}

/** @brief Parse the [mod] deps array of mod ids into the mod's dependency rows.
 *
 * Non-string elements are ignored. openpete_mods_init topo-sorts on these
 * rows so a dependency's entry runs before its dependents'; a missing or
 * cyclic dependency disables the mod with an error.
 * @param t The [mod] table.
 * @param mod The mod being parsed. */
static void parse_deps(toml_table_t* t, struct openpete_mod* mod) {
    toml_array_t* deps = toml_array_in(t, "deps");
    if (!deps) return;
    if (!mod->deps.elem_size)
        mod_fvec_init(&mod->deps, sizeof(mod_dep_t), MOD_DEPS_INIT,
                      NULL, 0);
    int n = toml_array_nelem(deps);
    for (int i = 0; i < n; i++) {
        toml_datum_t d = toml_string_at(deps, i);
        if (!d.ok) continue;
        mod_dep_t* slot = (mod_dep_t*)mod_fvec_push(&mod->deps);
        if (slot) snprintf(slot->id, MOD_ID_MAX, "%s", d.u.s);
        free(d.u.s);
        if (!slot) break;
    }
}

/** @brief Add the ids one manifest key names to a mod's game list.
 *
 * The key is one id or an array of ids; non-string elements are ignored.
 * An id that names no registered game is kept, with a warning: as a
 * required game it refuses the mod, since no library disc supplies it.
 * @param t The [mod] table.
 * @param key "requires_games" or "optional_games".
 * @param required 1 for requires_games.
 * @param l The list the ids are added to.
 * @param mod_id The mod id, for log lines. */
static void parse_game_key(toml_table_t* t, const char* key, int required,
                           mod_game_list_t* l, const char* mod_id) {
    toml_array_t* a = toml_array_in(t, key);
    toml_datum_t one = a ? (toml_datum_t){0} : toml_string_in(t, key);
    const int n = a ? toml_array_nelem(a) : (one.ok ? 1 : 0);
    for (int i = 0; i < n; i++) {
        toml_datum_t d = a ? toml_string_at(a, i) : one;
        if (!d.ok) continue;
        if (!openpete_game_registered(d.u.s))
            OPL_WARN_F("mods", "%s: %s names \"%s\", which is no game this "
                       "build knows", mod_id, key, d.u.s);
        if (mod_game_list_add(l, d.u.s, required) < 0)
            OPL_ERROR_F("mods", "%s: %s \"%s\" not added (an id is at most "
                        "%d bytes, and a mod names at most %d games)",
                        mod_id, key, d.u.s, MOD_GAME_ID_MAX - 1, MOD_GAMES_MAX);
        free(d.u.s);
    }
}

/** @brief Parse [mod] requires_games and optional_games into a game list, replacing its rows.
 *
 * @param t The [mod] table.
 * @param l The list.
 * @param mod_id The mod id, for log lines. */
static void parse_games(toml_table_t* t, mod_game_list_t* l, const char* mod_id) {
    memset(l, 0, sizeof *l);
    parse_game_key(t, "requires_games", 1, l, mod_id);
    parse_game_key(t, "optional_games", 0, l, mod_id);
}

/** @brief Parse the [[binding]] tables (name, key, optional purpose) into the mod's binding rows.
 *
 * A table missing name or key is skipped with an error. The rows make
 * host-key use visible: mod_register_key_defaults registers them with the
 * keymap, openpete_mods_init warns when two loaded mods resolve to the same
 * effective key (reads are non-exclusive), and a [keys.mod.<id>] config
 * row rebinds one without editing the mod.
 * @param root The manifest root table.
 * @param mod The mod being parsed.
 * @param path Manifest path for log lines. */
static void parse_bindings(toml_table_t* root, struct openpete_mod* mod,
                           const char* path) {
    toml_array_t* binds = toml_array_in(root, "binding");
    if (!binds) return;
    if (!mod->bindings.elem_size)
        mod_fvec_init(&mod->bindings, sizeof(mod_binding_t),
                      MOD_BINDINGS_INIT, NULL, 0);
    int n = toml_array_nelem(binds);
    for (int i = 0; i < n; i++) {
        toml_table_t* b = toml_table_at(binds, i);
        if (!b) continue;
        toml_datum_t bn = toml_string_in(b, "name");
        toml_datum_t bk = toml_string_in(b, "key");
        toml_datum_t bp = toml_string_in(b, "purpose");
        if (bn.ok && bk.ok) {
            mod_binding_t* mb =
                (mod_binding_t*)mod_fvec_push(&mod->bindings);
            if (mb) {
                snprintf(mb->name, sizeof mb->name, "%s", bn.u.s);
                snprintf(mb->key, sizeof mb->key, "%s", bk.u.s);
                snprintf(mb->purpose, sizeof mb->purpose, "%s",
                         bp.ok ? bp.u.s : "");
            }
        } else {
            OPL_ERROR_F("mods", "%s: [[binding]] needs name and key", path);
        }
        if (bn.ok) free(bn.u.s);
        if (bk.ok) free(bk.u.s);
        if (bp.ok) free(bp.u.s);
    }
}

/** @brief Read the default key of a [[config]] table in the row's own type.
 *
 * A float row also accepts an integer default. A missing or mistyped
 * default leaves the row's default unchanged.
 * @param c The [[config]] table.
 * @param r The row, whose type is already set. */
static void parse_config_default(toml_table_t* c, mod_cfg_row_t* r) {
    toml_datum_t d;
    switch (r->type) {
    case 'b':
        if ((d = toml_bool_in(c, "default")).ok) r->def_i = d.u.b ? 1 : 0;
        break;
    case 'i':
        if ((d = toml_int_in(c, "default")).ok) r->def_i = d.u.i;
        break;
    case 'd':
        if ((d = toml_double_in(c, "default")).ok) r->def_d = d.u.d;
        else if ((d = toml_int_in(c, "default")).ok)
            r->def_d = (double)d.u.i;
        break;
    case 's':
        if ((d = toml_string_in(c, "default")).ok) {
            snprintf(r->def_s, sizeof r->def_s, "%s", d.u.s);
            free(d.u.s);
        }
        break;
    default: break;
    }
}

/** @brief Copy an optional string key of a [[config]] table into a fixed buffer, truncating; an absent key leaves the buffer as it was.
 * @param c The table.
 * @param key The key.
 * @param out The buffer.
 * @param cap Its capacity. */
static void cfg_string_in(toml_table_t* c, const char* key, char* out, size_t cap) {
    toml_datum_t d = toml_string_in(c, key);
    if (!d.ok) return;
    snprintf(out, cap, "%s", d.u.s);
    free(d.u.s);
}

/** @brief Parse one [[config]] table into a schema row.
 *
 * key and type are required; type is bool, int, float or string. label,
 * group, help, numeric min and max, the default, and for a string row an
 * items list are optional.
 * @param c The [[config]] table.
 * @param r The row to fill.
 * @param path Manifest path for log lines.
 * @return 0, or -1 after an error line when key or type is missing or the
 *         type is unknown. */
static int parse_config_row(toml_table_t* c, mod_cfg_row_t* r,
                            const char* path) {
    toml_datum_t ck = toml_string_in(c, "key");
    toml_datum_t ct = toml_string_in(c, "type");
    if (!ck.ok || !ct.ok) {
        OPL_ERROR_F("mods", "%s: [[config]] needs key and type", path);
        if (ck.ok) free(ck.u.s);
        if (ct.ok) free(ct.u.s);
        return -1;
    }
    char type = 0;
    if (strcmp(ct.u.s, "bool") == 0)        type = 'b';
    else if (strcmp(ct.u.s, "int") == 0)    type = 'i';
    else if (strcmp(ct.u.s, "float") == 0)  type = 'd';
    else if (strcmp(ct.u.s, "string") == 0) type = 's';
    if (!type) {
        OPL_ERROR_F("mods", "%s: [[config]] \"%s\": unknown type \"%s\"",
                    path, ck.u.s, ct.u.s);
        free(ck.u.s);
        free(ct.u.s);
        return -1;
    }
    snprintf(r->key, sizeof r->key, "%s", ck.u.s);
    r->type = type;
    free(ck.u.s);
    free(ct.u.s);
    toml_datum_t d;
    cfg_string_in(c, "label", r->label, sizeof r->label);
    cfg_string_in(c, "group", r->group, sizeof r->group);
    cfg_string_in(c, "help", r->help, sizeof r->help);
    if ((d = toml_double_in(c, "min")).ok) r->min = d.u.d;
    if ((d = toml_double_in(c, "max")).ok) r->max = d.u.d;
    if ((d = toml_bool_in(c, "secret")).ok) r->secret = d.u.b != 0;
    parse_config_default(c, r);
    toml_array_t* it = toml_array_in(c, "items");
    if (it && type == 's') {
        mod_fvec_init(&r->items, sizeof(mod_cfg_item_t),
                      MOD_CFG_ITEMS_INIT, NULL, 0);
        int ni = toml_array_nelem(it);
        for (int k = 0; k < ni; k++) {
            toml_datum_t iv = toml_string_at(it, k);
            if (!iv.ok) continue;
            mod_cfg_item_t* slot =
                (mod_cfg_item_t*)mod_fvec_push(&r->items);
            if (slot) snprintf(slot->s, sizeof slot->s, "%s", iv.u.s);
            free(iv.u.s);
            if (!slot) break;
        }
    }
    return 0;
}

/** @brief Parse the [[config]] schema rows that the Mods panel renders.
 *
 * Each table goes through parse_config_row; a row it refuses is dropped
 * after its error line rather than guessed at. Logs the row count when
 * nonzero.
 * @param root The manifest root table.
 * @param mod The mod being parsed.
 * @param path Manifest path for log lines. */
static void parse_config(toml_table_t* root, struct openpete_mod* mod,
                         const char* path) {
    toml_array_t* cfgs = toml_array_in(root, "config");
    if (!cfgs) return;
    if (!mod->cfg_rows.elem_size)
        mod_fvec_init(&mod->cfg_rows, sizeof(mod_cfg_row_t),
                      MOD_CFG_ROWS_INIT, NULL, 0);
    int n = toml_array_nelem(cfgs);
    for (int i = 0; i < n; i++) {
        toml_table_t* c = toml_table_at(cfgs, i);
        if (!c) continue;
        mod_cfg_row_t* r = (mod_cfg_row_t*)mod_fvec_push(&mod->cfg_rows);
        if (!r) {
            OPL_ERROR_F("mods", "%s: config row allocation failed", path);
            break;
        }
        if (parse_config_row(c, r, path) != 0)
            mod_fvec_truncate(&mod->cfg_rows,
                              mod_fvec_count(&mod->cfg_rows) - 1);
    }
    if (mod_cfg_count(mod))
        OPL_INFO_F("mods", "%s: %d config schema row(s)", mod->id,
                   mod_cfg_count(mod));
}

/** @brief Parse the [[level]] tables, declarative custom levels, into the mod's level rows.
 *
 * name, files and donor are required; a table missing one is skipped with
 * an error. replace, music and title are optional. dragons, gems and eggs
 * are bounded by the guest tables' element types (u_char, short, u_char)
 * and read -1 when absent or out of range (level_count_key).
 * @param root The manifest root table.
 * @param mod The mod being parsed.
 * @param path Manifest path for log lines. */
static void parse_levels(toml_table_t* root, struct openpete_mod* mod,
                         const char* path) {
    toml_array_t* la = toml_array_in(root, "level");
    if (!la) return;
    if (!mod->levels.elem_size)
        mod_fvec_init(&mod->levels, sizeof(mod_level_row_t),
                      MOD_LEVELS_INIT, NULL, 0);
    int nl = toml_array_nelem(la);
    for (int i = 0; i < nl; i++) {
        toml_table_t* lt = toml_table_at(la, i);
        if (!lt) continue;
        toml_datum_t ln = toml_string_in(lt, "name");
        toml_datum_t lf = toml_string_in(lt, "files");
        toml_datum_t ld = toml_string_in(lt, "donor");
        toml_datum_t lr = toml_bool_in(lt, "replace");
        toml_datum_t lm = toml_string_in(lt, "music");
        toml_datum_t lti = toml_string_in(lt, "title");
        if (ln.ok && lf.ok && ld.ok) {
            mod_level_row_t* L =
                (mod_level_row_t*)mod_fvec_push(&mod->levels);
            if (L) {
                snprintf(L->name, sizeof L->name, "%s", ln.u.s);
                snprintf(L->files, sizeof L->files, "%s", lf.u.s);
                snprintf(L->donor, sizeof L->donor, "%s", ld.u.s);
                L->replace = lr.ok && lr.u.b;
                snprintf(L->music, sizeof L->music, "%s",
                         lm.ok ? lm.u.s : "");
                snprintf(L->title, sizeof L->title, "%s",
                         lti.ok ? lti.u.s : "");
                /* Bounds are the guest tables' own element types:
                 * u_char, short, u_char. */
                L->dragons = level_count_key(lt, "dragons", 255, path,
                                             ln.u.s);
                L->gems    = level_count_key(lt, "gems", 32767, path,
                                             ln.u.s);
                L->eggs    = level_count_key(lt, "eggs", 255, path,
                                             ln.u.s);
            }
        } else {
            OPL_ERROR_F("mods", "%s: [[level]] needs name, files and "
                        "donor - skipped", path);
        }
        if (ln.ok) free(ln.u.s);
        if (lf.ok) free(lf.u.s);
        if (ld.ok) free(ld.u.s);
        if (lm.ok) free(lm.u.s);
        if (lti.ok) free(lti.u.s);
    }
}

/** @brief Parse a [[material]] row's params list, the floats handed to its shader as a uniform block.
 *
 * Integer elements are accepted and converted. An absent list returns 0
 * and leaves the row's params unchanged.
 * @param mt The [[material]] table.
 * @param r The row to fill.
 * @param path Manifest path for log lines.
 * @return 0, or -1 after an error line when the list holds more than
 *         MOD_MATERIAL_PARAMS_MAX elements or an element is not a
 *         number. */
static int parse_material_params(toml_table_t* mt, mod_material_row_t* r,
                                 const char* path) {
    toml_array_t* pa = mod_mat_array_in(mt, MOD_MAT_KEY_PARAMS);
    if (!pa) return 0;
    int np = toml_array_nelem(pa);
    if (np > MOD_MATERIAL_PARAMS_MAX) {
        OPL_ERROR_F("mods", "%s: [[material]] params has %d floats, max "
                    "%d - skipped", path, np, MOD_MATERIAL_PARAMS_MAX);
        return -1;
    }
    for (int k = 0; k < np; k++) {
        toml_datum_t pv = toml_double_at(pa, k);
        if (pv.ok) { r->params[k] = (float)pv.u.d; continue; }
        toml_datum_t iv = toml_int_at(pa, k);   /* TOML keeps 1 and 1.0 distinct */
        if (!iv.ok) {
            OPL_ERROR_F("mods", "%s: [[material]] params[%d] is not a "
                        "number - skipped", path, k);
            return -1;
        }
        r->params[k] = (float)iv.u.i;
    }
    r->n_params = np;
    return 0;
}

/** @brief Parse the flag keys of one [[material]] row into its OP_SEL_* flags.
 *
 * tier ("hp" or "lp"), textured and env_anim narrow and mirror the C
 * flags exactly; an absent tier, textured or env_anim narrows nothing.
 * env_anim = false adds OP_SEL_ENV_STATIC on a mod pinned at
 * MOD_API_ENV_STATIC or later and narrows nothing below it. exclusive =
 * true adds OP_SEL_EXCLUSIVE on a mod pinned at MOD_API_COMPOSE or later
 * and is ignored below it, as an unknown key is.
 * @param mt The [[material]] table.
 * @param r The row to fill.
 * @param api_pin The mod's manifest api pin.
 * @param path Manifest path for log lines.
 * @return 0, or -1 after an error line when tier names a value the engine does not know. */
static int parse_material_flags(toml_table_t* mt, mod_material_row_t* r, int api_pin,
                                const char* path) {
    toml_datum_t d;
    if ((d = mod_mat_string_in(mt, MOD_MAT_KEY_TIER)).ok) {
        int bad = 0;
        if (strcmp(d.u.s, "hp") == 0)      r->flags |= OP_SEL_HP_TIER;
        else if (strcmp(d.u.s, "lp") == 0) r->flags |= OP_SEL_LP_TIER;
        else {
            OPL_ERROR_F("mods", "%s: [[material]] tier must be \"hp\" or "
                        "\"lp\" (got \"%s\") - skipped", path, d.u.s);
            bad = 1;
        }
        free(d.u.s);
        if (bad) return -1;
    }
    if ((d = mod_mat_bool_in(mt, MOD_MAT_KEY_TEXTURED)).ok)
        r->flags |= d.u.b ? OP_SEL_TEXTURED : OP_SEL_UNTEXTURED;
    if ((d = mod_mat_bool_in(mt, MOD_MAT_KEY_ENV_ANIM)).ok) {
        if (d.u.b)                                r->flags |= OP_SEL_ENV_ANIM;
        else if (api_pin >= MOD_API_ENV_STATIC)   r->flags |= OP_SEL_ENV_STATIC;
    }
    if (api_pin >= MOD_API_COMPOSE && (d = mod_mat_bool_in(mt, MOD_MAT_KEY_EXCLUSIVE)).ok && d.u.b)
        r->flags |= OP_SEL_EXCLUSIVE;
    return 0;
}

/** @brief Parse the narrowing selector keys of one [[material]] row.
 *
 * channel (by name, through mod_channel_from_name), ident, class,
 * texture, level and enabled set the row's fields; the flag keys go
 * through parse_material_flags. A key of the wrong TOML type is ignored.
 * @param mt The [[material]] table.
 * @param r The row to fill.
 * @param api_pin The mod's manifest api pin.
 * @param path Manifest path for log lines.
 * @return 0, or -1 after an error line when channel or tier names a value
 *         the engine does not know. */
static int parse_material_selector(toml_table_t* mt, mod_material_row_t* r, int api_pin,
                                   const char* path) {
    toml_datum_t d;
    if ((d = mod_mat_string_in(mt, MOD_MAT_KEY_CHANNEL)).ok) {
        r->channel = mod_channel_from_name(d.u.s);
        int bad = r->channel == -2;
        if (bad)
            OPL_ERROR_F("mods", "%s: [[material]] unknown channel \"%s\" "
                        "- skipped", path, d.u.s);
        free(d.u.s);
        if (bad) return -1;
    }
    if ((d = mod_mat_int_in(mt, MOD_MAT_KEY_IDENT)).ok)   r->ident      = (int)d.u.i;
    if ((d = mod_mat_int_in(mt, MOD_MAT_KEY_CLASS)).ok)   r->moby_class = (int)d.u.i;
    if ((d = mod_mat_int_in(mt, MOD_MAT_KEY_TEXTURE)).ok) r->texture    = (int)d.u.i;
    if ((d = mod_mat_int_in(mt, MOD_MAT_KEY_LEVEL)).ok)   r->level      = (int)d.u.i;
    if ((d = mod_mat_bool_in(mt, MOD_MAT_KEY_ENABLED)).ok) r->enabled   = d.u.b ? 1 : 0;
    return parse_material_flags(mt, r, api_pin, path);
}

/** @brief Test whether a [[material]] row's game key selects the running game.
 *
 * The key is one id or an array of ids, matched exactly; an absent key
 * selects every game the mod loads on. A row for another game is logged
 * and dropped.
 * @param mt The [[material]] table.
 * @param path Manifest path for log lines.
 * @param row Row index, for log lines.
 * @return 1 when the row applies to this game, 0 otherwise. */
static int material_row_selects_game(toml_table_t* mt, const char* path,
                                     int row) {
    const char* game = mods_build_game();
    toml_array_t* ga = mod_mat_array_in(mt, MOD_MAT_KEY_GAME);
    int match = 0;
    if (ga) {
        for (int i = 0; i < toml_array_nelem(ga); i++) {
            toml_datum_t d = toml_string_at(ga, i);
            if (!d.ok) continue;
            if (strcmp(d.u.s, game) == 0) match = 1;
            free(d.u.s);
        }
    } else {
        toml_datum_t d = mod_mat_string_in(mt, MOD_MAT_KEY_GAME);
        if (!d.ok) return 1;
        match = strcmp(d.u.s, game) == 0;
        free(d.u.s);
    }
    if (!match)
        OPL_INFO_F("mods", "%s: [[material]] row %d targets other games - "
                   "skipped (this is %s)", path, row, game);
    return match;
}

/** @brief Test whether the running game's material channel mask serves a row's channel.
 *
 * Applies material_channel_served, the test the C registration entries
 * share. A row the game cannot serve is logged, naming the game, and
 * dropped; the rest of the mod loads.
 * @param r The parsed row.
 * @param path Manifest path for log lines.
 * @param row Row index, for log lines.
 * @return 1 when the row's channel is served, 0 otherwise. */
static int material_row_channel_served(const mod_material_row_t* r,
                                       const char* path, int row) {
    const int served = material_channel_served(r->channel);
    if (!served)
        OPL_WARN_F("mods", "%s: [[material]] row %d: channel %d unsupported "
                   "on %s - skipped", path, row, r->channel, game_get_id());
    return served;
}

/** @brief Warn about one [[material]] key the engine does not know; the row is used without it (mod_mat_unknown_fn).
 *
 * @param user The mod being parsed.
 * @param row The first row the key stands in.
 * @param key The key as written.
 * @param nearest The key it was probably meant as, or NULL. */
static void material_key_unknown(void* user, int row, const char* key, const char* nearest) {
    const struct openpete_mod* mod = (const struct openpete_mod*)user;
    OPL_WARN_F("mods", "%s: [[material]] row %d: unknown key \"%s\"%s%s%s - ignored", mod->id, row, key,
               nearest ? " (did you mean \"" : "", nearest ? nearest : "", nearest ? "\"?)" : "");
}

/** @brief Parse the [[material]] tables, declarative reshade rows that need no C, into the mod's material rows.
 *
 * A row needs frag or vert. Selector fields default to -1 (match any) and
 * enabled to 1. An unknown channel or tier spelling refuses the row
 * instead of defaulting: a typo that widened the selection would repaint
 * geometry the author did not select, and a selector never matches wider
 * than written. A row whose game key excludes the running game, or whose
 * channel the game's channel mask does not serve, is logged and skipped.
 * A key no row has (mod_mat_keys.h) is ignored; each is named once, unless
 * the load parses the manifest again (keys_only).
 * Logs the row count when nonzero.
 * @param root The manifest root table.
 * @param mod The mod being parsed.
 * @param path Manifest path for log lines. */
static void parse_materials(toml_table_t* root, struct openpete_mod* mod,
                            const char* path) {
    toml_array_t* ma = toml_array_in(root, "material");
    if (!ma) return;
    if (!mod->keys_only) mod_mat_keys_unknown(ma, material_key_unknown, mod);
    if (!mod->mat_rows.elem_size)
        mod_fvec_init(&mod->mat_rows, sizeof(mod_material_row_t),
                      MOD_MATERIAL_ROWS_INIT, NULL, 0);
    int nm = toml_array_nelem(ma);
    for (int i = 0; i < nm; i++) {
        toml_table_t* mt = toml_table_at(ma, i);
        if (!mt) continue;
        mod_material_row_t r;
        memset(&r, 0, sizeof r);
        r.channel = r.ident = r.moby_class = r.texture = r.level = -1;
        r.enabled = 1;

        toml_datum_t d;
        if ((d = mod_mat_string_in(mt, MOD_MAT_KEY_FRAG)).ok) {
            snprintf(r.frag, sizeof r.frag, "%s", d.u.s); free(d.u.s);
        }
        if ((d = mod_mat_string_in(mt, MOD_MAT_KEY_VERT)).ok) {
            snprintf(r.vert, sizeof r.vert, "%s", d.u.s); free(d.u.s);
        }
        if (!r.frag[0] && !r.vert[0]) {
            OPL_ERROR_F("mods", "%s: [[material]] needs frag (or vert) - "
                        "skipped", path);
            continue;
        }
        if (!material_row_selects_game(mt, path, i)) continue;
        if (parse_material_selector(mt, &r, (int)mod->api_pin, path) != 0) continue;
        if (!material_row_channel_served(&r, path, i)) continue;
        if (parse_material_params(mt, &r, path) != 0) continue;
        mod_material_row_t* slot =
            (mod_material_row_t*)mod_fvec_push(&mod->mat_rows);
        if (!slot) {
            OPL_ERROR_F("mods", "%s: material row allocation failed", path);
            break;
        }
        *slot = r;
    }
    if (mod_mat_count(mod))
        OPL_INFO_F("mods", "%s: %d declarative material row(s)", mod->id,
                   mod_mat_count(mod));
}

/* Per-mod row tables, counted across the population. The census node
 * cannot live in the tables themselves: every mod owns a copy of the
 * struct, and the pending-to-live copy would duplicate the node while
 * the list still pointed at the pending slot. */
static mod_fixed s_census_deps, s_census_bindings, s_census_cfg_rows,
                 s_census_cfg_items, s_census_mat_rows, s_census_levels;

/** @brief Record a parsed mod's row-table sizes in the process-wide census counters.
 *
 * Notes the count and capacity of the dependency, binding, config,
 * material and level tables, and the widest choice list of any config
 * row. The counters are armed on the first call. */
static void mod_rows_census(const struct openpete_mod* mod) {
    static int armed;
    if (!armed) {
        armed = 1;
        mod_fixed_init(&s_census_deps, "mod_deps", MOD_DEPS_INIT, 0);
        mod_fixed_init(&s_census_bindings, "mod_bindings",
                       MOD_BINDINGS_INIT, 0);
        mod_fixed_init(&s_census_cfg_rows, "mod_cfg_rows",
                       MOD_CFG_ROWS_INIT, 0);
        mod_fixed_init(&s_census_cfg_items, "mod_cfg_items",
                       MOD_CFG_ITEMS_INIT, 0);
        mod_fixed_init(&s_census_mat_rows, "mod_material_rows",
                       MOD_MATERIAL_ROWS_INIT, 0);
        mod_fixed_init(&s_census_levels, "mod_levels", MOD_LEVELS_INIT, 0);
    }
    mod_fixed_note(&s_census_deps, mod_fvec_count(&mod->deps),
                   mod->deps.cap);
    mod_fixed_note(&s_census_bindings, mod_fvec_count(&mod->bindings),
                   mod->bindings.cap);
    mod_fixed_note(&s_census_cfg_rows, mod_fvec_count(&mod->cfg_rows),
                   mod->cfg_rows.cap);
    mod_fixed_note(&s_census_mat_rows, mod_fvec_count(&mod->mat_rows),
                   mod->mat_rows.cap);
    mod_fixed_note(&s_census_levels, mod_fvec_count(&mod->levels),
                   mod->levels.cap);
    /* The widest choice list any one row carries. */
    for (int i = 0; i < mod_cfg_count(mod); i++) {
        const mod_cfg_row_t* r = mod_cfg_at(mod, i);
        mod_fixed_note(&s_census_cfg_items, mod_fvec_count(&r->items),
                       r->items.cap);
    }
}

/** @brief Push the names of one [prepare] array, refusing a value that is no list of names.
 * @param t The [prepare] table.
 * @param key The key.
 * @param kind What its names are.
 * @param mod The mod being parsed.
 * @param path The manifest's path, for the log.
 * @return 1 when the key is present, 0 when it is absent, -1 when it is refused. */
static int parse_prepare_names(toml_table_t* t, const char* key, mod_prep_row_kind_t kind,
                               struct openpete_mod* mod, const char* path) {
    if (!toml_key_exists(t, key)) return 0;
    toml_array_t* a = toml_array_in(t, key);
    for (int i = 0; a && i < toml_array_nelem(a); i++) {
        toml_datum_t d = toml_string_at(a, i);
        mod_prep_row_t row = { .kind = kind };
        const int fits = d.ok && d.u.s[0] && strlen(d.u.s) < sizeof row.text;
        if (fits) snprintf(row.text, sizeof row.text, "%s", d.u.s);
        if (d.ok) free(d.u.s);
        mod_prep_row_t* slot = fits ? (mod_prep_row_t*)mod_fvec_push(&mod->prep_rows) : NULL;
        if (!slot) {
            a = NULL;
            break;
        }
        *slot = row;
    }
    if (a && (toml_array_nelem(a) > 0 || kind != MOD_PREP_ROW_FILE)) return 1;
    OPL_ERROR_F("mods", "%s: [prepare] %s is no list of names - disabled", path, key);
    return -1;
}

/** @brief Refuse a [prepare] disc that is neither the running game's nor listed as a game the mod uses.
 * @return 0, or -1, logged. */
static int parse_prepare_discs(const struct openpete_mod* mod, const char* path) {
    for (size_t i = 0; i < mod_fvec_count(&mod->prep_rows); i++) {
        const mod_prep_row_t* r = (const mod_prep_row_t*)mod_fvec_at(&mod->prep_rows, i);
        if (r->kind != MOD_PREP_ROW_DISC ||
            mod_games_route(&mod->games, game_get_id(), r->text) != MOD_DISC_UNLISTED)
            continue;
        OPL_ERROR_F("mods", "%s: [prepare] discs names \"%s\", which is neither the running game nor in "
                    "requires_games or optional_games - disabled", path, r->text);
        return -1;
    }
    return 0;
}

/** @brief Refuse a [prepare] key nobody reads: under a misspelt name an input would be missing from the key.
 * @return 0, or -1, logged. */
static int parse_prepare_unknown(toml_table_t* t, const char* path) {
    static const char* const known[] = { "version", "files", "config", "discs", "required", "verify" };
    for (int i = 0; toml_key_in(t, i); i++) {
        size_t k = 0;
        while (k < sizeof known / sizeof known[0] && strcmp(known[k], toml_key_in(t, i)) != 0) k++;
        if (k < sizeof known / sizeof known[0]) continue;
        OPL_ERROR_F("mods", "%s: [prepare] has no key \"%s\" - disabled", path, toml_key_in(t, i));
        return -1;
    }
    return 0;
}

/** @brief Parse the [prepare] block: version, files, config, discs, required, verify.
 *
 * Without `files` the step's sources are every file under src/, and without
 * `discs` it reads the running game's disc. A value of the wrong type refuses
 * the mod, since its key would not cover what the author meant, and so does
 * an `api` that an engine without prepare steps would accept.
 * @param root The manifest root table.
 * @param mod The mod being parsed, its games read.
 * @param path The manifest's path, for the log.
 * @return 0, or -1 when the mod is refused. */
static int parse_prepare(toml_table_t* root, struct openpete_mod* mod, const char* path) {
    mod->prep_declared = 0;
    toml_table_t* t = toml_table_in(root, "prepare");
    if (!t && !toml_key_exists(root, "prepare")) return 0;
    if (!t) {
        OPL_ERROR_F("mods", "%s: prepare is one table, written [prepare] - disabled", path);
        return -1;
    }
    if (mod->api_pin < MOD_API_PREPARE) {
        OPL_ERROR_F("mods", "%s: a [prepare] block needs api = %d or higher in [mod] - disabled", path, MOD_API_PREPARE);
        return -1;
    }
    if (!mod->prep_rows.elem_size)
        mod_fvec_init(&mod->prep_rows, sizeof(mod_prep_row_t), MOD_PREP_ROWS_INIT, NULL, 0);
    const toml_datum_t ver = toml_int_in(t, "version"), req = toml_bool_in(t, "required"),
                       verify = toml_bool_in(t, "verify");
    const struct { const char* key; int ok; } typed[] = {
        { "version", ver.ok }, { "required", req.ok }, { "verify", verify.ok } };
    for (int i = 0; i < 3; i++) {
        if (typed[i].ok || !toml_key_exists(t, typed[i].key)) continue;
        OPL_ERROR_F("mods", "%s: [prepare] %s has the wrong type - disabled", path, typed[i].key);
        return -1;
    }
    if (parse_prepare_unknown(t, path) != 0) return -1;
    const int files = parse_prepare_names(t, "files", MOD_PREP_ROW_FILE, mod, path);
    const int config = parse_prepare_names(t, "config", MOD_PREP_ROW_CONFIG, mod, path);
    const int discs = parse_prepare_names(t, "discs", MOD_PREP_ROW_DISC, mod, path);
    if (files < 0 || config < 0 || discs < 0 || parse_prepare_discs(mod, path) != 0) return -1;
    if (discs == 0) {
        mod_prep_row_t* row = (mod_prep_row_t*)mod_fvec_push(&mod->prep_rows);
        if (!row) return -1;
        row->kind = MOD_PREP_ROW_DISC;
        snprintf(row->text, sizeof row->text, "%s", game_get_id());
    }
    mod->prep_version = ver.ok ? ver.u.i : 1;
    mod->prep_optional = req.ok && !req.u.b;
    mod->prep_verify = verify.ok && verify.u.b;
    mod->prep_declared = 1;
    s_files_moved = 1;
    return 0;
}

/** @brief Parse <mod_dir>/mod.toml into a mod record.
 *
 * Reads the [mod] header, then the dependency, binding, config, level,
 * material and filter tables, and records the sizes of all but the last in
 * the census. A failure after
 * the header can leave rows already pushed into @p mod; the caller
 * releases them with mod_rows_free.
 * @param mod_dir Mod directory.
 * @param mod Zeroed record to fill.
 * @param expect The identity a hot reload keeps, or NULL.
 * @return 0 on success, -1 when mod.toml does not open (silently), does
 *         not parse, has no [mod] table, or has an invalid or too-new
 *         header, or one whose identity differs from @p expect. */
static int parse_manifest(const char* mod_dir, struct openpete_mod* mod,
                          const mod_identity_t* expect) {
    char path[MOD_PATH_MAX];
    snprintf(path, sizeof path, "%s/mod.toml", mod_dir);
    FILE* fp = fopen(path, "r");
    if (!fp) return -1;

    char errbuf[256];
    toml_table_t* root = toml_parse_file(fp, errbuf, sizeof errbuf);
    fclose(fp);
    if (!root) {
        OPL_ERROR_F("mods", "%s: TOML parse error: %s", path, errbuf);
        return -1;
    }

    int rc = -1;
    toml_table_t* t = toml_table_in(root, "mod");
    if (!t) {
        OPL_ERROR_F("mods", "%s: missing [mod] table", path);
        goto out;
    }
    if (parse_mod_header(t, mod, mod_dir, path, expect) != 0) goto out;
    parse_deps(t, mod);
    parse_games(t, &mod->games, mod->id);
    parse_bindings(root, mod, path);
    parse_config(root, mod, path);
    parse_levels(root, mod, path);
    parse_materials(root, mod, path);
    if (parse_prepare(root, mod, path) != 0) goto out;
    openpete_mods_filters_read(&mod->filters, root, mod->name, mod->id, mod->keys_only ? NULL : path);
    mod_rows_census(mod);
    rc = 0;
out:
    toml_free(root);
    return rc;
}

/** @brief Feed a file's contents into a SHA-256 context.
 *
 * @return 0, or -1 when the file does not open. */
static int hash_file(openpete_sha256_ctx* c, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0)
        openpete_sha256_update(c, buf, got);
    fclose(f);
    return 0;
}

/** @brief qsort comparator ordering mod_src_t rows by path with strcmp.
 *
 * Sorting the sources makes the build key independent of readdir order,
 * which is filesystem-dependent. */
static int cmp_src(const void* a, const void* b) {
    return strcmp(((const mod_src_t*)a)->path, ((const mod_src_t*)b)->path);
}


/** @brief Resolve the compiler for mod builds into @p cc.
 *
 * Order: env OPENPETE_MOD_CC; the bundled toolchain the distribution
 * package stages next to the exe
 * (recomp/tools/llvm-mingw/bin/x86_64-w64-mingw32-clang.exe on Windows,
 * recomp/tools/clang/bin/clang elsewhere); env OPENPETE_CC; then, on
 * POSIX only, env CC or cc. On Windows with none of the first three,
 * @p cc is the empty string and callers fall back to a prebuilt object.
 * @param cc Output buffer.
 * @param cap Size of @p cc. */
static void mods_resolve_cc(char* cc, size_t cap) {
    const char* env = op_envrow_get("OPENPETE_MOD_CC");
    if (env && env[0]) {
        snprintf(cc, cap, "%s", env);
        return;
    }
    {
        const char* base = SDL_GetBasePath(); /* trailing sep, SDL-owned */
#ifdef _WIN32
        static const char* const rel = "recomp/tools/llvm-mingw/bin/"
                                       "x86_64-w64-mingw32-clang.exe";
#else
        static const char* const rel = "recomp/tools/clang/bin/clang";
#endif
        char bundled[MOD_PATH_MAX];
        snprintf(bundled, sizeof bundled, "%s%s", base ? base : "./", rel);
        if (file_mtime(bundled) != (time_t)-1) {
            snprintf(cc, cap, "%s", bundled);
            return;
        }
    }
    env = openpete_config_env("OPENPETE_CC");
    if (env && env[0]) {
        snprintf(cc, cap, "%s", env);
        return;
    }
#ifdef _WIN32
    cc[0] = '\0';
#else
    env = getenv("CC");
    snprintf(cc, cap, "%s", env && env[0] ? env : "cc");
#endif
}

/** @brief Return the first line of the resolved mod compiler's --version output, probed once per process.
 *
 * sdk_prefix folds it into every build key, so a toolchain change, or a
 * stamp written on a machine with a different compiler, invalidates the
 * cache instead of reusing an object another compiler built. With no
 * compiler resolved or a failed probe it is the empty string, and the key
 * covers the API version, the SDK and the sources only.
 * @return The identity string, owned by the function. */
static const char* mods_cc_identity(void) {
    static int  s_probed = 0;
    static char s_identity[256];
    if (s_probed) return s_identity;
    s_probed = 1;
    char cc[MOD_PATH_MAX];
    mods_resolve_cc(cc, sizeof cc);
    if (!cc[0]) return s_identity;
    const char* argv[] = { cc, "--version", NULL };
    char out[1024];
    if (openpete_host_spawn_argv(argv, NULL, out, sizeof out) < 0) return s_identity;
    out[strcspn(out, "\r\n")] = '\0';
    snprintf(s_identity, sizeof s_identity, "%.*s", (int)sizeof s_identity - 1, out);
    return s_identity;
}

/** The bundled toolchain's mod sysroot (scripts/setup_linux_clang.sh),
 *  resolved beside the mod compiler once per process. */
typedef struct {
    int  ok;                    /**< 1 when both inputs exist. */
    char isystem[MOD_PATH_MAX + 32];  /**< <tree>/sysroot/include. */
    char builtins[MOD_PATH_MAX + 64]; /**< <tree>/sysroot/lib/libclang_rt.builtins.a. */
    char stamp[512];            /**< sysroot/STAMP's first line: the pins. */
} mod_cc_sysroot_t;

/** @brief Return the mod sysroot that sits beside the resolved compiler, probed once per process.
 *
 * The bundled Linux toolchain carries glibc and Linux uapi headers in
 * <tree>/sysroot/include and the compiler-rt builtins archive in
 * <tree>/sysroot/lib, where <tree> is the parent of the compiler's bin/
 * directory. When both exist the mod compile line reads no header,
 * crt object or library from the host (mod_compile). A compiler named
 * without a directory, or one whose tree has no sysroot (a system
 * compiler), leaves ok = 0 and the compile line unchanged. Always ok = 0
 * on Windows, whose llvm-mingw toolchain carries its own CRT.
 * @return The cached result, owned by the function; not thread-safe. */
static const mod_cc_sysroot_t* mods_cc_sysroot(void) {
    static int              s_probed = 0;
    static mod_cc_sysroot_t s_sys;
    if (s_probed) return &s_sys;
    s_probed = 1;
#ifndef _WIN32
    char cc[MOD_PATH_MAX];
    mods_resolve_cc(cc, sizeof cc);
    char* slash = strrchr(cc, '/');
    if (!slash) return &s_sys;
    *slash = '\0'; /* cc now names its bin/ directory */
    char probe[MOD_PATH_MAX + 48];
    snprintf(s_sys.isystem, sizeof s_sys.isystem, "%s/../sysroot/include", cc);
    snprintf(s_sys.builtins, sizeof s_sys.builtins,
             "%s/../sysroot/lib/libclang_rt.builtins.a", cc);
    snprintf(probe, sizeof probe, "%s/stdio.h", s_sys.isystem);
    if (file_mtime(probe) == (time_t)-1 ||
        file_mtime(s_sys.builtins) == (time_t)-1)
        return &s_sys;
    snprintf(probe, sizeof probe, "%s/../sysroot/STAMP", cc);
    FILE* f = fopen(probe, "rb");
    if (f) {
        if (!fgets(s_sys.stamp, sizeof s_sys.stamp, f)) s_sys.stamp[0] = '\0';
        fclose(f);
    }
    s_sys.ok = 1;
#endif
    return &s_sys;
}

/* The flags a compiler with a sysroot (mods_cc_sysroot) adds after
 * mod_cc_flags: no host header directory (the sysroot's goes in with
 * -isystem), no crt objects and no default libraries. The object then
 * carries no DT_NEEDED; its libc and libm references bind at dlopen to
 * the process, which already holds both, and the compiler runtime comes
 * from the builtins archive appended after the sources. */
static const char* const mod_cc_sysroot_flags[] = {
    "-nostdlibinc", "-nostdlib", "-nostartfiles",
};
#define MOD_CC_SYSROOT_FLAG_COUNT \
    (sizeof mod_cc_sysroot_flags / sizeof mod_cc_sysroot_flags[0])

/* Census only: the list is freed as soon as it has been used, so a
 * named vec would be gone from the list by the exit report. One
 * process-global counter carries the population's high-water. */
static mod_fixed s_census_srcs;

/** @brief List <mod_dir>/src/<n>.c as a vec of mod_src_t, sorted by path.
 *
 * Non-recursive; the sort makes the compile line independent of directory
 * order. A row that cannot be allocated ends the listing early with the
 * rows gathered so far. The result is quiet when src/ is absent, since the
 * callers decide whether that is a binary-only mod, an assets-only mod, or
 * an error.
 * @param mod_dir Mod directory.
 * @param out Vec to fill; initialised only when src/ opens, so the caller
 *        passes a zeroed vec and releases it with mod_fvec_free.
 * @return The number of sources, 0 when src/ holds no .c file, or -1 when
 *         there is no src/ directory. */
static int mod_list_srcs(const char* mod_dir, mod_fvec* out) {
    char src_dir[MOD_PATH_MAX];
    snprintf(src_dir, sizeof src_dir, "%s/src", mod_dir);
    DIR* d = opendir(src_dir);
    if (!d) return -1;
    mod_fvec_init(out, sizeof(mod_src_t), MOD_SRCS_INIT, NULL, 0);
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        size_t len = strlen(e->d_name);
        if (len < 3 || strcmp(e->d_name + len - 2, ".c") != 0) continue;
        char path[sizeof ((mod_src_t*)0)->path];
        if (snprintf(path, sizeof path, "%s/%s", src_dir, e->d_name) >= (int)sizeof path) {
            OPL_ERROR_F("mods", "%s/%s: source path exceeds %zu bytes - not compiled",
                        src_dir, e->d_name, sizeof path - 1);
            continue;
        }
        mod_src_t* slot = (mod_src_t*)mod_fvec_push(out);
        if (!slot) break;
        memcpy(slot->path, path, sizeof path);
    }
    closedir(d);
    /* The sources reach the compiler in this order, so it must not
     * depend on the directory's. */
    size_t n = mod_fvec_count(out);
    if (n > 1)
        qsort(mod_fvec_data(out), n, sizeof(mod_src_t), cmp_src);
    static int census_armed;
    if (!census_armed) {
        census_armed = 1;
        mod_fixed_init(&s_census_srcs, "mod_srcs", MOD_SRCS_INIT, 0);
    }
    mod_fixed_note(&s_census_srcs, n, out->cap);
    return (int)n;
}

/** @brief Return the path of source row i of a mod_list_srcs vec.
 *
 * @param v Vec filled by mod_list_srcs.
 * @param i Row index below the count; not range-checked.
 * @return The path, stored in the row. */
static const char* src_path(const mod_fvec* v, int i) {
    return ((const mod_src_t*)mod_fvec_at(v, (size_t)i))->path;
}

/* CONTENT-HASH build key: api version + compiler identity + game id +
 * compile flags + SDK file bytes (each from the directory it resolves in) + every file
 * under src/ + the files of the dependency list (mod_deps.h). mtime churn (git checkout, cp, zip
 * re-extract) never changes it; an SDK regen, api bump, toolchain swap,
 * or real source edit always does. Returns 0 with key_out filled, -1 if
 * the mod has no compilable sources. */
/* The SDK half of the build key is the same for every mod and is the
 * large half - a few hundred KB of generated headers against a few KB of
 * mod source - so it is hashed once per round and the digest state is
 * cloned per mod. The byte stream fed to the hash is unchanged, so the
 * keys, and every stamp already on disk, are identical to hashing it
 * per mod. The hot-reload watch drops the prefix before each poll round
 * so an SDK edit is still noticed. */
static openpete_sha256_ctx s_sdk_prefix;
static char                s_sdk_prefix_dir[MOD_PATH_MAX];
static char                s_sdk_prefix_game[32];
static int                 s_sdk_prefix_ok = 0;
static uint64_t            s_sdk_prefix_stamp;

/* The compile line's flags between the compiler and the include paths.
 * sdk_prefix hashes them into every build key, so a flag change rebuilds
 * every stamped mod. Windows: one dllexport in a mod source would turn off
 * the MinGW linker's export of every global, and with it
 * openpete_mod_entry, openpete_mod_abi and openpete_mod_game;
 * --export-all-symbols keeps them all. Elsewhere _GNU_SOURCE makes glibc's
 * headers declare its extensions (RTLD_DEFAULT, dladdr). */
static const char* const mod_cc_flags[] = {
    "-shared",
#ifndef _WIN32
    "-fPIC", "-D_GNU_SOURCE",
#else
    "-Wl,--export-all-symbols",
#endif
    "-O2", "-g", "-fno-strict-aliasing", "-Wall", "-Wundef",
};
#define MOD_CC_FLAG_COUNT (sizeof mod_cc_flags / sizeof mod_cc_flags[0])

/* The path remaps mod_compile adds after mod_cc_flags, in this order, as
 * templates: `<cwd>`, `<toolchain>`, `<sdk>` and `<mod>` stand for the
 * working directory the compiler inherits, the compiler's install tree,
 * the SDK directory and the mod's directory, and `<id>` for the mod id.
 * They keep every absolute path of the machine out of the object (DWARF
 * names and DW_AT_comp_dir, __FILE__), so the module a bug report ships
 * holds no home path. GCC and clang apply the last remap that matches, so
 * the most specific directory comes last. The working directory is
 * remapped rather than named with -fdebug-compilation-dir, which GCC does
 * not accept. sdk_prefix hashes the templates, not the paths: an object
 * built under the remaps does not depend on where the directories are (an
 * AppImage mounts its tree at a new path every launch). */
static const char* const mod_cc_map_templates[] = {
    "-ffile-prefix-map=<cwd>=.",
    "-ffile-prefix-map=<toolchain>=toolchain",
    "-ffile-prefix-map=<sdk>=sdk",
    "-ffile-prefix-map=<mod>=mods/<id>",
};
#define MOD_CC_MAP_COUNT (sizeof mod_cc_map_templates / sizeof mod_cc_map_templates[0])

static const char* const sdk_inputs[] = {
    "openpete_mod_api.h", "openpete_mod_prepare.h", "openpete_mod_ui.h", "openpete_sdk_symbols.h",
    "openpete_sdk_wrappers.h", "psx_runtime.h",
    "openpete_game_structs.h", "openpete_game.h",
    "openpete_mod_abi.c",
    "openpete_imgui.h", "openpete_imgui_table.h",
    "openpete_imgui_macros.h", "dcimgui.h", "imconfig.h",
};
#define SDK_INPUT_COUNT (sizeof sdk_inputs / sizeof sdk_inputs[0])

/** @brief Resolve an SDK file the way a mod's compile line does: the running game's directory before the SDK root.
 *
 * The compile line passes `-I <sdk>/games/<game-id>` before `-I <sdk>`,
 * so a file present in both resolves to the per-game copy.
 * @param sdk_dir The staged SDK root.
 * @param name File name.
 * @param out Receives the resolved path (the root path when the file is
 *        in neither); truncated to @p cap.
 * @param cap Size of @p out.
 * @return 1 when the file resolved in the per-game directory, else 0. */
static int sdk_input_path(const char* sdk_dir, const char* name, char* out,
                          size_t cap) {
    struct stat st;
    snprintf(out, cap, "%s/games/%s/%s", sdk_dir, mods_build_game(), name);
    if (stat(out, &st) == 0) return 1;
    snprintf(out, cap, "%s/%s", sdk_dir, name);
    return 0;
}

/** @brief Fold the mtime and size of every SDK build-key input into one FNV-1a-style number.
 *
 * The digest decides a build key; this stamp only decides whether
 * sdk_prefix_recheck drops the cached digest. Each input is stat()ed
 * where sdk_input_path resolves it; a missing input folds as 0.
 * @param sdk_dir The staged SDK directory.
 * @return The stamp. */
static uint64_t sdk_prefix_stamp(const char* sdk_dir) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < SDK_INPUT_COUNT; i++) {
        char p[MOD_PATH_MAX];
        uint64_t v = (uint64_t)sdk_input_path(sdk_dir, sdk_inputs[i], p,
                                              sizeof p);
        struct stat st;
        if (stat(p, &st) == 0)
            v += (uint64_t)st.st_mtime * 1000003ull + (uint64_t)st.st_size;
        h = (h ^ v) * 1099511628211ull;
    }
    return h;
}

/** @brief Drop the cached SDK prefix digest when the SDK directory, the game or the stamp of its inputs changed.
 *
 * The hot-reload poll calls it on the sim thread every 64 ticks, where
 * stat()ing the inputs is far cheaper than rehashing their bytes. No-op
 * when no prefix is cached.
 * @param sdk_dir The staged SDK directory. */
static void sdk_prefix_recheck(const char* sdk_dir) {
    if (!s_sdk_prefix_ok) return;
    if (strcmp(s_sdk_prefix_dir, sdk_dir) != 0 ||
        strcmp(s_sdk_prefix_game, mods_build_game()) != 0 ||
        sdk_prefix_stamp(sdk_dir) != s_sdk_prefix_stamp)
        s_sdk_prefix_ok = 0;
}

/** @brief Return the SHA-256 state that every mod's build key starts from.
 *
 * Hashes the API version, the compiler identity, the running game's id,
 * the compile line's fixed flags (mod_cc_flags) and path-remap templates (mod_cc_map_templates), with a compiler sysroot its flags and the pins in its STAMP, then for each file of sdk_inputs in order the directory it resolves in
 * (sdk_input_path: per-game or root) and its bytes; an absent file
 * contributes its resolution byte only. The state is cached per (SDK
 * directory, game id) until sdk_prefix_recheck drops it, and callers
 * copy it before feeding a mod's sources.
 * @param sdk_dir The staged SDK directory.
 * @return The cached state, owned by the function; not thread-safe. */
static const openpete_sha256_ctx* sdk_prefix(const char* sdk_dir) {
    const char* game = mods_build_game();
    if (s_sdk_prefix_ok && strcmp(s_sdk_prefix_dir, sdk_dir) == 0 &&
        strcmp(s_sdk_prefix_game, game) == 0)
        return &s_sdk_prefix;
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    const unsigned api_ver = OPENPETE_MOD_API_VERSION;
    openpete_sha256_update(&hc, &api_ver, sizeof api_ver);
    {
        const char* ident = mods_cc_identity();
        openpete_sha256_update(&hc, ident, strlen(ident));
    }
    openpete_sha256_update(&hc, game, strlen(game) + 1);
    for (size_t i = 0; i < MOD_CC_FLAG_COUNT; i++)
        openpete_sha256_update(&hc, mod_cc_flags[i],
                               strlen(mod_cc_flags[i]) + 1);
    for (size_t i = 0; i < MOD_CC_MAP_COUNT; i++)
        openpete_sha256_update(&hc, mod_cc_map_templates[i],
                               strlen(mod_cc_map_templates[i]) + 1);
    {
        /* The sysroot's pins, not its path: an AppImage mounts at a new
         * path every launch, and the key must not change with it. */
        const mod_cc_sysroot_t* sys = mods_cc_sysroot();
        if (sys->ok) {
            for (size_t i = 0; i < MOD_CC_SYSROOT_FLAG_COUNT; i++)
                openpete_sha256_update(&hc, mod_cc_sysroot_flags[i],
                                       strlen(mod_cc_sysroot_flags[i]) + 1);
            openpete_sha256_update(&hc, sys->stamp, strlen(sys->stamp) + 1);
        }
    }
    for (size_t i = 0; i < SDK_INPUT_COUNT; i++) {
        char p[MOD_PATH_MAX];
        const uint8_t per_game =
            (uint8_t)sdk_input_path(sdk_dir, sdk_inputs[i], p, sizeof p);
        openpete_sha256_update(&hc, &per_game, 1);
        (void)hash_file(&hc, p); /* absent file = stable no-op */
    }
    s_sdk_prefix = hc;
    snprintf(s_sdk_prefix_dir, sizeof s_sdk_prefix_dir, "%s", sdk_dir);
    snprintf(s_sdk_prefix_game, sizeof s_sdk_prefix_game, "%s", game);
    s_sdk_prefix_stamp = sdk_prefix_stamp(sdk_dir);
    s_sdk_prefix_ok = 1;
    return &s_sdk_prefix;
}

/* Stamp suffixes: MOD_STAMP_OK holds the build key and the size of the
 * cached object (mod_object.h), MOD_STAMP_FAIL the build key whose compile
 * the compiler rejected. MOD_DEPS_LIST names the files the sources read
 * (mod_deps.h) when they were last given to the compiler. */
#define MOD_STAMP_OK   ".hash"
#define MOD_STAMP_FAIL ".fail"
#define MOD_DEPS_LIST  ".deps"
/* A mod directory, the game id, the mod id and a suffix. */
#define MOD_STAMP_PATH_MAX (MOD_PATH_MAX + 128)

/** @brief Format the path of a mod's build-key stamp or dependency list, <mod_dir>/.build/<game-id>/<id> plus @p suffix.
 *
 * @param suffix MOD_STAMP_OK, MOD_STAMP_FAIL or MOD_DEPS_LIST.
 * @param out Output buffer; the path is truncated to @p cap.
 * @param cap Size of @p out. */
static void mod_stamp_path(const char* mod_dir, const char* id,
                           const char* suffix, char* out, size_t cap) {
    snprintf(out, cap, "%s/.build/%s/%s%s", mod_dir, mods_build_game(), id,
             suffix);
}

/** @brief Start a mod's build key: the SDK prefix, then every file under src/.
 *
 * @param mod_dir Mod directory holding src/.
 * @param sdk_dir SDK directory whose headers enter the prefix hash.
 * @param hc Receives the state. */
static void mod_key_begin(const char* mod_dir, const char* sdk_dir, openpete_sha256_ctx* hc) {
    *hc = *sdk_prefix(sdk_dir);
    openpete_mod_src_hash(mod_dir, hc);
}

/** @brief Finish a mod's build key with the files its dependency list names.
 *
 * Without a list the key covers the SDK and src/ alone.
 * @param hc mod_key_begin's state; spent by the call.
 * @param key_out Receives 64 hex digits and a NUL. */
static void mod_key_end(openpete_sha256_ctx* hc, const char* mod_dir, const char* id, char key_out[65]) {
    char deps_path[MOD_STAMP_PATH_MAX];
    mod_stamp_path(mod_dir, id, MOD_DEPS_LIST, deps_path, sizeof deps_path);
    (void)openpete_mod_deps_hash(deps_path, mod_dir, hc);
    uint8_t digest[32];
    openpete_sha256_final(hc, digest);
    openpete_sha256_hex(digest, key_out);
}

/** @brief Hash a mod's compile inputs into the hex build key of its compiled object.
 *
 * The key covers the SDK prefix hash of sdk_dir, every file under src/ and
 * every file of the dependency list the last compile left
 * (mod_deps.h), so a change to any of them alters it and
 * a config-only change does not. The result is compared with the stamp
 * beside the cached object to decide whether to recompile.
 * @param mod_dir Mod directory holding src/.
 * @param id The mod id, which names the dependency list.
 * @param sdk_dir SDK directory whose headers enter the prefix hash.
 * @param key_out Receives 64 hex digits and a NUL; untouched on failure.
 * @return 0, or -1 when the mod has no source files. */
static int mod_compute_key(const char* mod_dir, const char* id,
                           const char* sdk_dir, char key_out[65]) {
    mod_fvec srcs;
    memset(&srcs, 0, sizeof srcs);
    const int n_srcs = mod_list_srcs(mod_dir, &srcs);
    if (n_srcs > 0) {
        openpete_sha256_ctx hc;
        mod_key_begin(mod_dir, sdk_dir, &hc);
        mod_key_end(&hc, mod_dir, id, key_out);
    }
    mod_fvec_free(&srcs);
    return n_srcs > 0 ? 0 : -1;
}

/** @brief Hash a mod's config.toml into a hex key for the hot-reload watch.
 *
 * Config is not a compile input, so its key is tracked apart from
 * mod_compute_key and a config-only change reloads the mod against the
 * cached object. An absent file yields the key "-".
 * @return 0 always. */
static int config_compute_key(const char* mod_dir, char key_out[65]) {
    char p[MOD_PATH_MAX + 16];
    snprintf(p, sizeof p, "%s/config.toml", mod_dir);
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    if (hash_file(&hc, p) != 0) {
        snprintf(key_out, 65, "-");   /* no config file */
        return 0;
    }
    uint8_t digest[32];
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, key_out);
    return 0;
}

/** @brief Read a mod's stamp file.
 *
 * @param suffix MOD_STAMP_OK or MOD_STAMP_FAIL.
 * @param out Receives the content; an empty key when the file does not open. */
static void mod_read_stamp(const char* mod_dir, const char* id,
                           const char* suffix, openpete_mod_stamp_t* out) {
    char stamp_path[MOD_STAMP_PATH_MAX];
    mod_stamp_path(mod_dir, id, suffix, stamp_path, sizeof stamp_path);
    openpete_mod_stamp_read(stamp_path, out);
}

/** @brief Classify a mod's cached object for the running game against a build key.
 *
 * An object with no dependency list beside it is not current: its key says
 * nothing about the headers it was built from.
 * @return openpete_mod_object_state of `.build/<game-id>/<id>` plus the
 *         platform object extension and `.build/<game-id>/<id>.hash`;
 *         MOD_OBJECT_UNPROVEN for a current object without a list, and
 *         MOD_OBJECT_STALE when the object's path does not fit. */
static openpete_mod_object_state_t mod_key_state(const char* mod_dir, const char* id,
                                                 const char* key) {
    char so_path[MOD_PATH_MAX], stamp_path[MOD_STAMP_PATH_MAX], deps_path[MOD_STAMP_PATH_MAX];
    if (mod_obj_path(mod_dir, id, so_path, sizeof so_path) != 0) return MOD_OBJECT_STALE;
    mod_stamp_path(mod_dir, id, MOD_STAMP_OK, stamp_path, sizeof stamp_path);
    mod_stamp_path(mod_dir, id, MOD_DEPS_LIST, deps_path, sizeof deps_path);
    const openpete_mod_object_state_t state = openpete_mod_object_state(id, so_path, stamp_path, key);
    if (state == MOD_OBJECT_CURRENT && file_mtime(deps_path) == (time_t)-1) return MOD_OBJECT_UNPROVEN;
    return state;
}

/** @brief Test whether the compiler already rejected a mod's sources under a build key.
 *
 * The key covers the sources, the files they include, the SDK, the compile
 * flags and the compiler's identity, so an unchanged failing mod is not recompiled on
 * every boot and any edit to those inputs compiles again. Inputs outside
 * the key (system headers and libraries) do not clear it; --compile-mods
 * recompiles regardless.
 * @return 1 when `.build/<game-id>/<id>.fail` holds `key`, 0 otherwise. */
static int mod_key_failed(const char* mod_dir, const char* id,
                          const char* key) {
    openpete_mod_stamp_t stamped;
    mod_read_stamp(mod_dir, id, MOD_STAMP_FAIL, &stamped);
    return strcmp(stamped.key, key) == 0;
}

/** @brief Format the path the compiler writes a mod's object to.
 *
 * A stamped build goes to `<id>.new-<pid>` beside @p out_path, so neither a
 * killed compiler nor a second process compiling the same mod touches the
 * object in use; openpete_mod_object_publish moves it into place. An
 * unstamped one (a hot-reload object, whose name is its own) is written to
 * @p out_path itself.
 * @param build_dir The mod's `.build/<game-id>`.
 * @param out_path The object's final path.
 * @param stamp mod_compile's.
 * @param out Output buffer; truncated to @p cap.
 * @param cap Size of @p out. */
static void mod_built_path(const char* build_dir, const char* id,
                           const char* out_path, int stamp, char* out,
                           size_t cap) {
    if (stamp)
        snprintf(out, cap, "%s/%s.new-%d" MOD_DL_EXT, build_dir, id, mod_getpid());
    else
        snprintf(out, cap, "%s", out_path);
}

/** @brief Write the compiler response file listing a mod's sources.
 *
 * Writes each of the `n_srcs` source paths, then
 * `<sdk_dir>/openpete_mod_abi.c`, one per line, double-quoted, with every
 * backslash converted to a forward slash. Both tokenizers accept `/`,
 * and neither accepts `\\` the same way: mingw-gcc reads an @file
 * GNU-style, where a backslash escapes the next character, while the
 * bundled llvm-mingw clang reads it Windows-style.
 *
 * @return 0 on success, -1 when the file cannot be opened or a write or
 *         the close fails. */
static int write_sources_rsp(const char* rsp_path, const mod_fvec* srcs,
                             int n_srcs, const char* sdk_dir) {
    FILE* f = fopen(rsp_path, "wb");
    if (!f) return -1;
    for (int i = 0; i <= n_srcs; i++) {
        char p[MOD_PATH_MAX + 32];
        if (i < n_srcs)
            snprintf(p, sizeof p, "%s", src_path(srcs, i));
        else
            snprintf(p, sizeof p, "%s/openpete_mod_abi.c", sdk_dir);
        for (char* q = p; *q; q++)
            if (*q == '\\') *q = '/';
        fprintf(f, "\"%s\"\n", p);
    }
    int ok = ferror(f) == 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

/** @brief The part of a compiler command line that a compile and a dependency scan share.
 *
 * argv points into the other members, so the value is not copied. */
typedef struct {
    char cc[MOD_PATH_MAX];
    char inc_game[MOD_PATH_MAX + 48], inc[MOD_PATH_MAX + 4], rsp_arg[MOD_PATH_MAX + 20];
    char map_mod[2 * MOD_PATH_MAX + 64], map_sdk[MOD_PATH_MAX + 32];
    char map_tc[MOD_PATH_MAX + 40], map_cwd[MOD_PATH_MAX + 32];
    /* The shared part, then the caller's arguments and a NULL. */
    const char* argv[MOD_CC_FLAG_COUNT + MOD_CC_MAP_COUNT + MOD_CC_SYSROOT_FLAG_COUNT + 14];
    size_t argc;
} mod_cc_line;

/** @brief Build the arguments a mod's sources are read under, from the compiler to the include paths.
 *
 * `-I <sdk>/games/<game-id>` comes before `-I <sdk>` and `-Wundef` is on, so
 * the running game's generated headers and openpete_game.h shadow any root
 * copy and a misspelled game macro warns; on Windows
 * `-Wl,--export-all-symbols` keeps every global the loader resolves
 * exported when a source marks one `dllexport`; elsewhere `-D_GNU_SOURCE`
 * makes glibc's headers declare its extensions (`RTLD_DEFAULT`, `dladdr`)
 * to the mod's sources. The fixed flags come from mod_cc_flags, which the
 * build key hashes; the path remaps of mod_cc_map_templates follow them. A
 * compiler with a sysroot beside it (mods_cc_sysroot, the bundled Linux
 * clang) adds mod_cc_sysroot_flags and `-isystem <sysroot>/include`, so the
 * build reads nothing from the host.
 * @param l Receives the line; cc is already set.
 * @param rsp_path The response file listing the sources; rsp_arg receives its argument. */
static void mod_cc_line_init(mod_cc_line* l, const char* mod_dir, const char* id,
                             const char* sdk_dir, const char* rsp_path) {
    snprintf(l->inc_game, sizeof l->inc_game, "-I%s/games/%s", sdk_dir, mods_build_game());
    snprintf(l->inc, sizeof l->inc, "-I%s", sdk_dir);
    snprintf(l->rsp_arg, sizeof l->rsp_arg, "@%s", rsp_path);
    /* mod_cc_map_templates, filled in. The toolchain tree is the parent
     * of the compiler's bin/ directory; a compiler named without a
     * directory has none to map. */
    char tree[MOD_PATH_MAX], cwd[MOD_PATH_MAX];
    snprintf(l->map_mod, sizeof l->map_mod, "-ffile-prefix-map=%s=mods/%s", mod_dir, id);
    snprintf(l->map_sdk, sizeof l->map_sdk, "-ffile-prefix-map=%s=sdk", sdk_dir);
    snprintf(tree, sizeof tree, "%s", l->cc);
    for (int up = 0; up < 2; up++) {
        char* sl = strrchr(tree, '/');
#ifdef _WIN32
        char* bs = strrchr(tree, '\\');
        if (bs && (!sl || bs > sl)) sl = bs;
#endif
        if (sl) *sl = '\0'; else tree[0] = '\0';
    }
    snprintf(l->map_tc, sizeof l->map_tc, "-ffile-prefix-map=%s=toolchain", tree);
    if (!getcwd(cwd, sizeof cwd)) cwd[0] = '\0';
    snprintf(l->map_cwd, sizeof l->map_cwd, "-ffile-prefix-map=%s=.", cwd);
    l->argc = 0;
    l->argv[l->argc++] = l->cc;
    for (size_t i = 0; i < MOD_CC_FLAG_COUNT; i++)
        l->argv[l->argc++] = mod_cc_flags[i];
    if (cwd[0]) l->argv[l->argc++] = l->map_cwd;
    if (tree[0]) l->argv[l->argc++] = l->map_tc;
    l->argv[l->argc++] = l->map_sdk;
    l->argv[l->argc++] = l->map_mod;
    const mod_cc_sysroot_t* sys = mods_cc_sysroot();
    if (sys->ok) {
        for (size_t i = 0; i < MOD_CC_SYSROOT_FLAG_COUNT; i++)
            l->argv[l->argc++] = mod_cc_sysroot_flags[i];
        l->argv[l->argc++] = "-isystem";
        l->argv[l->argc++] = sys->isystem;
    }
    l->argv[l->argc++] = l->inc_game;
    l->argv[l->argc++] = l->inc;
}

/** @brief Run a command line, its shared part followed by some arguments.
 *
 * @param l The line; argc still counts the shared part after the call.
 * @param args The arguments, up to a NULL.
 * @param log_path Receives the compiler's output.
 * @return openpete_host_spawn_argv_stoppable's result. */
static int mod_cc_run(mod_cc_line* l, const char* const* args, const char* log_path) {
    size_t n = l->argc;
    while (*args) l->argv[n++] = *args++;
    l->argv[n] = NULL;
    return openpete_host_spawn_argv_stoppable(l->argv, log_path, NULL, 0);
}

/** @brief Ask the compiler what a mod's sources include and write the mod's dependency list.
 *
 * Preprocesses every source under the compile's own flags (mod_deps.h). A
 * source with an error still gives its rule, so the list of a mod that does
 * not compile is whole. A compiler that gives no rules leaves an empty
 * list, under which the key covers the SDK and src/ alone, so the
 * mod still compiles once and not at every start.
 * @param l The shared command line.
 * @param n_srcs The mod's source count.
 * @return 1 when every source gave its rule, 0 when some did not or the list
 *         could not be written, or OPENPETE_HOST_SPAWN_STOPPED. */
static int mod_scan_deps(mod_cc_line* l, const char* mod_dir, const char* id,
                         const char* sdk_dir, int n_srcs) {
    char list_path[MOD_STAMP_PATH_MAX], out_path[MOD_STAMP_PATH_MAX];
    mod_stamp_path(mod_dir, id, MOD_DEPS_LIST, list_path, sizeof list_path);
    mod_stamp_path(mod_dir, id, ".scan", out_path, sizeof out_path);
    const char* const args[] = { OPENPETE_MOD_DEPS_ARGS, l->rsp_arg, NULL };
    const int rc = mod_cc_run(l, args, out_path);
    if (rc == OPENPETE_HOST_SPAWN_STOPPED) {
        remove(out_path);
        return rc;
    }
    int rules = 0;
    char* out = openpete_mod_glsl_read_file(out_path, NULL);
    char* list = openpete_mod_deps_parse(out ? out : "", mod_dir, sdk_dir, &rules);
    const int written = list && op_atomic_write_file(list_path, list, strlen(list)) == 0;
    free(list);
    free(out);
    remove(out_path);
    /* One rule more than the sources: the SDK's ABI descriptor. */
    if (written && rules > n_srcs) return 1;
    OPL_WARN_F("mods", "%s: the compiler listed the includes of %d of %d files; an edit to "
               "a header it left out does not recompile the mod", id, rules, n_srcs + 1);
    return 0;
}

/** @brief Compile a mod's src/ C files into out_path with the resolved compiler, its output in .build/<game-id>/compile.log.
 *
 * The command line is mod_cc_line_init's, the sources and the SDK's ABI
 * descriptor in a response file, and, after them, the builtins archive of a
 * compiler with a sysroot. mod_scan_deps lists what the sources include
 * first, and the key under which the object is recorded covers that list.
 * Log lines carry the
 * label `<id> [<game-id>]`. `stamp`
 * = 1 compiles beside the object (mod_built_path), puts the result in place
 * and records the build key, so an unchanged mod never
 * recompiles (0 = hot-reload .hotN objects on Windows, where the base DLL
 * is file-locked and must go stale until the next boot). A failed compile
 * leaves the existing object and its stamp, which names the sources that
 * object came from; with `stamp` = 1, a
 * compiler exit status and a whole list it records the key in the `.fail`
 * stamp (mod_key_failed), which a later success removes. The compiler runs
 * stoppable (openpete_host_spawn_argv_stoppable): a stop (the player quit
 * the launcher's progress view) kills it, removes the file it was writing,
 * and records no `.fail` stamp, so the next pick compiles the mod again.
 * @param key Receives the build key of the inputs this call read.
 * @return 0 on success, -1 when there are no sources, no compiler, the
 *         response file cannot be written, the compile fails, or the
 *         object cannot be put in place. */
static int mod_compile(const char* mod_dir, const char* id,
                       const char* sdk_dir, char key[65],
                       const char* out_path, int stamp) {
    mod_fvec srcs;
    memset(&srcs, 0, sizeof srcs);
    int n_srcs = mod_list_srcs(mod_dir, &srcs);
    if (n_srcs <= 0) {
        OPL_ERROR_F("mods", "%s: no .c sources in src/", id);
        mod_fvec_free(&srcs);
        return -1;
    }

    mod_cc_line line;
    mods_resolve_cc(line.cc, sizeof line.cc);
    if (!line.cc[0]) {
        OPL_ERROR_F("mods", "%s: no compiler - expected the bundled "
                    "toolchain at recomp/tools/ next to the exe, or set "
                    "OPENPETE_MOD_CC", id);
        mod_fvec_free(&srcs);
        return -1;
    }

    char build_dir[MOD_PATH_MAX];
    mod_make_build_dir(mod_dir); /* EEXIST is fine */
    mod_game_build_dir(mod_dir, build_dir, sizeof build_dir);
    const char* game = mods_build_game();

    char stamp_path[MOD_STAMP_PATH_MAX], fail_path[MOD_STAMP_PATH_MAX];
    mod_stamp_path(mod_dir, id, MOD_STAMP_OK, stamp_path, sizeof stamp_path);
    mod_stamp_path(mod_dir, id, MOD_STAMP_FAIL, fail_path, sizeof fail_path);

    char built[MOD_PATH_MAX + MOD_ID_MAX + 32];
    mod_built_path(build_dir, id, out_path, stamp, built, sizeof built);

    /* The sources go in a response file, not on the command line, whose
     * length the platform limits (32767 characters on Windows). The ABI
     * descriptor rides the same file (openpete_mod_api.h, "ABI
     * descriptor"): compiled against the same SDK as the mod's own
     * sources, it records the api the object is really built for. */
    char rsp_path[MOD_PATH_MAX + 16];
    snprintf(rsp_path, sizeof rsp_path, "%s/sources.rsp", build_dir);
    if (write_sources_rsp(rsp_path, &srcs, n_srcs, sdk_dir) != 0) {
        OPL_ERROR_F("mods", "%s: cannot write %s", id, rsp_path);
        mod_fvec_free(&srcs);
        return -1;
    }
    /* The sources are hashed before the scan reads them: one edited in
     * between leaves a key no later start computes, and compiles again. */
    openpete_sha256_ctx hc;
    mod_key_begin(mod_dir, sdk_dir, &hc);
    mod_fvec_free(&srcs);

    /* The compiler is started from an argument vector, never a shell: a
     * mods, SDK or output path holding a quote, a space, `%NAME%` or `$`
     * is one argument, taken literally. */
    char log_path[MOD_PATH_MAX + 16];
    snprintf(log_path, sizeof log_path, "%s/compile.log", build_dir);
    mod_cc_line_init(&line, mod_dir, id, sdk_dir, rsp_path);

    OPL_INFO_F("mods", "%s [%s]: compiling %d source file%s", id, game,
               n_srcs, n_srcs == 1 ? "" : "s");
    const int listed = mod_scan_deps(&line, mod_dir, id, sdk_dir, n_srcs);
    mod_key_end(&hc, mod_dir, id, key);
    const mod_cc_sysroot_t* sys = mods_cc_sysroot();
    /* After the sources, so the archive members they reference link. */
    const char* const args[] = { "-o", built, line.rsp_arg, sys->ok ? sys->builtins : NULL, NULL };
    const int rc = listed == OPENPETE_HOST_SPAWN_STOPPED ? listed : mod_cc_run(&line, args, log_path);
    if (rc == OPENPETE_HOST_SPAWN_STOPPED) {
        OPL_INFO_F("mods", "%s [%s]: compile stopped; the mod stays stale", id, game);
        remove(built);
        return -1;
    }
    if (rc != 0) {
        OPL_ERROR_F("mods", "%s [%s]: compile failed (see %s/compile.log) "
                    "- disabled", id, game, build_dir);
        /* The object in place survives - it may be an author-shipped
         * prebuilt (cross-build handoff) that a no-compiler boot can
         * still fall back to. */
        remove(built);
        /* A compiler exit status rejects these inputs; -1 (not started,
         * killed by a signal) says nothing about them and is not
         * recorded, nor is a key that leaves out a file it was read from. */
        if (stamp && rc > 0 && listed)
            (void)openpete_mod_stamp_write(fail_path, key, -1);
        return -1;
    }
    if (!stamp) return 0;
    if (openpete_mod_object_publish(built, out_path, stamp_path, key) != 0) {
        OPL_ERROR_F("mods", "%s [%s]: cannot put the compiled object at %s", id, game,
                    out_path);
        return -1;
    }
    remove(fail_path);
    return 0;
}

/** @brief Keep a mod on its unproven object when no rebuild of it can be had.
 *
 * An object whose stamp holds the wanted key but records no size came from
 * these very sources; a compiler that no longer accepts them, or a mods
 * directory that cannot be written, is no reason to lose the mod.
 * @param state The object's state before the rebuild.
 * @return 0 when the object in place is to be loaded, else -1. */
static int mod_keep_unproven(const char* id, const char* so_path,
                             openpete_mod_object_state_t state) {
    if (state != MOD_OBJECT_UNPROVEN) return -1;
    OPL_WARN_F("mods", "%s: not rebuilt; loading the existing %s, built from "
               "the same sources", id, so_path);
    return 0;
}

/** @brief Build a mod's src/ C files into `.build/<game-id>/<id>` plus the object extension when the build key differs from the stamped one.
 *
 * Stores the key in mod->build_key, the one a compile recorded when there was one, fills so_path with the
 * object path and mod->obj_kind with its mod_obj_kind_t. A missing, empty
 * or cut-short object counts as not built (mod_key_state). An object whose
 * stamp records no size, or with no dependency list, is rebuilt once, and kept when that fails
 * (mod_keep_unproven). A key the
 * compiler already rejected (mod_key_failed) is not compiled again. With no
 * compiler resolved, the prebuilt object mod_find_prebuilt finds is used,
 * with a warning when it is the per-game object and its stamp exists and
 * mismatches.
 * @return 0 on a cache hit, a fresh compile or a prebuilt fallback; -1
 *         when src/ has no .c files, no compiler and no prebuilt object
 *         exist, the key failed before, or the compile fails. */
static int build_mod(struct openpete_mod* mod, const char* sdk_dir,
                     char* so_path, size_t so_path_len) {
    char key[65];
    if (mod_compute_key(mod->dir, mod->id, sdk_dir, key) != 0) {
        OPL_ERROR_F("mods", "%s: no .c sources in src/", mod->id);
        return -1;
    }
    snprintf(mod->build_key, sizeof mod->build_key, "%s", key);

    if (mod_obj_path(mod->dir, mod->id, so_path, so_path_len) != 0) return -1;
    mod->obj_kind = MOD_OBJ_GAME;
    const openpete_mod_object_state_t state = mod_key_state(mod->dir, mod->id, key);
    if (state == MOD_OBJECT_CURRENT) {
        OPL_DEBUG_F("mods", "%s: cached %s up to date (key %.12s)",
                    mod->id, so_path, key);
        mod->obj_from_src = 1;
        return 0;
    }
    if (mod_key_failed(mod->dir, mod->id, key)) {
        OPL_ERROR_F("mods", "%s [%s]: these sources failed to compile (see "
                    "%s/.build/%s/compile.log); not recompiled until src/, "
                    "the SDK or the compiler changes, or --compile-mods - "
                    "disabled", mod->id, mods_build_game(), mod->dir,
                    mods_build_game());
        mod->obj_from_src = state == MOD_OBJECT_UNPROVEN;
        return mod_keep_unproven(mod->id, so_path, state);
    }

    {
        char cc[MOD_PATH_MAX];
        mods_resolve_cc(cc, sizeof cc);
        if (!cc[0]) {
            /* No compiler on this box (Windows without the bundled
             * toolchain): fall back to a prebuilt DLL. Verified-stale (a
             * stamp exists and mismatches) loads loudly; an unstamped
             * DLL (typical for cross-compiled staging) loads silently -
             * there is nothing trustworthy to compare against. */
            const int kind = mod_find_prebuilt(mod->dir, mod->id, so_path,
                                               so_path_len);
            if (kind >= 0) {
                openpete_mod_stamp_t stamped;
                mod->obj_kind = kind;
                mod_read_stamp(mod->dir, mod->id, MOD_STAMP_OK, &stamped);
                if (kind == MOD_OBJ_GAME && stamped.key[0] && strcmp(stamped.key, key) != 0)
                    OPL_WARN_F("mods", "%s: %s was built from DIFFERENT "
                               "sources/SDK than what is on disk - "
                               "loading it anyway (rebuild the DLL to "
                               "update)", mod->id, so_path);
                return 0;
            }
            OPL_ERROR_F("mods", "%s: no compiler and no prebuilt %s - "
                        "install the packaged toolchain (recomp/tools/), "
                        "set OPENPETE_MOD_CC, or build the DLL with e.g. "
                        "x86_64-w64-mingw32-gcc -shared -O2 -I<sdk> - "
                        "disabled", mod->id, so_path);
            return -1;
        }
    }
    const int rc = mod_compile(mod->dir, mod->id, sdk_dir, key, so_path, 1);
    snprintf(mod->build_key, sizeof mod->build_key, "%s", key);
    mod->obj_from_src = 1;
    return rc == 0 ? 0 : mod_keep_unproven(mod->id, so_path, state);
}

static void mod_register_rows(struct openpete_mod* mod);

/** @brief Arm a mod's manifest rows and call its entry point, the one path of every entry: boot, first enable and hot reload.
 *
 * The arena's per-mod call cursor is reset before the call, so an entry
 * run again replays its allocations. A nonzero result strips the rows and
 * whatever the entry registered.
 * @param mod The mod, its manifest and config read.
 * @param entry Its entry point.
 * @param ctx The dispatch site's kind: OPENPETE_MODS_CTX_ENTRY or _RELOAD_ENTRY.
 * @return The entry's result. */
static int mod_call_entry(struct openpete_mod* mod, mod_entry_fn entry, openpete_mods_ctx ctx) {
    /* Manifest rows register before the entry's C materials, so on one
     * selector the C registration wins from api pin 13 and the manifest row
     * below it (mod_mat_outranks). */
    mod_register_rows(mod);
    mod_order_note(mod, OPENPETE_MODSET_EV_ENTRY, 0, 0);
    openpete_mods_arena_entry_begin(mod->id);
    const openpete_mods_site_t site = openpete_mods_site_open(ctx);
    openpete_mods_guard_enter(mod->id);
    mod->in_entry = 1;
    const int rc = entry(&s_api, mod);
    mod->in_entry = 0;
    openpete_mods_guard_leave();
    openpete_mods_site_close(site);
    openpete_mods_arena_entry_end(mod->id);
    if (rc != 0) mod_strip_registrations(mod);
    return rc;
}

/** @brief Enter a mod for the first time: find openpete_mod_entry, run it (mod_call_entry) and resolve the UI section.
 *
 * Shared by the boot load and the deferred first-enable path. A missing
 * entry symbol or a nonzero entry result disables the mod. Sets entered on
 * success.
 * @return 0, or -1 on failure. */
static int mod_run_entry(struct openpete_mod* mod) {
    mod_entry_fn entry =
        (mod_entry_fn)mod_dlsym(mod->dl, "openpete_mod_entry");
    if (!entry) {
        OPL_ERROR_F("mods", "%s: no openpete_mod_entry symbol - disabled",
                    mod->id);
        return -1; /* keep the .so resident; it is inert without chains */
    }
    const int rc = mod_call_entry(mod, entry, OPENPETE_MODS_CTX_ENTRY);
    if (rc != 0) {
        OPL_ERROR_F("mods", "%s: openpete_mod_entry returned %d - disabled",
                    mod->id, rc);
        return -1;
    }
    mod_resolve_ui_section(mod, mod->dl);
    mod->entered = 1;
    openpete_mods_bus_publish(); /* its handlers join the membership */
    if (s_mods_init_ran) openpete_modsave_on_entered();
    return 0;
}

/** @brief Register a mod's [[material]] rows, the zero-C material tier.
 *
 * Runs before openpete_mod_entry so a mixed mod's C registrations land
 * later and win the pixels (the last match takes them): the manifest is
 * the declared default, C is the refinement. Each row registers its frag
 * and optional vert shader, then the material, then applies its params and
 * its disabled state. A row whose shader fails to build or whose
 * registration fails is dropped with an error and the rest still arm; a
 * row is never downgraded to a wider selector. */
static void mod_register_materials(struct openpete_mod* mod) {
    for (int i = 0; i < mod_mat_count(mod); i++) {
        const mod_material_row_t* r = mod_mat_at(mod, i);
        int frag = -1, vert = -1;
        if (r->frag[0]) {
            frag = openpete_mods_shader_register(mod, r->frag);
            if (frag < 0) {
                OPL_ERROR_F("mods", "%s: [[material]] frag \"%s\" failed to "
                            "build - row skipped", mod->id, r->frag);
                continue;
            }
        }
        if (r->vert[0]) {
            vert = openpete_mods_shader_register(mod, r->vert);
            if (vert < 0) {
                OPL_ERROR_F("mods", "%s: [[material]] vert \"%s\" failed to "
                            "build - row skipped", mod->id, r->vert);
                continue;
            }
        }
        openpete_mod_material_selector_t sel = openpete_mod_material_sel_any();
        sel.channel    = r->channel;
        sel.ident      = r->ident;
        sel.moby_class = r->moby_class;
        sel.texture    = r->texture;
        sel.level      = r->level;
        sel.flags      = r->flags;
        int h = openpete_mods_material_register(mod, &sel, vert, frag, NULL);
        if (h < 0) continue;          /* register already logged the reason */
        if (r->n_params)
            (void)openpete_mods_material_set_params(
                mod, h, r->params, (uint32_t)(r->n_params * sizeof(float)));
        if (!r->enabled)
            (void)openpete_mods_material_enable(mod, h, 0);
    }
}

/** @brief Return the value that a mod's config.toml has for a number of its texture filter (an openpete_mod_filter_value_fn), the row's default without one. */
static double filter_value(void* ud, const openpete_mod_filter_param_t* p) {
    openpete_mod_t* const mod = (openpete_mod_t*)ud;
    if (p->type == 'b') return openpete_mods_config_bool(mod, p->key, p->def != 0.0);
    if (p->type == 'i') return (double)openpete_mods_config_int(mod, p->key, (int64_t)p->def);
    return openpete_mods_config_float(mod, p->key, p->def);
}

/** @brief Arm the rows of a mod's manifest that need no C: its materials and its texture filters.
 *
 * Every way in passes here once a load: boot, first enable and reload, of a
 * mod with an object (mod_call_entry) and of one without. */
static void mod_register_rows(struct openpete_mod* mod) {
    mod_register_materials(mod);
    openpete_mod_files_t at;
    openpete_mods_files_of(mod, &at);
    openpete_mods_filters_arm(&mod->filters, mod->id, &at, filter_value, mod);
}

/** @brief Register the asset directories mod_select_assets found as overlay roots.
 *
 * Called
 * after entry, so roots register in entry order; the texture and music
 * namespaces consume them. */
static void mod_register_assets(struct openpete_mod* mod) {
    (void)openpete_mods_register_asset_roots(&mod->assets, mod->id);
}

/** @brief Name the running game's i-th level data file below an asset directory.
 * @return 0, or -1 past the last and in a game that reads none. */
static int mod_level_file(int i, char* rel, size_t cap) {
    const openpete_level_ops_t* ops = openpete_mods_game_desc()->level_ops;
    return ops && ops->level_file ? ops->level_file(i, rel, cap) : -1;
}

/** @brief Return whether a path below a directory names something. */
static int is_below(const char* dir, const char* rel) {
    char path[OPENPETE_PATH_MAX + 64];
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", dir, rel);
    return stat(path, &st) == 0;
}

/** @brief Look for the level data the running game reads from a mod's asset directories, and set files_digest.
 *
 * The digest is that of the mod's result, and with it the names of the made
 * level files that the mod's folder overrides: a state saved with the
 * folder's file is not one of the made file. What the folder's file holds is
 * the mod's version to tell, as for a mod without a prepare step.
 * @param mod The mod, its result chosen and its asset directories listed.
 * @return 1 when there is a level data file, else 0. */
static int mod_scan_levels(struct openpete_mod* mod) {
    const int last = mod->assets.n - 1;
    const char* const made = mod->prep_sel.dir;
    const int has_made = last > 0 && made[0] && strncmp(mod->assets.dir[last], made, strlen(made)) == 0;
    int any = 0, found = 0, overridden = 0;
    char path[OPENPETE_PATH_MAX], rel[64];
    openpete_sha256_ctx names;
    memcpy(mod->files_digest, mod->prep_sel.digest, sizeof mod->files_digest);
    for (int i = 0; i <= last; i++) any |= is_below(mod->assets.dir[i], "wad");
    openpete_sha256_init(&names);
    openpete_sha256_update(&names, mod->files_digest, strlen(mod->files_digest));
    for (int i = 0; any && mod_level_file(i, rel, sizeof rel) == 0; i++) {
        const int from = openpete_mod_files_asset_find(&mod->assets, rel, path, sizeof path);
        found |= from >= 0;
        if (!has_made || from < 0 || from == last || !is_below(mod->assets.dir[last], rel)) continue;
        openpete_sha256_update(&names, rel, strlen(rel) + 1);
        overridden = 1;
    }
    if (overridden) {
        uint8_t sum[32];
        openpete_sha256_final(&names, sum);
        openpete_sha256_hex(sum, mod->files_digest);
    }
    return found;
}

/** @brief Record that a mod's assets hold level data, and log it when the manifest declares sim_mutative = false.
 * @param mod The mod.
 * @param found Whether they do. */
static void mod_note_level_files(struct openpete_mod* mod, int found) {
    if (found && !mod->level_files && mod->sim_mutative == 0)
        OPL_WARN_F("mods", "%s: sim_mutative = false does not hold for a mod with level data in assets/wad/, which the "
                   "game reads; it counts as mutative in saves and savestates", mod->id);
    mod->level_files = found;
}

/** @brief Choose a mod's asset directory for the running game and record whether it exists.
 *
 * `assets/<game id>/` when that directory exists, else `assets/`: a mod
 * shipping content for several games keeps one subtree per game, named in
 * that game's own terms, and a single-game mod keeps its flat tree. Sets
 * mod->assets_dir, and mod->assets from the folder and the prepared files:
 * again after each choice of a result, since the savestate tag names the
 * files the mod runs with. */
static void mod_select_assets(struct openpete_mod* mod) {
    struct stat st;
    openpete_mod_files_t at;
    openpete_mods_files_of(mod, &at);
    openpete_mod_files_asset_dirs(&at, game_get_id(), &mod->assets);
    snprintf(mod->assets_dir, sizeof mod->assets_dir, "%s/assets/%s",
             mod->dir, game_get_id());
    if (stat(mod->assets_dir, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(mod->assets_dir, sizeof mod->assets_dir, "%s/assets", mod->dir);
    mod_note_level_files(mod, mod_scan_levels(mod));
    modset_tags_drop();
}

/** @brief Replace a reloaded mod's overlay roots when its asset directories are no longer those registered.
 *
 * Only a mod that has or had a prepare step can come to other directories;
 * the roots of any other stay as its first entry registered them.
 * @param mod The mod, its directories selected and its new entry run or refused.
 * @param was The directories its roots were registered from. */
static void mod_replace_assets(struct openpete_mod* mod, const openpete_mod_asset_dirs_t* was) {
    int same = was->n == mod->assets.n;
    for (int i = 0; same && i < was->n; i++) same = strcmp(was->dir[i], mod->assets.dir[i]) == 0;
    if (same) return;
    const int first = openpete_mods_asset_root_count();
    mod_register_assets(mod);
    openpete_mods_retire_asset_roots(mod->id, first);
    s_toggle_epoch++;
}

/** @brief Register a mod's [[level]] rows with the content registry from its asset directory.
 *
 * On a game whose descriptor serves no level ops every row is refused with
 * one line naming the game, and the rest of the mod loads. */
static void mod_register_levels(struct openpete_mod* mod) {
    const int n = mod_level_count(mod);
    if (n > 0 && !openpete_mods_game_desc()->level_ops) {
        OPL_WARN_F("mods", "%s: %d [[level]] row(s) refused - %s serves no "
                   "level ops", mod->id, n, game_get_id());
        return;
    }
    for (int i = 0; i < n; i++) {
        const mod_level_row_t* L = mod_level_at(mod, i);
        openpete_level_counts_t counts = {
            L->dragons,
            L->gems,
            L->eggs,
        };
        (void)openpete_mods_custom_register(mod->id,
                                            L->name,
                                            L->files,
                                            mod->assets_dir,
                                            L->donor,
                                            L->replace,
                                            L->music,
                                            L->title,
                                            &counts,
                                            mod->log_tag);
    }
}

/** @brief Open a mod's object, refusing a damaged one before the platform's loader maps it.
 *
 * Each failure logs the mod, the file and the reason.
 * @return The handle, or NULL. */
static void* mod_open_object(const char* id, const char* path) {
    char why[128];
    if (openpete_mod_object_damaged(path, why, sizeof why)) {
        OPL_ERROR_F("mods", "%s: %s is damaged: %s - disabled; reinstall the "
                    "mod to replace it", id, path, why);
        return NULL;
    }
    void* dl = mod_dlopen(path);
    if (!dl)
        OPL_ERROR_F("mods", "%s: dlopen of %s failed: %s - disabled", id, path,
                    mod_dlerror());
    return dl;
}

/** @brief Choose the object a mod runs, building it when its sources are newer, and store the answer in the mod.
 *
 * The object comes from build_mod when the mod has src/ and the SDK is
 * present, else from the prebuilt object mod_find_prebuilt finds, taken
 * as it is. A mod with neither is declarative. A refusal is logged once; a
 * second call returns the stored answer until obj_picked is cleared.
 * @param mod The mod; receives obj_path, obj_kind, obj_from_src and has_src.
 * @param sdk_dir The SDK.
 * @return 1 with an object, 0 for a declarative mod, -1 when refused. */
static int mod_pick_object(struct openpete_mod* mod, const char* sdk_dir) {
    if (mod->obj_picked) return mod->obj_found;
    mod->obj_picked = 1;
    mod->obj_found = -1;
    mod->obj_from_src = 0;
    char* so_path = mod->obj_path;
    char src_dir[MOD_PATH_MAX + 8];
    snprintf(src_dir, sizeof src_dir, "%s/src", mod->dir);
    struct stat st;
    mod->has_src = (stat(src_dir, &st) == 0 && S_ISDIR(st.st_mode));
    const int sdk = mod->has_src && mods_sdk_present(sdk_dir);
    if (sdk) {
        if (mod->prep_declared) src_stamp_now(mod, mod->src_stamp);
        if (build_mod(mod, sdk_dir, so_path, sizeof mod->obj_path) != 0) return -1;
        return mod->obj_found = 1;
    }
    if (mod->has_src) mods_sdk_missing_notice(sdk_dir);
    const int kind = mod_find_prebuilt(mod->dir, mod->id, so_path, sizeof mod->obj_path);
    mod->obj_kind = kind;
    if (kind < 0 && !mod->has_src) return mod->obj_found = 0;
    if (kind < 0) {
        OPL_ERROR_F("mods", "%s: has src/ but no SDK to compile it "
                    "against and no prebuilt %s - disabled",
                    mod->id, so_path);
        return -1;
    }
    if (mod->has_src)
        OPL_INFO_F("mods", "%s: no SDK, loading prebuilt %s as-is",
                   mod->id, so_path);
    else
        /* The prebuilt object IS the mod: never hashed or compiled,
         * skipped by hot reload. */
        OPL_INFO_F("mods", "%s: binary-only mod (no src/), loading %s "
                   "as-is", mod->id, so_path);
    return mod->obj_found = 1;
}

/** @brief Load one parsed mod: register its custom levels, obtain and dlopen its object, and optionally enter it.
 *
 * mod_pick_object chooses the object. A mod without one is declarative: its
 * manifest rows and files are the whole mod. After dlopen the abi descriptor, the game
 * identity (mod_check_game) and the ImGui descriptor are checked and
 * config.toml is loaded.
 *
 * run_entry 0 is the deferred-entry load (the load-all path): no mod code
 * runs and no material or asset root registers, so a boot-disabled mod is
 * inert until its first enable runs mod_enter_deferred.
 * @return 0, or -1 when the mod is disabled. */
static int load_mod(struct openpete_mod* mod, const char* sdk_dir,
                    int run_entry) {
    const char* const so_path = mod->obj_path;
    mod_select_assets(mod);
    mod_register_levels(mod);
    const int found = mod_pick_object(mod, sdk_dir);
    if (found < 0) return -1;
    if (found == 0) {
        /* A manifest and its files are a whole mod. */
        if (mod_check_prepare(mod->id, NULL, mod->prep_declared) != 0) return -1;
        if (mod_cfg_count(mod) > 0) {   /* its texture filters read settings */
            openpete_mods_config_load(mod, mod->dir, mod->log_tag);
            (void)config_compute_key(mod->dir, mod->cfg_key);
        }
        if (!run_entry) {
            OPL_INFO_F("mods", "loaded %s v%s (declarative; disabled)",
                       mod->id, mod->version);
            return 0;
        }
        OPL_INFO_F("mods", "loaded %s v%s (declarative)", mod->id,
                   mod->version);
        mod->entered = 1;
        mod_order_note(mod, OPENPETE_MODSET_EV_ENTRY, 0, 0);
        mod_register_rows(mod);   /* a manifest-only mod IS its rows */
        mod_register_assets(mod);
        return 0;
    }

    mod->dl = mod_open_object(mod->id, so_path);
    if (!mod->dl) return -1;
    if (mod_check_abi(mod->dl, mod->id, so_path) != 0 ||
        mod_check_game(mod->id, mod->dl, so_path, mod->obj_kind, &mod->game_any) != 0 ||
        mod_check_prepare(mod->id, mod->dl, mod->prep_declared) != 0 ||
        mod_resolve_imgui(mod, mod->dl, so_path) != 0) {
        mod->dl = NULL; /* the object stays mapped; nothing in it runs */
        return -1;
    }
    openpete_mods_config_load(mod, mod->dir, mod->log_tag);
    (void)config_compute_key(mod->dir, mod->cfg_key);
    (void)openpete_mods_shader_watch_key(mod->dir, mod->shader_key);
    if (!run_entry) {
        OPL_INFO_F("mods", "loaded %s v%s (%s; entry deferred until "
                   "enabled)", mod->id, mod->version, so_path);
        return 0;
    }
    if (prep_entry_check(mod) != 0) {
        mod->enabled = 0;   /* loaded and off, its reason on its row */
        return 0;
    }
    if (mod_run_entry(mod) != 0) return -1;
    OPL_INFO_F("mods", "loaded %s v%s (%s)", mod->id, mod->version,
               so_path);
    mod_register_assets(mod);
    return 0;
}

int openpete_mods_take_entered(const char** out, int cap) {
    int n = 0;
    for (int i = 0; i < mod_count() && n < cap; i++) {
        struct openpete_mod* m = mod_at(i);
        if (atomic_exchange(&m->late_entered, 0)) out[n++] = m->id;
    }
    return n;
}

/** @brief Enter a deferred-entry mod on its first enable, at a tick boundary.
 *
 * Enters its dependencies first, recursively (a library's entry must have
 * run before its dependent's; a dependency's enabled state is not
 * changed), then runs entry, or for an object-less mod marks it entered
 * and arms its manifest rows, then registers the assets/ root and
 * invalidates the modset tag. Boot-scanned asset consumers (texture pack)
 * see the root only after a restart; per-play consumers (music) apply
 * immediately. Late entry registers at the chain tail, the highest
 * priority; a restart slots the mod into enabled.txt order. Each mod it
 * enters gets its late_entered flag set, which the renderer's next compose
 * takes (openpete_mods_take_entered). A no-op for a mod already entered.
 * The caller has chosen the prepared files of all of them (prep_choose).
 * @return 0, or -1 when a mod is held, a dependency is not loaded or an entry fails. */
static int mod_enter_deferred(struct openpete_mod* mod) {
    if (mod->entered) return 0;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const char* dep_id = mod_dep_at(mod, d)->id;
        struct openpete_mod* dep = NULL;
        for (int i = 0; i < mod_count(); i++)
            if (strcmp(mod_at(i)->id, dep_id) == 0) {
                dep = mod_at(i);
                break;
            }
        if (!dep) {
            OPL_ERROR_F("mods", "%s: dependency \"%s\" is not loaded",
                        mod->id, dep_id);
            return -1;
        }
        if (mod_enter_deferred(dep) != 0) return -1;
    }
    if (mod->held[0]) return -1;
    if (mod->dl) {
        if (mod_run_entry(mod) != 0) return -1;
    } else {
        mod->entered = 1; /* assets-only: the overlay root IS the mod */
        mod_order_note(mod, OPENPETE_MODSET_EV_ENTRY, 0, 0);
        mod_register_rows(mod);
    }
    mod_register_assets(mod);
    s_tag_built = 0; /* the modset tags now include this mod if divergent */
    atomic_store(&mod->late_entered, 1);
    return 0;
}

/* ---- enabled-list resolution ---------------------------------------- */

/* Dependency topo-sort. DFS, stable in enabled order: a dep
 * loads before its dependents, so dependents keep HIGHER chain priority
 * than their libraries, and a library's entry has run by the time its
 * client's does. Missing dep / cycle = actionable error, dependent
 * disabled, run continues. */
enum { TS_WHITE = 0, TS_GRAY, TS_BLACK, TS_FAILED };

typedef struct {
    const mod_fvec*      pending;    /* struct openpete_mod rows */
    int                  n_pending;
    mod_fvec             state;      /* int per pending row */
    mod_fvec             topo;       /* int, the visit order */
    int                  n_topo;
    const char*          mods_dir;
} topo_ctx_t;

/** @brief Find the pending row whose id equals a dependency id.
 *
 * @return The row index, or -1 when no pending mod has the id. */
static int topo_find(const topo_ctx_t* c, const char* id) {
    for (int j = 0; j < c->n_pending; j++)
        if (strcmp(pend_at(c->pending, j)->id, id) == 0) return j;
    return -1;
}

/** @brief Name the list that says which mods are on, for a line that asks the player to edit it.
 * @param mods_dir The mods root.
 * @param out Receives enabled.txt with its path, or the --mods list.
 * @param cap Size of @p out. */
static void enabled_list_name(const char* mods_dir, char* out, size_t cap) {
    if (strcmp(s_order_src, "enabled.txt") == 0) snprintf(out, cap, "%s/enabled.txt", mods_dir);
    else snprintf(out, cap, "the --mods list");
}

/** @brief Depth-first visit of pending mod i that appends it to the load order after its dependencies.
 *
 * Colours rows in c->state: a row met while GRAY closes a cycle, a
 * dependency id absent from the pending set is a missing dependency, and
 * a failed dependency fails its dependents; each marks the row TS_FAILED
 * and logs one error naming the cause. A row that finishes is marked
 * TS_BLACK and its index is pushed onto c->topo, so dependencies precede
 * dependents in enabled order. A failed topo push returns -1 with the row
 * already BLACK.
 * @param c Sort context.
 * @param i Pending row index.
 * @return 0 when the row is loadable (or already visited), -1 when it
 *         failed. */
static int topo_visit(topo_ctx_t* c, int i) { /* 0 = ok, -1 = failed */
    if (int_row(&c->state, i) == TS_BLACK)  return 0;
    if (int_row(&c->state, i) == TS_FAILED) return -1;
    if (int_row(&c->state, i) == TS_GRAY) {
        OPL_ERROR_F("mods", "dependency cycle through \"%s\" - disabled "
                    "(break the cycle in the mods' mod.toml deps)",
                    pend_at(c->pending, i)->id);
        int_row_set(&c->state, i, TS_FAILED);
        return -1;
    }
    int_row_set(&c->state, i, TS_GRAY);
    for (int d = 0; d < mod_dep_count(pend_at(c->pending, i)); d++) {
        const char* dep_id = mod_dep_at(pend_at(c->pending, i), d)->id;
        int j = topo_find(c, dep_id);
        if (j < 0) {
            char where[MOD_PATH_MAX + 16];
            enabled_list_name(c->mods_dir, where, sizeof where);
            OPL_ERROR_F("mods", "\"%s\" requires \"%s\", which is not "
                        "enabled - add it to %s (ahead of "
                        "\"%s\") or install it; \"%s\" disabled",
                        pend_at(c->pending, i)->id, dep_id,
                        where, pend_at(c->pending, i)->id, pend_at(c->pending, i)->id);
            int_row_set(&c->state, i, TS_FAILED);
            return -1;
        }
        if (topo_visit(c, j) != 0) {
            if (int_row(&c->state, i) != TS_FAILED) {
                OPL_ERROR_F("mods", "\"%s\" disabled: its dependency "
                            "\"%s\" failed", pend_at(c->pending, i)->id,
                            dep_id);
                int_row_set(&c->state, i, TS_FAILED);
            }
            return -1;
        }
    }
    if (int_row(&c->state, i) == TS_FAILED) return -1; /* cycle marked us */
    int_row_set(&c->state, i, TS_BLACK);
    {
        int* slot = (int*)mod_fvec_push(&c->topo);
        if (!slot) return -1;
        *slot = i;
        c->n_topo++;
    }
    return 0;
}

/** @brief Refuse each pending mod a required game of which has no disc in the library.
 *
 * Marks the row TS_FAILED before the topo sort, so it never loads and a
 * mod depending on it is disabled as for a failed dependency. Each refusal
 * logs one error and adds a Mods panel row naming the game.
 * @param c Sort context, its state sized to the pending rows. */
static void mods_refuse_missing_games(topo_ctx_t* c) {
    for (int i = 0; i < c->n_pending; i++) {
        const struct openpete_mod* m = pend_at(c->pending, i);
        const char* g = mod_games_first_missing(&m->games, game_get_id());
        if (!g) continue;
        char why[160];
        if (openpete_game_registered(g))
            snprintf(why, sizeof why, "requires %s, which has no disc in the "
                     "library - add its disc to load this mod", g);
        else
            snprintf(why, sizeof why, "requires %s, which is no game this "
                     "build knows", g);
        OPL_ERROR_F("mods", "\"%s\" %s; \"%s\" disabled", m->id, why, m->id);
        mod_games_refused_add(m->id, why);
        int_row_set(&c->state, i, TS_FAILED);
    }
}

/* ---- discovery (shared by prepare + init) ---------------------------- */

typedef struct {
    char id[MOD_ID_MAX];
    char dir[MOD_PATH_MAX]; /* folder, or .unpacked/<id> for zip mods */
    int  boot_on;           /* in the enabled set (vs a deferred-entry
                             * load-all row) */
    mod_identity_t who;     /* refs_drop_copies: the manifest's id and api */
    char version[32];
} mod_ref_t;

/** @brief Return row i of a mod_ref_t vec, or NULL at or past the count.
 *
 * Callers index below their own count and dereference without a check. */
static mod_ref_t* ref_at(const mod_fvec* v, int i) {
    return (mod_ref_t*)mod_fvec_at(v, (size_t)i);
}

/* The mods root the last discovery resolved, for openpete_mods_root_dir;
 * empty until then. */
static char s_mods_root_dir[MOD_PATH_MAX];

const char* openpete_mods_root_dir(void) {
    return s_mods_root_dir[0] ? s_mods_root_dir : NULL;
}

/** @brief Resolve the mods root directory.
 *
 * Order: opts->mods_dir, env OPENPETE_MODS_DIR, then the writable data
 * location openpete_paths_data_dir resolves for "mods". Mods are compiled
 * and unpacked in place (.build/, .unpacked/), so the root must be
 * writable: openpete_paths puts it next to the exe in a portable install
 * and under the per-user data directory otherwise, which is what a
 * read-only install medium leaves.
 * @param opts Parsed options, or NULL.
 * @param mods_dir Output buffer.
 * @param mods_dir_cap Size of @p mods_dir.
 * @return 0 with @p mods_dir filled, or -1 when no base path resolves. */
static int mods_root(const openpete_options_t* opts, char* mods_dir,
                     size_t mods_dir_cap) {
    const char* src = opts && opts->mods_dir ? opts->mods_dir
                                             : op_envrow_get("OPENPETE_MODS_DIR");
    if (src) {
        snprintf(mods_dir, mods_dir_cap, "%s", src);
        return 0;
    }
    return openpete_paths_data_dir("mods", mods_dir, mods_dir_cap, 0);
}

/** @brief Show a folder in the system's file manager.
 * @param dir The folder.
 * @param what What it is, for the log.
 * @return 0, or -1 when it could not be opened. */
static int folder_show(const char* dir, const char* what) {
    char url[MOD_PATH_MAX + 8];
#if defined(__APPLE__)
    snprintf(url, sizeof url, "file://%s", dir);
#else
    snprintf(url, sizeof url, "%s", dir);
#endif
    const char* stub = op_envrow_get("OPENPETE_LAUNCHER_OPEN_URL_STUB");
    if (stub && *stub && *stub != '0') {
        OPL_INFO_F("mods", "%s: opened %s (stubbed: nothing opened)", what, dir);
        return 0;
    }
    if (!SDL_OpenURL(url)) {
        OPL_WARN_F("mods", "%s: could not open %s: %s", what, dir, SDL_GetError());
        return -1;
    }
    OPL_INFO_F("mods", "%s: opened %s", what, dir);
    return 0;
}

int openpete_mods_open_folder(const openpete_options_t* opts) {
    char dir[MOD_PATH_MAX];
    if (opts) {
        if (mods_root(opts, dir, sizeof dir) != 0) return -1;
    } else if (s_mods_root_dir[0]) {
        snprintf(dir, sizeof dir, "%s", s_mods_root_dir);
    } else {
        return -1;
    }
    (void)SDL_CreateDirectory(dir);   /* fails harmlessly when it exists */
    return folder_show(dir, "mods folder");
}

/** @brief Fill a mod ref with a candidate id and its mod dir.
 *
 * The dir is `<mods_dir>/<id>` when that folder holds a mod.toml, else the
 * zip's `<mods_dir>/.unpacked/<id>`. */
static void mod_ref_resolve(const char* mods_dir, const char* id,
                            mod_ref_t* r) {
    snprintf(r->id, sizeof r->id, "%s", id);
    snprintf(r->dir, sizeof r->dir, "%s/%s", mods_dir, id);
    char probe[MOD_PATH_MAX + 12];
    snprintf(probe, sizeof probe, "%s/mod.toml", r->dir);
    if (file_mtime(probe) == (time_t)-1) /* zip-unpacked mod */
        snprintf(r->dir, sizeof r->dir, "%s/.unpacked/%s", mods_dir, id);
}

/** @brief Append one declared game id to the mismatch text, comma-separated.
 *
 * Saturates at the buffer instead of overrunning it: once full, the
 * length stays at cap - 1.
 * @param want The text buffer.
 * @param cap Size of @p want.
 * @param used Current length of the text.
 * @param id The id to append.
 * @return The new length. */
static size_t want_append(char* want, size_t cap, size_t used,
                          const char* id) {
    if (used + 1 >= cap) return used;
    int wrote = snprintf(want + used, cap - used, "%s%s",
                         used ? ", " : "", id);
    if (wrote < 0) return used;
    used += (size_t)wrote;
    return used >= cap ? cap - 1 : used;
}

/** @brief Test whether a [mod] game array names @p game, collecting the declared ids into @p want.
 *
 * An empty array, or one holding no strings, names no game: nothing
 * matches, which is the same narrowing direction as a misspelling. On a
 * match @p want is cleared.
 * @param ga The game array.
 * @param game The game id.
 * @param want Receives the declared ids, comma-separated.
 * @param want_cap Size of @p want.
 * @return 1 when an element equals @p game, else 0. */
static int game_array_names(toml_array_t* ga, const char* game, char* want,
                            size_t want_cap) {
    const int n = toml_array_nelem(ga);
    size_t used = 0;
    int match = 0;
    for (int i = 0; i < n; i++) {
        toml_datum_t d = toml_string_at(ga, i);
        if (!d.ok) continue;
        if (strcmp(d.u.s, game) == 0) match = 1;
        used = want_append(want, want_cap, used, d.u.s);
        free(d.u.s);
    }
    if (match) want[0] = 0;
    return match;
}

/** @brief Apply the game selection rule of a manifest's [mod] table to @p game.
 *
 * The game key is one id or an array of them, matched exactly. An absent
 * key selects every game when the table pins api MOD_API_SCOPED or later,
 * and spyro-1 alone otherwise (pin below it or absent), since such a mod
 * was written against the Spyro 1 SDK; *implied is then set. A value
 * naming no game the exe knows matches nothing, so a misspelling narrows a
 * mod's reach instead of widening it. On a mismatch @p want receives the
 * selected ids, comma-separated, so the log can name them.
 * @param t The [mod] table.
 * @param game The game id.
 * @param want Receives the selected ids on a mismatch; the caller clears it.
 * @param want_cap Size of @p want.
 * @param implied Set to 1 when the legacy rule selected spyro-1.
 * @return 1 when the table selects @p game, 0 otherwise. */
static int mod_table_selects_game(toml_table_t* t, const char* game,
                                  char* want, size_t want_cap, int* implied) {
    toml_array_t* ga = toml_array_in(t, "game");
    if (ga) return game_array_names(ga, game, want, want_cap);
    toml_datum_t g = toml_string_in(t, "game");
    const char* sel = NULL;
    if (!g.ok) {
        toml_datum_t api = toml_int_in(t, "api");
        if (api.ok && api.u.i >= MOD_API_SCOPED) return 1;
        *implied = 1;
        sel = "spyro-1";
    }
    const int match = strcmp(g.ok ? g.u.s : sel, game) == 0;
    if (!match) (void)want_append(want, want_cap, 0, g.ok ? g.u.s : sel);
    if (g.ok) free(g.u.s);
    return match;
}

/** @brief Test whether a mod's manifest selects the game mods are built for.
 *
 * Read here rather than in parse_manifest because discovery feeds the
 * pre-boot compile pass as well as the loader: a mod for another title
 * has to leave the candidate set before its C is handed to this game's
 * SDK. Applies mod_table_selects_game to the [mod] table with
 * mods_build_game(). A manifest that will not open or parse, or has no
 * [mod] table, stays a candidate; parse_manifest reports that case.
 * @param mod_dir The mod directory.
 * @param want Receives the selected ids on a mismatch; the caller clears it.
 * @param want_cap Size of @p want.
 * @param implied Set to 1 when the legacy rule selected spyro-1.
 * @return 1 when the mod targets this game, 0 otherwise. */
static int mod_targets_this_game(const char* mod_dir, char* want,
                                 size_t want_cap, int* implied) {
    char path[MOD_PATH_MAX + 12];
    snprintf(path, sizeof path, "%s/mod.toml", mod_dir);
    FILE* fp = fopen(path, "r");
    if (!fp) return 1;
    char errbuf[256];
    toml_table_t* root = toml_parse_file(fp, errbuf, sizeof errbuf);
    fclose(fp);
    if (!root) return 1;
    toml_table_t* t = toml_table_in(root, "mod");
    const int match = !t || mod_table_selects_game(t, mods_build_game(),
                                                   want, want_cap, implied);
    toml_free(root);
    return match;
}

/** @brief Tell the texture filters' table of a mod in the mods folder, which may be the choice without being loaded.
 *
 * @param dir Its folder.
 * @param what What it is to the loader. */
static void scan_note(const char* dir, openpete_mod_filter_found_t what) {
    mod_identity_t who;
    if (manifest_identity(dir, &who, NULL, 0) == 0) openpete_mods_filters_scanned(who.id, what);
}

/** @brief Tell the texture filters' table which mods the loader sets out to load, so that one of them that is missing afterwards is known for not loaded. */
static void refs_note(mod_fvec* refs, int n) {
    for (int i = 0; i < n; i++) scan_note(ref_at(refs, i)->dir, OPENPETE_MOD_FILTER_FOUND_TO_LOAD);
}

/** @brief Keep or drop a discovery candidate by its manifest's game key.
 *
 * Resolves the candidate's dir (folder or .unpacked zip) and asks
 * mod_targets_this_game. A mod for another game is dropped with an info
 * line naming the ids it declares; each scan logs it again.
 * @param mods_dir The mods root.
 * @param id The candidate id.
 * @return 1 to keep the candidate, 0 to drop it. */
static int scan_keep_for_game(const char* mods_dir, const char* id) {
    mod_ref_t r;
    mod_ref_resolve(mods_dir, id, &r);
    char want[96];
    int implied = 0;
    want[0] = 0;
    const int here = mod_targets_this_game(r.dir, want, sizeof want, &implied);
    scan_note(r.dir, here);
    if (here) return 1;
    char shown[160];
    if (implied)
        snprintf(shown, sizeof shown, "game \"%s\" (no [mod] game key, api "
                 "pin below %d or absent)", want, MOD_API_SCOPED);
    else if (want[0]) snprintf(shown, sizeof shown, "game \"%s\"", want);
    else              snprintf(shown, sizeof shown, "no game");
    OPL_INFO_F("mods", "%s targets %s - skipped (this is %s)",
               id, shown, mods_build_game());
    return 0;
}

/// @brief Report whether `<mods_dir>/<id>/` holds a mod.toml.
static int mod_folder_present(const char* mods_dir, const char* id) {
    char manifest[MOD_PATH_MAX + 12];
    snprintf(manifest, sizeof manifest, "%s/%s/mod.toml", mods_dir, id);
    return file_mtime(manifest) != (time_t)-1;
}

/** @brief Scan the mods root for candidate ids and append one mod_id_row_t per candidate to @p ids.
 *
 * A candidate is a subdirectory holding mod.toml, or an <id>.zip archive
 * that openpete_mod_unpack_zip_once extracts to .unpacked/<id>/ (content-hash stamped,
 * so it re-extracts only when the zip changes). Names starting with '.'
 * are skipped, and so is a zip beside a folder of its id: the folder is the
 * copy a player edits, and one id gives one row. A mod whose manifest
 * names another game is dropped by scan_keep_for_game. Rows are in
 * readdir order.
 * @param mods_dir The mods root.
 * @param ids Row vector the ids are appended to.
 * @return The row count of @p ids, or 0 when the directory does not
 *         open. */
static int mods_scan(const char* mods_dir, mod_fvec* ids) {
    openpete_mods_filters_scanned(NULL, 0);
    DIR* d = opendir(mods_dir);
    if (!d) return 0; /* no mods directory: inert */

    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        char id[MOD_ID_MAX];
        mod_id_row_t* row;
        if (e->d_name[0] == '.') continue;
        size_t nl = strlen(e->d_name);
        if (nl > 4 && strcmp(e->d_name + nl - 4, ".zip") == 0) {
            snprintf(id, sizeof id, "%.*s", (int)(nl - 4), e->d_name);
            if (mod_folder_present(mods_dir, id)) {
                OPL_INFO_F("mods", "%s: the folder mods/%s/ is used in its place", e->d_name, id);
                continue;
            }
            if (openpete_mod_unpack_zip_once(mods_dir, id) != 0 ||
                !scan_keep_for_game(mods_dir, id))
                continue;
        } else {
            if (!mod_folder_present(mods_dir, e->d_name)) continue;
            if (!scan_keep_for_game(mods_dir, e->d_name)) continue;
            snprintf(id, sizeof id, "%s", e->d_name);
        }
        row = (mod_id_row_t*)mod_fvec_push(ids);
        if (!row) {
            OPL_ERROR_F("mods", "mods scan: id list allocation failed - "
                        "\"%s\" skipped", id);
            continue;
        }
        snprintf(row->id, sizeof row->id, "%s", id);
    }
    closedir(d);
    return (int)mod_fvec_count(ids);
}

/// @brief Compare two mod_id_row_t rows by id text, the qsort order for id lists.
static int cmp_id_row(const void* a, const void* b) {
    return strcmp((const char*)a, (const char*)b);
}

/** @brief Trim leading and trailing spaces and tabs from an id in place.
 *
 * Ids compare exactly, so an untrimmed "crt-beans " would be skipped as
 * unknown.
 * @param s The id text; trailing blanks are overwritten with NULs.
 * @return The first non-blank character of @p s. */
static char* trim_id(char* s) {
    while (*s == ' ' || *s == '\t') s++;
    char* t = s + strlen(s);
    while (t > s && (t[-1] == ' ' || t[-1] == '\t')) *--t = 0;
    return s;
}

/** @brief Append one id to an order list.
 *
 * @param order The order list of mod_id_row_t.
 * @param id The id; copied, truncated to MOD_ID_MAX - 1 characters.
 * @return 1 when appended, 0 when the push fails. */
static int order_push(mod_fvec* order, const char* id) {
    int n = (int)mod_fvec_count(order);
    if (!mod_fvec_push(order)) return 0;
    snprintf(id_row(order, n), MOD_ID_MAX, "%s", id);
    return 1;
}

/** @brief Build the order list from a --mods or OPENPETE_MODS comma-separated id list.
 *
 * Each item is trimmed; an empty item is ignored and an id of MOD_ID_MAX
 * characters or more is skipped with a warning.
 * @param list The comma-separated list.
 * @param order The order list appended to.
 * @return The number of ids appended. */
static int order_from_mods_flag(const char* list, mod_fvec* order) {
    int n = 0;
    for (const char* p = list; *p; ) {
        const char* comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        char item[MOD_ID_MAX * 2];
        char* s;
        snprintf(item, sizeof item, "%.*s", (int)len, p);
        s = trim_id(item);
        if (strlen(s) >= MOD_ID_MAX)
            OPL_WARN_F("mods", "--mods: id \"%.32s...\" exceeds %d "
                       "characters - skipped", s, MOD_ID_MAX - 1);
        else if (*s)
            n += order_push(order, s);
        if (!comma) break;
        p = comma + 1;
    }
    return n;
}

/** @brief Build the order list from an open enabled.txt, one id per line.
 *
 * Blank lines and lines whose first non-blank character is '#' are
 * skipped. Each iteration consumes one whole line: the rest of a line
 * longer than the 511-character buffer is drained, so its tail never
 * reads as a separate id, and an over-long non-comment line is skipped
 * with a warning. A line counts as truncated only when fgets filled the
 * buffer without a newline; a final line without a newline, which many
 * editors write, is a complete line and loads. An id of MOD_ID_MAX
 * characters or more is skipped with a warning.
 * @param en The open enabled.txt.
 * @param order The order list appended to.
 * @return The number of ids appended. */
static int order_from_enabled_txt(FILE* en, mod_fvec* order) {
    char line[512];
    int n = 0, first = 1;
    while (fgets(line, sizeof line, en)) {
        size_t got = strlen(line);
        int truncated = (got == sizeof line - 1) && line[got - 1] != '\n';
        char* s;
        if (truncated) { /* drain the rest of the over-long line */
            int c;
            while ((c = fgetc(en)) != EOF && c != '\n') { }
        }
        line[strcspn(line, "\r\n")] = 0;
        s = trim_id(line + (first ? op_text_bom(line) : 0));
        first = 0;
        if (!*s || *s == '#') continue;
        if (truncated)
            OPL_WARN_F("mods", "enabled.txt: line starting \"%.32s\" is "
                       "longer than %d characters - skipped",
                       s, (int)(sizeof line - 1));
        else if (strlen(s) >= MOD_ID_MAX)
            OPL_WARN_F("mods", "enabled.txt: id \"%.32s...\" exceeds "
                       "%d characters - skipped", s, MOD_ID_MAX - 1);
        else
            n += order_push(order, s);
    }
    return n;
}

/** @brief Build the order list from every scanned id in lexicographic order.
 *
 * Used when neither --mods, OPENPETE_MODS nor enabled.txt gives a list.
 * @param ids The scanned ids; sorted in place.
 * @param n_ids Number of rows in @p ids.
 * @param order The order list appended to.
 * @return The number of ids appended. */
static int order_from_scan(mod_fvec* ids, int n_ids, mod_fvec* order) {
    int n = 0;
    qsort(mod_fvec_data(ids), (size_t)n_ids, sizeof(mod_id_row_t),
          cmp_id_row);
    for (int i = 0; i < n_ids; i++) {
        if (!order_push(order, id_row(ids, i))) break;
        n++;
    }
    return n;
}

/** @brief Say why an enabled id the scan did not list is skipped.
 *
 * A folder with a manifest and a zip were scanned, and the scan has logged
 * what kept the mod out (another game's mod, a damaged zip); only the list's
 * name is added then. Else the folder lacks its manifest, or there is none:
 * typical after enabling a mod the deployed mods directory does not have.
 * @param mods_dir The mods root.
 * @param want The id. */
static void enabled_id_skipped(const char* mods_dir, const char* want) {
    char d[MOD_PATH_MAX + 12], zip[MOD_PATH_MAX + 12];
    snprintf(d, sizeof d, "%s/%s/mod.toml", mods_dir, want);
    snprintf(zip, sizeof zip, "%s/%s.zip", mods_dir, want);
    if (file_mtime(d) != (time_t)-1 || file_mtime(zip) != (time_t)-1) {
        OPL_INFO_F("mods", "%s names \"%s\" - skipped for the reason given above", s_order_src, want);
        return;
    }
    snprintf(d, sizeof d, "%s/%s", mods_dir, want);
    if (file_mtime(d) == (time_t)-1)
        OPL_WARN_F("mods", "%s names \"%s\" but there is no mods/%s/ folder (or <id>.zip) here - skipped "
                   "(mods dir: %s)", s_order_src, want, want, mods_dir);
    else
        OPL_WARN_F("mods", "%s names \"%s\" but mods/%s/ has no mod.toml - skipped", s_order_src, want, want);
}

/** @brief Say that a ref is left out for another copy of its mod: a warning and a Mods panel row that name both folders, or a line when the enabled list names one folder twice. */
static void ref_copy_note(const mod_ref_t* lost, const mod_ref_t* used) {
    if (strcmp(lost->dir, used->dir) == 0) {
        OPL_INFO_F("mods", "%s names \"%s\" more than once - its last place counts", s_order_src, lost->id);
        return;
    }
    char why[MOD_ID_MAX * 2 + 160];
    snprintf(why, sizeof why, "mods/%s (version %s) is the same mod and is used - remove one of the two",
             used->id, used->version);
    OPL_WARN_F("mods", "\"%s\" (version %s) is not loaded: %s", lost->id, lost->version, why);
    mod_games_refused_add(lost->id, why);
}

/** @brief Leave out of a ref list each mod of which another copy is used (mod_copy_used).
 *
 * All of them would be refused as keyless otherwise. A mod whose manifest
 * parse_manifest refuses takes no part, so it never displaces one that
 * loads. An id too long to be stored whole counts as none, since two
 * different ids can be cut to one text.
 * @param refs The mod_ref_t vector, in priority order within the enabled set. */
static void refs_drop_copies(mod_fvec* refs) {
    const int n = (int)mod_fvec_count(refs);
    mod_copy_t* c = n > 1 ? (mod_copy_t*)calloc((size_t)n, sizeof *c) : NULL;
    if (!c) return;
    for (int i = 0; i < n; i++) {
        mod_ref_t* r = ref_at(refs, i);
        if (manifest_identity(r->dir, &r->who, r->version, sizeof r->version) != 0 || r->who.id_long)
            r->who.id[0] = 0;
        c[i] = (mod_copy_t){r->who.id, r->version, r->who.api_pin, r->boot_on};
    }
    char* lost = (char*)calloc((size_t)n, 1);
    for (int i = 0; lost && i < n; i++) {
        const int used = mod_copy_used(c, n, i, MOD_API_SCOPED, OPENPETE_MOD_API_VERSION);
        if (used == i) continue;
        lost[i] = 1;
        ref_copy_note(ref_at(refs, i), ref_at(refs, used));
    }
    int w = 0;
    for (int i = 0; i < n; i++) {
        if (lost && lost[i]) continue;
        if (w != i) *ref_at(refs, w) = *ref_at(refs, i);
        w++;
    }
    mod_fvec_truncate(refs, (size_t)w);
    free(lost);
    free(c);
}

/** @brief Resolve the mods root and append one mod_ref_t per mod to load to @p out, the enabled set first in priority order.
 *
 * openpete_mods_prepare, openpete_mods_init and
 * openpete_mods_register_key_defaults all run it, so they see the same
 * set; it is idempotent (zip unpack is content-stamped). The enabled set
 * is opts->mods_enabled or env OPENPETE_MODS (a comma list that replaces
 * enabled.txt; an empty list enables nothing), else enabled.txt, else
 * every scanned id in lexicographic order; the order is the priority
 * (later is higher). An enabled id with no scanned candidate is skipped
 * with a line that says why (enabled_id_skipped). Enabled refs get boot_on = 1. When the set came from
 * enabled.txt and the run is not headless, every other scanned mod is
 * appended with boot_on = 0 (loaded, entry deferred to its first enable),
 * so the Mods panel can list and enable it. Of several copies of one mod
 * from api MOD_API_SCOPED on the list keeps one (refs_drop_copies). Sets s_order_src for the
 * warnings.
 * @param opts Parsed options, or NULL.
 * @param mods_dir Receives the mods root.
 * @param mods_dir_cap Size of @p mods_dir.
 * @param out Vector of mod_ref_t appended to.
 * @return The number of refs appended; 0 when no root resolves, no mod is
 *         scanned, or the --mods list names none. */
static int mods_discover(const openpete_options_t* opts,
                         char* mods_dir, size_t mods_dir_cap,
                         mod_fvec* out) {
    if (mods_root(opts, mods_dir, mods_dir_cap) != 0) return 0;
    snprintf(s_mods_root_dir, sizeof s_mods_root_dir, "%s", mods_dir);

    /* --mods (env OPENPETE_MODS) replaces enabled.txt wholesale: a
     * comma-separated id list, same order-IS-priority semantics. An
     * empty list is meaningful - "enable nothing" - so it is checked
     * for presence, not truthiness. */
    const char* enabled_override =
        opts && opts->mods_enabled ? opts->mods_enabled
                                   : op_envrow_get("OPENPETE_MODS");
    s_order_src = enabled_override ? "--mods" : "enabled.txt";

    mod_fvec ids, order;
    int n_ids, n_order, n_out = 0;
    mod_fvec_init(&ids, sizeof(mod_id_row_t), 64, NULL, 0);
    mod_fvec_init(&order, sizeof(mod_id_row_t), 64, NULL, 0);
    n_ids = mods_scan(mods_dir, &ids);
    if (n_ids == 0) { mod_fvec_free(&ids); mod_fvec_free(&order); return 0; }

    /* enabled.txt (one id per line) fixes the order; the order IS the
     * priority (later = higher). Fallback: lexicographic. */
    char en_path[MOD_PATH_MAX];
    snprintf(en_path, sizeof en_path, "%s/enabled.txt", mods_dir);
    FILE* en = enabled_override ? NULL : fopen(en_path, "r");
    if (enabled_override)  n_order = order_from_mods_flag(enabled_override,
                                                          &order);
    else if (en)           n_order = order_from_enabled_txt(en, &order);
    else                   n_order = order_from_scan(&ids, n_ids, &order);
    if (en) fclose(en);
    if (enabled_override && n_order == 0) {
        OPL_INFO_F("mods", "--mods lists no mods - none enabled "
                   "(mods dir: %s)", mods_dir);
        mod_fvec_free(&ids); mod_fvec_free(&order);
        return 0;
    }

    for (int i = 0; i < n_order; i++) {
        mod_ref_t* slot;
        int known = 0;
        for (int j = 0; j < n_ids; j++)
            if (strcmp(id_row(&order, i), id_row(&ids, j)) == 0) known = 1;
        if (!known) {
            enabled_id_skipped(mods_dir, id_row(&order, i));
            continue;
        }
        slot = (mod_ref_t*)mod_fvec_push(out);
        if (!slot) break;
        mod_ref_resolve(mods_dir, id_row(&order, i), slot);
        slot->boot_on = 1;
        n_out++;
    }

    /* Deferred-entry load-all (interactive path): every other
     * discovered mod loads too - compiled and dlopen'd, entry deferred
     * to its first enable - so the overlay's Mods panel can list and
     * enable the whole directory. Scope guard: --mods/OPENPETE_MODS
     * (every harness/CI case) and headless runs keep exact-set
     * semantics; the no-enabled.txt fallback already enables all. */
    if (!enabled_override && en && opts && !opts->headless) {
        qsort(mod_fvec_data(&ids), (size_t)n_ids, sizeof(mod_id_row_t),
              cmp_id_row);
        for (int i = 0; i < n_ids; i++) {
            mod_ref_t* slot;
            int listed = 0;
            for (int j = 0; j < n_out && !listed; j++)
                if (strcmp(ref_at(out, j)->id, id_row(&ids, i)) == 0)
                    listed = 1;
            if (listed) continue;
            slot = (mod_ref_t*)mod_fvec_push(out);
            if (!slot) break;
            mod_ref_resolve(mods_dir, id_row(&ids, i), slot);
            slot->boot_on = 0;
            n_out++;
        }
    }
    mod_fvec_free(&ids);
    mod_fvec_free(&order);
    refs_drop_copies(out);
    return (int)mod_fvec_count(out);
}

/** @brief Report one mod's required games with no disc in the library, for openpete_mods_missing_games.
 *
 * @param mod_dir The mod's directory.
 * @param id The mod id.
 * @param running The game about to run, or NULL.
 * @param fn Called once per missing game.
 * @param ud Passed to @p fn.
 * @return The number of calls made. */
static int mod_missing_games(const char* mod_dir, const char* id, const char* running,
                             openpete_mods_missing_game_fn fn, void* ud) {
    char path[MOD_PATH_MAX + 12];
    snprintf(path, sizeof path, "%s/mod.toml", mod_dir);
    FILE* fp = fopen(path, "r");
    if (!fp) return 0;
    char errbuf[256];
    toml_table_t* root = toml_parse_file(fp, errbuf, sizeof errbuf);
    fclose(fp);
    toml_table_t* t = root ? toml_table_in(root, "mod") : NULL;
    char want[96] = "";
    int implied = 0, calls = 0;
    if (t && (!running || mod_table_selects_game(t, running, want, sizeof want,
                                                 &implied))) {
        toml_datum_t own = toml_string_in(t, "game");
        mod_game_list_t games;
        parse_games(t, &games, id);
        for (int i = 0; i < games.n; i++) {
            const char* g = games.rows[i].id;
            const char* skip = running ? running : (own.ok ? own.u.s : "");
            char cue[MOD_PATH_MAX];
            if (!games.rows[i].required || strcmp(g, skip) == 0 ||
                !openpete_game_registered(g) ||
                openpete_library_game_disc(g, cue, sizeof cue) == 0)
                continue;
            fn(ud, id, g);
            calls++;
        }
        if (own.ok) free(own.u.s);
    }
    if (root) toml_free(root);
    return calls;
}

int openpete_mods_missing_games(const openpete_options_t* opts, const char* running,
                                openpete_mods_missing_game_fn fn, void* ud) {
    char mods_dir[MOD_PATH_MAX];
    if (!fn || mods_root(opts, mods_dir, sizeof mods_dir) != 0) return 0;
    const char* list = opts && opts->mods_enabled ? opts->mods_enabled
                                                  : op_envrow_get("OPENPETE_MODS");
    mod_fvec order;
    mod_fvec_init(&order, sizeof(mod_id_row_t), 64, NULL, 0);
    char en_path[MOD_PATH_MAX + 16];
    snprintf(en_path, sizeof en_path, "%s/enabled.txt", mods_dir);
    FILE* en = list ? NULL : fopen(en_path, "r");
    const int n = list ? order_from_mods_flag(list, &order)
                       : en ? order_from_enabled_txt(en, &order) : 0;
    if (en) fclose(en);
    int calls = 0;
    for (int i = 0; i < n; i++) {
        mod_ref_t r;
        mod_ref_resolve(mods_dir, id_row(&order, i), &r);
        calls += mod_missing_games(r.dir, r.id, running, fn, ud);
    }
    mod_fvec_free(&order);
    return calls;
}

/** @brief Write the staged SDK directory, <exe dir>/sdk, into @p out.
 *
 * Falls back to ./sdk when SDL reports no base path. The path is
 * truncated to @p cap.
 * @param out Output buffer.
 * @param cap Size of @p out. */
static void mods_sdk_dir(char* out, size_t cap) {
    const char* base = SDL_GetBasePath();
    snprintf(out, cap, "%ssdk", base ? base : "./");
}

/** @brief Test whether @p sdk_dir holds the SDK root's openpete_mod_api.h and games/<game>/openpete_game.h as regular files.
 *
 * @param sdk_dir The SDK directory.
 * @param game The game id.
 * @return 1 when both exist, else 0. */
static int sdk_game_staged(const char* sdk_dir, const char* game) {
    char p[MOD_PATH_MAX + 64];
    struct stat st;
    snprintf(p, sizeof p, "%s/openpete_mod_api.h", sdk_dir);
    if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    snprintf(p, sizeof p, "%s/games/%s/openpete_game.h", sdk_dir, game);
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

/** @brief Test whether the staged SDK serves the running game, probing for its openpete_mod_api.h and games/<game-id>/openpete_game.h.
 *
 * An install packaged without --with-mod-sdk has no <exe>/sdk, and a
 * compile would fail inside the compiler with a header-not-found in
 * compile.log that names nothing. Callers check this first, skip the
 * compile, and name the cause once through mods_sdk_missing_notice. The
 * api header is the probe because every compile line includes it; the
 * game header, because without it an object records no game and the
 * loader refuses it.
 * @param sdk_dir The staged SDK directory.
 * @return 1 when both exist as regular files, else 0. */
static int mods_sdk_present(const char* sdk_dir) {
    return sdk_game_staged(sdk_dir, mods_build_game());
}

/** @brief Write the SDK directory --compile-mods compiles against into @p out.
 *
 * OPENPETE_MOD_SDK_DIR, when set and nonempty, replaces <exe dir>/sdk
 * (a harness variable: it points one game's binary at the build tree's
 * mod-sdk-test/sdk/); compile-on-boot and the loader never read it.
 * @param out Output buffer.
 * @param cap Size of @p out. */
static void mods_compile_sdk_dir(char* out, size_t cap) {
    const char* e = op_envrow_get("OPENPETE_MOD_SDK_DIR");
    if (e && *e) {
        snprintf(out, cap, "%s", e);
        OPL_INFO_F("mods", "--compile-mods: SDK %s (OPENPETE_MOD_SDK_DIR)",
                   out);
        return;
    }
    mods_sdk_dir(out, cap);
}

/** @brief Log once per process that this build ships without the mod SDK.
 *
 * States that source mods are not compiled and that a prebuilt object
 * still loads. Later calls do nothing.
 * @param sdk_dir The SDK path the probe looked in, named in the line. */
static void mods_sdk_missing_notice(const char* sdk_dir) {
    static int s_said = 0;
    if (s_said) return;
    s_said = 1;
    OPL_WARN_F("mods", "no mod SDK for %s at %s (openpete_mod_api.h and "
               "games/%s/): this build was packaged without it - source "
               "mods are not compiled; a prebuilt object in .build/%s/, "
               ".build/any/ or .build/ still loads", mods_build_game(), sdk_dir,
               mods_build_game(), mods_build_game());
}

/* ---- compile-on-boot prepare (openpete-mod-compile-on-boot) ---------- */

struct mods_prepare_ctx {
    mod_fvec                  refs;   /* mod_ref_t */
    mod_fvec                  keys;   /* mod_key_row_t, one per ref */
    mod_fvec                  stale;  /* int, indices into refs */
    int                       n_stale;
    char                      sdk_dir[MOD_PATH_MAX];
    openpete_mods_progress_fn progress;
};

/** @brief Compile every stale mod of a prepare context, reporting progress.
 *
 * Runs as one task, on a worker thread when the caller supplies a runner.
 * Calls the progress callback with "COMPILING MODS" before each compile
 * and once more with the full count. A failed compile is logged by
 * mod_compile and left for openpete_mods_init to report; it does not stop
 * the loop.
 * @param ud The struct mods_prepare_ctx to work through.
 * @return 0 always. */
static int mods_prepare_task(void* ud) {
    struct mods_prepare_ctx* c = (struct mods_prepare_ctx*)ud;
    for (int i = 0; i < c->n_stale; i++) {
        int si = int_row(&c->stale, i);
        const mod_ref_t* r = ref_at(&c->refs, si);
        if (c->progress) c->progress("COMPILING MODS", i, c->n_stale);
        char so_path[MOD_PATH_MAX];
        if (mod_obj_path(r->dir, r->id, so_path, sizeof so_path) != 0) continue;
        /* A failure is logged (+ compile.log) and left for init to
         * report as disabled - prepare never aborts the boot. */
        (void)mod_compile(r->dir, r->id, c->sdk_dir,
                          ((mod_key_row_t*)mod_fvec_at(&c->keys, (size_t)si))->k,
                          so_path, 1);
    }
    if (c->progress) c->progress("COMPILING MODS", c->n_stale, c->n_stale);
    return 0;
}

int openpete_mods_prepare(const openpete_options_t* opts,
                          openpete_mods_progress_fn progress,
                          openpete_mods_run_task_fn run_task) {
    {
        char cc[MOD_PATH_MAX];
        mods_resolve_cc(cc, sizeof cc);
        if (!cc[0]) return 0; /* no compiler on this box: init's
                               * prebuilt-DLL fallback owns messaging */
    }
    /* Boot-once, main-thread. The lists are heap-backed; releasing them
     * before the memset keeps a second call from orphaning the first
     * call's rows (free on a zeroed vec is a no-op). */
    static struct mods_prepare_ctx c;
    mod_fvec_free(&c.refs);
    mod_fvec_free(&c.keys);
    mod_fvec_free(&c.stale);
    memset(&c, 0, sizeof c);
    mod_fvec_init(&c.refs, sizeof(mod_ref_t), 64, NULL, 0);
    mod_fvec_init(&c.keys, sizeof(mod_key_row_t), 64, NULL, 0);
    mod_fvec_init(&c.stale, sizeof(int), 64, NULL, 0);
    char mods_dir[MOD_PATH_MAX];
    int n_refs = mods_discover(opts, mods_dir, sizeof mods_dir, &c.refs);
    if (n_refs <= 0) return 0;
    if (mod_fvec_resize(&c.keys, (size_t)n_refs) != 0) return 0;
    mods_sdk_dir(c.sdk_dir, sizeof c.sdk_dir);
    if (!mods_sdk_present(c.sdk_dir)) {
        for (int i = 0; i < n_refs; i++) {
            char key[65];
            if (mod_compute_key(ref_at(&c.refs, i)->dir, ref_at(&c.refs, i)->id, c.sdk_dir, key) == 0) {
                mods_sdk_missing_notice(c.sdk_dir); /* a src/ mod exists */
                break;
            }
        }
        return 0;
    }
    c.progress = progress;

    /* Pass 1: pure hashing - milliseconds; no window, no compile. */
    for (int i = 0; i < n_refs; i++) {
        char key[65];
        int* slot;
        const mod_ref_t* r = ref_at(&c.refs, i);
        if (mod_compute_key(r->dir, r->id, c.sdk_dir, key) != 0)
            continue; /* assets-only or binary-only mod */
        if (mod_key_state(r->dir, r->id, key) == MOD_OBJECT_CURRENT ||
            mod_key_failed(r->dir, r->id, key))
            continue; /* current, or rejected before: init reports it */
        memcpy(((mod_key_row_t*)mod_fvec_at(&c.keys, (size_t)i))->k, key,
               sizeof key);
        slot = (int*)mod_fvec_push(&c.stale);
        if (!slot) break;
        *slot = i;
        c.n_stale++;
    }
    if (c.n_stale == 0) return 0;

    /* Pass 2: compile the stale set as ONE worker task (the splash
     * runner is not reentrant); progress from inside the worker
     * lazy-opens the UI. */
    OPL_INFO_F("mods", "%d mod%s stale - compiling before boot",
               c.n_stale, c.n_stale == 1 ? "" : "s");
    if (run_task)
        (void)run_task(mods_prepare_task, &c);
    else
        (void)mods_prepare_task(&c);
    return c.n_stale;
}

/** @brief Compile every mod in @p mods_dir whose manifest targets mods_build_game(), for --compile-mods.
 *
 * Scans every candidate, ignoring enabled.txt so a disabled mod's breakage
 * still surfaces; the scan's game filter drops, with one log line each,
 * the mods for other games. A mod whose cached build matches its key is
 * counted up to date; assets-only and binary-only mods are skipped. A
 * key the compiler rejected before (mod_key_failed) compiles again, so
 * this mode retries a failure whose cause lies outside the build key.
 * @param mods_dir The mods root.
 * @param sdk_dir The SDK directory holding games/<mods_build_game()>/.
 * @return The number of failed compiles. */
static int compile_all_for_game(const char* mods_dir, const char* sdk_dir) {
    mod_fvec ids;
    mod_fvec_init(&ids, sizeof(mod_id_row_t), 64, NULL, 0);
    int n_ids = mods_scan(mods_dir, &ids);
    if (n_ids > 1)
        qsort(mod_fvec_data(&ids), (size_t)n_ids, sizeof(mod_id_row_t),
              cmp_id_row);
    int n_compiled = 0, n_cached = 0, n_failed = 0;
    for (int i = 0; i < n_ids; i++) {
        mod_ref_t r;
        mod_ref_resolve(mods_dir, id_row(&ids, i), &r);
        char key[65];
        if (mod_compute_key(r.dir, r.id, sdk_dir, key) != 0)
            continue; /* assets-only or binary-only mod: nothing to do */
        if (mod_key_state(r.dir, r.id, key) == MOD_OBJECT_CURRENT) {
            n_cached++;
            continue;
        }
        char so_path[MOD_PATH_MAX];
        if (mod_obj_path(r.dir, r.id, so_path, sizeof so_path) != 0) {
            n_failed++;
            continue;
        }
        if (mod_compile(r.dir, r.id, sdk_dir, key, so_path, 1) == 0)
            n_compiled++;
        else
            n_failed++; /* mod_compile logged + pointed at compile.log */
    }
    mod_fvec_free(&ids);
    OPL_INFO_F("mods", "--compile-mods [%s]: %d compiled, %d up to date, "
               "%d failed (%s)", mods_build_game(), n_compiled, n_cached,
               n_failed, mods_dir);
    return n_failed;
}

/** @brief Collect the ids of the games staged under <sdk_dir>/games/, sorted.
 *
 * A staged game is a subdirectory holding openpete_game.h beside the SDK
 * root's openpete_mod_api.h (sdk_game_staged).
 * @param sdk_dir The SDK directory.
 * @param ids Row vector of mod_id_row_t the ids are appended to.
 * @return The number of staged games. */
static int sdk_staged_games(const char* sdk_dir, mod_fvec* ids) {
    char games_dir[MOD_PATH_MAX];
    if (snprintf(games_dir, sizeof games_dir, "%s/games", sdk_dir) >= (int)sizeof games_dir)
        return 0;
    DIR* d = opendir(games_dir);
    if (!d) return 0;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof s_build_game ||
            !sdk_game_staged(sdk_dir, e->d_name))
            continue;
        mod_id_row_t* row = (mod_id_row_t*)mod_fvec_push(ids);
        if (row) snprintf(row->id, sizeof row->id, "%s", e->d_name);
    }
    closedir(d);
    const size_t n = mod_fvec_count(ids);
    if (n > 1) qsort(mod_fvec_data(ids), n, sizeof(mod_id_row_t), cmp_id_row);
    return (int)n;
}

int openpete_mods_compile_all(const openpete_options_t* opts) {
    {
        char cc[MOD_PATH_MAX];
        mods_resolve_cc(cc, sizeof cc);
        if (!cc[0]) {
            OPL_ERROR_F("mods", "--compile-mods: no compiler - expected "
                        "the bundled toolchain at recomp/tools/ next to "
                        "the exe, or set OPENPETE_MOD_CC");
            return -1;
        }
    }
    char mods_dir[MOD_PATH_MAX];
    if (mods_root(opts, mods_dir, sizeof mods_dir) != 0) {
        OPL_ERROR_F("mods", "--compile-mods: no mods dir resolvable");
        return -1;
    }
    char sdk_dir[MOD_PATH_MAX];
    mods_compile_sdk_dir(sdk_dir, sizeof sdk_dir);

    /* One pass per staged game: the per-game headers, the [mod] game
     * filter, the build key and the object directory all follow the
     * staged id, not the game this executable links. */
    mod_fvec games;
    mod_fvec_init(&games, sizeof(mod_id_row_t), 4, NULL, 0);
    const int n_games = sdk_staged_games(sdk_dir, &games);
    if (n_games == 0) {
        mod_fvec_free(&games);
        mods_sdk_missing_notice(sdk_dir);
        OPL_ERROR_F("mods", "--compile-mods: no SDK at %s", sdk_dir);
        return -1;
    }
    int n_failed = 0;
    for (int g = 0; g < n_games; g++) {
        snprintf(s_build_game, sizeof s_build_game, "%.*s",
                 (int)sizeof s_build_game - 1, id_row(&games, g));
        OPL_INFO_F("mods", "--compile-mods: staged %s (%s/games/%s)",
                   s_build_game, sdk_dir, s_build_game);
        n_failed += compile_all_for_game(mods_dir, sdk_dir);
    }
    s_build_game[0] = 0;
    mod_fvec_free(&games);
    return n_failed;
}

/** @brief Give every discovered row its mod key, mark keyless rows, refuse the pinned ones, and seal the key table.
 *
 * Runs once over every row discovery holds, deferred-entry rows included,
 * so a later first enable never meets a collision. A row is keyless when
 * its id was cut (MOD_ID_MAX bytes or more: the stored id is not the id a
 * peer hashes), its key is 0, or its key equals another row's, in which
 * case both rows are marked and both ids named. A keyless row whose `api`
 * pin is MOD_API_SCOPED (13) or more is refused here, its rows freed and
 * the run compacted; one pinned lower or unpinned loads with its bus calls
 * and mod_key refused. Every keyed row is added to the key table.
 * @param pending The parsed rows.
 * @param n The row count.
 * @return The row count after the refusals. */
static int mods_assign_keys(mod_fvec* pending, int n) {
    for (int i = 0; i < n; i++) {
        struct openpete_mod* m = pend_at(pending, i);
        m->bus_key = m->id_long ? 0u : openpete_mod_key_of(m->id);
        if (m->id_long)
            OPL_WARN_F("mods", "\"%s...\" is keyless: its id is %d bytes or "
                       "longer", m->id, MOD_ID_MAX);
        else if (m->bus_key == 0)
            OPL_WARN_F("mods", "\"%s\" is keyless: its key is 0", m->id);
    }
    /* Pairs on the original keys; a row marked by one pair keeps being
     * compared, so a third row with the same key is named too. */
    mod_fvec keys;
    mod_fvec_init(&keys, sizeof(uint32_t), 64, NULL, 0);
    (void)mod_fvec_resize(&keys, (size_t)n);
    for (int i = 0; i < n && (size_t)i < mod_fvec_count(&keys); i++)
        *(uint32_t*)mod_fvec_at(&keys, (size_t)i) = pend_at(pending, i)->bus_key;
    for (int i = 0; i < n && (size_t)i < mod_fvec_count(&keys); i++)
        for (int j = i + 1; j < n; j++) {
            const uint32_t ki = *(uint32_t*)mod_fvec_at(&keys, (size_t)i);
            if (!ki || ki != *(uint32_t*)mod_fvec_at(&keys, (size_t)j)) continue;
            OPL_WARN_F("mods", "\"%s\" and \"%s\" are keyless: their ids "
                       "share the mod key 0x%08X", pend_at(pending, i)->id,
                       pend_at(pending, j)->id, ki);
            pend_at(pending, i)->bus_key = 0;
            pend_at(pending, j)->bus_key = 0;
        }
    mod_fvec_free(&keys);
    int w = 0;
    for (int i = 0; i < n; i++) {
        struct openpete_mod* m = pend_at(pending, i);
        if (!m->bus_key && m->api_pin >= MOD_API_SCOPED) {
            OPL_ERROR_F("mods", "\"%s\" refused: a keyless mod cannot load "
                        "with api %u (api %d or later needs a mod key; change "
                        "the id) - disabled", m->id, m->api_pin, MOD_API_SCOPED);
            mod_rows_free(m);
            continue;
        }
        if (!m->bus_key)
            OPL_WARN_F("mods", "\"%s\" loads with api %u; its bus and service "
                       "calls and mod_key are refused", m->id, m->api_pin);
        else
            (void)openpete_mods_keys_add(m->id, m->bus_key);
        if (w != i) {
            *pend_at(pending, w) = *m;
            mod_rows_disown(m);
        }
        w++;
    }
    mod_fvec_truncate(pending, (size_t)w);
    openpete_mods_keys_seal();
    return w;
}

void openpete_mods_register_key_defaults(const openpete_options_t* opts) {
    char mods_dir[MOD_PATH_MAX];
    mod_fvec refs;
    mod_fvec_init(&refs, sizeof(mod_ref_t), 64, NULL, 0);
    int n_refs = mods_discover(opts, mods_dir, sizeof mods_dir, &refs);
    static struct openpete_mod scratch;   /* ~7 KB; see the note in init */
    for (int i = 0; i < n_refs; i++) {
        /* The slot is reused per ref: release the previous manifest's
         * rows before the memset drops the pointers to them. */
        mod_rows_free(&scratch);
        memset(&scratch, 0, sizeof scratch);
        scratch.keys_only = 1;
        if (parse_manifest(ref_at(&refs, i)->dir, &scratch, NULL) != 0) continue;
        mod_register_key_defaults(&scratch, ref_at(&refs, i)->boot_on);
    }
    mod_rows_free(&scratch);   /* the last ref's rows */
    mod_fvec_free(&refs);
}

/** @brief Read the mark against a texture filter that stopped the last run. */
static void filter_mark_boot(void) {
    char path[MOD_PATH_MAX];
    openpete_mod_filter_mark_boot(openpete_paths_state_file("texture-filter.mark", path, sizeof path, 1) == 0 ? path : NULL);
}

/** @brief Start the link-cache prefetch over every enabled mod's directory (openpete_mod_link_prefetch_start), so the first member-set sync reads its link caches from memory. */
static void mods_link_prefetch_start(void) {
    const int n = mod_count();
    const char** dirs = n > 0 ? (const char**)calloc((size_t)n, sizeof *dirs) : NULL;
    if (!dirs) return;
    int k = 0;
    for (int i = 0; i < n; i++)
        if (atomic_load(&mod_at(i)->enabled)) dirs[k++] = mod_at(i)->dir;
    openpete_mod_link_prefetch_start(dirs, k, s_sdk_dir);
    free(dirs);
}

/* What boot loads and in which order. The prepare pass makes the plan and
 * leaves it to openpete_mods_init, so a refusal is logged once and a mod init
 * would refuse is not prepared. */
typedef struct {
    int        n_refs;      /* discovered mods; 0 loads nothing */
    char       mods_dir[MOD_PATH_MAX];
    mod_fvec   pending;     /* struct openpete_mod, the parsed rows */
    int        n_pending;
    topo_ctx_t tc;
    mod_fvec   must_enter;  /* int per pending row: a dependency of a mod that enters */
    char       stuck[MOD_ID_MAX]; /* the mod whose prepare step did not stop, for the reason of those behind it */
} boot_plan_t;

/* The plan between the prepare pass and init. */
static _Atomic(boot_plan_t*) s_plan_left;

/** @brief Mark the direct dependencies of a row that do not enter by themselves.
 * @param plan The plan.
 * @param i The row.
 * @return 1 when a mark is new. */
static int mods_plan_mark_deps(boot_plan_t* plan, int i) {
    const struct openpete_mod* m = pend_at(&plan->pending, i);
    int changed = 0;
    for (int d = 0; d < mod_dep_count(m); d++) {
        const int j = topo_find(&plan->tc, mod_dep_at(m, d)->id);
        if (j < 0 || pend_at(&plan->pending, j)->boot_on || int_row(&plan->must_enter, j)) continue;
        int_row_set(&plan->must_enter, j, 1);
        changed = 1;
    }
    return changed;
}

/** @brief Mark the dependencies, direct and indirect, of every row that enters at boot.
 *
 * A library's entry must run before its client's: the dependency enters but
 * stays disabled when it is not in the enabled set itself. The rows the sort
 * refused count too: the libraries of such a mod enter without it.
 * @param plan The plan, its rows sorted. */
static void mods_plan_must_enter(boot_plan_t* plan) {
    (void)mod_fvec_resize(&plan->must_enter, (size_t)plan->n_pending);
    for (int changed = 1; changed;) {
        changed = 0;
        for (int i = 0; i < plan->n_pending; i++)
            if (pend_at(&plan->pending, i)->boot_on || int_row(&plan->must_enter, i)) changed |= mods_plan_mark_deps(plan, i);
    }
}

/** @brief Discover the mods and parse, key, refuse and sort them.
 *
 * Fills s_sdk_dir and registers the manifests' key defaults. The
 * rows live on the heap: one holds several paths, and a local array of them
 * overflows the Windows main thread's stack.
 * @param opts Parsed options, or NULL.
 * @return The plan, for mods_plan_free; NULL when out of memory. */
static boot_plan_t* mods_plan_make(const openpete_options_t* opts) {
    boot_plan_t* plan = (boot_plan_t*)calloc(1, sizeof *plan);
    if (!plan) return NULL;
    mods_capture_disc_path(opts);
    mod_fvec refs;
    mod_fvec_init(&refs, sizeof(mod_ref_t), 64, NULL, 0);
    plan->n_refs = mods_discover(opts, plan->mods_dir, sizeof plan->mods_dir, &refs);
    mod_fvec_init(&plan->pending, sizeof(struct openpete_mod), 64, NULL, 0);
    mod_fvec_init(&plan->must_enter, sizeof(int), 64, NULL, 0);
    refs_note(&refs, plan->n_refs);
    if (plan->n_refs > 0) mods_sdk_dir(s_sdk_dir, sizeof s_sdk_dir);
    int n = 0;
    for (int i = 0; i < plan->n_refs; i++) {
        struct openpete_mod* mod = (struct openpete_mod*)mod_fvec_push(&plan->pending);
        if (!mod) break;
        if (parse_manifest(ref_at(&refs, i)->dir, mod, NULL) != 0) {
            /* A partial parse can already have pushed rows; the slot is
             * about to be reused by the next ref. */
            mod_rows_free(mod);
            mod_fvec_truncate(&plan->pending, (size_t)n);
            continue;
        }
        mod->boot_on = ref_at(&refs, i)->boot_on;
        mod_register_key_defaults(mod, mod->boot_on);
        n++;
    }
    mod_fvec_free(&refs);
    if (plan->n_refs <= 0) return plan;
    plan->n_pending = mods_assign_keys(&plan->pending, n);

    /* Sort by hard dependencies (see topo_visit). */
    topo_ctx_t* tc = &plan->tc;
    tc->pending   = &plan->pending;
    tc->n_pending = plan->n_pending;
    tc->mods_dir  = plan->mods_dir;
    mod_fvec_init(&tc->state, sizeof(int), 64, NULL, 0);
    mod_fvec_init(&tc->topo, sizeof(int), 64, NULL, 0);
    (void)mod_fvec_resize(&tc->state, (size_t)plan->n_pending);
    mods_games_snapshot();
    mods_refuse_missing_games(tc);
    for (int i = 0; i < plan->n_pending; i++) (void)topo_visit(tc, i);
    mods_plan_must_enter(plan);
    return plan;
}

/** @brief Free a plan and the rows no live mod took over.
 *
 * Such a row is one topo_visit failed, for a cycle or a missing dependency:
 * it is not in the sorted list. A row a mod took over was disowned.
 * @param plan The plan, or NULL. */
static void mods_plan_free(boot_plan_t* plan) {
    if (!plan) return;
    for (size_t i = 0; i < mod_fvec_count(&plan->pending); i++) mod_rows_free(pend_at(&plan->pending, (int)i));
    mod_fvec_free(&plan->must_enter);
    mod_fvec_free(&plan->tc.state);
    mod_fvec_free(&plan->tc.topo);
    mod_fvec_free(&plan->pending);
    free(plan);
}

/* ---- the prepare step: declared inputs, results, runs ------------------- */

/* Boot asks for these through openpete_mods_prepare_steps; NULL members
 * and a NULL pointer stand for a run without a screen. */
typedef openpete_mods_prepare_ui_t prep_ui_t;

/* What a mod's declared inputs are at one moment, with everything the
 * store's struct points at. */
typedef struct {
    openpete_prep_inputs_t   in;
    openpete_mod_config_t*   config;
    char                     root[OPENPETE_PATH_MAX];
    const char**             files;
    openpete_prep_setting_t* settings;
    openpete_prep_disc_t*    discs;
    struct { char image[MOD_PATH_MAX]; char sha[72]; }* images;
} prep_inputs_t;

static _Atomic int s_prep_hits;

/** @brief Return a [prepare] row of a mod. */
static const mod_prep_row_t* mod_prep_at(const struct openpete_mod* m, int i) {
    return (const mod_prep_row_t*)mod_fvec_at(&m->prep_rows, (size_t)i);
}

/** @brief Find the sector image of a game's disc and the hash the library recorded for it.
 * @param game The game.
 * @param image Receives the path; "" without a disc.
 * @param cap Its capacity.
 * @param sha Receives the hash; "" for a disc outside the library. */
static void prep_disc_of(const char* game, char* image, size_t cap, char sha[72]) {
    const int running = strcmp(game, game_get_id()) == 0;
    const int slot = running ? -1 : mod_games_slot(game);
    const char* path = running ? s_disc_path : slot >= 0 ? mod_games_slot_path(slot, 0) : NULL;
    image[0] = sha[0] = 0;
    if (!path || !*path) return;
    if (openpete_psx_resolve_disc_bin(path, image, cap, NULL, 0) != 0) {
        image[0] = 0;
        return;
    }
    if (openpete_library_disc_identity(path, NULL, 0, sha, 72) != 0) sha[0] = 0;
}

/** @brief Free what prep_inputs_make filled; the config stays with a step that took it over.
 * @param p The inputs; zeroed. */
static void prep_inputs_free(prep_inputs_t* p) {
    if (p->settings) openpete_prep_settings_drop(p->settings, p->in.setting_count);
    openpete_mod_config_free(p->config);
    free(p->files);
    free(p->settings);
    free(p->discs);
    free(p->images);
    memset(p, 0, sizeof *p);
}

/** @brief Read what a mod's [prepare] block declares: its settings, its discs, and the object when src/ did not make it.
 * @param mod The mod, its object chosen.
 * @param loaded The settings the mod's entry will read, or NULL to read config.toml into the inputs' own table.
 * @param edits Settings to put over those of config.toml, or NULL.
 * @param p Receives the inputs, for prep_inputs_free.
 * @return 0, or -1 when out of memory or without a data directory. */
static int prep_inputs_make(const struct openpete_mod* mod, const openpete_mod_config_t* loaded,
                            const openpete_mod_edits_t* edits, prep_inputs_t* p) {
    memset(p, 0, sizeof *p);
    const int n = (int)mod_fvec_count(&mod->prep_rows);
    p->files = (const char**)calloc((size_t)n + 1, sizeof *p->files);
    p->settings = (openpete_prep_setting_t*)calloc((size_t)n + 1, sizeof *p->settings);
    p->discs = (openpete_prep_disc_t*)calloc((size_t)n + 1, sizeof *p->discs);
    p->images = calloc((size_t)n + 1, sizeof *p->images);
    if (!loaded) loaded = p->config = openpete_mod_config_read_edited(mod->dir, mod->log_tag, edits ? edits->n : 0, edits ? edits->rows : NULL);
    if (!p->files || !p->settings || !p->discs || !p->images || !loaded ||
        openpete_paths_prepared_dir(p->root, sizeof p->root, 1) != 0) {
        prep_inputs_free(p);
        return -1;
    }
    openpete_prep_inputs_t* in = &p->in;
    for (int i = 0; i < n; i++) {
        const mod_prep_row_t* r = mod_prep_at(mod, i);
        if (r->kind == MOD_PREP_ROW_FILE) p->files[in->file_count++] = r->text;
        if (r->kind == MOD_PREP_ROW_CONFIG) p->settings[in->setting_count++].name = r->text;
        if (r->kind != MOD_PREP_ROW_DISC) continue;
        const int d = in->disc_count++;
        prep_disc_of(r->text, p->images[d].image, sizeof p->images[d].image, p->images[d].sha);
        p->discs[d] = (openpete_prep_disc_t){ r->text, p->images[d].image[0] ? p->images[d].image : NULL,
                                              p->images[d].sha[0] ? p->images[d].sha : NULL };
    }
    openpete_prep_settings_fill(loaded, p->settings, in->setting_count);
    in->root = p->root;
    in->mod_id = mod->id;
    in->game = game_get_id();
    in->mod_dir = mod->dir;
    in->engine = openpete_build_version();
    in->version = mod->prep_version;
    in->files = p->files;
    in->object = mod->obj_from_src ? NULL : mod_obj_src(mod);
    in->settings = p->settings;
    in->discs = p->discs;
    in->verify = mod->prep_verify;
    return 0;
}

/** @brief Keep a mod off until its next enable and say why, in the log and on its row.
 *
 * What was chosen for it is chosen anew then: a held mod has no selection. */
__attribute__((format(printf, 2, 3)))
static void prep_hold(struct openpete_mod* mod, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(mod->held, sizeof mod->held, fmt, ap);
    va_end(ap);
    mod->prep_sel.state = MOD_PREP_NONE;
    OPL_ERROR_F("mods", "%s: stays off: %s", mod->id, mod->held);
}

/** @brief Log each made file the engine takes from the mod's folder instead, count them and list them for the menu.
 * @param mod The mod.
 * @param f The outcome, a hit.
 * @param sel Receives the number and the list. */
static void prep_note_overridden(const struct openpete_mod* mod, const openpete_prep_found_t* f, mod_prep_sel_t* sel) {
    size_t at = 0;
    for (int i = 0; i < f->output_count; i++) {
        char by[OPENPETE_PATH_MAX];
        if (!openpete_mod_files_overridden(mod->dir, f->outputs[i], game_get_id(), by, sizeof by)) continue;
        sel->overridden++;
        const size_t len = strlen(f->outputs[i]);
        if (at + len + 2 <= sizeof sel->own) {
            memcpy(sel->own + at, f->outputs[i], len);
            at += len;
            sel->own[at++] = '\n';
        }
        OPL_WARN_F("mods", "%s: %s in the mod's folder is used in place of the generated %s; delete it to use the "
                   "generated one", mod->id, by, f->outputs[i]);
    }
}

/** @brief Turn the outcome of a lookup or a run into what the mod's entry reads.
 *
 * This alone decides whether a mod runs without files: one with
 * `required = false` does, whatever kept its step from giving them.
 * @param mod The mod, for its id.
 * @param optional The manifest's `required = false`.
 * @param f The outcome.
 * @return The result, or MOD_PREP_NONE when the mod may not enter. */
static mod_prep_sel_t prep_select(const struct openpete_mod* mod, int optional, const openpete_prep_found_t* f) {
    mod_prep_sel_t sel = { .state = MOD_PREP_NONE };
    if (f->key) snprintf(sel.asked, sizeof sel.asked, "%s", openpete_prep_key_hex(f->key));
    if (f->state == OPENPETE_PREP_HIT) {
        snprintf(sel.dir, sizeof sel.dir, "%s", f->dir);
        snprintf(sel.key, sizeof sel.key, "%s", openpete_prep_key_hex(f->key));
        memcpy(sel.digest, f->digest, sizeof sel.digest);
        sel.state = MOD_PREP_READY;
        OPL_INFO_F("mods", "%s: prepared files: %s", mod->id, sel.dir);
        prep_note_overridden(mod, f, &sel);
    } else if (optional) {
        sel.state = MOD_PREP_WITHOUT;
        snprintf(sel.why, sizeof sel.why, "%s", f->why[0] ? f->why : "unknown reason");
        OPL_WARN_F("mods", "%s: enters without prepared files: %s", mod->id, f->why);
    }
    return sel;
}

/** @brief Take over the outcome of a lookup or a run, or hold the mod with the reason there is none.
 * @param mod The mod.
 * @param f The outcome. */
static void prep_settle(struct openpete_mod* mod, const openpete_prep_found_t* f) {
    s_files_moved = 1;
    mod->prep_sel = prep_select(mod, mod->prep_optional, f);
    if (mod->prep_sel.state == MOD_PREP_NONE)
        prep_hold(mod, "its files could not be prepared: %s", f->why[0] ? f->why : "unknown reason");
    else
        mod->held[0] = 0;
}

/** @brief Load a copy of a mod's object and return its prepare step (an openpete_prep_open_fn). */
static openpete_prep_step_fn prep_open(const char* id, const char* path, int kind, char* why) {
    int any;
    void* dl = mod_dlopen(path);
    if (!dl) {
        snprintf(why, OPENPETE_PREP_WHY_MAX, "the mod's object does not load: %s", mod_dlerror());
        return NULL;
    }
    if (mod_check_abi(dl, id, path) != 0 || mod_check_game(id, dl, path, kind, &any) != 0) {
        snprintf(why, OPENPETE_PREP_WHY_MAX, "the mod's object is refused");
        return NULL;
    }
    const openpete_prep_step_fn fn = (openpete_prep_step_fn)mod_dlsym(dl, "openpete_mod_prepare");
    if (!fn) snprintf(why, OPENPETE_PREP_WHY_MAX, "the mod exports no openpete_mod_prepare");
    return fn;
}

/** @brief Refuse an object whose export and manifest disagree about a prepare step.
 * @param id The mod id.
 * @param dl The object, or NULL for a mod without one.
 * @param declared The manifest has a [prepare] block.
 * @return 0 when both or neither name one, else -1 with a line naming the missing half. */
static int mod_check_prepare(const char* id, void* dl, int declared) {
    const int exported = dl && mod_dlsym(dl, "openpete_mod_prepare") != NULL;
    if (exported == declared) return 0;
    if (declared)
        OPL_ERROR_F("mods", "%s: the manifest has a [prepare] block, but the mod exports no openpete_mod_prepare - "
                    "disabled", id);
    else
        OPL_ERROR_F("mods", "%s: the mod exports openpete_mod_prepare, but its manifest has no [prepare] block - "
                    "disabled", id);
    return -1;
}

/** @brief Report whether the game is to end: the player quit, or a request came from outside while a step ran. */
static int prep_quit(const prep_ui_t* ui) { return openpete_prep_end_asked() || (ui && ui->quit()); }

/** @brief Report whether the mod being prepared is to stop: the player skipped it, or the game is to end. */
static int prep_ui_stop(const prep_ui_t* ui) { return prep_quit(ui) || (ui && ui->skipped()); }

/** @brief Compute a mod's key and look for its result, on the lookup thread, showing a long hash.
 * @param mod The mod.
 * @param p Its inputs.
 * @param ui The screen, or NULL.
 * @param f Receives the outcome. */
static void prep_lookup(const struct openpete_mod* mod, const prep_inputs_t* p, const prep_ui_t* ui,
                        openpete_prep_found_t* f) {
    openpete_prep_job_t* job = openpete_prep_lookup_start(&p->in, 0);
    if (!job) {
        *f = (openpete_prep_found_t){ .state = OPENPETE_PREP_ERROR, .why = "out of memory" };
        return;
    }
    uint64_t done = 0, total = 0;
    int waited = 0;
    while (!openpete_prep_lookup_done(job, &done, &total)) {
        if (prep_ui_stop(ui)) openpete_prep_lookup_cancel(job);
        if (ui && waited++ >= 100 && total > 0) {
            char stage[128];
            snprintf(stage, sizeof stage, "Checking the disc for %.60s", mod->name[0] ? mod->name : mod->id);
            ui->progress(stage, (int)(done >> 20), (int)(total >> 20) + 1);
        }
        SDL_Delay(waited < 100 ? 1 : 10);
    }
    openpete_prep_lookup_finish(job, f);
}

/** @brief Start a task that gets a mod's files.
 * @param mod The mod, or the parsed manifest of its change; its object is that of mod_obj_src.
 * @param edits Settings to put over those of config.toml, or NULL.
 * @param retry Pass over a remembered failure.
 * @param again Pass over a stored result as well.
 * @return The task, or NULL when out of memory or when the edits do not fit config.toml. */
static openpete_prep_task_t* prep_task_new(const struct openpete_mod* mod, const openpete_mod_edits_t* edits, int retry,
                                           int again) {
    prep_inputs_t p;
    if (prep_inputs_make(mod, NULL, edits, &p) != 0) return NULL;
    const openpete_prep_task_desc_t desc = {
        .step = { .in = &p.in, .config = p.config, .edits = edits, .log_tag = mod->log_tag, .object = mod_obj_src(mod),
                  .kind = mod->obj_kind, .open = prep_open },
        .flags = retry ? OPENPETE_PREP_RETRY : 0u,
        .again = again,
    };
    p.config = NULL;
    openpete_prep_task_t* t = openpete_prep_task_start(&desc);
    prep_inputs_free(&p);
    return t;
}

/** @brief Run a mod's prepare step for the boot screen and wait for it, at most OPENPETE_PREP_STOP_MS once it was asked to stop.
 * @param mod The mod.
 * @param p Its inputs; the step takes the config over.
 * @param ui The screen, or NULL.
 * @param f The lookup's outcome, whose key the step takes over; receives the run's. */
static void prep_run(const struct openpete_mod* mod, prep_inputs_t* p, const prep_ui_t* ui, openpete_prep_found_t* f) {
    const openpete_prep_task_desc_t desc = { .step = {
        .in = &p->in, .key = f->key, .config = p->config, .log_tag = mod->log_tag,
        .object = mod->obj_path, .kind = mod->obj_kind, .open = prep_open,
    } };
    f->key = NULL;
    openpete_prep_found_free(f);
    memset(f, 0, sizeof *f);
    p->config = NULL;
    openpete_prep_end_watch(1);
    openpete_prep_task_t* task = openpete_prep_task_start(&desc);
    if (!task) {
        openpete_prep_end_watch(0);
        f->state = OPENPETE_PREP_ERROR;
        snprintf(f->why, sizeof f->why, "out of memory");
        return;
    }
    if (ui) ui->skippable(1);
    while (!openpete_prep_task_poll(task)) {
        if (prep_ui_stop(ui)) openpete_prep_task_cancel(task);
        if (ui) {
            openpete_prep_progress_t at;
            char stage[192];
            openpete_prep_task_progress(task, &at);
            snprintf(stage, sizeof stage, "Preparing %.60s%s%s", mod->name[0] ? mod->name : mod->id,
                     at.label[0] ? ": " : "", at.label);
            ui->progress(stage, at.total ? (int)((double)at.done / (double)at.total * 1000.0) : 0, at.total ? 1000 : 0);
        }
        SDL_Delay(5);
    }
    if (ui) ui->skippable(0);
    openpete_prep_task_finish(task, f);
    openpete_prep_end_watch(0);
}

/** @brief Report whether OPENPETE_MODS_PREPARE_REBUILD, a comma-separated list, names a mod. */
static int prep_rebuild_asked(const char* id) {
    const char* list = op_envrow_get("OPENPETE_MODS_PREPARE_REBUILD");
    const size_t n = strlen(id);
    for (const char* p = list; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL)
        if (strncmp(p, id, n) == 0 && (p[n] == 0 || p[n] == ',')) return 1;
    return 0;
}

/** @brief Warn when `files` names no pattern for a source that is compiled into the object: an edit to it would leave old files in place.
 * @param mod The mod, its object built from src/.
 * @param key The key, which knows the declared files. */
static void prep_warn_sources(const struct openpete_mod* mod, const openpete_prep_key_t* key) {
    mod_fvec srcs = { 0 };
    char out[256] = "";
    size_t len = 0;
    int n = 0;
    const size_t skip = strlen(mod->dir) + 1;
    (void)mod_list_srcs(mod->dir, &srcs);
    for (int i = 0; i < (int)mod_fvec_count(&srcs); i++) {
        uint8_t sha[32];
        const char* rel = src_path(&srcs, i) + skip;
        if (openpete_prep_key_file(key, rel, sha) >= 0) continue;
        if (n++ < 4) len += (size_t)snprintf(out + len, len < sizeof out ? sizeof out - len : 0, "%s%s", len ? ", " : "", rel);
        if (len >= sizeof out) len = sizeof out - 1;
    }
    mod_fvec_free(&srcs);
    if (n)
        OPL_WARN_F("mods", "%s: `files` in [prepare] names no pattern for %d compiled source(s) (%s%s): an edit there does "
                   "not make the files again. Add \"src/**\"", mod->id, n, out, n > 4 ? ", ..." : "");
}

/** @brief Look for a mod's result: choose its object, read its inputs, look the key up.
 * @param mod The mod.
 * @param p Receives the inputs when a run is needed.
 * @param ui The screen, or NULL.
 * @param f Receives the outcome when a run is needed.
 * @return 1 when a run is needed; 0 when the mod is settled, or its object is refused, which its load reports. */
static int prep_find(struct openpete_mod* mod, prep_inputs_t* p, const prep_ui_t* ui, openpete_prep_found_t* f) {
    memset(f, 0, sizeof *f);
    memset(p, 0, sizeof *p);
    if (mod_pick_object(mod, s_sdk_dir) <= 0) return 0;
    if (prep_inputs_make(mod, NULL, NULL, p) != 0) {
        f->state = OPENPETE_PREP_ERROR;
        snprintf(f->why, sizeof f->why, "no place to keep them");
    } else {
        prep_lookup(mod, p, ui, f);
    }
    if (f->key && mod->obj_from_src && p->in.file_count) prep_warn_sources(mod, f->key);
    const int again = f->key && !mod->prep_rebuilt && prep_rebuild_asked(mod->id) &&
                      (f->state == OPENPETE_PREP_HIT || f->state == OPENPETE_PREP_FAILED);
    if (f->state == OPENPETE_PREP_MISS || again) return 1;
    if (f->state == OPENPETE_PREP_HIT) atomic_fetch_add(&s_prep_hits, 1);
    prep_settle(mod, f);
    prep_inputs_free(p);
    openpete_prep_found_free(f);
    return 0;
}

/* How often inputs that change during a run start a mod over in one boot. */
#define PREP_TRIES 3

/** @brief Run a mod's step for a missing result and settle the mod, starting over from its sources when an input changed meanwhile.
 * @param mod The mod.
 * @param p Its inputs, freed.
 * @param ui The screen, or NULL.
 * @param f The lookup's outcome, freed. */
static void prep_make(struct openpete_mod* mod, prep_inputs_t* p, const prep_ui_t* ui, openpete_prep_found_t* f) {
    for (int left = PREP_TRIES;;) {
        mod->prep_rebuilt = 1;
        prep_run(mod, p, ui, f);
        if (f->state != OPENPETE_PREP_CHANGED || --left == 0) break;
        OPL_INFO_F("mods", "%s: its files or settings changed during the run; starting over", mod->id);
        prep_inputs_free(p);
        openpete_prep_found_free(f);
        mod->obj_picked = 0;
        if (!prep_find(mod, p, ui, f)) return;
    }
    if (f->state == OPENPETE_PREP_CHANGED) snprintf(f->why, sizeof f->why, "its files keep changing");
    prep_settle(mod, f);
    prep_inputs_free(p);
    openpete_prep_found_free(f);
}

/** @brief Keep a mod off at boot for a reason that can pass, and have its enable queued for the first tick. */
__attribute__((format(printf, 2, 3)))
static void prep_hold_later(struct openpete_mod* mod, const char* fmt, ...) {
    char why[OPENPETE_PREP_WHY_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, sizeof why, fmt, ap);
    va_end(ap);
    prep_hold(mod, "%s", why);
    mod->enter_later = 1;
}

/* How a key asked for earlier stands to the inputs now. */
typedef enum { KEY_SAME = 0, KEY_OTHER, KEY_UNKNOWN } key_is_t;

/** @brief Compare a key with that of a mod's inputs as they are now.
 *
 * Without @p read only config.toml is read, and a file or disc whose hash
 * this process does not know for its size and time leaves the answer open.
 * @param mod The mod, or the parsed manifest of its change.
 * @param loaded The settings its entry will read, or NULL for those of config.toml.
 * @param edits Settings to put over them, or NULL.
 * @param read The files may be read.
 * @param want The key.
 * @return How it stands. */
static key_is_t prep_key_is(const struct openpete_mod* mod, const openpete_mod_config_t* loaded,
                            const openpete_mod_edits_t* edits, int read, const char* want) {
    const openpete_prep_ctl_t ctl = {
        .flags = OPENPETE_PREP_KEY_ONLY | OPENPETE_PREP_NO_DISC_READ | (read ? 0u : OPENPETE_PREP_NO_FILE_READ),
    };
    prep_inputs_t p;
    if (prep_inputs_make(mod, loaded, edits, &p) != 0) return KEY_OTHER;
    openpete_prep_found_t f;
    openpete_prep_lookup(&p.in, &ctl, &f);
    const key_is_t is = f.state == OPENPETE_PREP_UNKNOWN ? KEY_UNKNOWN
                        : f.state == OPENPETE_PREP_MISS && strcmp(openpete_prep_key_hex(f.key), want) == 0 ? KEY_SAME
                                                                                                         : KEY_OTHER;
    openpete_prep_found_free(&f);
    prep_inputs_free(&p);
    return is;
}

/** @brief Test, as the last step before a mod's entry at boot or in a reload, that its result belongs to the manifest and to the settings already loaded for it.
 *
 * A mismatch holds the mod: its object is loaded by now, and another one may
 * be what the new files need.
 * @param mod The mod, its config loaded.
 * @return 0 when it may enter, -1 when it is held. */
static int prep_entry_check(struct openpete_mod* mod) {
    if (!mod->prep_declared || mod->prep_sel.state == MOD_PREP_WITHOUT) return 0;
    const openpete_mod_config_t* const cfg = openpete_mods_config_table(mod);
    key_is_t is = mod->prep_sel.state == MOD_PREP_READY ? prep_key_is(mod, cfg, NULL, 0, mod->prep_sel.asked) : KEY_OTHER;
    if (is == KEY_UNKNOWN) is = prep_key_is(mod, cfg, NULL, 1, mod->prep_sel.asked);
    if (is == KEY_SAME) return 0;
    prep_hold_later(mod, "its files or settings changed while it was loaded");
    return -1;
}

/* ---- the prepare step beside a running game ------------------------------ */

/* How often inputs that somebody else changes start a mod over, and how long
 * files that are written all the time are waited for. */
#define PREP_SETTLE_MS 10000
static const char k_restless[] = "something keeps changing its files or settings; try again when nothing writes to them";
static const char k_ends[] = "the game ends";
static const char k_blocked[] = "another mod is still making files and does not stop. Start the game again to get them";
static const char k_undone[] = "the settings are back to those the mod runs with";

/** @brief Count one more start after a change of the inputs.
 * @param tries The count.
 * @return 1 when it may start over, 0 when it has done so often enough. */
static int start_over(int* tries) { return ++*tries < PREP_TRIES; }

/** @brief Report whether files whose last writing is too recent to trust their time may be waited for.
 * @param by When they are given up; set by the first call.
 * @return 1 while they may. */
static int may_settle(Uint64* by) {
    const Uint64 now = SDL_GetTicks(); /* clock-guard: wall */
    if (!*by) *by = now + PREP_SETTLE_MS;
    return now < *by;
}

/** @brief Take requests from outside to end the process while any task lives, and serve one as the player's quit.
 *
 * One that came as the last task ended is served too. The quit stops what
 * runs (prep_tasks_end). */
static void prep_watch(void) {
    static _Atomic int s_on;
    int live = 0;
    for (int i = 0; i < mod_count(); i++) live |= mod_at(i)->task != NULL;
    if (atomic_exchange(&s_on, live) != live) openpete_prep_end_watch(live);
    if (!openpete_prep_end_take()) return;
    OPL_INFO_F("mods", "%s", "the game was asked to end during a prepare step: it quits");
    openpete_quit();
}

/** @brief Take the outcome of a mod's ended task and free the task.
 * @param mod The mod.
 * @param f Receives the outcome, for openpete_prep_found_free. */
static void task_take(struct openpete_mod* mod, openpete_prep_found_t* f) {
    openpete_prep_task_finish(mod->task, f);
    mod->task = NULL;
    if (f->state == OPENPETE_PREP_HIT) atomic_fetch_add(&s_prep_hits, 1);
    openpete_prep_shelf_changed();
}

/** @brief Cancel a mod's task that waits behind a step that was given up and has not ended, since that wait might never end.
 * @param mod The mod, with a task.
 * @return 1 when it was cancelled. */
static int task_unblock(struct openpete_mod* mod) {
    openpete_prep_progress_t at;
    openpete_prep_task_progress(mod->task, &at);
    if (at.phase != OPENPETE_PREP_WAITING || !openpete_prep_lane_blocked()) return 0;
    OPL_ERROR_F("mods", "%s: its files wait for %s, whose prepare step does not stop", mod->id, at.label);
    openpete_prep_task_cancel(mod->task);
    return 1;
}

/** @brief Report whether a mod's task has ended, on request waiting for that.
 *
 * The wait goes on polling the other mods' tasks, since one that was
 * cancelled and does not stop has to be abandoned to free this one. Behind an
 * abandoned step the task is cancelled, since that wait might never end, and
 * so it is when the game quits.
 * @param mod The mod, with a task.
 * @param sync Wait.
 * @return 1 when it has ended. */
static int task_ended(struct openpete_mod* mod, int sync) {
    while (!openpete_prep_task_poll(mod->task)) {
        if (!sync) return 0;
        (void)task_unblock(mod);
        for (int i = 0; i < mod_count(); i++)
            if (mod_at(i)->task) (void)openpete_prep_task_poll(mod_at(i)->task);
        prep_watch();
        if (openpete_shutdown_requested()) openpete_prep_task_cancel(mod->task);
        SDL_Delay(1);
    }
    return 1;
}

/** @brief Forget what kept a mod and its dependencies from their files, before an enable a person or a schedule asks for.
 * @param mod The mod.
 * @param depth Dependency depth of @p mod. */
static void prep_try_again(struct openpete_mod* mod, int depth) {
    if (mod->entered || depth > MOD_PREP_DEPTH) return;
    if (mod->prep_sel.state == MOD_PREP_WITHOUT) mod->prep_sel.state = MOD_PREP_NONE;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        if (dep) prep_try_again(dep, depth + 1);
    }
}

/** @brief Read the settings of a mod that is off again when config.toml is another file than the one they came from. */
static void prep_settings_now(struct openpete_mod* mod) {
    char key[65];
    if (config_compute_key(mod->dir, key) == 0 && strcmp(key, mod->cfg_key) == 0) return;
    const int pt_was = openpete_present_thread_borrow();   /* the Mods tab reads them */
    openpete_mods_config_load(mod, mod->dir, mod->log_tag);
    openpete_mods_filters_numbers(&mod->filters, filter_value, mod);
    snprintf(mod->cfg_key, sizeof mod->cfg_key, "%s", key);
    openpete_present_thread_return(pt_was);
}

/** @brief Take a mod's outcome over (prep_settle) where the Mods tab does not read it meanwhile.
 * @param mod The mod.
 * @param f The outcome.
 * @return 0 when the mod may enter, -1 when it is held. */
static int prep_decide(struct openpete_mod* mod, const openpete_prep_found_t* f) {
    const int pt_was = openpete_present_thread_borrow();
    prep_settle(mod, f);
    openpete_present_thread_return(pt_was);
    return mod->prep_sel.state == MOD_PREP_NONE ? -1 : 0;
}

/** @brief Make an outcome of a reason that is none of the store's or the step's.
 * @param why The reason.
 * @return The outcome, which holds nothing to free. */
static openpete_prep_found_t prep_no_files(const char* why) {
    openpete_prep_found_t f = { .state = OPENPETE_PREP_ERROR };
    snprintf(f.why, sizeof f.why, "%s", why);
    return f;
}

/** @brief Give up an enable's files.
 * @param mod The mod.
 * @param why The reason.
 * @return As prep_decide. */
static int prep_give_up(struct openpete_mod* mod, const char* why) {
    const openpete_prep_found_t f = prep_no_files(why);
    return prep_decide(mod, &f);
}

/** @brief Report whether settings were written for a mod that is off since this was asked last. */
static int applied_since(struct openpete_mod* mod) {
    const int n = atomic_load(&mod->applied), since = n != mod->applied_seen;
    mod->applied_seen = n;
    return since;
}

/** @brief Take the outcome of the task an enable waited for.
 * @param mod The mod; its task has ended.
 * @param req The enable.
 * @return 0 when the mod has a selection or another task is to follow, -1 when it stays off. */
static int prep_take(struct openpete_mod* mod, toggle_req_t* req) {
    const int stopped = openpete_prep_task_cancelled(mod->task);
    openpete_prep_found_t f;
    int rc = 0;
    task_take(mod, &f);
    if (f.state == OPENPETE_PREP_CHANGED) {
        if (!applied_since(mod) && !start_over(&req->tries)) rc = prep_give_up(mod, k_restless);
    } else if (f.state == OPENPETE_PREP_CANCELLED && stopped) {
        if (openpete_shutdown_requested()) rc = -1;
        else if ((req->sync || req->behind) && openpete_prep_lane_blocked()) rc = prep_give_up(mod, k_blocked);
        req->behind = 0;
    } else {
        rc = prep_decide(mod, &f);
    }
    openpete_prep_found_free(&f);
    return rc;
}

/** @brief Test the selection of a waiting enable against the inputs as they are now.
 *
 * Going without files stands until somebody applies a setting: there are none
 * that could belong to other inputs.
 * @param mod The mod, its settings read.
 * @param req The enable.
 * @return 1 when it holds, 0 when files have to be looked for, -1 when the mod stays off because its inputs do not stand still. */
static int prep_holds(struct openpete_mod* mod, toggle_req_t* req) {
    if (mod->prep_sel.state == MOD_PREP_NONE || mod->make_again) return 0;
    if (mod->prep_sel.state == MOD_PREP_WITHOUT) return !applied_since(mod);
    const key_is_t is = prep_key_is(mod, openpete_mods_config_table(mod), NULL, req->sync, mod->prep_sel.asked);
    if (is == KEY_SAME) return 1;
    if (is == KEY_UNKNOWN ? may_settle(&req->settle_by) : applied_since(mod) || start_over(&req->tries)) return 0;
    return prep_give_up(mod, k_restless) == 0 ? 1 : -1;
}

/** @brief Start the task of a waiting enable, for the inputs as they are now.
 * @param mod The mod, not entered and without a task.
 * @param req The enable.
 * @return 0, or -1 when the mod stays off. */
static int prep_enable_start(struct openpete_mod* mod, toggle_req_t* req) {
    char stamp[65];
    (void)applied_since(mod);   /* the task has them all */
    mod->prep_sel.state = MOD_PREP_NONE;
    src_stamp_now(mod, stamp);
    if (strcmp(stamp, mod->src_stamp) != 0) mod->obj_from_src = 0;   /* its object is of older sources */
    mod->task = prep_task_new(mod, NULL, 1, mod->make_again);
    mod->make_again = 0;
    req->remade = 1;
    return mod->task ? 0 : prep_give_up(mod, "no memory or no place to keep them");
}

/** @brief Take a waiting enable of a mod with a prepare step one step on: a result chosen for the inputs as they are, a task, or a reason to stay off.
 *
 * A mod that may run without files does not wait behind a step that does not
 * stop; one that needs them does, until its thread returns or the player cancels.
 * @param mod The mod, not entered.
 * @param req The enable.
 * @return 0 with a selection whose key holds now, 1 while a task runs, -1 when the mod stays off. */
static int prep_get(struct openpete_mod* mod, struct toggle_req* req) {
    for (;;) {
        if (mod->task) {
            mod->task_for = MOD_TASK_ENABLE;
            if (mod->prep_optional && !req->sync) req->behind |= task_unblock(mod);
            if (!task_ended(mod, req->sync)) return 1;
            if (prep_take(mod, req) != 0) return -1;
        }
        prep_settings_now(mod);
        const int holds = prep_holds(mod, req);
        if (holds != 0) return holds > 0 ? 0 : -1;
        if (prep_enable_start(mod, req) != 0) return -1;
    }
}

/* ---- a change of a running mod ------------------------------------------- */

/** @brief Drop the settings of a mod's change and tell the player, in the log and on the screen.
 * @param mod The mod.
 * @param why The reason. */
static void change_unsaved(struct openpete_mod* mod, const char* why) {
    mod_change_t* c = &mod->change;
    if (!c->edits.n) return;
    OPL_WARN_F("mods", "%s: %d setting(s) not saved: %s", mod->id, c->edits.n, why);
    openpete_osd_notify("host", "mods.config", 0, "%s: SETTING%s NOT SAVED", mod->name[0] ? mod->name : mod->id,
                        c->edits.n > 1 ? "S" : "");
    mod->ask_told = 1;
    toggle_in_lock();
    openpete_mod_edits_clear(&c->edits);
    toggle_in_unlock();
}

/** @brief End a mod's change, whatever came of it: stop what works for it and forget what it was to do. */
static void change_end(struct openpete_mod* mod) {
    mod_change_t* c = &mod->change;
    if (mod->task && mod->task_for == MOD_TASK_CHANGE) openpete_prep_task_cancel(mod->task);
    c->active = c->moved = c->again = c->retry = c->restart = c->tries = 0;
    c->settle_by = 0;
    c->chosen.state = MOD_PREP_NONE;
}

/** @brief Give up a mod's change: nothing is written, and the mod stays what it is.
 * @param mod The mod; one without a change is left alone.
 * @param why The reason. */
static void change_drop(struct openpete_mod* mod, const char* why) {
    mod_change_t* c = &mod->change;
    if (!c->active) return;
    change_unsaved(mod, why);
    OPL_WARN_F("mods", "%s: the change is dropped: %s - keeping the running mod", mod->id, why);
    snprintf(c->why, sizeof c->why, "%s", why);
    c->restless = strcmp(why, k_restless) == 0;
    s_files_moved = 1;
    change_end(mod);
}

/** @brief End what a mod's change was to do for its settings: they are not saved, and what else it was begun for goes on without them.
 * @param mod The mod, with a change that no task works for.
 * @param why The reason. */
static void change_fail(struct openpete_mod* mod, const char* why) {
    mod_change_t* c = &mod->change;
    if (!c->edits.n || !c->moved || strcmp(why, k_restless) == 0) {
        change_drop(mod, why);
        return;
    }
    change_unsaved(mod, why);
    c->chosen.state = MOD_PREP_NONE;
    c->restart = 1;
}

/** @brief Parse a mod's manifest as it is now, for a change.
 * @param mod The mod.
 * @return The manifest with the object the change will run, for change_next_free; NULL when it does not parse or names another mod. */
static struct openpete_mod* change_next(const struct openpete_mod* mod) {
    struct openpete_mod* next = (struct openpete_mod*)calloc(1, sizeof *next);
    if (!next) return NULL;
    next->keys_only = 1;
    if (parse_manifest(mod->dir, next, NULL) != 0 || strcmp(next->id, mod->id) != 0) {
        mod_rows_free(next);
        free(next);
        return NULL;
    }
    const int fresh = mod->staged[0] != 0;
    snprintf(next->obj_path, sizeof next->obj_path, "%s", fresh ? mod->staged : mod_obj_src(mod));
    next->obj_kind = fresh ? MOD_OBJ_GAME : mod->obj_kind;
    next->obj_from_src = fresh || mod->obj_from_src;
    return next;
}

/** @brief Free what change_next returned. */
static void change_next_free(struct openpete_mod* next) {
    if (!next) return;
    mod_rows_free(next);
    free(next);
}

/** @brief Report whether a change comes to what the mod runs with already. */
static int change_idle(const struct openpete_mod* mod) {
    const mod_change_t* c = &mod->change;
    return c->quiet && !c->edits.n && strcmp(c->chosen.dir, mod->prep_sel.dir) == 0;
}

/** @brief Write a change's settings, now that their files are there, and ask for the reload.
 * @param mod The mod; its change holds what the reload takes. */
static void change_finish(struct openpete_mod* mod) {
    mod_change_t* c = &mod->change;
    if (c->edits.n && openpete_mods_config_write(mod->dir, mod->log_tag, c->edits.n, c->edits.rows) != 0) {
        change_fail(mod, "config.toml could not be written");
        return;
    }
    if (c->edits.n) openpete_bugrec_taint(BUGREC_TAINT_MOD_CONFIG);
    if (!change_idle(mod)) mod->cfg_reload_pending = 1;
    toggle_in_lock();
    openpete_mod_edits_clear(&c->edits);
    toggle_in_unlock();
    mod->prep_next = c->chosen;
    c->why[0] = 0;
    change_end(mod);
}

static void change_choose(struct openpete_mod* mod, const openpete_prep_found_t* f);

/** @brief Start, or start over, the task of a mod's change with everything the change holds by now, or give its files up when its inputs do not stand still.
 * @param mod The mod; neither a task nor a shader job works for it. */
static void change_start(struct openpete_mod* mod) {
    mod_change_t* c = &mod->change;
    c->restart = 0;
    c->chosen.state = MOD_PREP_NONE;
    if (c->tries >= PREP_TRIES) {
        const openpete_prep_found_t f = prep_no_files(k_restless);
        change_choose(mod, &f);
        return;
    }
    if (mod_stage(mod) != 0) {
        change_drop(mod, "its sources do not compile");
        return;
    }
    struct openpete_mod* next = change_next(mod);
    if (!next) {
        change_drop(mod, "its manifest cannot be used");
    } else if (!next->prep_declared) {
        memset(&c->chosen, 0, sizeof c->chosen);
        change_finish(mod);
    } else {
        c->optional = next->prep_optional;
        mod->task = prep_task_new(next, &c->edits, c->retry, c->again);
        mod->task_for = MOD_TASK_CHANGE;
        if (!mod->task) change_fail(mod, "its files could not be prepared: no memory, or the settings do not fit config.toml");
    }
    change_next_free(next);
}

/** @brief Start the off-thread compile of the shaders a change's reload registers, as a live enable does (prep_start).
 *
 * A schedule's reload compiles on its own tick.
 * @param mod The mod, its change's files chosen.
 * @param next The manifest the reload reads.
 * @return 1 when a job runs in mod->prep, 0 when there is nothing to compile. */
static int change_shaders(struct openpete_mod* mod, struct openpete_mod* next) {
    if (mod->change.sync || change_idle(mod)) return 0;
    prep_shaders_t* ps = (prep_shaders_t*)calloc(1, sizeof *ps);
    if (!ps) return 0;
    next->prep_sel = mod->change.chosen;
    next->dl = mod->dl;   /* a mod with code registers what lies in shaders/ */
    prep_collect(next, ps, 0);
    if (ps->n) mod->prep = mod_prep_submit(mod->id, prep_shaders_run, ps, prep_shaders_free);
    else prep_shaders_free(ps);
    return mod->prep != NULL;
}

/** @brief Go on with what was chosen for a change when it belongs to the inputs as they are now, else start over.
 * @param mod The mod.
 * @param compiled Its shaders are compiled. */
static void change_commit(struct openpete_mod* mod, int compiled) {
    mod_change_t* c = &mod->change;
    struct openpete_mod* next = mod_stage(mod) == 0 ? change_next(mod) : NULL;
    if (!next) {
        change_drop(mod, "its manifest or its sources cannot be used");
        return;
    }
    const key_is_t is = c->chosen.state == MOD_PREP_WITHOUT ? KEY_SAME
                                                            : prep_key_is(next, NULL, &c->edits, c->sync, c->chosen.asked);
    if (is == KEY_SAME) {
        if (compiled || !change_shaders(mod, next)) change_finish(mod);
    } else if (is == KEY_UNKNOWN ? may_settle(&c->settle_by) : start_over(&c->tries)) {
        c->again = 0;   /* the files were made: the next lookup finds them when nothing changed */
        c->restart = 1;
    } else {
        const openpete_prep_found_t f = prep_no_files(k_restless);
        change_choose(mod, &f);
    }
    change_next_free(next);
}

/** @brief Choose what a change runs with from the outcome of its files.
 *
 * A mod that has files keeps them, its settings and its object when the new
 * files do not come, also when it may run without.
 * @param mod The mod.
 * @param f The outcome. */
static void change_choose(struct openpete_mod* mod, const openpete_prep_found_t* f) {
    mod_change_t* c = &mod->change;
    c->chosen = prep_select(mod, c->optional && mod->prep_sel.state != MOD_PREP_READY, f);
    c->restless = strcmp(f->why, k_restless) == 0;
    if (c->chosen.state != MOD_PREP_NONE) change_commit(mod, 0);
    else change_fail(mod, f->why);
}

/** @brief Take the outcome of a change's task.
 * @param mod The mod; its task has ended. */
static void change_take(struct openpete_mod* mod) {
    mod_change_t* c = &mod->change;
    openpete_prep_found_t f;
    task_take(mod, &f);
    if (f.state == OPENPETE_PREP_CANCELLED) snprintf(f.why, sizeof f.why, "%s", k_blocked);
    if (!c->active || c->restart) {
        /* dropped, or of older settings */
    } else if (f.state == OPENPETE_PREP_CANCELLED && openpete_shutdown_requested()) {
        change_drop(mod, k_ends);
    } else if (f.state == OPENPETE_PREP_CHANGED && start_over(&c->tries)) {
        c->restart = 1;
    } else {
        if (f.state == OPENPETE_PREP_CHANGED) snprintf(f.why, sizeof f.why, "%s", k_restless);
        change_choose(mod, &f);
    }
    openpete_prep_found_free(&f);
}

/** @brief Take the compiled shaders of a change that still stands, or drop those of one that does not.
 * @param mod The mod; its shader job has ended. */
static void change_compiled(struct openpete_mod* mod) {
    mod_prep_release(mod->prep);
    mod->prep = NULL;
    if (mod->change.chosen.state != MOD_PREP_NONE) change_commit(mod, 1);
    else openpete_mods_shader_prepare_forget(mod->dir);
}

/** @brief Take a mod's change as far as it goes now; a schedule's goes to its end. */
static void change_step(struct openpete_mod* mod) {
    mod_change_t* c = &mod->change;
    do {
        if (mod->task && mod->task_for == MOD_TASK_CHANGE) {
            if (!task_ended(mod, c->sync)) return;
            change_take(mod);
        }
        if (mod->prep && mod->entered) {
            while (c->sync && !mod_prep_done(mod->prep)) SDL_Delay(1);
            if (!mod_prep_done(mod->prep)) return;
            change_compiled(mod);
        }
        if (c->active && c->restart && !mod->task) change_start(mod);
    } while (c->active && c->sync);
}

/** @brief Begin a change of a running mod, or have the one that waits start over.
 *
 * How often inputs may change before it is given up counts from its
 * beginning, and from the last time a person asked.
 * @param mod The mod, entered.
 * @param what CHANGE_*: who asks.
 * @param sync The sim thread waits for it. */
static void change_begin(struct openpete_mod* mod, unsigned what, int sync) {
    mod_change_t* c = &mod->change;
    c->quiet = (what & CHANGE_QUIET) && (!c->active || c->quiet);
    if (!c->active || (what & (CHANGE_AGAIN | CHANGE_RETRY))) {
        c->tries = 0;
        c->settle_by = 0;
    }
    c->active = c->restart = 1;
    c->chosen.state = MOD_PREP_NONE;
    c->moved |= (what & CHANGE_MOVED) != 0;
    c->again |= (what & CHANGE_AGAIN) != 0;
    c->retry |= (what & CHANGE_RETRY) != 0;
    c->sync = sync;
    if (mod->task && mod->task_for == MOD_TASK_CHANGE) openpete_prep_task_cancel(mod->task);
    change_step(mod);
}

/** @brief Read a setting's value in the type an edit has: from a table, else the default of the mod's row for it.
 * @param mod The mod.
 * @param cfg The table.
 * @param like The edit.
 * @param buf Holds a text value, 128 bytes.
 * @param out Receives the value.
 * @return 1, or 0 when neither knows the setting. */
static int change_value_now(const struct openpete_mod* mod, const openpete_mod_config_t* cfg,
                            const openpete_mods_cfg_edit_t* like, char* buf, openpete_mods_cfg_edit_t* out) {
    char text[256];
    const mod_cfg_row_t* row = NULL;
    for (int i = 0; i < mod_cfg_count(mod) && !row; i++)
        if (strcmp(mod_cfg_at(mod, i)->key, like->key) == 0) row = mod_cfg_at(mod, i);
    const int have = openpete_mod_config_text(cfg, like->key, text, sizeof text);
    if (!have && !row) return 0;
    *out = *like;
    out->sval = buf;
    buf[0] = 0;
    if (like->type == 's') (void)openpete_mod_config_str(cfg, like->key, row ? row->def_s : "", buf, 128);
    else if (like->type == 'd') out->fval = openpete_mod_config_float(cfg, like->key, row ? row->def_d : 0.0);
    else if (like->type == 'b') out->ival = openpete_mod_config_bool(cfg, like->key, row && row->def_i);
    else out->ival = openpete_mod_config_int(cfg, like->key, row ? row->def_i : 0);
    return 1;
}

/** @brief Report whether a table, or without a row in it the default, gives a setting the value of an edit. */
static int change_has(const struct openpete_mod* mod, const openpete_mod_config_t* cfg, const openpete_mods_cfg_edit_t* e) {
    char buf[128];
    openpete_mods_cfg_edit_t now;
    return cfg && change_value_now(mod, cfg, e, buf, &now) && openpete_mod_edit_same(&now, e);
}

/** @brief Report whether a mod's [prepare] block declares a setting. */
static int prep_names_setting(const struct openpete_mod* mod, const char* key) {
    for (int i = 0; i < (int)mod_fvec_count(&mod->prep_rows); i++)
        if (mod_prep_at(mod, i)->kind == MOD_PREP_ROW_CONFIG && strcmp(mod_prep_at(mod, i)->text, key) == 0) return 1;
    return 0;
}

/** @brief Add settings to the change of a running mod with a prepare step.
 *
 * One that has its value already, pending or running, adds nothing, and one
 * that goes back to the running value leaves the change. The file has to hold
 * the running value too: a hand can have left another one there. A setting
 * the files depend on makes a task that runs start over; the others are
 * written with the rest.
 * @param mod The mod, entered.
 * @param n The number of settings.
 * @param e The settings.
 * @param sync The sim thread waits for the files. */
static void change_apply(struct openpete_mod* mod, int n, const openpete_mods_cfg_edit_t* e, int sync) {
    mod_change_t* c = &mod->change;
    openpete_mod_config_t* const file = openpete_mod_config_read(mod->dir, mod->log_tag);
    const openpete_mod_config_t* const cfg = openpete_mods_config_table(mod);
    int changed = 0, listed = 0;
    toggle_in_lock();
    for (int i = 0; i < n; i++) {
        const int runs = change_has(mod, cfg, &e[i]) && change_has(mod, file, &e[i]);
        const int moved = runs ? openpete_mod_edits_drop(&c->edits, e[i].key) : openpete_mod_edits_set(&c->edits, &e[i]) > 0;
        changed |= moved;
        listed |= moved && prep_names_setting(mod, e[i].key);
    }
    toggle_in_unlock();
    openpete_mod_config_free(file);
    if (!changed) return;
    if (c->active && !c->edits.n && !c->moved) {
        change_drop(mod, k_undone);
        c->why[0] = 0;   /* what the player did is no reason to show */
    } else if (!c->active || listed || sync) {
        change_begin(mod, CHANGE_SETTINGS | CHANGE_RETRY, sync);
    }
}

/** @brief Add the sizes and times of the files a mod's prepare step may read to a hash, without reading them. */
static void prep_stamp_inputs(const struct openpete_mod* mod, openpete_sha256_ctx* h) {
    prep_inputs_t p;
    if (prep_inputs_make(mod, NULL, NULL, &p) != 0) return;
    char stamp[65];
    openpete_prep_files_stamp(&p.in, stamp);
    openpete_sha256_update(h, stamp, strlen(stamp));
    prep_inputs_free(&p);
}

/** @brief Report whether the files a running mod has are those of its manifest, settings and files as they are now, as far as that is known without reading them. */
static int change_stands(const struct openpete_mod* mod) {
    struct openpete_mod* next = change_next(mod);
    const int stands = next && next->prep_declared && prep_key_is(next, NULL, NULL, 0, mod->prep_sel.asked) == KEY_SAME;
    change_next_free(next);
    return stands;
}

/** @brief Begin a change when a mod's inputs are others than those the hot-reload poll saw last.
 *
 * What failed or was cancelled is not tried again until something moves, and
 * what was given up because it kept moving not before two looks in a row
 * find the same and what it runs with instead is loaded.
 * @param mod The mod, entered, with a prepare step.
 * @param seen The hashes of its sources, settings and shaders.
 * @param quiet They are those it runs with. */
static void change_poll_inputs(struct openpete_mod* mod, const char* seen, int quiet) {
    char toml[MOD_PATH_MAX + 16];
    uint8_t manifest[32] = { 0 }, all[32];
    openpete_sha256_ctx h;
    snprintf(toml, sizeof toml, "%s/mod.toml", mod->dir);
    (void)openpete_mod_file_digest(toml, manifest);
    openpete_sha256_init(&h);
    openpete_sha256_update(&h, seen, strlen(seen));
    openpete_sha256_update(&h, manifest, sizeof manifest);
    prep_stamp_inputs(mod, &h);
    openpete_sha256_final(&h, all);
    char now[65];
    for (int i = 0; i < 32; i++) snprintf(now + 2 * i, 3, "%02x", all[i]);
    mod_change_t* c = &mod->change;
    const int moved = strcmp(now, mod->poll_tried) != 0;
    snprintf(mod->poll_tried, sizeof mod->poll_tried, "%s", now);
    if (c->restless ? moved || c->active : !moved) return;
    c->restless = 0;
    /* A manifest holds more than the key does, such as a texture filter's channels. */
    openpete_sha256_hex(manifest, now);
    if (mod->poll_toml[0] && strcmp(now, mod->poll_toml) != 0) quiet = 0;
    snprintf(mod->poll_toml, sizeof mod->poll_toml, "%s", now);
    if (quiet && !c->active && change_stands(mod)) return;
    if (c->active) c->tries++;   /* at the last one change_start gives the files up, once nothing works for them */
    change_begin(mod, CHANGE_MOVED | (quiet ? CHANGE_QUIET : 0u), 0);
}

/** @brief Make a mod's files anew, as the player asks: for the running mod, for the enable that failed, or for later.
 * @param mod The mod, with a prepare step. */
static void prep_rebuild(struct openpete_mod* mod) {
    if (mod->entered) {
        change_begin(mod, CHANGE_MOVED | CHANGE_AGAIN | CHANGE_RETRY, 0);
        return;
    }
    openpete_prep_progress_t at = { 0 };
    if (mod->task) openpete_prep_task_progress(mod->task, &at);
    if (at.phase != OPENPETE_PREP_LOOKING) return;   /* they are being made */
    mod->make_again = 1;
    if (mod->task) openpete_prep_task_cancel(mod->task);   /* an enable starts it again; one for later is started below */
    if (mod->task && mod->task_for == MOD_TASK_ENABLE) return;
    if (mod->held[0]) {
        (void)request_ask(mod->id, REQ_TOGGLE, 1, 0);
        return;
    }
    openpete_prep_found_t f;
    if (mod->task && openpete_prep_task_poll(mod->task)) {
        task_take(mod, &f);
        openpete_prep_found_free(&f);
    }
    if (mod->task) return;
    mod->make_again = 0;
    mod->task_for = MOD_TASK_STORE;
    mod->task = prep_task_new(mod, NULL, 1, 1);
}

/** @brief At a tick boundary or in a paused pass, take every task that no enable waits for one step on. */
static void prep_pump(void) {
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        change_step(mod);
        if (!mod->task || mod->task_for != MOD_TASK_STORE || !openpete_prep_task_poll(mod->task)) continue;
        openpete_prep_found_t f;
        task_take(mod, &f);
        if (f.state != OPENPETE_PREP_CANCELLED) {
            (void)prep_decide(mod, &f);
            mod_select_assets(mod);
        }
        openpete_prep_found_free(&f);
    }
    prep_watch();
}

/* ---- what the menus show of it --------------------------------------------- */

static atomic_int s_files_copies;  /* how often files_publish wrote */
static atomic_int s_files_working; /* the first mod a menu can cancel, as index + 1; 0 for none */
static atomic_int s_files_others;  /* how many more there are */

/** @brief Find the player's enable of a mod that waits. */
static const toggle_req_t* enable_waiting(const struct openpete_mod* mod) {
    for (size_t r = 0; r < mod_fvec_count(&s_toggle_q); r++) {
        const toggle_req_t* q = (const toggle_req_t*)mod_fvec_at(&s_toggle_q, r);
        if (q->act == REQ_TOGGLE && q->on && strcmp(q->id, mod->id) == 0) return q;
    }
    return NULL;
}

/** @brief Find the mod whose task an enable waits for: the mod itself or one it enters with it.
 * @return The mod, or NULL. */
static struct openpete_mod* task_awaited(struct openpete_mod* mod, int depth) {
    if (mod->task) return mod;
    if (mod->entered || depth > MOD_PREP_DEPTH) return NULL;
    for (int d = 0; d < mod_dep_count(mod); d++) {
        struct openpete_mod* dep = mod_by_id(mod_dep_at(mod, d)->id);
        struct openpete_mod* at = dep && !dep->entered ? task_awaited(dep, depth + 1) : NULL;
        if (at) return at;
    }
    return NULL;
}

/** @brief Return the name a player knows a mod by. */
static const char* mod_name_of(const char* id) {
    const struct openpete_mod* mod = mod_by_id(id);
    return mod && mod->name[0] ? mod->name : id;
}

/** @brief Fill in where a task is.
 * @param mod The mod whose row it is for.
 * @param at The mod whose task it is.
 * @param out Receives the step, how far it is, the label and the other mod. */
static void files_of_task(const struct openpete_mod* mod, struct openpete_mod* at, openpete_mods_files_t* out) {
    static const openpete_mods_step_t k_step[] = {
        [OPENPETE_PREP_LOOKING] = OPENPETE_MODS_STEP_CHECKING, [OPENPETE_PREP_WAITING] = OPENPETE_MODS_STEP_WAITING,
        [OPENPETE_PREP_RUNNING] = OPENPETE_MODS_STEP_MAKING,   [OPENPETE_PREP_STOPPING] = OPENPETE_MODS_STEP_STOPPING,
        [OPENPETE_PREP_ENDED] = OPENPETE_MODS_STEP_CHECKING,
    };
    openpete_prep_progress_t p;
    openpete_prep_task_progress(at->task, &p);
    out->step = k_step[p.phase];
    out->done = p.done;
    out->total = p.total;
    if (p.phase == OPENPETE_PREP_WAITING && !p.label[0]) {
        out->step = OPENPETE_MODS_STEP_CHECKING;   /* its turn has come, or nobody holds it up */
    } else if (p.phase == OPENPETE_PREP_WAITING) {
        out->stuck = openpete_prep_lane_blocked();
        snprintf(out->other, sizeof out->other, "%.*s", (int)sizeof out->other - 1, mod_name_of(p.label));
        return;
    }
    snprintf(out->label, sizeof out->label, "%s", p.label);
    if (at != mod) snprintf(out->other, sizeof out->other, "%s", mod_name_of(at->id));
}

/** @brief Describe a mod's files as they are at this boundary.
 * @param mod The mod.
 * @param out Receives the description.
 * @return What its row can cancel. */
static mod_ask_t files_describe(struct openpete_mod* mod, openpete_mods_files_t* out) {
    const mod_change_t* c = &mod->change;
    const mod_prep_sel_t* sel = &mod->prep_sel;
    const mod_ask_t ask = !mod->entered && enable_waiting(mod) ? MOD_ASK_ENABLE
                          : c->active                          ? MOD_ASK_CHANGE
                          : mod->task && mod->task_for == MOD_TASK_STORE && !openpete_prep_task_cancelled(mod->task)
                              ? MOD_ASK_STORE
                              : MOD_ASK_NONE;
    memset(out, 0, sizeof *out);
    out->prepares = mod->prep_declared;
    out->pending = c->edits.n;
    out->present = sel->state == MOD_PREP_READY;
    out->in_use = mod->entered;
    out->overridden = sel->overridden;
    snprintf(out->own, sizeof out->own, "%s", sel->own);
    if (!c->active) snprintf(out->dropped, sizeof out->dropped, "%s", c->why);
    struct openpete_mod* const at = ask == MOD_ASK_ENABLE ? task_awaited(mod, 0) : mod->task ? mod : NULL;
    if (at) files_of_task(mod, at, out);
    else if (ask != MOD_ASK_NONE) out->step = mod->prep ? OPENPETE_MODS_STEP_COMPILING : OPENPETE_MODS_STEP_CHECKING;
    out->cancellable = ask != MOD_ASK_NONE;
    out->enabling = ask == MOD_ASK_ENABLE;
    return ask;
}

/** @brief Tell the player how what they asked for has ended, once.
 *
 * Nothing is told of a cancel, of files that were there already, and of
 * settings whose own notice is on the screen.
 * @param mod The mod, whose ask is over. */
static void files_notice(struct openpete_mod* mod) {
    const char* const name = mod_name_of(mod->id);
    const int cancelled = mod->ask == MOD_ASK_CHANGE && strcmp(mod->change.why, "cancelled") == 0;
    const char* say = NULL;
    if (mod->ask == MOD_ASK_ENABLE && !mod->entered) say = mod->held[0] ? "STAYS OFF" : NULL;
    else if (mod->ask == MOD_ASK_STORE && mod->held[0]) say = "FILES NOT MADE";
    else if (mod->ask == MOD_ASK_CHANGE && mod->change.why[0]) say = cancelled ? NULL : "FILES NOT MADE";
    else if (mod->ask == MOD_ASK_ENABLE && mod->prep_sel.state == MOD_PREP_WITHOUT) say = "ON WITHOUT ITS FILES";
    else if (mod->ask_made && (mod->ask != MOD_ASK_STORE || mod->prep_sel.state == MOD_PREP_READY)) say = "FILES READY";
    if (!say || mod->ask_told) return;
    char key[OPENPETE_OSD_KEY_MAX];
    snprintf(key, sizeof key, "files.%.*s", (int)(sizeof key - sizeof "files."), mod->id);
    openpete_osd_notify("host", key, 0, "%s: %s", name, say);
    OPL_INFO_F("mods", "%s: notice: %s", mod->id, say);
}

/** @brief Copy one mod's description to where the menus read it, and end what its row showed.
 * @param mod The mod.
 * @return 1 when its row can cancel something. */
static int files_publish_one(struct openpete_mod* mod) {
    openpete_mods_files_t now;
    const mod_ask_t ask = files_describe(mod, &now);
    if (mod->ask != MOD_ASK_NONE && ask != mod->ask) files_notice(mod);
    if (ask != mod->ask) mod->ask_made = mod->ask_told = 0;
    mod->ask = ask;
    mod->ask_made |= now.step == OPENPETE_MODS_STEP_MAKING || now.step == OPENPETE_MODS_STEP_WAITING;
    toggle_in_lock();
    mod->files = now;
    toggle_in_unlock();
    return now.cancellable;
}

/** @brief At a tick boundary or in a paused pass, bring what the menus show up to date.
 *
 * While nothing is asked for and nothing has changed it reads four fields of
 * each mod and writes nothing. */
static void files_publish(void) {
    int live = openpete_prep_shelf_step() || mod_fvec_count(&s_toggle_q) > 0;
    for (int i = 0; i < mod_count() && !live; i++) {
        const struct openpete_mod* mod = mod_at(i);
        live = mod->task || mod->prep || mod->change.active;
    }
    if (!live && !atomic_load_explicit(&s_files_moved, memory_order_relaxed)) return;
    atomic_store(&s_files_moved, live);   /* the end of what is live is one more change */
    atomic_fetch_add(&s_files_copies, 1);
    int first = 0, all = 0;
    for (int i = 0; i < mod_count(); i++) {
        if (!files_publish_one(mod_at(i))) continue;
        if (!all++) first = i + 1;
    }
    atomic_store(&s_files_others, all > 1 ? all - 1 : 0);
    atomic_store(&s_files_working, first);
}

int openpete_mods_files_working(int* others) {
    if (others) *others = atomic_load_explicit(&s_files_others, memory_order_relaxed);
    return atomic_load_explicit(&s_files_working, memory_order_relaxed) - 1;
}

int openpete_mods_files(int i, openpete_mods_files_t* out) {
    if (i < 0 || i >= mod_count() || !out) return 0;
    toggle_in_lock();
    *out = mod_at(i)->files;
    toggle_in_unlock();
    return 1;
}

int openpete_mods_cfg_pending(int i, const char* key, openpete_mods_cfg_edit_t* out, char* text, size_t cap) {
    if (i < 0 || i >= mod_count()) return 0;
    toggle_in_lock();
    const openpete_mods_cfg_edit_t* e = openpete_mod_edits_find(&mod_at(i)->change.edits, key);
    if (e) {
        *out = *e;
        snprintf(text, cap, "%s", e->type == 's' && e->sval ? e->sval : "");
    }
    toggle_in_unlock();
    if (!e) return 0;
    out->key = key;
    out->sval = text;
    return 1;
}

/** @brief Report how a stored result's mod stands: as openpete_mods_stored_t's loaded. */
static int stored_loaded(const char* id, const char* game) {
    if (mod_by_id(id)) return strcmp(game, game_get_id()) == 0;
    for (int i = 0; i < openpete_mods_refused_count(); i++) {
        const char *refused = NULL, *why = NULL;
        if (openpete_mods_refused_at(i, &refused, &why) && strcmp(refused, id) == 0) return 0;
    }
    return -1;
}

int openpete_mods_stored(openpete_mods_stored_t* rows, int cap) {
    openpete_prep_shelf_row_t got[MODS_STORED_SHOWN];
    openpete_prep_shelf_ask();
    const int n = openpete_prep_shelf_list(got, cap < MODS_STORED_SHOWN ? cap : MODS_STORED_SHOWN);
    for (int i = 0; i < n && i < cap && i < MODS_STORED_SHOWN; i++) {
        rows[i] = (openpete_mods_stored_t){ .bytes = got[i].bytes, .loaded = stored_loaded(got[i].id, got[i].game),
                                            .deleting = got[i].busy };
        snprintf(rows[i].id, sizeof rows[i].id, "%.*s", (int)sizeof rows[i].id - 1, got[i].id);
        snprintf(rows[i].game, sizeof rows[i].game, "%s", got[i].game);
        snprintf(rows[i].why, sizeof rows[i].why, "%s", got[i].why);
    }
    return n;
}

int openpete_mods_stored_open(const char* id, const char* game) {
    char root[OPENPETE_PATH_MAX], dir[OPENPETE_PATH_MAX + 128];
    if (!openpete_prep_path_ok(id) || !openpete_prep_path_ok(game) ||
        openpete_paths_prepared_dir(root, sizeof root, 0) != 0)
        return -1;
    snprintf(dir, sizeof dir, "%s/%s/%s", root, id, game);
    return folder_show(dir, "stored files");
}

/** @brief Stop every task before the session ends, waiting at most OPENPETE_PREP_STOP_MS for all of them together. */
static void prep_tasks_end(void) {
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        change_drop(mod, k_ends);
        if (mod->task) openpete_prep_task_cancel(mod->task);
    }
    for (int i = 0; i < mod_count(); i++) {
        struct openpete_mod* mod = mod_at(i);
        if (!mod->task) continue;
        while (!openpete_prep_task_poll(mod->task)) SDL_Delay(1);
        openpete_prep_found_t f;
        task_take(mod, &f);
        openpete_prep_found_free(&f);
    }
    prep_watch();   /* nothing is left to watch for */
    numbers_save(1);
    for (size_t q = 0; q < toggle_take_requests(); q++) {
        toggle_req_t* req = (toggle_req_t*)mod_fvec_at(&s_toggle_q, q);
        if (req->act == REQ_APPLY) OPL_WARN_F("mods", "%s: %d setting(s) not saved: %s", req->id, req->edits.n, k_ends);
        openpete_mod_edits_clear(&req->edits);
    }
}

/** @brief Keep a mod off when one it depends on is held, for the reason that one has now.
 * @param mod The mod.
 * @param dep The dependency, or NULL.
 * @return 1 when the mod is held. */
static int prep_hold_for(struct openpete_mod* mod, const struct openpete_mod* dep) {
    if (!dep || !dep->held[0]) return 0;
    char why[OPENPETE_PREP_WHY_MAX];
    snprintf(why, sizeof why, "it needs %s, which stays off: %.300s", dep->id, dep->held);
    if (strcmp(why, mod->held) != 0) {
        const int pt_was = openpete_present_thread_borrow();   /* the Mods tab reads it */
        prep_hold(mod, "%s", why);
        openpete_present_thread_return(pt_was);
    }
    mod->enter_later |= dep->enter_later;
    return 1;
}

/** @brief Test before a reload that the change has its prepared files, when the mod has or gets a prepare step.
 *
 * The files are those of a finished change, and the test is that the
 * manifest, the settings and the object are still the ones they were made
 * for. Otherwise the running mod stays and a change begins, which asks for
 * the reload again. A manifest without the block, before and after, is not
 * parsed here, so its warnings come once.
 * @param mod The mod; its prep_next is what the swap takes.
 * @param prepares The changed manifest has a [prepare] block.
 * @param dl The object the reload would swap in.
 * @param from_src The object was built from the present src/.
 * @return 0 when the reload may go on, else -1. */
static int prep_reload_check(struct openpete_mod* mod, int prepares, void* dl, int from_src) {
    if (!mod->prep_declared && !prepares) return mod_check_prepare(mod->id, dl, 0);
    struct openpete_mod* next = change_next(mod);
    if (!next) {
        OPL_ERROR_F("mods", "%s: reload manifest unreadable - keeping the running object", mod->id);
        return -1;
    }
    int rc = mod_check_prepare(mod->id, dl, next->prep_declared);
    if (rc == 0 && !next->prep_declared) memset(&mod->prep_next, 0, sizeof mod->prep_next);
    if (rc == 0 && next->prep_declared &&
        (mod->prep_next.state == MOD_PREP_NONE ||
         (mod->prep_next.state == MOD_PREP_READY &&
          prep_key_is(next, NULL, NULL, mod->change.sync, mod->prep_next.asked) != KEY_SAME))) {
        rc = -1;
        if (!mod->change.active) change_begin(mod, CHANGE_MOVED, mod->change.sync);
    }
    if (rc == 0) mod->obj_from_src = from_src;
    change_next_free(next);
    return rc;
}

/** @brief api->prepared_dir: the result entry was given. */
static const char* api_prepared_dir(openpete_mod_t* self) {
    return self->prep_sel.dir[0] ? self->prep_sel.dir : NULL;
}

/** @brief Log what prepare steps did so far, when a loaded mod has one. */
static void prep_report(void) {
    openpete_prep_counts_t c;
    openpete_prep_counts(&c);
    OPL_INFO_F("mods", "prepare counts: runs=%d hits=%d records=%d refusals=%d disc_hashes=%d active_max=%d abandoned=%d "
               "menu_copies=%d store_counts=%d",
               c.runs, atomic_load(&s_prep_hits), c.records, c.refusals, openpete_prep_disc_hashes(), c.active_max,
               c.abandoned, atomic_load(&s_files_copies), openpete_prep_shelf_counts());
}

int openpete_mods_prepare_abandoned(void) { return openpete_prep_lane_blocked(); }

/* A mod whose result is missing, between the two halves of the pass. */
typedef struct {
    struct openpete_mod*  mod;
    prep_inputs_t         p;
    openpete_prep_found_t f;
} prep_todo_t;

typedef struct {
    boot_plan_t*     plan;
    const prep_ui_t* ui;
    prep_todo_t*     items;
    int              n;
} prep_pass_t;

/** @brief Hold a mod of the pass when a mod it depends on is held. */
static int prep_deps_held(const boot_plan_t* plan, struct openpete_mod* mod) {
    for (int d = 0; d < mod_dep_count(mod); d++) {
        const int j = topo_find(&plan->tc, mod_dep_at(mod, d)->id);
        if (j >= 0 && prep_hold_for(mod, pend_at(&plan->pending, j))) return 1;
    }
    return 0;
}

/** @brief Settle one mod whose result is missing: run its step unless something keeps it from running. */
static void prep_item_make(boot_plan_t* plan, prep_todo_t* it, const prep_ui_t* ui) {
    const int dropped = prep_quit(ui);
    if (!dropped && !prep_deps_held(plan, it->mod) && !openpete_prep_lane_blocked()) {
        prep_make(it->mod, &it->p, ui, &it->f);
        if (openpete_prep_lane_blocked()) snprintf(plan->stuck, sizeof plan->stuck, "%s", it->mod->id);
        return;
    }
    if (!dropped && !it->mod->held[0])
        prep_hold_later(it->mod, "its files wait for %s, whose prepare step does not stop", plan->stuck);
    prep_inputs_free(&it->p);
    openpete_prep_found_free(&it->f);
}

/** @brief The boot pass as one task (openpete_mods_task_fn): every lookup in load order, then the runs that are needed.
 * @param ud The prep_pass_t.
 * @return 0. */
static int prep_pass_task(void* ud) {
    prep_pass_t* c = (prep_pass_t*)ud;
    boot_plan_t* const plan = c->plan;
    for (int t = 0; t < plan->tc.n_topo && !prep_quit(c->ui); t++) {
        const int i = int_row(&plan->tc.topo, t);
        struct openpete_mod* mod = pend_at(&plan->pending, i);
        if (!mod->prep_declared || !(mod->boot_on || int_row(&plan->must_enter, i))) continue;
        c->items[c->n].mod = mod;
        if (prep_find(mod, &c->items[c->n].p, c->ui, &c->items[c->n].f)) c->n++;
    }
    for (int k = 0; k < c->n; k++) prep_item_make(plan, &c->items[k], c->ui);
    if (prep_quit(c->ui)) mod_prep_shutdown();
    return 0;
}

void openpete_mods_prepare_steps(const openpete_options_t* opts, const openpete_mods_prepare_ui_t* ui,
                                 openpete_mods_run_task_fn run_task) {
    boot_plan_t* const plan = mods_plan_make(opts);
    atomic_store(&s_plan_left, plan);
    int declared = 0;
    for (int i = 0; plan && i < plan->n_pending; i++)
        declared += pend_at(&plan->pending, i)->prep_declared;
    if (!declared) return;
    prep_pass_t c = { plan, ui, (prep_todo_t*)calloc((size_t)declared, sizeof(prep_todo_t)), 0 };
    if (!c.items) return;
    if (run_task) (void)run_task(prep_pass_task, &c);
    else (void)prep_pass_task(&c);
    free(c.items);
    prep_report();
    openpete_prep_end_now();
}

/** @brief Return the key a binding of a mod answers to now, its override in [keys.mod.<id>] included. */
static const char* binding_key(const struct openpete_mod* mod, const mod_binding_t* b) {
    return openpete_keymap_mod_effective_key(mod->id, b->name, b->key);
}

/** @brief Warn of each binding of a later mod that answers to the same key as this one.
 * @param i The index of the binding's mod.
 * @param b The binding. */
static void binding_conflicts(int i, const mod_binding_t* b) {
    char key[80];
    snprintf(key, sizeof key, "%s", binding_key(mod_at(i), b));
    if (strcmp(key, "(unbound)") == 0) return;
    for (int j = i + 1; j < mod_count(); j++)
        for (int k = 0; k < mod_binding_count(mod_at(j)); k++) {
            const mod_binding_t* other = mod_binding_at(mod_at(j), k);
            if (strcmp(key, binding_key(mod_at(j), other)) == 0)
                OPL_WARN_F("mods", "key \"%s\" bound by both %s (%s) and %s (%s)", key, mod_at(i)->id, b->purpose,
                           mod_at(j)->id, other->purpose);
        }
}

/** @brief Name every key that two loaded mods claim, with both purposes.
 *
 * It is legal, since reads are not exclusive, but surprising. The effective
 * keys are compared, not the declared ones: a rebind in [keys.mod.<id>] is
 * how a player resolves a clash, and must end the warning. */
static void mods_binding_conflicts(void) {
    for (int i = 0; i < mod_count(); i++)
        for (int b = 0; b < mod_binding_count(mod_at(i)); b++) binding_conflicts(i, mod_binding_at(mod_at(i), b));
}

/** @brief Queue the enables of the mods a boot left out for a reason that can pass.
 * @param sync The run has no player: they land on the first tick. */
static void prep_queue_late(int sync) {
    for (int i = 0; i < mod_count(); i++)
        if (mod_at(i)->enter_later && mod_at(i)->boot_on) (void)request_ask(mod_at(i)->id, REQ_TOGGLE, 1, sync);
}

int openpete_mods_init(const openpete_options_t* opts) {
    /* The game descriptor is fixed from here on (openpete_mods_set_game_desc). */
    s_mods_init_ran = 1;

    /* The ImGui guard attributes a refused call by mod index; the loader
     * owns the index-to-id mapping. */
    openpete_imgui_guard_set_mod_id_fn(openpete_mods_id);

    /* The registry's write observer and save filter serve the overlay and
     * the settings writer with or without mods; the handle table covers
     * the rows the game module added before this call. */
    openpete_mods_hc_init();

    /* Before the no-mods early return below, so a run that loads nothing
     * still reports the census. */
    mod_vec_census_arm();

    /* Pure vk windowed = native is the sole display and the PSX ordering table
     * is not rasterized, so render-function overrides are visual no-ops. Under
     * psycross / ab / diff / headless the PSX path still rasterizes. */
    s_native_hides_psx = opts && opts->renderer == OPENPETE_RENDERER_VK
                              && !opts->headless;

    /* Before the first mod entry below, which the guard brackets. */
    mods_guard_install(opts);

    mods_hot_reload_arm(opts);
    openpete_texture_filter_boot(opts);
    filter_mark_boot();

    mods_capture_disc_path(opts);

    boot_plan_t* plan = atomic_exchange(&s_plan_left, NULL);
    if (!plan) plan = mods_plan_make(opts);
    if (!plan || plan->n_refs <= 0) {
        mods_plan_free(plan);
        openpete_modsave_on_mods_init();
        openpete_mods_filters_boundary();
        return 0;
    }
    topo_ctx_t* const tc = &plan->tc;
    mod_fvec* const pending = &plan->pending;
    const int n_pending = plan->n_pending;

    /* Phase C: build + load in topo order; a load failure cascades to
     * dependents (their imports would dangle). */
    int loaded = 0, enabled = 0;
    mod_fvec load_ok;   /* int per pending row */
    mod_fvec_init(&load_ok, sizeof(int), 64, NULL, 0);
    (void)mod_fvec_resize(&load_ok, (size_t)n_pending);
    for (int t = 0; t < tc->n_topo; t++) {
        int i = int_row(&tc->topo, t);
        int deps_ok = 1;
        for (int d = 0; d < mod_dep_count(pend_at(pending, i)); d++) {
            int j = topo_find(tc,
                              mod_dep_at(pend_at(pending, i), d)->id);
            if (j < 0 || !int_row(&load_ok, j)) deps_ok = 0;
        }
        if (!deps_ok) {
            OPL_ERROR_F("mods", "\"%s\" disabled: a dependency failed to "
                        "load", pend_at(pending, i)->id);
            mod_rows_free(pend_at(pending, i));
            continue;
        }
        if (!s_mods.elem_size)
            mod_cvec_init(&s_mods, sizeof(struct openpete_mod), MODS_BLOCK,
                          "mods", MODS_BLOCK);
        struct openpete_mod* mod =
            (struct openpete_mod*)mod_cvec_push(&s_mods);
        if (!mod) {
            OPL_ERROR_F("mods", "mod table allocation failed - \"%s\" not "
                        "loaded", pend_at(pending, i)->id);
            break;
        }
        *mod = *pend_at(pending, i);
        /* The copy took the row storage with it; the pending slot must
         * not free what the live row now owns. */
        mod_rows_disown(pend_at(pending, i));
        /* Both set before load_mod, which runs the entry: the row is in
         * the live table from the push on, so anything the entry
         * registers asks the table about this mod and must read its
         * final state. A registration surface records whether its owner
         * starts disabled, so an enabled mod whose row still read
         * "disabled" would register a hook that never runs. */
        mod->load_index = mod_count() - 1;
        for (int d = 0; d < mod_dep_count(mod); d++)
            if (prep_hold_for(mod, mod_by_id(mod_dep_at(mod, d)->id))) break;
        mod->enabled = mod->boot_on && !mod->held[0];
        if (load_mod(mod, s_sdk_dir,
                     !mod->held[0] && (mod->boot_on || int_row(&plan->must_enter, i))) != 0) {
            openpete_keymap_set_mod_enabled(mod->id, 0);
            /* Drop the dead tail element, the way the fixed table left
             * the slot for the next copy to overwrite. */
            mod_rows_free(mod);
            mod_cvec_remove_at(&s_mods, (size_t)mod_count() - 1);
            continue;
        }
        int_row_set(&load_ok, i, 1);
        loaded++;
        if (mod->enabled) enabled++;
        /* Boot-disabled rows: make every registration surface agree.
         * Matters for entered-but-disabled deps: their entry registered
         * chains/hooks, which default to enabled. */
        if (mod->held[0]) openpete_keymap_set_mod_enabled(mod->id, 0);
        if (!mod->enabled) {
            openpete_mods_chain_set_owner_enabled(mod->id, 0);
            openpete_mods_draw_set_owner_enabled(mod->id, 0);
            openpete_mods_registry_set_owner_enabled(mod->id, 0);
        }
    }


    mods_binding_conflicts();
    if (enabled > 0)
        OPL_INFO_F("mods", "%d mod%s active (dir: %s)", enabled,
                   enabled == 1 ? "" : "s", plan->mods_dir);
    if (loaded > enabled)
        OPL_INFO_F("mods", "%d more mod%s loaded disabled (entry "
                   "deferred) - enable via the M-overlay Mods panel or "
                   "the O-menu", loaded - enabled,
                   loaded - enabled == 1 ? "" : "s");
    schedule_parse("OPENPETE_MODS_TOGGLE", "tick:id:0|1|p|r|c", "toggle", toggle_sched_row);
    schedule_parse("OPENPETE_MODS_CFG_APPLY", "[p]tick:id:key=value[:p|l|s]", "config-apply", cfg_sched_row);
    prep_queue_late(opts && opts->headless);

    /* The working lists die with the boot; the live table owns the rows
     * copied into it. */
    mod_fvec_free(&load_ok);
    mods_plan_free(plan);
    mods_link_prefetch_start();
    /* After every boot entry: arms the save records, sizes the key's block
     * by the parsed mod table and runs the duplicate save-override check. */
    openpete_modsave_on_mods_init();
    /* Before the renderer makes its first pipelines. */
    openpete_mods_filters_boundary();
    return loaded;
}

