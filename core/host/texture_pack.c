/* texture_pack.c - see texture_pack.h.
 *
 * Registry model: one entry per live upload rect. A new load that overlaps a
 * live entry kills it (exact-rect re-upload replaces in place, keeping the
 * slot). Moves duplicate identity to the destination (translated); clears
 * kill covered entries. CLUTs are ordinary entries (their rects are CLUT
 * rows); the texture<->CLUT pairing happens at resolve time, where the full
 * palette row is hashed from the live native VRAM model (authoritative by
 * construction - the draw samples that same model) on each resolve-cache
 * miss; results are cached against the registry generation.
 *
 * Hashing: XXH3-64 (vendored third_party/xxhash). The texture hash covers
 * the FULL upload source; sub-rect draws share it and carry their box in the
 * resolved id: the hash covers exactly what was uploaded, never a guessed
 * VRAM region. */
#include "texture_pack.h"
#include "openpete_log.h"
#include "openpete_env_rows.h"
#include "openpete_str.h"      /* op_appendf: census lines built whole */
#include "openpete_crash.h"
#include "openpete_discontinuity.h"
#include "openpete_mods.h" /* asset-overlay roots */
#include "game_extras.h"   /* game_get_id */
#include "openpete_native_vram.h"
#include "openpete_profile.h"

#include "PsyX/PsyX_public.h"  /* PsyX_VRAM_Snapshot - restore-time rescan */
/* PsyCross: copies a rect of the CPU VRAM mirror tightly into dst
 * (PsyX_render.h, a C++ header). */
extern void GR_ReadVRAM(unsigned short *dst, int x, int y, int dst_w, int dst_h);

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include "openpete_thread_roles.h"

/* Registry lock. The entry table, the resolve/match/fit caches and the pack
 * table are written by the guest's VRAM ops (on the thread running the
 * guest) and read by resolve/match from the bake AND from the compose,
 * which may run on a present thread. One recursive mutex around every
 * public entry that touches them; uncontended except at upload time. */
static SDL_Mutex *s_reg_mx;
/** @brief Return the registry mutex, creating it on first use.
 *
 * The lazy creation is not synchronized: two threads making the first call
 * concurrently can each create a mutex. */
static SDL_Mutex *reg_mx(void) { if (!s_reg_mx) s_reg_mx = SDL_CreateMutex(); return s_reg_mx; }
/* The registry lock as a capability: the state added under it carries
 * OP_GUARDED_BY_CAP(s_reg_lock). */
static const op_lock_cap_t s_reg_lock;
/** @brief Take the registry lock (s_reg_mx, created on first use). */
static void reg_lock(void) OP_ACQUIRE_CAP(s_reg_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_LockMutex(reg_mx()); }
/** @brief Release the registry lock. */
static void reg_unlock(void) OP_RELEASE_CAP(s_reg_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_UnlockMutex(s_reg_mx); }

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "stb_image.h"   /* stbi_load; the decoder is stb_image_impl.c */

#include <SDL3/SDL.h>  /* SDL_GetBasePath - same discovery music_override uses */
#include "openpete_paths.h" /* the writable user pack root */
#include "openpete_atomic_file.h" /* index.tsv: rewritten whole, renamed over */
#include "screenshot.h"     /* openpete_encode_png_rgba: the dump's PNGs */
#include "mod_vec.h"
#include <dirent.h>

#define TP_MAX_ENTRIES   4096
#define TP_MAX_ANNOT     128
#define TP_RESOLVE_SLOTS 4096   /* direct-mapped resolve cache (power of 2) */
#define TP_QUERY_N       9      /* tpage x, y, clut x, y, bpp, u0, v0, u1, v1 */

/* An inclusive-exclusive rect, x0 <= x < x1. */
typedef struct { int x0, y0, x1, y1; } tp_rect;

/** @brief Grow a rect to cover the box (x, y, w, h).
 * @param r The rect.
 * @param x Box left. @param y Box top. @param w Box width. @param h Box height. */
static void tp_rect_join(tp_rect *r, int x, int y, int w, int h)
{
    if (x < r->x0) r->x0 = x;
    if (y < r->y0) r->y0 = y;
    if (x + w > r->x1) r->x1 = x + w;
    if (y + h > r->y1) r->y1 = y + h;
}

typedef struct {
    int      alive;
    int      x, y, w, h;        /* VRAM 16-bit-pixel units */
    tp_rect  dmg;               /* the part later writes overwrote, in VRAM
                                 * units: one box round all of them, always
                                 * smaller than the rect; x1 == x0 = none */
    uint64_t thash;             /* XXH3-64 of the full upload source */
    const char *asset;          /* symbolic name or NULL */
} tp_entry;

typedef struct {
    int x, y, w, h;
    const char *name;
    uint64_t thash;             /* content the name is bound to; 0 = armed,
                                 * binds to the next upload landing on the rect */
} tp_annot;

typedef struct {                /* resolve cache slot */
    int      q[TP_QUERY_N];     /* the query (tp_resolve_index); bpp 0 = empty */
    uint32_t gen;
    uint32_t ver;               /* VRAM image version (openpete_vram_read_view) */
    texture_pack_id id;
    int      hit;               /* 1 = resolves, 0 = negative entry */
} tp_slot;

static tp_entry s_ent[TP_MAX_ENTRIES];
static int      s_ent_n = 0;          /* high-water mark */
static tp_annot s_annot[TP_MAX_ANNOT];
static int      s_annot_n = 0;
static uint32_t s_gen = 1;            /* bumped on any registry mutation */
/* One resolve cache per VRAM image a thread reads (openpete_vram_read_view):
 * [0] the model, [1] the composed image. The phash a slot holds is computed
 * from that image, and a present thread's composed image trails the model
 * by the scenes it has not yet presented, so one cache shared by both would
 * hand each thread the other's palette hashes. */
static tp_slot  s_cache[2][TP_RESOLVE_SLOTS];
static int      s_inited = 0;

/* ---- replacement pack state ---------------------------------------------- */
/* The pack INDEX is built at init by parsing every PNG filename in the dir
 * (identity is fully encoded in the name); images load lazily on first
 * match. Matching is containment-based - see texture_pack.h. */
/* Entries the first block holds; the table grows by whole blocks. */
#define TP_PACK_BLOCK 8192
typedef struct {
    uint64_t thash, phash;
    int bpp;
    int bx, by, bw, bh;            /* the file's upload-relative texel box */
    int symbolic;                  /* named asset file (<asset>.png) - matched by
                                    * the game layer's texture_pack_annotate name;
                                    * covers the FULL upload */
    int sprite;                    /* sprite form: chash names the texels of the
                                    * box, thash is unused, and the file serves
                                    * any upload holding those texels there */
    uint64_t chash;                /* sprite form: tp_box_chash of the box */
    unsigned char *px;             /* decoded by the worker; read only once
                                    * px_state is TP_PX_READY */
    int w, h;
    int load_failed;
    SDL_AtomicInt px_state;        /* TP_PX_* - publishes px across threads */
    unsigned char urgent;          /* a draw is waiting on this one */
    int src;                       /* index into s_srcs */
    char name[96];                 /* filename; for symbolic: asset name (no .png) */
} tp_pack_entry;
/* Chunked: the decode worker dereferences an entry by index while a late
 * mod source appends on the sim thread, and a block never moves. */
static mod_cvec s_pack;   /* tp_pack_entry */

/** @brief Return pack entry i, or NULL when i is outside [0, pack_count()). */
static tp_pack_entry* pack_at(int i) {
    return (tp_pack_entry*)mod_cvec_at(&s_pack, (size_t)i);
}
/** @brief Return the number of entries in the pack table. */
static int pack_count(void) { return (int)mod_cvec_count(&s_pack); }

/** @brief Append a pack entry and return it, or return NULL and log to stderr when the allocation fails.
 *
 * Initializes the chunked table on first use. */
static tp_pack_entry* pack_push(void) {
    tp_pack_entry *e;
    if (!s_pack.elem_size)
        mod_cvec_init(&s_pack, sizeof(tp_pack_entry), TP_PACK_BLOCK,
                      "texpack_pack", TP_PACK_BLOCK);
    e = (tp_pack_entry*)mod_cvec_push(&s_pack);
    if (!e) OPL_WARN_F("texpack", "entry table allocation failed");
    return e;
}

/* Pack file forms: a block name keys the upload's hash, a symbolic name an
 * annotated asset, a sprite name the texels of its box. */
enum { TP_FORM_BLOCK, TP_FORM_SYMBOLIC, TP_FORM_SPRITE, TP_FORMS };

/** @brief Return a pack entry's form, TP_FORM_BLOCK, TP_FORM_SYMBOLIC or TP_FORM_SPRITE.
 * @param e The entry.
 * @return The form. */
static int tp_form(const tp_pack_entry *e)
{
    return e->symbolic ? TP_FORM_SYMBOLIC : e->sprite ? TP_FORM_SPRITE : TP_FORM_BLOCK;
}

static int  s_repl_active = 0;
/* Layered sources (asset-overlay v1): the explicit folder or the default
 * folders' per-game sources (tp_repl_scan); then one per enabled mod with
 * an assets/textures/ dir, in enabled order. A
 * later source shipping the SAME identity replaces the earlier
 * entry at scan time (last-writer-wins - the overlay's single priority
 * truth), logged for the resolved-asset assert. */
#define TP_SRC_BLOCK 17
typedef struct {
    char dir[OPENPETE_PATH_MAX + 16];   /* an asset root and /textures */
    char label[64];
    int  root;       /* asset root index + 1; 0 = base pack (always serves) */
} tp_source;
/* Chunked for the same reason as s_pack: the decode worker reads a
 * source's dir while a late root appends. */
static mod_cvec s_srcs;   /* tp_source */

/** @brief Return pack source i, or NULL when i is outside [0, src_count()). */
static tp_source* src_at(int i) {
    return (tp_source*)mod_cvec_at(&s_srcs, (size_t)i);
}
/** @brief Return the number of pack sources. */
static int src_count(void) { return (int)mod_cvec_count(&s_srcs); }

/** @brief Append a pack source and return it, or return NULL and log to stderr when the allocation fails.
 *
 * Initializes the chunked table on first use. */
static tp_source* src_push(void) {
    tp_source *sp;
    if (!s_srcs.elem_size)
        mod_cvec_init(&s_srcs, sizeof(tp_source), TP_SRC_BLOCK, "texpack_src",
                      TP_SRC_BLOCK);
    sp = (tp_source*)mod_cvec_push(&s_srcs);
    if (!sp) OPL_WARN_F("texpack", "source table allocation failed");
    return sp;
}

/** @brief Return 1 when source src serves: the base and user packs always, a mod's while its asset root serves.
 *
 * The mod check reads the live enable state, so a toggle takes effect on
 * the next match. An index with no source also returns 1. */
static int tp_src_enabled(int src) {
    const tp_source *sp = src_at(src);
    return !sp || !sp->root || openpete_mods_asset_root_serves(sp->root - 1);
}

static int tp_add_root_source(int r);
static void tp_decode_prefetch_all(void);
static void tp_ix_drop(void) OP_REQUIRES_CAP(s_reg_lock);
static int s_seen_roots = 0; /* asset roots already turned into sources */

/** @brief Fold mod toggles and newly registered asset roots into the pack state.
 *
 * A change of openpete_mods_toggle_epoch() changes which sources serve, so
 * it bumps s_gen, which invalidates every memo slot keyed on the
 * generation (resolve, match, decode). A mod with a deferred entry
 * registers its asset root at its first in-game enable, after the boot
 * scan enumerated sources; every root index past s_seen_roots is turned
 * into a source by tp_add_root_source, and when any source was added the
 * generation is bumped, s_repl_active is recomputed from the pack count,
 * and the decode prefetch starts. Called from resolve, match, overlaps,
 * texture_pack_replacements_active and texture_pack_generation, each
 * under the registry lock: two threads polling at once would otherwise
 * both scan a new root and append its entries twice, racing on the pack
 * table. The common case costs one epoch read and one root-count read. */
static void tp_poll_modset(void) OP_REQUIRES_CAP(s_reg_lock) {
    static unsigned s_seen_epoch = 0;
    unsigned ep = openpete_mods_toggle_epoch();
    if (ep != s_seen_epoch) { s_seen_epoch = ep; s_gen++; }
    int n = openpete_mods_asset_root_count();
    if (n > s_seen_roots) {
        int grew = 0;
        for (int r = s_seen_roots; r < n; r++) grew |= tp_add_root_source(r);
        s_seen_roots = n;
        if (grew) {
            s_gen++;
            s_repl_active = pack_count() > 0;
            /* A mod's pack arrives here, not through tp_repl_scan - this is
             * the activation path that matters in practice, so it is the one
             * that must start the prefetch. */
            tp_decode_prefetch_all();
        }
    }
}
static char s_dir_override[OPENPETE_PATH_MAX];   /* --texpack-dir; empty = unset (see set_dir_override) */

void texture_pack_set_dir_override(const char *dir)
{
    if (dir && *dir) snprintf(s_dir_override, sizeof s_dir_override, "%s", dir);
    else             s_dir_override[0] = '\0';
}

/* memo: identity key -> pack entry index (or -1 = no match). Slot count
 * is a power of two at least twice the pack, so the probe window stays
 * short however many entries the sources bring. */
#define TP_MATCH_SLOTS_MIN 8192
typedef struct { uint64_t key; uint32_t gen; int entry; } tp_match_slot;
static mod_fvec s_match;   /* tp_match_slot, power-of-two slot count */

/** @brief Size the match memo to the smallest power of two at least 8192 and at least twice the pack count, and zero it.
 *
 * A failed resize leaves the memo empty, which costs the match its
 * memoization and nothing else. */
static void tp_match_reset(void) {
    size_t want = TP_MATCH_SLOTS_MIN;
    while (want < (size_t)pack_count() * 2u) want *= 2u;
    if (!s_match.elem_size)
        mod_fvec_init(&s_match, sizeof(tp_match_slot), TP_MATCH_SLOTS_MIN,
                      "texpack_match", TP_MATCH_SLOTS_MIN);
    if (mod_fvec_count(&s_match) != want &&
        mod_fvec_resize(&s_match, want) != 0)
        mod_fvec_truncate(&s_match, 0);
    if (mod_fvec_count(&s_match))
        memset(mod_fvec_data(&s_match), 0,
               mod_fvec_count(&s_match) * sizeof(tp_match_slot));
}

/** @brief Return 1 when s opens with a hash field: 16 hex digits, after an `s` when sprite is set.
 * @param s The text.
 * @param sprite Nonzero for the sprite form's `s<16 hex>`.
 * @return 1 on a hash field, else 0. */
static int tp_opens_hash(const char *s, int sprite)
{
    if (sprite && *s++ != 's') return 0;
    for (int k = 0; k < 16; k++)
        if (!isxdigit((unsigned char)s[k])) return 0;
    return 1;
}

/** @brief Fill out from one pack file name, as a block-form, sprite-form or symbolic entry.
 *
 * The block form is <thash>-<bx>x<by>+<bw>x<bh>-<phash>-<bpp>bpp.png and the
 * sprite form s<chash>-<bx>x<by>+<bw>x<bh>-<phash>-<bpp>bpp.png, every hash
 * 16 hex digits. A name that opens with neither hash field is taken to carry
 * a leading `<label>-` (the dumper's scene-category slug, organisational
 * only), and the parse starts after its first '-'. A block or sprite entry
 * stores the whole file name. Any other name is symbolic, `<asset>.png`,
 * matched against a texture_pack_annotate name and covering the full
 * upload; it stores the name without the extension. out is zeroed first.
 * @param fname The file name.
 * @param dot The file name's last '.'.
 * @param out Receives the entry. */
static void tp_parse_name(const char *fname, const char *dot,
                          tp_pack_entry *out)
{
    unsigned long long th, ph;
    int bx, by, bw, bh, bpp;
    const char *idpart = fname;
    const char *dash = strchr(fname, '-');
    memset(out, 0, sizeof *out);
    if (dash && !tp_opens_hash(fname, 0) && !tp_opens_hash(fname, 1)) idpart = dash + 1;
    const int sprite = tp_opens_hash(idpart, 1);
    if (sscanf(idpart + sprite, "%16llx-%dx%d+%dx%d-%16llx-%dbpp.png",
               &th, &bx, &by, &bw, &bh, &ph, &bpp) == 7) {
        out->sprite = sprite;
        if (sprite) out->chash = th; else out->thash = th;
        out->phash = ph; out->bpp = bpp;
        out->bx = bx; out->by = by; out->bw = bw; out->bh = bh;
        snprintf(out->name, sizeof out->name, "%s", fname);
    } else {
        out->symbolic = 1;
        snprintf(out->name, sizeof out->name, "%.*s",
                 (int)(dot - fname), fname);
    }
}

/** @brief Return the index of the first pack entry with the same identity as q, or -1.
 *
 * Symbolic entries compare by name; block and sprite entries by form, the
 * form's hash (thash or chash), phash, bpp and box. */
static int tp_find_identity(const tp_pack_entry *q)
{
    for (int i = 0; i < pack_count(); i++) {
        const tp_pack_entry *pe = pack_at(i);
        if (pe->symbolic != q->symbolic || pe->sprite != q->sprite) continue;
        if (q->symbolic ? (strcmp(pe->name, q->name) == 0)
                        : (pe->thash == q->thash && pe->chash == q->chash &&
                           pe->phash == q->phash &&
                           pe->bpp == q->bpp &&
                           pe->bx == q->bx &&
                           pe->by == q->by &&
                           pe->bw == q->bw &&
                           pe->bh == q->bh))
            return i;
    }
    return -1;
}

/** @brief Append one scanned file as a pack entry; return 0 when the table could not grow.
 *
 * A duplicate identity from an earlier source is logged to stderr and both
 * entries stay resident: the match loops pick the later (higher-priority)
 * enabled one, so a live toggle falls back to the earlier source's file.
 * The log is the resolved-asset table: with both sources enabled, the
 * later one wins. */
static int tp_entry_add(int src, const tp_pack_entry *tmp)
{
    int hit = tp_find_identity(tmp);
    tp_pack_entry *slot;
    if (hit >= 0)
        fprintf(stderr, "[texpack] %s overrides \"%s\" (was %s)\n",
                src_at(src)->label, tmp->name,
                src_at(pack_at(hit)->src)->label);
    slot = pack_push();
    if (!slot) return 0;
    *slot = *tmp;
    return 1;
}

/** @brief Append every `*.png` file in source src's directory to s_pack and return the number added.
 *
 * The scan is flat, so subdirectories under the same textures/ root (such
 * as own/, the declarative own-texture ids) are skipped. A name of 96
 * bytes or more is logged and skipped; the scan stops when the table cannot grow. A
 * missing directory adds nothing. */
static int tp_scan_dir(int src)
{
    DIR *d = opendir(src_at(src)->dir);
    if (!d) return 0;
    int touched = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        const char *dot = strrchr(de->d_name, '.');
        tp_pack_entry tmp;
        if (!dot || strcmp(dot, ".png") != 0) continue;
        if (strlen(de->d_name) >= sizeof tmp.name) {
            fprintf(stderr, "[texpack] %s/%s: name longer than %d bytes - skipped\n", src_at(src)->dir,
                    de->d_name, (int)sizeof tmp.name - 1);
            continue;
        }
        tp_parse_name(de->d_name, dot, &tmp);
        tmp.src = src;
        if (!tp_entry_add(src, &tmp)) break;
        touched++;
    }
    closedir(d);
    return touched;
}

/** @brief Add mod asset root r's `textures` directory as a pack source and scan it; return nonzero when any entry was added.
 *
 * The source is labelled after the root's mod and serves while the root
 * does. A retired root adds none. It is appended even when its directory holds
 * no file. A nonempty scan is logged to stderr. */
static int tp_add_root_source(int r)
{
    const char* owner = NULL;
    const char* root = openpete_mods_asset_root(r, &owner);
    if (!root) return 0;
    tp_source *sp = src_push();
    if (!sp) return 0;
    int si = src_count() - 1;
    snprintf(sp->dir, sizeof sp->dir, "%s/textures", root);
    snprintf(sp->label, sizeof sp->label, "mod %s", owner ? owner : "?");
    sp->root = r + 1;
    int before = pack_count();
    int added = tp_scan_dir(si);
    if (added > 0 || pack_count() != before)
        fprintf(stderr, "[texpack] + %s: %d entr%s (%s)\n",
                src_at(si)->label, added, added == 1 ? "y" : "ies",
                src_at(si)->dir);
    return added > 0 || pack_count() != before;
}

/* ---- Background replacement decode ---------------------------------------
 *
 * Decoding a replacement is a blocking PNG read off disk. Doing it inline in
 * texture_pack_match is doing it during draw-time texture resolve - on the
 * game fiber, inside the tick - so the host loop stops for as long as the
 * read takes. A level's worth arriving at once (first render of a scene the
 * pack covers) has stalled it for 228-275 ms, far past the pacer's slip
 * clamp, which silently discards that much wall-clock from the game clock.
 *
 * Decodes therefore run on a worker. The whole enabled pack is prefetched
 * when it goes active, so by the time a draw wants an entry it is normally
 * already resident; anything the prefetch has not reached is queued at the
 * front on first use, and that draw falls back to the base texture for as
 * long as it takes. The tick never blocks on disk either way.
 *
 * Prefetch stops adding to resident memory past TP_PREFETCH_BUDGET; entries
 * beyond it stay on the on-demand path rather than being dropped, so a pack
 * larger than the budget still renders fully, just with brief fallback the
 * first time each texture is drawn. */
#define TP_PX_NONE   0
#define TP_PX_QUEUED 1
#define TP_PX_READY  2
#define TP_PX_FAILED 3

/* Decoded-pixel ceiling for *prefetch*. On-demand decodes ignore it - a
 * texture a draw is actually waiting for is always worth the memory. */
#define TP_PREFETCH_BUDGET ((size_t)256 * 1024 * 1024)

/* Prefetch ring depth, one slot of which stays empty. A push into a full
 * ring is refused and tp_decode_request returns the entry to TP_PX_NONE, so
 * the next draw that wants it requests it again. */
#define TP_Q_CAP 8193

static struct {
    SDL_Thread    *th;
    SDL_Mutex     *mu;
    SDL_Condition *cv;
    int            q[TP_Q_CAP];
    int            head, tail;     /* ring: head = next out, tail = next in */
    int            busy;           /* a decode is in flight */
    int            quit;
    size_t         resident;       /* decoded bytes currently held */
    int            pf_outstanding; /* prefetch items still queued/in flight */
    Uint64         pf_t0;          /* prefetch start, for the completion log */
    unsigned       pf_done;        /* decoded by the prefetch */
    unsigned       budget_skips;   /* prefetch items deferred to on-demand */
    int            budget_logged;
} s_dec;

/** @brief Return nonzero when the decode ring holds no entry.
 *
 * The caller holds s_dec.mu. */
static int tp_q_empty(void) { return s_dec.head == s_dec.tail; }

/** @brief Push pack entry ei onto the decode ring, at the head when front is set; refuse it when the ring is full.
 *
 * The caller holds s_dec.mu and has already set the entry to
 * TP_PX_QUEUED; on a refusal it owns returning the entry to TP_PX_NONE.
 * @return 1 when the entry is on the ring, 0 when the ring was full. */
static int tp_q_push(int ei, int front) {
    int nxt = (s_dec.tail + 1) % TP_Q_CAP;
    if (nxt == s_dec.head) return 0;          /* full */
    if (front) {
        s_dec.head = (s_dec.head + TP_Q_CAP - 1) % TP_Q_CAP;
        s_dec.q[s_dec.head] = ei;
    } else {
        s_dec.q[s_dec.tail] = ei;
        s_dec.tail = nxt;
    }
    return 1;
}

/** @brief Decode pack entry ei's PNG to RGBA8 and publish it as READY.
 *
 * Reads `<source dir>/<name>` (with `.png` appended for a symbolic entry)
 * through stb_image. A failed load is logged and sets load_failed and the
 * FAILED state, so it is tried and named once.
 * On success it stores w, h and px, issues a release barrier, then sets
 * READY, so a reader that sees READY sees all three, and adds the decoded
 * byte count to s_dec.resident and one to pf_done. Runs on the decode worker,
 * or on the requesting thread when no worker could start. */
static void tp_decode_one(int ei) {
    tp_pack_entry *e = pack_at(ei);
    char path[sizeof(((tp_source *)0)->dir) + sizeof(((tp_pack_entry *)0)->name) + 8];
    if (!e) return;
    snprintf(path, sizeof path, "%s/%s%s", src_at(e->src)->dir, e->name,
             e->symbolic ? ".png" : "");
    int comp = 0, w = 0, h = 0;
    unsigned char *px = stbi_load(path, &w, &h, &comp, 4);
    if (!px) {
        e->load_failed = 1;
        fprintf(stderr, "[texpack] %s: PNG decode failed - the game's own texture is drawn\n", path);
        SDL_SetAtomicInt(&e->px_state, TP_PX_FAILED);
        return;
    }
    e->w = w; e->h = h;
    e->px = px;
    /* Publish w/h/px before the state flip, so a reader that sees READY sees
     * all three. */
    SDL_MemoryBarrierRelease();
    SDL_SetAtomicInt(&e->px_state, TP_PX_READY);

    SDL_LockMutex(s_dec.mu);
    s_dec.resident += (size_t)w * (size_t)h * 4u;
    s_dec.pf_done++;
    SDL_UnlockMutex(s_dec.mu);
}

/** @brief Body of the texture-pack decode thread: decode queued pack images until shutdown. */
static int SDLCALL tp_decode_main(void *unused) {
    OP_ROLE_BIND(texdec);
    (void)unused;
    openpete_crash_thread_attach();
    for (;;) {
        SDL_LockMutex(s_dec.mu);
        while (!s_dec.quit && tp_q_empty())
            SDL_WaitCondition(s_dec.cv, s_dec.mu);
        if (s_dec.quit) { SDL_UnlockMutex(s_dec.mu); return 0; }
        int ei = s_dec.q[s_dec.head];
        s_dec.head = (s_dec.head + 1) % TP_Q_CAP;
        s_dec.busy = 1;
        int over = s_dec.resident >= TP_PREFETCH_BUDGET;
        SDL_UnlockMutex(s_dec.mu);

        tp_pack_entry *e = pack_at(ei);
        if (!e) { SDL_LockMutex(s_dec.mu); s_dec.busy = 0; SDL_UnlockMutex(s_dec.mu); continue; }
        if (over && !e->urgent) {
            /* Back to NONE, not FAILED: the first draw that wants it will
             * re-queue it as urgent and it decodes then. */
            SDL_SetAtomicInt(&e->px_state, TP_PX_NONE);
            SDL_LockMutex(s_dec.mu);
            s_dec.budget_skips++;
            int say = !s_dec.budget_logged;
            s_dec.budget_logged = 1;
            size_t res = s_dec.resident;
            SDL_UnlockMutex(s_dec.mu);
            if (say)
                fprintf(stderr, "[texpack] prefetch budget reached (%zu MiB "
                        "resident); remaining entries decode on first draw, "
                        "which shows the base texture briefly\n",
                        res / (1024u * 1024u));
        } else {
            tp_decode_one(ei);
        }

        SDL_LockMutex(s_dec.mu);
        s_dec.busy = 0;
        if (s_dec.pf_outstanding > 0 && --s_dec.pf_outstanding == 0) {
            double ms = (double)(SDL_GetTicksNS() - s_dec.pf_t0) / 1e6;
            unsigned n = s_dec.pf_done;
            size_t res = s_dec.resident;
            SDL_UnlockMutex(s_dec.mu);
            fprintf(stderr, "[texpack] prefetch complete: %u decoded, "
                    "%zu KiB resident, %.0f ms\n", n, res / 1024u, ms);
            SDL_LockMutex(s_dec.mu);
        }
        SDL_BroadcastCondition(s_dec.cv);
        SDL_UnlockMutex(s_dec.mu);
    }
}

/** @brief Start the decode worker thread if it is not running.
 *
 * Creates the worker's mutex and condition variable on first use and clears
 * the quit flag. Leaves s_dec.th NULL when creation fails, which makes
 * tp_decode_request decode inline. */
static void tp_decode_start(void) {
    if (s_dec.th) return;
    if (!s_dec.mu) s_dec.mu = SDL_CreateMutex();
    if (!s_dec.cv) s_dec.cv = SDL_CreateCondition();
    if (!s_dec.mu || !s_dec.cv) return;
    s_dec.quit = 0;
    s_dec.th = SDL_CreateThread(tp_decode_main, "openpete-texdec", NULL);
}

/** @brief Empty the decode queue and wait for any in-flight decode.
 *
 * tp_repl_scan calls it before clearing s_pack, which the worker indexes;
 * shutdown stops the worker through tp_decode_stop instead. A no-op before
 * the worker's mutex exists. */
static void tp_decode_quiesce(void) {
    if (!s_dec.mu) return;
    SDL_LockMutex(s_dec.mu);
    s_dec.head = s_dec.tail = 0;
    while (s_dec.busy) SDL_WaitCondition(s_dec.cv, s_dec.mu);
    SDL_UnlockMutex(s_dec.mu);
}

/** @brief Stop the decode worker, discarding queued entries, and join it.
 *
 * Sets quit, empties the ring and wakes the worker; a decode in flight
 * finishes first. Entries dropped from the ring keep their QUEUED state, and
 * s_dec.resident and pf_outstanding are not reset. A no-op when no worker
 * runs. */
static void tp_decode_stop(void) {
    if (!s_dec.th) return;
    SDL_LockMutex(s_dec.mu);
    s_dec.quit = 1;
    s_dec.head = s_dec.tail = 0;
    SDL_BroadcastCondition(s_dec.cv);
    SDL_UnlockMutex(s_dec.mu);
    SDL_WaitThread(s_dec.th, NULL);
    s_dec.th = NULL;
}

/** @brief Queue pack entry ei for decode unless it is already decoded, failed, or queued.
 *
 * `urgent` marks a draw as waiting: the entry goes to the head of the
 * queue and the worker decodes it past the prefetch memory budget; the
 * mark is set even when the entry is already queued. The worker thread is
 * started on demand; when it cannot start, the entry decodes inline.
 * @return 1 when this call put the entry on the ring, 0 otherwise (already
 *         ready, failed or queued, decoded inline, or refused by a full ring). */
static int tp_decode_request(int ei, int urgent) {
    tp_pack_entry *e = pack_at(ei);
    if (!e) return 0;
    if (urgent) e->urgent = 1;
    int st = SDL_GetAtomicInt(&e->px_state);
    if (st != TP_PX_NONE) return 0;            /* ready, failed, or queued */
    if (!s_dec.th) tp_decode_start();
    if (!s_dec.th) {                           /* no worker - decode inline */
        tp_decode_one(ei);
        return 0;
    }
    if (!SDL_CompareAndSwapAtomicInt(&e->px_state, TP_PX_NONE, TP_PX_QUEUED))
        return 0;                              /* another thread queued it */
    SDL_LockMutex(s_dec.mu);
    /* A full ring leaves the entry at NONE, the state the worker's budget
     * skip also returns to, so a later draw re-requests it. */
    int queued = tp_q_push(ei, urgent);
    if (!queued) SDL_SetAtomicInt(&e->px_state, TP_PX_NONE);
    SDL_SignalCondition(s_dec.cv);
    SDL_UnlockMutex(s_dec.mu);
    return queued;
}

/** @brief Queue every entry of an enabled source for decode, so a draw normally finds its replacement already resident.
 *
 * Returns without queueing when no pack is active or
 * OPENPETE_TEXPACK_PREFETCH starts with '0'. The count of entries that
 * reached the ring is added to the outstanding prefetch count, whose
 * completion the worker logs; an entry the full ring refused is not
 * outstanding. */
static void tp_decode_prefetch_all(void) {
    if (!s_repl_active) return;
    /* OPENPETE_TEXPACK_PREFETCH=0 leaves every entry on the on-demand path -
     * a diagnostic leg for pricing the prefetch against the contention it
     * causes while it runs. */
    const char *pf = op_envrow_get("OPENPETE_TEXPACK_PREFETCH");
    if (pf && *pf == '0') {
        fprintf(stderr, "%s", "[texpack] prefetch disabled; replacements "
                "decode on first draw\n");
        return;
    }
    tp_decode_start();
    SDL_LockMutex(s_dec.mu);
    s_dec.pf_t0 = SDL_GetTicksNS();
    s_dec.pf_done = 0;
    SDL_UnlockMutex(s_dec.mu);
    int n = 0;
    for (int i = 0; i < pack_count(); i++)
        if (tp_src_enabled(pack_at(i)->src)) n += tp_decode_request(i, 0);
    SDL_LockMutex(s_dec.mu);
    s_dec.pf_outstanding += n;
    SDL_UnlockMutex(s_dec.mu);
    if (n)
        fprintf(stderr, "[texpack] prefetching %d replacement%s off-tick\n",
                n, n == 1 ? "" : "s");
}

/* The game that reads the shared default folder's own files as well as its
 * per-game subfolder: its packs predate the per-game folders. A symbolic
 * name (`ui_atlas.png`) names a game layer's texture_pack_annotate asset,
 * and two games can give one name to different textures, so no other game
 * reads the shared files. */
#define TP_SHARED_FOLDER_GAME "spyro-1"

/** @brief Append directory dir as an unowned pack source labelled label and scan it.
 * @param dir The directory; a missing one adds a source with no entries.
 * @param label The source's log label. */
static void tp_add_dir_source(const char *dir, const char *label)
{
    tp_source *src = src_push();
    if (!src) return;
    snprintf(src->dir, sizeof src->dir, "%s", dir);
    snprintf(src->label, sizeof src->label, "%s", label);
    tp_scan_dir(src_count() - 1);
}

/** @brief Append a default pack folder's sources for the running game and scan them.
 *
 * Adds `<folder>/<game id>`, preceded by `<folder>` itself when the game is
 * TP_SHARED_FOLDER_GAME, so the per-game file wins a tie between the two.
 * A run with no registered game adds nothing.
 * @param folder The default folder (`assets/textures` beside the executable or in the data directory).
 * @param label The sources' log label. */
static void tp_add_game_sources(const char *folder, const char *label)
{
    const char *game = game_get_id();
    char dir[sizeof(((tp_source *)0)->dir)];
    if (!game || !game[0]) return;
    if (strcmp(game, TP_SHARED_FOLDER_GAME) == 0) tp_add_dir_source(folder, label);
    if (snprintf(dir, sizeof dir, "%s/%s", folder, game) >= (int)sizeof dir) {
        fprintf(stderr, "[texpack] %s/%s: path exceeds %zu bytes - skipped\n",
                folder, game, sizeof dir - 1);
        return;
    }
    tp_add_dir_source(dir, label);
}

/** @brief Rebuild the replacement pack index from every source directory.
 *
 * Quiesces the decode worker and clears the pack and source tables. Sources
 * are then added in a fixed order (later wins): --texpack-dir, else
 * OPENPETE_TEXPACK_DIR, as one folder read as given; otherwise the default
 * folders, `<exe dir>/assets/textures` then the user data directory's
 * `assets/textures` when it differs, each read through tp_add_game_sources;
 * then every mod asset root registered so far. Decoded pixels of the cleared
 * entries are not freed here; the caller must have none. Sets s_repl_active
 * from the pack count and starts the prefetch. Returns early, leaving the
 * pack inactive, when no override is set and the exe base path is
 * unavailable. */
static void tp_repl_scan(void)
{
    /* The worker indexes s_pack; this rebuilds it. */
    tp_decode_quiesce();
    s_repl_active = 0;
    mod_cvec_clear(&s_pack);
    reg_lock();
    tp_ix_drop();
    reg_unlock();
    tp_match_reset();
    mod_cvec_clear(&s_srcs);
    /* Precedence: --texpack-dir override > OPENPETE_TEXPACK_DIR env > the
     * default folders. An explicit folder is not joined by anything. */
    const char *env = op_envrow_get("OPENPETE_TEXPACK_DIR");
    if (s_dir_override[0]) {
        tp_add_dir_source(s_dir_override, "base pack");
    } else if (env && *env) {
        tp_add_dir_source(env, "base pack");
    } else {
        const char *bp = SDL_GetBasePath();
        char base[sizeof(((tp_source *)0)->dir)];
        if (!bp) return;
        snprintf(base, sizeof base, "%sassets/textures", bp);
        tp_add_game_sources(base, "base pack");
        /* The shipped pack sits inside the install, which may be read-only,
         * so the user's own drop-in folder is a second default folder that
         * outranks it. openpete_paths_data_dir fails when the path does not
         * fit, so sizing `user` short of a source dir by "/textures" keeps
         * the joined path whole. */
        char user[sizeof(((tp_source *)0)->dir) - (sizeof "/textures" - 1)];
        if (openpete_paths_data_dir("assets", user, sizeof user, 0) == 0) {
            char dir[sizeof(((tp_source *)0)->dir)];
            snprintf(dir, sizeof dir, "%s/textures", user);
            if (strcmp(dir, base) != 0) tp_add_game_sources(dir, "user pack");
        }
    }
    /* Mod asset roots, enabled order = priority (later wins). */
    int n_roots = openpete_mods_asset_root_count();
    for (int r = 0; r < n_roots; r++) (void)tp_add_root_source(r);
    s_seen_roots = n_roots;
    s_repl_active = pack_count() > 0;
    tp_match_reset();
    if (s_repl_active) {
        int nform[TP_FORMS] = { 0 };
        for (int i = 0; i < pack_count(); i++) nform[tp_form(pack_at(i))]++;
        fprintf(stderr, "[texpack] replacement pack active: %d entries "
                "(block=%d sprite=%d symbolic=%d; %d source%s)\n", pack_count(),
                nform[TP_FORM_BLOCK], nform[TP_FORM_SPRITE], nform[TP_FORM_SYMBOLIC],
                src_count(), src_count() == 1 ? "" : "s");
    }
    tp_decode_prefetch_all();
}

/* Draws texture_pack_match served, by the matched file's form; reported at
 * shutdown so a harness can require a replacement to have engaged. */
static uint64_t s_served[TP_FORMS];
static void tp_sprite_cost_report(void) OP_REQUIRES_CAP(s_reg_lock);
static void tp_served_census_write(void) OP_REQUIRES_CAP(s_reg_lock);
static void tp_sprite_reset(void) OP_REQUIRES_CAP(s_reg_lock);
static void tp_fitc_reset(void) OP_REQUIRES_CAP(s_reg_lock);
/* Matches the memo did not answer, each a contest run; reported at shutdown. */
static uint64_t s_match_scans OP_GUARDED_BY_CAP(s_reg_lock);
/* The dump lock: the dump's clusters, index.tsv rows and files.
 * texture_pack_init creates the mutex. */
static SDL_Mutex *s_dump_mx;
static const op_lock_cap_t s_dump_lock;
/** @brief Take the dump lock; a no-op before texture_pack_init. */
static void dump_lock(void) OP_ACQUIRE_CAP(s_dump_lock) OP_NO_THREAD_SAFETY_ANALYSIS { if (s_dump_mx) SDL_LockMutex(s_dump_mx); }
/** @brief Release the dump lock. */
static void dump_unlock(void) OP_RELEASE_CAP(s_dump_lock) OP_NO_THREAD_SAFETY_ANALYSIS { if (s_dump_mx) SDL_UnlockMutex(s_dump_mx); }

void texture_pack_init(void)
{
    if (s_inited) return;
    s_inited = 1;
    if (!s_dump_mx) s_dump_mx = SDL_CreateMutex();
    (void)openpete_on_guest_discontinuity(texture_pack_on_restore);
    tp_repl_scan();
}

/* 1 when the last texture_pack_state_apply took a section: the registry's
 * overwritten parts were then checked against the VRAM restored with it. */
static int s_state_applied OP_GUARDED_BY_CAP(s_reg_lock);

/** @brief Return nonzero when live registry entry e intersects the rect (x, y, w, h). */
static int tp_overlap(const tp_entry *e, int x, int y, int w, int h)
{
    return e->alive && x < e->x + e->w && e->x < x + w &&
                       y < e->y + e->h && e->y < y + h;
}

/** @brief Return nonzero when a part of entry e's rect was overwritten after its upload. */
static int tp_damaged(const tp_entry *e) { return e->dmg.x1 > e->dmg.x0; }

/** @brief Record on every live entry but one that a write covered the rect (x, y, w, h).
 *
 * An overlapped entry's overwritten box grows to hold the overlap; the
 * entry dies when the box holds its whole rect. Texels outside the box are
 * the upload's own, so live entries never overlap outside their boxes.
 * @param keep The entry the write belongs to, left as it is, or NULL.
 * @param x Left column.
 * @param y Top row.
 * @param w Width.
 * @param h Height. */
static void tp_overwrite(const tp_entry *keep, int x, int y, int w, int h)
{
    for (int i = 0; i < s_ent_n; i++) {
        tp_entry *e = &s_ent[i];
        if (e == keep || !tp_overlap(e, x, y, w, h)) continue;
        const int x0 = x > e->x ? x : e->x, y0 = y > e->y ? y : e->y;
        const int x1 = x + w < e->x + e->w ? x + w : e->x + e->w;
        const int y1 = y + h < e->y + e->h ? y + h : e->y + e->h;
        if (!tp_damaged(e)) e->dmg = (tp_rect){ x0, y0, x1, y1 };
        else tp_rect_join(&e->dmg, x0, y0, x1 - x0, y1 - y0);
        if (e->dmg.x1 - e->dmg.x0 == e->w && e->dmg.y1 - e->dmg.y0 == e->h) e->alive = 0;
    }
}

/** @brief Make a partly overwritten entry whole again: its rect holds its upload's bytes.
 *
 * The other entries on the rect lose the part it covers, as if the upload
 * had run again, so the writes that put the bytes back leave no entry of
 * their own in front of it.
 * @param e The entry. */
static void tp_heal_entry(tp_entry *e)
{
    e->dmg = (tp_rect){ 0, 0, 0, 0 };
    tp_overwrite(e, e->x, e->y, e->w, e->h);
}

/** @brief Hash w halfwords of each of h rows, read at a stride, as an upload's thash.
 * @param src The first row.
 * @param w Halfwords per row.
 * @param h Rows.
 * @param stride Halfwords from one row to the next.
 * @return The XXH3-64 hash. */
static uint64_t tp_rows_hash(const uint16_t *src, int w, int h, int stride)
{
    if (stride == w) return XXH3_64bits(src, (size_t)w * h * 2);
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    for (int i = 0; i < h; i++)
        XXH3_64bits_update(&st, src + (size_t)i * stride, (size_t)w * 2);
    return XXH3_64bits_digest(&st);
}

/** @brief Return 1 when entry e lies inside a vw x vh VRAM. */
static int tp_in_vram(const tp_entry *e, int vw, int vh)
{
    return e->x >= 0 && e->y >= 0 && e->x + e->w <= vw && e->y + e->h <= vh;
}

/** @brief Return 1 when entry e's rect lies in a VRAM image and hashes to its upload there.
 * @param e The entry.
 * @param img The image, vw halfwords a row.
 * @param vw Its width.
 * @param vh Its height. */
static int tp_restored_whole(const tp_entry *e, const uint16_t *img, int vw, int vh)
{
    return tp_in_vram(e, vw, vh) &&
           tp_rows_hash(img + (size_t)e->y * (size_t)vw + e->x, e->w, e->h, vw) == e->thash;
}

/** @brief Return 1 when entry e's rect holds its upload's bytes once a pending write has landed.
 *
 * PsyCross announces a write before its mirror takes it, so the written
 * texels come from their source and the rest from the mirror. The native
 * model is not read: it trails the mirror after a restore.
 * @param e The entry.
 * @param x The write's left column.
 * @param y Its top row.
 * @param w Its width.
 * @param h Its height.
 * @param src Its source rows.
 * @param stride Halfwords from one source row to the next. */
static int tp_whole_after(const tp_entry *e, int x, int y, int w, int h,
                          const uint16_t *src, int stride)
{
    if (!tp_in_vram(e, OPENPETE_VRAM_W, OPENPETE_VRAM_H)) return 0;
    uint16_t *px = (uint16_t *)malloc((size_t)e->w * e->h * 2);
    if (!px) return 0;
    GR_ReadVRAM(px, e->x, e->y, e->w, e->h);
    const int x0 = x > e->x ? x : e->x, y0 = y > e->y ? y : e->y;
    const int x1 = x + w < e->x + e->w ? x + w : e->x + e->w;
    const int y1 = y + h < e->y + e->h ? y + h : e->y + e->h;
    for (int r = y0; r < y1; r++)
        memcpy(px + (size_t)(r - e->y) * e->w + (x0 - e->x),
               src + (size_t)(r - y) * stride + (x0 - x), (size_t)(x1 - x0) * 2);
    const int whole = tp_rows_hash(px, e->w, e->h, e->w) == e->thash;
    free(px);
    return whole;
}

/** @brief Return 1 when a partly overwritten entry intersects the rect (x, y, w, h).
 * @param x Left column.
 * @param y Top row.
 * @param w Width.
 * @param h Height. */
static int tp_any_damaged(int x, int y, int w, int h)
{
    for (int i = 0; i < s_ent_n; i++)
        if (tp_overlap(&s_ent[i], x, y, w, h) && tp_damaged(&s_ent[i])) return 1;
    return 0;
}

/** @brief Heal every partly overwritten entry whose upload a write completes again.
 *
 * A pause screen borrows part of a level's texture block and writes the
 * saved bytes back in rects of its own, so the block's identity returns
 * with its bytes. Only entries the write touches are re-hashed.
 * @param x The write's left column.
 * @param y Its top row.
 * @param w Its width.
 * @param h Its height.
 * @param src Its source rows.
 * @param stride Halfwords from one source row to the next. */
static void tp_heal(int x, int y, int w, int h, const uint16_t *src, int stride)
{
    for (int i = 0; i < s_ent_n; i++) {
        tp_entry *e = &s_ent[i];
        if (tp_overlap(e, x, y, w, h) && tp_damaged(e) && tp_whole_after(e, x, y, w, h, src, stride))
            tp_heal_entry(e);
    }
}

/** @brief Body of texture_pack_on_restore; the caller holds the registry lock.
 *
 * Snapshots the PsyX VRAM mirror and re-hashes every live entry's rect
 * against its upload hash; a match makes a partly overwritten entry whole,
 * and a mismatch or an out-of-VRAM rect kills the entry, except a partly
 * overwritten one that came with the restored state's own section. A failed
 * snapshot kills every live entry. Bumps s_gen when any entry died or
 * healed and logs the counts to stderr. */
static void texture_pack_on_restore_locked(void) OP_REQUIRES_CAP(s_reg_lock) {
    if (!s_inited) return;
    unsigned bytes = PsyX_VRAM_GetSize();
    uint16_t *snap = (uint16_t *)malloc(bytes);
    if (!snap || PsyX_VRAM_Snapshot(snap, bytes) != 0) {
        /* Can't verify - kill everything rather than risk serving a stale
         * replacement over restored content. */
        free(snap);
        int killed = 0;
        for (int i = 0; i < s_ent_n; i++)
            if (s_ent[i].alive) { s_ent[i].alive = 0; killed++; }
        if (killed) s_gen++;
        OPL_WARN_F("texpack", "guest restore: VRAM snapshot failed; %d entries killed unverified", killed);
        return;
    }

    /* The PsyX mirror is the authoritative post-restore content (the native
     * model refreshes lazily at the next present). Re-hash each live rect;
     * identity survives iff the content still matches. thash covers the
     * clamped rect only (stride skips the clamped columns), so a clamped
     * upload re-hashes equal to its thash. */
    const int vw = OPENPETE_VRAM_W;
    const int vh = (int)(bytes / ((unsigned)vw * 2u));
    int kept = 0, partly = 0, killed = 0, healed = 0;
    for (int i = 0; i < s_ent_n; i++) {
        tp_entry *e = &s_ent[i];
        if (!e->alive) continue;
        const int damaged = tp_damaged(e);
        if (tp_restored_whole(e, snap, vw, vh)) {
            if (damaged) { tp_heal_entry(e); healed++; }
            kept++;
        } else if (damaged && s_state_applied) {
            partly++;      /* recorded with the VRAM just restored */
        } else {
            e->alive = 0; killed++;
        }
    }
    free(snap);
    if (killed || healed) s_gen++;
    fprintf(stderr, "[texpack] guest restore: %d entries verified live, "
            "%d stale (killed), %d partly overwritten\n", kept, killed, partly);
}
void texture_pack_on_restore(void) { reg_lock(); texture_pack_on_restore_locked(); reg_unlock(); }

/* ---- guest-state snapshot -------------------------------------------------
 *
 * Section layout, little-endian: u32 magic 'TPR1', u32 entry count, then per
 * live entry u16 x, y, w, h and u64 thash, in slot order; slot order carries
 * no meaning beyond the bytes compared. The record of a partly overwritten
 * entry is followed by one holding the overwritten box, its x with
 * TP_STATE_DMG set and its hash that of tp_rest_hash, by which a reader
 * tells that the box belongs to the entry and to the VRAM beside the
 * section. A build that knows no such record reads
 * two entries, neither of which passes its re-hash after the load: the
 * first holds other bytes, the second lies outside VRAM. */
#define TP_STATE_MAGIC 0x31525054u   /* "TPR1" */
#define TP_STATE_HEAD  8u
#define TP_STATE_ENT   16u
#define TP_STATE_DMG   0x8000u

/** @brief Return the number of section records the live registry takes; the caller holds the registry lock. */
static unsigned tp_state_records(void)
{
    unsigned n = 0;
    for (int i = 0; i < s_ent_n; i++)
        if (s_ent[i].alive) n += tp_damaged(&s_ent[i]) ? 2u : 1u;
    return n;
}

/** @brief Hash what a partly overwritten entry still holds of its upload, with the rects that say where.
 *
 * XXH3-64 of the entry's record and its box's x, y, w, h as the section
 * stores them, then of the texels outside the box in the PsyX VRAM mirror:
 * row by row from the top, in a row the box crosses the part left of it and
 * then the part right of it. The rects are hashed because the texels alone
 * do not tell a box from one moved over equal texels.
 * @param e The entry, inside VRAM, its box inside it.
 * @param rec The entry's record and the first 8 bytes of its box record.
 * @return The hash. */
static uint64_t tp_rest_hash(const tp_entry *e, const uint8_t rec[TP_STATE_ENT + 8])
{
    uint16_t row[OPENPETE_VRAM_W];
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    XXH3_64bits_update(&st, rec, TP_STATE_ENT + 8);
    for (int y = e->y; y < e->y + e->h; y++) {
        const int hit = y >= e->dmg.y0 && y < e->dmg.y1;
        const int left = hit ? e->dmg.x0 - e->x : e->w;
        const int right = hit ? e->dmg.x1 - e->x : e->w;
        GR_ReadVRAM(row, e->x, y, e->w, 1);
        XXH3_64bits_update(&st, row, (size_t)left * 2);
        XXH3_64bits_update(&st, row + right, (size_t)(e->w - right) * 2);
    }
    return XXH3_64bits_digest(&st);
}

/** @brief Encode one live entry as its section record, and its overwritten box as a second when it has one.
 * @param e The entry.
 * @param out Receives the bytes.
 * @return The records written, 1 or 2. */
static unsigned tp_state_put(const tp_entry *e, uint8_t out[2 * TP_STATE_ENT])
{
    const uint16_t r[4] = { (uint16_t)e->x, (uint16_t)e->y, (uint16_t)e->w, (uint16_t)e->h };
    memcpy(out, r, sizeof r);
    memcpy(out + sizeof r, &e->thash, sizeof e->thash);
    if (!tp_damaged(e)) return 1;
    const uint16_t d[4] = { (uint16_t)((unsigned)e->dmg.x0 | TP_STATE_DMG), (uint16_t)e->dmg.y0,
                            (uint16_t)(e->dmg.x1 - e->dmg.x0), (uint16_t)(e->dmg.y1 - e->dmg.y0) };
    memcpy(out + TP_STATE_ENT, d, sizeof d);
    const uint64_t rest = tp_rest_hash(e, out);
    memcpy(out + TP_STATE_ENT + sizeof d, &rest, sizeof rest);
    return 2;
}

/** @brief Return 1 when an entry read from a section with a box record is what that section's writer held, over the VRAM as it is.
 *
 * The entry is inside VRAM, its box is inside it, not empty and smaller
 * than it, and the texels outside the box hash to the box record's hash.
 * @param e The entry, its box set.
 * @param recs Its two records. */
static int tp_state_sound(const tp_entry *e, const uint8_t recs[2 * TP_STATE_ENT])
{
    const tp_rect *d = &e->dmg;
    if (!tp_in_vram(e, OPENPETE_VRAM_W, OPENPETE_VRAM_H)) return 0;
    if (d->x0 >= d->x1 || d->y0 >= d->y1) return 0;
    if (d->x0 < e->x || d->y0 < e->y || d->x1 > e->x + e->w || d->y1 > e->y + e->h) return 0;
    if (d->x1 - d->x0 == e->w && d->y1 - d->y0 == e->h) return 0;
    uint64_t rest;
    memcpy(&rest, recs + TP_STATE_ENT + 8, sizeof rest);
    return tp_rest_hash(e, recs) == rest;
}

unsigned texture_pack_state_size(void)
{
    reg_lock();
    const unsigned n = s_inited ? TP_STATE_HEAD + TP_STATE_ENT * tp_state_records() : 0u;
    reg_unlock();
    return n;
}

unsigned texture_pack_state_save(void *dst, unsigned n)
{
    reg_lock();
    const unsigned live = tp_state_records();
    const unsigned need = TP_STATE_HEAD + TP_STATE_ENT * live;
    if (!s_inited || !dst || n < need) { reg_unlock(); return 0; }
    uint8_t *p = (uint8_t *)dst;
    const uint32_t head[2] = { TP_STATE_MAGIC, live };
    memcpy(p, head, sizeof head);
    p += TP_STATE_HEAD;
    for (int i = 0; i < s_ent_n; i++) {
        if (!s_ent[i].alive) continue;
        p += TP_STATE_ENT * tp_state_put(&s_ent[i], p);
    }
    reg_unlock();
    return need;
}

/** @brief Return 1 when the live entries, in slot order, encode to exactly the section's entry bytes; the caller holds the registry lock.
 * @param ents The section's entry bytes.
 * @param count The section's entry count. */
static int tp_state_equal(const uint8_t *ents, unsigned count)
{
    if (tp_state_records() != count) return 0;
    unsigned k = 0;
    for (int i = 0; i < s_ent_n; i++) {
        if (!s_ent[i].alive) continue;
        uint8_t b[2 * TP_STATE_ENT];
        const unsigned n = tp_state_put(&s_ent[i], b);
        if (memcmp(b, ents + (size_t)k * TP_STATE_ENT, (size_t)n * TP_STATE_ENT) != 0) return 0;
        k += n;
    }
    return 1;
}

/** @brief Return the entries a section's records hold, or -1 when they are malformed.
 *
 * Malformed: a box record with no entry record right before it, or more
 * than TP_MAX_ENTRIES entries.
 * @param ents The section's records.
 * @param count Their number. */
static int tp_state_count(const uint8_t *ents, unsigned count)
{
    int n = 0, entry = 0;
    for (unsigned k = 0; k < count; k++) {
        uint16_t x;
        memcpy(&x, ents + (size_t)k * TP_STATE_ENT, sizeof x);
        if (!(x & TP_STATE_DMG)) { n++; entry = 1; continue; }
        if (!entry) return -1;
        entry = 0;
    }
    return n <= TP_MAX_ENTRIES ? n : -1;
}

/** @brief Make a section record's entry live in slot e, named by the bound annotation that holds its rect and hash.
 * @param e The slot.
 * @param r The record's x, y, w, h.
 * @param thash The record's hash. */
static void tp_state_take(tp_entry *e, const uint16_t r[4], uint64_t thash)
{
    *e = (tp_entry){ .alive = 1, .x = r[0], .y = r[1], .w = r[2], .h = r[3], .thash = thash };
    for (int a = 0; a < s_annot_n; a++) {
        const tp_annot *an = &s_annot[a];
        if (an->thash && an->thash == e->thash && an->x == e->x &&
            an->y == e->y && an->w == e->w && an->h == e->h)
            e->asset = an->name;
    }
}

/** @brief Body of texture_pack_state_apply; the caller holds the registry lock. */
static int texture_pack_state_apply_locked(const uint8_t *src, unsigned n) OP_REQUIRES_CAP(s_reg_lock)
{
    s_state_applied = 0;
    if (n == 0) return 0;
    uint32_t head[2] = { 0, 0 };
    if (src && n >= TP_STATE_HEAD) memcpy(head, src, sizeof head);
    if (!src || n < TP_STATE_HEAD || head[0] != TP_STATE_MAGIC ||
        head[1] > 2 * TP_MAX_ENTRIES || n != TP_STATE_HEAD + TP_STATE_ENT * head[1] ||
        tp_state_count(src + TP_STATE_HEAD, head[1]) < 0) {
        OPL_WARN_F("texpack", "state section refused: %u bytes, malformed", n);
        return -1;
    }
    s_state_applied = 1;
    const uint8_t *ents = src + TP_STATE_HEAD;
    if (tp_state_equal(ents, head[1])) return 0;
    for (int i = 0; i < s_ent_n; i++) s_ent[i].alive = 0;
    s_ent_n = 0;
    int dropped = 0;
    for (unsigned k = 0; k < head[1]; k++) {
        uint16_t r[4];
        uint64_t thash;
        memcpy(r, ents + (size_t)k * TP_STATE_ENT, sizeof r);
        memcpy(&thash, ents + (size_t)k * TP_STATE_ENT + sizeof r, sizeof thash);
        if (r[0] & TP_STATE_DMG) {
            const int x = (int)(r[0] & ~TP_STATE_DMG);
            tp_entry *e = &s_ent[s_ent_n - 1];
            e->dmg = (tp_rect){ x, r[1], x + r[2], r[1] + r[3] };
            e->alive = tp_state_sound(e, ents + (size_t)(k - 1) * TP_STATE_ENT);
            dropped += !e->alive;
        } else {
            tp_state_take(&s_ent[s_ent_n++], r, thash);
        }
    }
    if (dropped)
        fprintf(stderr, "[texpack] state section: %d partly overwritten entries do not "
                "match the restored VRAM (dropped)\n", dropped);
    s_gen++;
    return 0;
}

int texture_pack_state_apply(const void *src, unsigned n)
{
    reg_lock();
    const int rc = texture_pack_state_apply_locked((const uint8_t *)src, n);
    reg_unlock();
    return rc;
}

void texture_pack_shutdown(void)
{
    if (op_envrow_get("OPENPETE_TEXPACK_DUMP_REGISTRY")) texture_pack_debug_dump();
    if (s_repl_active) {
        reg_lock();
        fprintf(stderr, "[texpack] served=%llu draws (symbolic=%llu hash=%llu sprite=%llu) match_scans=%llu\n",
                (unsigned long long)(s_served[TP_FORM_BLOCK] + s_served[TP_FORM_SYMBOLIC] +
                                     s_served[TP_FORM_SPRITE]),
                (unsigned long long)s_served[TP_FORM_SYMBOLIC],
                (unsigned long long)s_served[TP_FORM_BLOCK],
                (unsigned long long)s_served[TP_FORM_SPRITE],
                (unsigned long long)s_match_scans);
        tp_sprite_cost_report();
        tp_served_census_write();
        reg_unlock();
    }
    tp_decode_stop();
    for (int i = 0; i < pack_count(); i++) {
        tp_pack_entry *e = pack_at(i);
        if (e->px) { stbi_image_free(e->px); e->px = NULL; }
    }
    mod_cvec_clear(&s_pack);
    reg_lock();
    tp_sprite_reset();
    tp_fitc_reset();
    tp_ix_drop();
    s_match_scans = 0;
    reg_unlock();
    memset(s_served, 0, sizeof s_served);
    s_ent_n = 0; s_annot_n = 0; s_gen++; s_inited = 0; s_repl_active = 0;
}

int texture_pack_replacements_active(void)
{
    reg_lock();
    if (s_inited) tp_poll_modset(); /* late roots can activate the pack */
    const int active = s_repl_active;
    reg_unlock();
    return active;
}

/** @brief Return a registry slot: the first dead one, else a fresh one, else slot 0.
 *
 * A fresh slot extends the high-water mark s_ent_n up to TP_MAX_ENTRIES.
 * With the pool full it returns &s_ent[0] whether or not that entry is
 * alive, so the caller overwrites a live identity, and logs once to
 * stderr. The returned slot is not initialized. */
static tp_entry *tp_alloc(void)
{
    for (int i = 0; i < s_ent_n; i++) if (!s_ent[i].alive) return &s_ent[i];
    if (s_ent_n < TP_MAX_ENTRIES) return &s_ent[s_ent_n++];
    /* Pool exhausted: drop the oldest slot (index 0 heuristic). Should not
     * happen in practice (level loads clear-invalidate); log once. */
    static int warned = 0;
    if (!warned) { warned = 1; OPL_WARN_F("texpack", "entry pool full"); }
    return &s_ent[0];
}

/** @brief Body of texture_pack_on_load; the caller holds the registry lock.
 *
 * Ignores an empty rect or a NULL source. Bumps s_gen. An entry on the
 * identical rect is reused in place, else a slot comes from tp_alloc; every
 * other entry the rect overlaps loses that part (tp_overwrite). Hashes the
 * source rows (through src_stride) with XXH3-64 into thash, then binds the
 * entry to an annotation on the same rect: an armed annotation takes this
 * hash, and an annotation whose hash equals it names the entry. Last, an
 * entry whose upload these bytes complete again heals (tp_heal). */
static void texture_pack_on_load_locked(int x, int y, int w, int h,
                          const uint16_t *src, int src_stride) {
    if (w <= 0 || h <= 0 || !src) return;
    s_gen++;
    tp_entry *e = NULL;
    for (int i = 0; i < s_ent_n && !e; i++) {
        tp_entry *c = &s_ent[i];
        if (c->alive && c->x == x && c->y == y && c->w == w && c->h == h) e = c;
    }
    tp_overwrite(e, x, y, w, h);
    if (!e) e = tp_alloc();
    *e = (tp_entry){ .alive = 1, .x = x, .y = y, .w = w, .h = h,
                     .thash = tp_rows_hash(src, w, h, src_stride) };
    for (int i = 0; i < s_annot_n; i++) {
        tp_annot *a = &s_annot[i];
        if (a->x != x || a->y != y || a->w != w || a->h != h) continue;
        /* The rect is shared: the title UI atlas and every level's texture
         * page land on the same VRAM block. The name belongs to one content,
         * so it binds to the first upload's hash and later uploads to the rect
         * carry it only when their bytes match. */
        if (a->thash == 0) {
            a->thash = e->thash;
            fprintf(stderr, "[texpack] annotate %s: bound to thash=%016llx "
                    "(%d,%d %dx%d, on upload)\n", a->name,
                    (unsigned long long)a->thash, x, y, w, h);
        }
        if (a->thash == e->thash) e->asset = a->name;
    }
    tp_heal(x, y, w, h, src, src_stride);
}
void texture_pack_on_load(int x, int y, int w, int h,
                          const uint16_t *src, int src_stride) { reg_lock(); texture_pack_on_load_locked(x, y, w, h, src, src_stride); reg_unlock(); }


/** @brief Body of texture_pack_on_move; the caller holds the registry lock.
 *
 * Ignores an empty rect. Bumps s_gen. Entries overlapping the destination
 * lose that part (tp_overwrite), then each live entry contained in the
 * source rect is copied to the translated position, its overwritten box
 * with it, in a slot from tp_alloc. Last, an entry whose upload the moved
 * bytes complete again heals (tp_heal); the source is read only when a
 * partly overwritten entry lies at the destination.
 *
 * A move whose rects overlap copies no identity and heals nothing: the copy
 * runs row by row from the top, so it reads rows it has already written and
 * its result is not the source as it stands here. With the rects disjoint
 * the destination leaves every source entry as it was, and a copy, which
 * lies at the destination, is never itself taken for a source entry. */
static void texture_pack_on_move_locked(int src_x, int src_y, int w, int h,
                          int dst_x, int dst_y) {
    if (w <= 0 || h <= 0) return;
    s_gen++;
    /* An entry only partly inside the source rect is not copied: a sheared
     * texture has no stable identity. */
    tp_overwrite(NULL, dst_x, dst_y, w, h);
    if (src_x < dst_x + w && dst_x < src_x + w && src_y < dst_y + h && dst_y < src_y + h) return;
    const int n = s_ent_n;
    for (int i = 0; i < n; i++) {
        tp_entry *e = &s_ent[i];
        if (!e->alive) continue;
        if (e->x >= src_x && e->y >= src_y &&
            e->x + e->w <= src_x + w && e->y + e->h <= src_y + h) {
            tp_entry *d = tp_alloc();
            *d = *e;
            d->x = e->x - src_x + dst_x;
            d->y = e->y - src_y + dst_y;
            if (tp_damaged(d)) {
                d->dmg.x0 += dst_x - src_x; d->dmg.x1 += dst_x - src_x;
                d->dmg.y0 += dst_y - src_y; d->dmg.y1 += dst_y - src_y;
            }
        }
    }
    if (!tp_any_damaged(dst_x, dst_y, w, h)) return;
    uint16_t *px = (uint16_t *)malloc((size_t)w * h * 2);
    if (!px) return;
    GR_ReadVRAM(px, src_x, src_y, w, h);
    tp_heal(dst_x, dst_y, w, h, px, w);
    free(px);
}
void texture_pack_on_move(int src_x, int src_y, int w, int h,
                          int dst_x, int dst_y) { reg_lock(); texture_pack_on_move_locked(src_x, src_y, w, h, dst_x, dst_y); reg_unlock(); }


/** @brief Body of texture_pack_on_clear; the caller holds the registry lock.
 *
 * Ignores an empty rect. Bumps s_gen; every entry the rect overlaps loses
 * that part (tp_overwrite). */
static void texture_pack_on_clear_locked(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    s_gen++;
    tp_overwrite(NULL, x, y, w, h);
}
void texture_pack_on_clear(int x, int y, int w, int h) { reg_lock(); texture_pack_on_clear_locked(x, y, w, h); reg_unlock(); }


/** @brief Body of texture_pack_annotate; the caller holds the registry lock.
 *
 * Appends an annotation (dropped silently at TP_MAX_ANNOT) that keeps the
 * name pointer. Every whole live entry with exactly this rect supplies the hash
 * and takes the name, and s_gen steps, since a named entry resolves to
 * another identity (its asset) and the resolve cache and match memo hold
 * answers of the unnamed one; with none live the annotation stays armed for
 * the next upload on the rect, whose s_gen step covers the binding. Logs
 * which case applied to stderr. */
static void texture_pack_annotate_locked(int x, int y, int w, int h, const char *name) {
    if (s_annot_n >= TP_MAX_ANNOT) return;
    tp_annot *a = &s_annot[s_annot_n++];
    *a = (tp_annot){ x, y, w, h, name, 0 };
    /* An exact-rect entry live now is the content being named: bind the
     * annotation to its hash and name it. With none live the annotation
     * stays armed and binds to the next upload on the rect. */
    for (int i = 0; i < s_ent_n; i++) {
        tp_entry *e = &s_ent[i];
        if (e->alive && !tp_damaged(e) && e->x == x && e->y == y && e->w == w && e->h == h) {
            a->thash = e->thash;
            e->asset = name;
        }
    }
    if (a->thash) s_gen++;   /* the resolve cache and match memo hold the unnamed identity */
    if (a->thash)
        fprintf(stderr, "[texpack] annotate %s: bound to thash=%016llx "
                "(%d,%d %dx%d, live entry)\n", name,
                (unsigned long long)a->thash, x, y, w, h);
    else
        fprintf(stderr, "[texpack] annotate %s: armed for the next upload on "
                "%d,%d %dx%d\n", name, x, y, w, h);
}
void texture_pack_annotate(int x, int y, int w, int h, const char *name) { reg_lock(); texture_pack_annotate_locked(x, y, w, h, name); reg_unlock(); }


/* ---- resolve -------------------------------------------------------------- */

/// @brief Return the first live entry whose rect contains the rect (x, y, w, h) clear of its overwritten box, or NULL.
static const tp_entry *tp_cover(int x, int y, int w, int h)
{
    for (int i = 0; i < s_ent_n; i++) {
        const tp_entry *e = &s_ent[i];
        if (e->alive && x >= e->x && y >= e->y &&
            x + w <= e->x + e->w && y + h <= e->y + e->h &&
            !(tp_damaged(e) && x < e->dmg.x1 && e->dmg.x0 < x + w &&
              y < e->dmg.y1 && e->dmg.y0 < y + h)) return e;
    }
    return NULL;
}

/** @brief Hash the full CLUT row a texture's bpp addresses, read from the VRAM model.
 *
 * XXH3 over 16 entries for 4bpp and 256 for 8bpp, starting at
 * (clut_x, clut_y); 16bpp has no palette and returns 0. The row is not
 * trimmed to the indices the query box uses: the used range depends on
 * the box, and each clipped triangle of one tile scans a different range,
 * so a trimmed hash gives one tile several identities and containment
 * matching fails. Entries past the used range are stable because the VRAM
 * model is written only by the game's uploads, which are deterministic.
 * The row is read through openpete_vram_read: the present thread hashes the
 * composed image of the scene it draws, never the model the guest writes.
 * @param bpp Texture depth: 4, 8 or 16.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y CLUT row in VRAM.
 * @return The palette hash, 0 for 16bpp. */
static uint64_t tp_clut_hash(int bpp, int clut_x, int clut_y)
{
    if (bpp == 16) return 0;
    const uint16_t *vr = openpete_vram_read();
    const uint16_t *clut = vr + (size_t)clut_y * OPENPETE_VRAM_W + clut_x;
    return XXH3_64bits(clut, (bpp == 8 ? 256 : 16) * 2);
}

int texture_pack_query_box(float u0, float v0, float u1, float v1, int unread_axes, int box[4])
{
    int drop = 0;
    box[0] = (int)u0; box[1] = (int)v0; box[2] = (int)u1; box[3] = (int)v1;
    if ((unread_axes & TEXTURE_PACK_DROP_U) && box[2] > box[0]) { box[2]--; drop |= TEXTURE_PACK_DROP_U; }
    if ((unread_axes & TEXTURE_PACK_DROP_V) && box[3] > box[1]) { box[3]--; drop |= TEXTURE_PACK_DROP_V; }
    return drop;
}

/** @brief Return the 64-bit finalizer of MurmurHash3, a bijection whose every output bit depends on every input bit.
 * @param h The value.
 * @return The mixed value. */
static uint64_t tp_mix64(uint64_t h)
{
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return h;
}

/** @brief Return the resolve cache slot of a query.
 *
 * Each field enters as 16 bits and the two words are mixed through
 * tp_mix64, so queries that differ in any field spread over the slots;
 * the slot's stored query decides a hit, never the index.
 * @param q The query: tpage x, y, clut x, y, bpp, u0, v0, u1, v1.
 * @return The slot index, below TP_RESOLVE_SLOTS. */
static unsigned tp_resolve_index(const int q[TP_QUERY_N])
{
    const uint64_t a = (uint64_t)(uint16_t)q[0] | (uint64_t)(uint16_t)q[1] << 16 |
                       (uint64_t)(uint16_t)q[2] << 32 | (uint64_t)(uint16_t)q[3] << 48;
    const uint64_t b = (uint64_t)(uint16_t)q[4] | (uint64_t)(uint16_t)q[5] << 16 |
                       (uint64_t)(uint16_t)q[6] << 32 | (uint64_t)(uint16_t)q[7] << 48;
    return (unsigned)(tp_mix64(a ^ tp_mix64(b ^ (uint16_t)q[8])) & (TP_RESOLVE_SLOTS - 1));
}

/** @brief Body of texture_pack_resolve; the caller holds the registry lock.
 *
 * Returns 0 before init or for an inverted box. Otherwise it looks up a
 * direct-mapped slot of the calling thread's VRAM image's cache
 * (tp_resolve_index); the slot answers when its stored query equals this
 * one field for field and it was filled at the current s_gen and image
 * version, including negative results. On a miss it maps the box
 * to VRAM halfword columns by bpp, finds a live entry containing them
 * (tp_cover), and fills out from that entry's hash, the CLUT hash and the
 * box relative to the upload origin. */
static int texture_pack_resolve_locked(int tpage_x, int tpage_y, int clut_x, int clut_y,
                         int bpp, int u0, int v0, int u1, int v1,
                         texture_pack_id *out) OP_REQUIRES_CAP(s_reg_lock) {
    if (!s_inited || u1 < u0 || v1 < v0) return 0;
    tp_poll_modset();
    /* The query is the key, compared whole: a key folded into one word
     * shares bits between fields (CLUT x against box v0), and two boxes of
     * one page whose CLUTs sit in step with their rows would read each
     * other's identity. */
    const int q[TP_QUERY_N] = { tpage_x, tpage_y, clut_x, clut_y, bpp, u0, v0, u1, v1 };
    uint32_t ver;
    const int view = openpete_vram_read_view(&ver);
    tp_slot *sl = &s_cache[view][tp_resolve_index(q)];
    if (memcmp(sl->q, q, sizeof q) == 0 && sl->gen == s_gen && sl->ver == ver) {
        if (!sl->hit) return 0;
        *out = sl->id; return 1;
    }
    memcpy(sl->q, q, sizeof q); sl->gen = s_gen; sl->ver = ver; sl->hit = 0;

    /* The VRAM columns the texel box occupies depend on bpp packing. */
    int px0 = tpage_x, px1 = tpage_x;
    if (bpp == 16)     { px0 += u0;      px1 += u1; }
    else if (bpp == 8) { px0 += u0 >> 1; px1 += u1 >> 1; }
    else               { px0 += u0 >> 2; px1 += u1 >> 2; }
    const tp_entry *e = tp_cover(px0, tpage_y + v0, px1 - px0 + 1, v1 - v0 + 1);
    if (!e) return 0;

    texture_pack_id id;
    id.thash = e->thash;
    id.phash = tp_clut_hash(bpp, clut_x, clut_y);
    id.bpp   = bpp;
    /* Box relative to the upload origin, in TEXEL units of this bpp. */
    int shift = (bpp == 16) ? 0 : (bpp == 8) ? 1 : 2;
    id.box_x = ((tpage_x - e->x) << shift) + u0;   /* page origin offset + u */
    id.box_y = (tpage_y - e->y) + v0;
    id.box_w = u1 - u0 + 1;
    id.box_h = v1 - v0 + 1;
    id.up_w  = e->w << shift;
    id.up_h  = e->h;
    id.up_x  = e->x;
    id.up_y  = e->y;
    id.drop  = 0;
    id.asset = e->asset;
    sl->id = id; sl->hit = 1;
    *out = id;
    return 1;
}
int texture_pack_resolve(int tpage_x, int tpage_y, int clut_x, int clut_y,
                         int bpp, int u0, int v0, int u1, int v1,
                         texture_pack_id *out) { reg_lock(); int r_ = texture_pack_resolve_locked(tpage_x, tpage_y, clut_x, clut_y, bpp, u0, v0, u1, v1, out); reg_unlock(); return r_; }


/* ---- identity key (shared: census + replacement lookup) ------------------- */

/** @brief Hash thash, phash, box, bpp and the dropped axes into a nonzero identity key.
 *
 * Keys the match memo, the category census and texture_pack_id_hashkey,
 * which compare only the key. Each field pair is folded in through
 * tp_mix64, so two identities share a key with 64-bit hash odds; an XOR of
 * shifted fields would give boxes of one page whose shifted x and width
 * cancel (x ^ (w << 6) equal) one key. The dropped axes enter because the
 * contest ranks by the box they restore. */
static uint64_t tp_id_key(const texture_pack_id *id)
{
    uint64_t k = tp_mix64(id->thash ^ 0x9E3779B97F4A7C15ull);
    k = tp_mix64(k ^ id->phash);
    k = tp_mix64(k ^ ((uint64_t)(uint32_t)id->box_x << 32 | (uint32_t)id->box_y));
    k = tp_mix64(k ^ ((uint64_t)(uint32_t)id->box_w << 32 | (uint32_t)id->box_h));
    k = tp_mix64(k ^ ((uint64_t)(uint32_t)id->bpp << 32 | (uint32_t)(id->drop & 3)));
    return k ? k : 1;
}

uint64_t texture_pack_id_hashkey(const texture_pack_id *id) { return tp_id_key(id); }

/* ---- sprite-form content hash --------------------------------------------- */

/** @brief Return the XXH3-64 of a box's texels, row by row, unpacked to one byte per palette index at 4 and 8 bpp and the texel's two bytes at 16 bpp.
 *
 * The unpacking makes the hash cover the box's own texels only, whatever
 * the box's alignment to the halfword grid. The dump and the match both
 * name a sprite file through this function.
 * @param up The upload's first halfword in an image.
 * @param stride Halfwords per row of the image.
 * @param bpp 4, 8 or 16.
 * @param bx Box left, in texels of this bpp from the upload origin.
 * @param by Box top, in rows from the upload origin.
 * @param bw Box width in texels, at most 4096.
 * @param bh Box height in rows.
 * @return The hash. */
static uint64_t tp_box_chash(const uint16_t *up, size_t stride, int bpp,
                             int bx, int by, int bw, int bh)
{
    uint8_t row[8192];
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    const int shift = bpp == 16 ? 0 : bpp == 8 ? 1 : 2;
    const int bits = bpp == 16 ? 16 : bpp;
    for (int y = 0; y < bh; y++) {
        const uint16_t *src = up + (size_t)(by + y) * stride;
        size_t n = 0;
        for (int x = bx; x < bx + bw; x++) {
            const uint16_t w = src[x >> shift];
            if (bpp == 16) { memcpy(row + n, &w, 2); n += 2; continue; }
            row[n++] = (uint8_t)((w >> (bits * (x & ((1 << shift) - 1)))) & ((1u << bits) - 1u));
        }
        XXH3_64bits_update(&st, row, n);
    }
    return XXH3_64bits_digest(&st);
}

/* chash memo: the box hash of an upload's content. Inside a live registry
 * entry thash fixes the texels, so (thash, upload size, bpp, box) fixes the
 * hash and a slot never expires; it is filled only from an image whose
 * rect re-hashed to thash at the current version (tp_view_verify). A full
 * probe window overwrites its first slot. */
#define TP_CHASH_SLOTS 4096
#define TP_CHASH_PROBE 8
typedef struct {
    uint64_t thash, chash;
    int up_w, up_h, bpp, bx, by, bw, bh;
    int used;
} tp_chash_slot;
static tp_chash_slot s_chash[TP_CHASH_SLOTS] OP_GUARDED_BY_CAP(s_reg_lock);

/* Verification verdicts: whether an upload rect re-hashed to its thash in
 * one image at one version (the composed image's version on the present
 * thread, the registry generation on the guest thread). A pass lets a later
 * box of the same upload, image and version be hashed without re-reading
 * the rect; a failure answers unknown until the version steps. A ring; an
 * evicted verdict costs one more re-hash. */
#define TP_VMEMO_SLOTS 256
typedef struct { uint64_t thash; int up_x, up_y, view; uint32_t ver; int pass, used; } tp_vmemo_slot;
static tp_vmemo_slot s_vmemo[TP_VMEMO_SLOTS] OP_GUARDED_BY_CAP(s_reg_lock);
static int s_vmemo_next OP_GUARDED_BY_CAP(s_reg_lock);

/* Cost counters, per image read (0 the guest thread's, 1 the composed). */
static struct { uint64_t rect_n, rect_fail, rect_ns, memo_pass, box_n, box_ns; } s_scost[2] OP_GUARDED_BY_CAP(s_reg_lock);

/** @brief Return the chash memo slot of a key: its filled slot when one holds it, else the slot to fill.
 * @param id The identity; its thash, upload size and bpp key the slot.
 * @param e The sprite entry; its box keys the slot.
 * @param found Receives 1 when the returned slot holds the key.
 * @return The slot. */
static tp_chash_slot *tp_chash_probe(const texture_pack_id *id, const tp_pack_entry *e, int *found) OP_REQUIRES_CAP(s_reg_lock)
{
    const uint64_t k = id->thash ^ ((uint64_t)(uint32_t)((e->bx << 20) ^ (e->by << 8) ^
                                                        (e->bw << 26) ^ e->bh ^ id->bpp) << 1);
    const uint64_t base = k * 0xff51afd7ed558ccdull >> 32;
    tp_chash_slot *empty = NULL;
    for (int p = 0; p < TP_CHASH_PROBE; p++) {
        tp_chash_slot *c = &s_chash[(base + (uint64_t)p) & (TP_CHASH_SLOTS - 1)];
        if (!c->used) { if (!empty) empty = c; continue; }
        if (c->thash == id->thash && c->up_w == id->up_w && c->up_h == id->up_h &&
            c->bpp == id->bpp && c->bx == e->bx && c->by == e->by &&
            c->bw == e->bw && c->bh == e->bh) { *found = 1; return c; }
    }
    *found = 0;
    return empty ? empty : &s_chash[base & (TP_CHASH_SLOTS - 1)];
}

/* One match's view of the upload it resolved: read and verified at most
 * once per call. */
typedef struct {
    const texture_pack_id *id;
    int view;                 /* 1 = the composed image, 0 = the PsyX mirror */
    uint32_t ver;             /* the image version the verdict holds for */
    int state;                /* 0 unread, 1 verified, -1 not verified */
    const uint16_t *up;       /* the upload's first halfword; NULL on the guest thread after a memoized pass */
    size_t stride;            /* halfwords per row */
    uint16_t *copy;           /* the guest thread's copy of the rect */
} tp_upload_view;

/** @brief Open the upload view of an identity on the calling thread's image.
 * @param v Receives the view.
 * @param id The identity. */
static void tp_view_open(tp_upload_view *v, const texture_pack_id *id)
{
    memset(v, 0, sizeof *v);
    v->id = id;
    v->view = openpete_vram_read_view(&v->ver);
    if (!v->view) v->ver = s_gen;
}

/** @brief Free the guest thread's rect copy of an upload view.
 * @param v The view. */
static void tp_view_close(tp_upload_view *v)
{
    free(v->copy);
    v->copy = NULL;
}

/** @brief Return the memoized verdict of the view's upload at its image and version.
 * @param v The view.
 * @return 1 passed, -1 failed, 0 none held. */
static int tp_vmemo_find(const tp_upload_view *v) OP_REQUIRES_CAP(s_reg_lock)
{
    for (int i = 0; i < TP_VMEMO_SLOTS; i++) {
        const tp_vmemo_slot *f = &s_vmemo[i];
        if (f->used && f->thash == v->id->thash && f->up_x == v->id->up_x &&
            f->up_y == v->id->up_y && f->view == v->view && f->ver == v->ver) return f->pass ? 1 : -1;
    }
    return 0;
}

/** @brief Read the view's upload rect from the calling thread's image and check it re-hashes to thash.
 *
 * The present thread reads the composed image, which only its own journal
 * apply writes; any other thread copies the rect from the PsyX VRAM mirror,
 * which the guest thread alone writes and which holds restored content at
 * once. A rect outside VRAM or one whose hash differs fails. The verdict
 * is memoized for the upload origin, image and version, and a memoized one
 * answers without reading the rect: after a pass the composed image is
 * addressed in place, and the guest thread leaves up NULL so each box is
 * copied alone.
 * @param v The view; state becomes 1 or -1. */
static void tp_view_verify(tp_upload_view *v) OP_REQUIRES_CAP(s_reg_lock)
{
    const texture_pack_id *id = v->id;
    const int shift = id->bpp == 16 ? 0 : id->bpp == 8 ? 1 : 2;
    const int w = id->up_w >> shift, h = id->up_h;
    const int memo = tp_vmemo_find(v);
    v->state = memo < 0 ? -1 : memo;
    if (memo < 0) return;
    if (memo > 0) {
        s_scost[v->view].memo_pass++;
        if (v->view) {
            v->stride = OPENPETE_VRAM_W;
            v->up = openpete_vram_read() + (size_t)id->up_y * OPENPETE_VRAM_W + id->up_x;
        }
        return;
    }
    v->state = -1;
    const uint64_t t0 = SDL_GetTicksNS();
    uint64_t hash = ~id->thash;
    if (id->up_x >= 0 && id->up_y >= 0 && w > 0 && h > 0 &&
        id->up_x + w <= OPENPETE_VRAM_W && id->up_y + h <= OPENPETE_VRAM_H) {
        if (v->view) {
            v->stride = OPENPETE_VRAM_W;
            v->up = openpete_vram_read() + (size_t)id->up_y * OPENPETE_VRAM_W + id->up_x;
            XXH3_state_t st;
            XXH3_64bits_reset(&st);
            for (int r = 0; r < h; r++)
                XXH3_64bits_update(&st, v->up + (size_t)r * OPENPETE_VRAM_W, (size_t)w * 2);
            hash = XXH3_64bits_digest(&st);
        } else if ((v->copy = (uint16_t *)malloc((size_t)w * h * 2)) != NULL) {
            GR_ReadVRAM(v->copy, id->up_x, id->up_y, w, h);
            v->up = v->copy;
            v->stride = (size_t)w;
            hash = XXH3_64bits(v->copy, (size_t)w * h * 2);
        }
    }
    s_scost[v->view].rect_n++;
    s_scost[v->view].rect_ns += SDL_GetTicksNS() - t0;
    const int pass = hash == id->thash;
    if (pass) v->state = 1;
    else s_scost[v->view].rect_fail++;
    s_vmemo[s_vmemo_next] = (tp_vmemo_slot){ id->thash, id->up_x, id->up_y, v->view, v->ver, pass, 1 };
    s_vmemo_next = (s_vmemo_next + 1) % TP_VMEMO_SLOTS;
}

/** @brief Hash a box of a verified upload view: in place when the view holds the upload, else from a copy of the box's halfword columns.
 * @param v The verified view.
 * @param e The sprite entry whose box is hashed.
 * @param out Receives the box hash.
 * @return 1 hashed, 0 the copy could not be allocated. */
static int tp_view_box_chash(const tp_upload_view *v, const tp_pack_entry *e, uint64_t *out)
{
    const texture_pack_id *id = v->id;
    if (v->up) { *out = tp_box_chash(v->up, v->stride, id->bpp, e->bx, e->by, e->bw, e->bh); return 1; }
    const int shift = id->bpp == 16 ? 0 : id->bpp == 8 ? 1 : 2;
    const int hx0 = e->bx >> shift, cw = ((e->bx + e->bw - 1) >> shift) - hx0 + 1;
    uint16_t *box = (uint16_t *)malloc((size_t)cw * e->bh * 2);
    if (!box) return 0;
    GR_ReadVRAM(box, id->up_x + hx0, id->up_y + e->by, cw, e->bh);
    *out = tp_box_chash(box, (size_t)cw, id->bpp, e->bx - (hx0 << shift), 0, e->bw, e->bh);
    free(box);
    return 1;
}

/** @brief Return whether a sprite file's texels are the ones the view's upload holds at the file's box.
 *
 * A box outside the upload holds nothing. Otherwise the chash memo answers,
 * and on a miss the upload is verified (once per view, and not again while
 * the verdict memo holds a pass at the image's version) and the box hashed
 * from the verified image into the memo.
 * @param v The view.
 * @param e The sprite entry.
 * @return 1 when they are, 0 when they are not, -1 when the upload could
 *         not be verified on this image (the answer is unknown). */
static int tp_sprite_holds(tp_upload_view *v, const tp_pack_entry *e) OP_REQUIRES_CAP(s_reg_lock)
{
    const texture_pack_id *id = v->id;
    if (e->bx < 0 || e->by < 0 || e->bw <= 0 || e->bh <= 0 || e->bw > 4096 ||
        e->bx + e->bw > id->up_w || e->by + e->bh > id->up_h) return 0;
    int found;
    tp_chash_slot *c = tp_chash_probe(id, e, &found);
    if (found) return c->chash == e->chash;
    if (!v->state) tp_view_verify(v);
    if (v->state < 0) return -1;
    const uint64_t t0 = SDL_GetTicksNS();
    uint64_t chash;
    if (!tp_view_box_chash(v, e, &chash)) return -1;
    *c = (tp_chash_slot){ id->thash, chash, id->up_w, id->up_h, id->bpp, e->bx, e->by, e->bw, e->bh, 1 };
    s_scost[v->view].box_n++;
    s_scost[v->view].box_ns += SDL_GetTicksNS() - t0;
    return c->chash == e->chash;
}

/** @brief Empty the chash memo, the verdict memo and the cost counters. */
static void tp_sprite_reset(void) OP_REQUIRES_CAP(s_reg_lock)
{
    memset(s_chash, 0, sizeof s_chash);
    memset(s_vmemo, 0, sizeof s_vmemo);
    memset(s_scost, 0, sizeof s_scost);
    s_vmemo_next = 0;
}

/** @brief Print the sprite check's cost to stderr when any upload was verified or box hashed. */
static void tp_sprite_cost_report(void) OP_REQUIRES_CAP(s_reg_lock)
{
    static const char *const img[2] = { "mirror", "composed" };
    for (int i = 0; i < 2; i++) {
        if (!s_scost[i].rect_n && !s_scost[i].box_n) continue;
        fprintf(stderr, "[texpack] sprite check (%s): %llu rect re-hashes (%llu failed) %.3f ms, "
                "%llu memoized passes, %llu box hashes %.3f ms\n", img[i],
                (unsigned long long)s_scost[i].rect_n, (unsigned long long)s_scost[i].rect_fail,
                (double)s_scost[i].rect_ns / 1e6, (unsigned long long)s_scost[i].memo_pass,
                (unsigned long long)s_scost[i].box_n, (double)s_scost[i].box_ns / 1e6);
    }
}

/* ---- served census (OPENPETE_TEXPACK_SERVED_CENSUS) ------------------------- */

/* Draws served per (pack entry, upload hash, image), written at shutdown
 * as one line each to the file the variable names. */
#define TP_SCENSUS_SLOTS 8192
typedef struct { uint64_t thash, draws; int entry, view, used; } tp_scensus_slot;
static tp_scensus_slot *s_scensus OP_GUARDED_BY_CAP(s_reg_lock);
static int s_scensus_on OP_GUARDED_BY_CAP(s_reg_lock) = -1;   /* OPENPETE_TEXPACK_SERVED_CENSUS read: -1 not yet */
static int s_scensus_full OP_GUARDED_BY_CAP(s_reg_lock);

/** @brief Count one served draw in the served census when OPENPETE_TEXPACK_SERVED_CENSUS is set.
 * @param ei The pack entry that served.
 * @param thash The upload hash of the draw.
 * @param view The image read: 1 the composed image (the present thread), 0 the guest thread's. */
static void tp_served_note(int ei, uint64_t thash, int view) OP_REQUIRES_CAP(s_reg_lock)
{
    if (s_scensus_on < 0) s_scensus_on = op_envrow_get("OPENPETE_TEXPACK_SERVED_CENSUS") != NULL;
    if (!s_scensus_on) return;
    if (!s_scensus && !(s_scensus = calloc(TP_SCENSUS_SLOTS, sizeof *s_scensus))) { s_scensus_on = 0; return; }
    const uint64_t k = thash ^ ((uint64_t)(uint32_t)ei << 1) ^ (uint64_t)view;
    const uint64_t base = k * 0xff51afd7ed558ccdull >> 32;
    for (int p = 0; p < 32; p++) {
        tp_scensus_slot *c = &s_scensus[(base + (uint64_t)p) & (TP_SCENSUS_SLOTS - 1)];
        if (!c->used) *c = (tp_scensus_slot){ thash, 0, ei, view, 1 };
        else if (c->thash != thash || c->entry != ei || c->view != view) continue;
        c->draws++;
        return;
    }
    s_scensus_full = 1;
}

/** @brief Write the served census to the file OPENPETE_TEXPACK_SERVED_CENSUS names, one line per (file, upload hash, thread).
 *
 * Line: file name, upload hash, `present` or `sim`, draws, the file's directory, tab-separated.
 * A run that served nothing writes an empty file. A table that overflowed
 * ends with a `# truncated` line. */
static void tp_served_census_write(void) OP_REQUIRES_CAP(s_reg_lock)
{
    const char *path = op_envrow_get("OPENPETE_TEXPACK_SERVED_CENSUS");
    if (!path || !*path) return;
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "[texpack] served census: cannot write %s\n", path); return; }
    for (int i = 0; s_scensus && i < TP_SCENSUS_SLOTS; i++) {
        const tp_scensus_slot *c = &s_scensus[i];
        const tp_pack_entry *e = c->used ? pack_at(c->entry) : NULL;
        if (e)
            fprintf(f, "%s\t%016llx\t%s\t%llu\t%s\n", e->name, (unsigned long long)c->thash,
                    c->view ? "present" : "sim", (unsigned long long)c->draws, src_at(e->src)->dir);
    }
    if (s_scensus_full) fprintf(f, "# truncated\n");
    fclose(f);
    free(s_scensus);
    s_scensus = NULL;
}

/* ---- pack index ----------------------------------------------------------- */

/* The pack's entry indices grouped by the fields a lookup tests before the
 * box, so a match or an overlap test walks only the files that can serve
 * the identity: a block file groups under (thash, phash, bpp), a sprite file
 * under (phash, bpp), a symbolic file under its name. A group lists its
 * entries in ascending pack index, the order the contest visits them. Groups
 * whose 64-bit keys collide share one group, and every walker tests each
 * field again, so a collision lengthens a walk and changes no answer. The
 * index is built under the registry lock for the pack count it records and
 * rebuilt when the count differs; tp_repl_scan and texture_pack_shutdown,
 * which empty the pack, drop it. Without an index (an allocation failed) a
 * walk visits the whole pack. */
typedef struct { uint64_t key; int start, count; } tp_ix_group;
static struct {
    int *ent;            /* pack indices, by group, ascending within one */
    tp_ix_group *tab;    /* open-addressed by key; slots a power of two */
    size_t slots;
    int built;           /* the pack count indexed; -1 when none was built */
} s_ix OP_GUARDED_BY_CAP(s_reg_lock) = { NULL, NULL, 0, -1 };

/** @brief Return the index group key of a block file's (thash, phash, bpp), a sprite file's (phash, bpp) or a symbolic file's name.
 * @param form TP_FORM_BLOCK, TP_FORM_SPRITE or TP_FORM_SYMBOLIC.
 * @param thash The upload hash; read for the block form only.
 * @param phash The palette hash.
 * @param bpp 4, 8 or 16.
 * @param name The symbolic name; read for the symbolic form only.
 * @return The key, nonzero. */
static uint64_t tp_ix_key(int form, uint64_t thash, uint64_t phash, int bpp, const char *name)
{
    uint64_t k = form == TP_FORM_SYMBOLIC ? XXH3_64bits(name, strlen(name))
               : (form == TP_FORM_BLOCK ? thash : 0u) ^ (phash * 0x9E3779B97F4A7C15ull) ^
                 ((uint64_t)(uint32_t)bpp << 1);
    k ^= (uint64_t)form * 0xC2B2AE3D27D4EB4Full;
    return k ? k : 1u;
}

/** @brief Return the index group key of a pack entry.
 * @param e The entry.
 * @return The key. */
static uint64_t tp_ix_key_of(const tp_pack_entry *e)
{
    return tp_ix_key(tp_form(e), e->thash, e->phash, e->bpp, e->name);
}

typedef struct { uint64_t key; int index; } tp_ix_pair;

/** @brief Order two (key, pack index) pairs by key, then by index, for qsort.
 * @param a A pair.
 * @param b A pair.
 * @return Negative, zero or positive. */
static int tp_ix_pair_cmp(const void *a, const void *b)
{
    const tp_ix_pair *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return (x->index > y->index) - (x->index < y->index);
}

/** @brief Free the pack index; the next walk rebuilds it. */
static void tp_ix_drop(void) OP_REQUIRES_CAP(s_reg_lock)
{
    free(s_ix.ent);
    free(s_ix.tab);
    s_ix.ent = NULL; s_ix.tab = NULL; s_ix.slots = 0; s_ix.built = -1;
}

/** @brief Build the pack index for the current pack.
 *
 * Sorts (group key, pack index) pairs, lays each group's indices out
 * contiguously, and enters each group in a table of at least twice as many
 * slots as entries, so a lookup probes a short run. An allocation failure
 * leaves no index, recorded as built for this pack count, so walks visit the
 * whole pack until the count changes. */
static void tp_ix_build(void) OP_REQUIRES_CAP(s_reg_lock)
{
    const int n = pack_count();
    tp_ix_drop();
    s_ix.built = n;
    if (n <= 0) return;
    size_t slots = 16;
    while (slots < (size_t)n * 2u) slots *= 2u;
    tp_ix_pair *pr = malloc((size_t)n * sizeof *pr);
    int *ent = malloc((size_t)n * sizeof *ent);
    tp_ix_group *tab = calloc(slots, sizeof *tab);
    if (!pr || !ent || !tab) { free(pr); free(ent); free(tab); return; }
    for (int i = 0; i < n; i++) pr[i] = (tp_ix_pair){ tp_ix_key_of(pack_at(i)), i };
    qsort(pr, (size_t)n, sizeof *pr, tp_ix_pair_cmp);
    for (int i = 0; i < n;) {
        int j = i;
        for (; j < n && pr[j].key == pr[i].key; j++) ent[j] = pr[j].index;
        size_t s = (size_t)(pr[i].key * 0xff51afd7ed558ccdull >> 32) & (slots - 1);
        while (tab[s].key) s = (s + 1) & (slots - 1);
        tab[s] = (tp_ix_group){ pr[i].key, i, j - i };
        i = j;
    }
    free(pr);
    s_ix.ent = ent; s_ix.tab = tab; s_ix.slots = slots;
}

/** @brief Return the index group of a key, or NULL when no pack entry groups under it.
 * @param key The group key.
 * @return The group. */
static const tp_ix_group *tp_ix_find(uint64_t key) OP_REQUIRES_CAP(s_reg_lock)
{
    size_t s = (size_t)(key * 0xff51afd7ed558ccdull >> 32) & (s_ix.slots - 1);
    for (size_t p = 0; p < s_ix.slots; p++, s = (s + 1) & (s_ix.slots - 1)) {
        if (s_ix.tab[s].key == key) return &s_ix.tab[s];
        if (!s_ix.tab[s].key) return NULL;
    }
    return NULL;
}

/* A walk over the entries of at most two index groups, merged in ascending
 * pack index, or over the whole pack when there is no index. */
typedef struct {
    const int *a, *b;    /* the groups' indices */
    int na, nb, ia, ib;  /* their lengths and read positions */
    int all;             /* 1: no index, the walk visits 0 .. pack_count()-1 */
    int next;            /* the whole-pack walk's next index */
} tp_ix_walk;

/** @brief Open a walk over the pack entries grouped under two keys, building the index first when it is not current.
 * @param w Receives the walk.
 * @param ka A group key, or 0 for none.
 * @param kb A group key, or 0 for none; a key equal to ka adds nothing. */
static void tp_ix_open(tp_ix_walk *w, uint64_t ka, uint64_t kb) OP_REQUIRES_CAP(s_reg_lock)
{
    if (s_ix.built != pack_count()) tp_ix_build();
    memset(w, 0, sizeof *w);
    w->all = !s_ix.tab;
    if (w->all) return;
    const tp_ix_group *ga = ka ? tp_ix_find(ka) : NULL;
    const tp_ix_group *gb = kb && kb != ka ? tp_ix_find(kb) : NULL;
    if (ga) { w->a = s_ix.ent + ga->start; w->na = ga->count; }
    if (gb) { w->b = s_ix.ent + gb->start; w->nb = gb->count; }
}

/** @brief Return a walk's next pack index, ascending, or -1 at its end.
 * @param w The walk.
 * @return The index. */
static int tp_ix_next(tp_ix_walk *w)
{
    if (w->all) return w->next < pack_count() ? w->next++ : -1;
    const int ha = w->ia < w->na ? w->a[w->ia] : -1;
    const int hb = w->ib < w->nb ? w->b[w->ib] : -1;
    if (ha >= 0 && (hb < 0 || ha < hb)) { w->ia++; return ha; }
    if (hb >= 0) w->ib++;
    return hb;
}

/** @brief Open a walk over the block files under an identity's (thash, phash, bpp) and the sprite files under its (phash, bpp).
 * @param w Receives the walk.
 * @param id The identity. */
static void tp_ix_open_boxes(tp_ix_walk *w, const texture_pack_id *id) OP_REQUIRES_CAP(s_reg_lock)
{
    tp_ix_open(w, tp_ix_key(TP_FORM_BLOCK, id->thash, id->phash, id->bpp, NULL),
               tp_ix_key(TP_FORM_SPRITE, 0u, id->phash, id->bpp, NULL));
}

/* ---- replacement lookup --------------------------------------------------- */

/* A containing file's place in the contest; tp_rank_before orders two. */
typedef struct { long joined, own; int src, form, index; } tp_rank;

/** @brief Return 1 when pack entry e is a block or sprite file whose box contains the identity's box, with its bpp and phash, from an enabled source.
 * @param e The entry.
 * @param id The identity. */
static int tp_file_contains(const tp_pack_entry *e, const texture_pack_id *id)
{
    if (e->symbolic || !tp_src_enabled(e->src)) return 0;
    if (e->bpp != id->bpp || e->phash != id->phash) return 0;
    if (!e->sprite && e->thash != id->thash) return 0;
    return id->box_x >= e->bx && id->box_y >= e->by &&
           id->box_x + id->box_w <= e->bx + e->bw &&
           id->box_y + id->box_h <= e->by + e->bh;
}

/** @brief Compute a containing file's rank.
 *
 * joined is the area of the file's box joined with the draw's undropped
 * box: the query box grown by one texel on each axis in id->drop. Outside
 * the 2D feed nothing is dropped and joined equals the file's own area.
 * @param e The entry.
 * @param i Its index.
 * @param id The identity.
 * @return The rank. */
static tp_rank tp_rank_of(const tp_pack_entry *e, int i, const texture_pack_id *id)
{
    const int qx1 = id->box_x + id->box_w + ((id->drop & TEXTURE_PACK_DROP_U) ? 1 : 0);
    const int qy1 = id->box_y + id->box_h + ((id->drop & TEXTURE_PACK_DROP_V) ? 1 : 0);
    const int x1 = qx1 > e->bx + e->bw ? qx1 : e->bx + e->bw;
    const int y1 = qy1 > e->by + e->bh ? qy1 : e->by + e->bh;
    tp_rank r;
    r.joined = (long)(x1 - e->bx) * (y1 - e->by);
    r.own = (long)e->bw * e->bh;
    r.src = e->src;
    r.form = tp_form(e);
    r.index = i;
    return r;
}

/** @brief Return 1 when rank a wins over rank b.
 *
 * Smaller joined area, then the later source, then the block form, then
 * the smaller own area, then the later pack index.
 * @param a A rank.
 * @param b A rank. */
static int tp_rank_before(const tp_rank *a, const tp_rank *b)
{
    if (a->joined != b->joined) return a->joined < b->joined;
    if (a->src != b->src) return a->src > b->src;
    if (a->form != b->form) return a->form < b->form;
    if (a->own != b->own) return a->own < b->own;
    return a->index > b->index;
}

/** @brief Return the index of the last enabled symbolic file named as the identity's asset, or -1.
 * @param id The identity. */
static int tp_pick_symbolic(const texture_pack_id *id) OP_REQUIRES_CAP(s_reg_lock)
{
    int ei = -1;
    if (!id->asset) return -1;
    tp_ix_walk w;
    tp_ix_open(&w, tp_ix_key(TP_FORM_SYMBOLIC, 0u, 0u, 0, id->asset), 0u);
    for (int i; (i = tp_ix_next(&w)) >= 0;) {
        const tp_pack_entry *pe = pack_at(i);
        if (pe->symbolic && tp_src_enabled(pe->src) && strcmp(pe->name, id->asset) == 0)
            ei = i;                             /* keep last = later source */
    }
    return ei;
}

/** @brief Run the containment contest of block and sprite files for an identity.
 *
 * Every block file with the identity's thash and every sprite file whose
 * texels the upload holds at its box (tp_sprite_holds) competes when its
 * box contains the query box, with equal bpp and phash, from an enabled
 * source; tp_rank_before orders them. A sprite file is checked only when it
 * would win over the best file so far. When a sprite file that would win
 * cannot be checked on this thread's image, the contest has no answer.
 * @param id The identity.
 * @param v The identity's upload view.
 * @return The winner's index, -1 when no file serves, -2 when unknown. */
static int tp_pick_contest(const texture_pack_id *id, tp_upload_view *v) OP_REQUIRES_CAP(s_reg_lock)
{
    int ei = -1, unknown = 0;
    tp_rank best = { 0, 0, 0, 0, 0 }, unk = best;
    tp_ix_walk w;
    tp_ix_open_boxes(&w, id);
    for (int i; (i = tp_ix_next(&w)) >= 0;) {
        const tp_pack_entry *e = pack_at(i);
        if (!tp_file_contains(e, id)) continue;
        const tp_rank r = tp_rank_of(e, i, id);
        if (ei >= 0 && !tp_rank_before(&r, &best)) continue;
        const int holds = e->sprite ? tp_sprite_holds(v, e) : 1;
        if (holds < 0 && (!unknown || tp_rank_before(&r, &unk))) { unk = r; unknown = 1; }
        if (holds <= 0) continue;
        best = r; ei = i;
    }
    return unknown && (ei < 0 || tp_rank_before(&unk, &best)) ? -2 : ei;
}

/** @brief Return the match memo slot for an identity key in its 16-slot window: its own slot, else the first empty one, else the first written under an older generation, else the window's first slot.
 *
 * Every VRAM upload bumps s_gen, so each level load leaves the keys of the
 * generation before it in the memo. Taking their slots, and evicting the
 * window's first slot when every slot holds a live key, gives every key a
 * slot however many generations and keys came before it, so a key is
 * contested once per generation unless an eviction drops it.
 * @param key The identity key.
 * @return The slot, or NULL when the memo has no slots. */
static tp_match_slot *tp_match_probe(uint64_t key)
{
    const uint64_t base = key * 0xff51afd7ed558ccdull >> 32;
    const size_t slots = mod_fvec_count(&s_match);
    tp_match_slot *spare = NULL;
    for (int p = 0; slots && p < 16; p++) {
        tp_match_slot *c = (tp_match_slot*)mod_fvec_at(&s_match, (size_t)(base + (uint64_t)p) & (slots - 1));
        if (c->key == key || c->key == 0) return c;
        if (!spare && c->gen != s_gen) spare = c;
    }
    if (!spare && slots) spare = (tp_match_slot*)mod_fvec_at(&s_match, (size_t)base & (slots - 1));
    return spare;
}

/** @brief Fill a match result from a ready pack entry and count the draw.
 * @param e The entry.
 * @param ei Its index.
 * @param id The identity it serves.
 * @param view The image the draw reads (tp_served_note).
 * @param out Receives the pixels and the file's box (the full upload for a symbolic file). */
static void tp_match_fill(const tp_pack_entry *e, int ei, const texture_pack_id *id, int view,
                          texture_pack_repl *out) OP_REQUIRES_CAP(s_reg_lock)
{
    out->pixels = e->px; out->w = e->w; out->h = e->h;
    s_served[tp_form(e)]++;
    tp_served_note(ei, id->thash, view);
    if (e->symbolic) {
        out->box_x = 0; out->box_y = 0;
        out->box_w = id->up_w; out->box_h = id->up_h;
    } else {
        out->box_x = e->bx; out->box_y = e->by;
        out->box_w = e->bw; out->box_h = e->bh;
    }
}

/** @brief Body of texture_pack_match; the caller holds the registry lock.
 *
 * The memo answers per identity key and generation. On a miss the symbolic
 * file named as the asset wins, else the contest (tp_pick_contest) decides,
 * and the answer is memoized unless the contest had none. */
static int texture_pack_match_locked(const texture_pack_id *id, texture_pack_repl *out) OP_REQUIRES_CAP(s_reg_lock) {
    if (!id) return 0;
    tp_poll_modset(); /* before the active check: a late root activates */
    if (!s_repl_active) return 0;
    const uint64_t key = tp_id_key(id);
    tp_match_slot *m = tp_match_probe(key);
    tp_upload_view v;
    tp_view_open(&v, id);
    int ei;
    if (m && m->key == key && m->gen == s_gen) {
        ei = m->entry;                          /* memoized (incl. -1 = no match) */
    } else {
        s_match_scans++;
        ei = tp_pick_symbolic(id);
        if (ei < 0) ei = tp_pick_contest(id, &v);
        if (m && ei != -2) { m->key = key; m->gen = s_gen; m->entry = ei; }
    }
    tp_view_close(&v);
    tp_pack_entry *e = ei >= 0 ? pack_at(ei) : NULL;
    if (!e) return 0;
    /* Not resident yet: ask for it and draw the base texture on this draw
     * rather than blocking the tick on a disk read. */
    if (SDL_GetAtomicInt(&e->px_state) != TP_PX_READY) {
        tp_decode_request(ei, 1);
        if (SDL_GetAtomicInt(&e->px_state) != TP_PX_READY) return 0;
    }
    SDL_MemoryBarrierAcquire();                 /* pairs with the worker */
    if (!e->px) return 0;
    tp_match_fill(e, ei, id, v.view, out);
    return 1;
}
int texture_pack_match(const texture_pack_id *id, texture_pack_repl *out) { reg_lock(); int r_ = texture_pack_match_locked(id, out); reg_unlock(); return r_; }

int texture_pack_lookup(const texture_pack_query *q, texture_pack_id *id, texture_pack_repl *repl)
{
    reg_lock();
    int r = texture_pack_resolve_locked(q->tpage_x, q->tpage_y, q->clut_x, q->clut_y, q->bpp,
                                        q->u0, q->v0, q->u1, q->v1, id) ? TEXTURE_PACK_RESOLVED
                                                                        : TEXTURE_PACK_UNRESOLVED;
    if (r) {
        id->drop = q->drop;
        if (repl && texture_pack_match_locked(id, repl)) r = TEXTURE_PACK_SERVED;
    }
    reg_unlock();
    return r;
}


/** @brief Return 1 when a block or sprite file's box intersects the identity's box, with its bpp and phash, from an enabled source.
 * @param e The entry.
 * @param id The identity. */
static int tp_file_touches(const tp_pack_entry *e, const texture_pack_id *id)
{
    if (e->symbolic || !tp_src_enabled(e->src)) return 0;
    if (e->bpp != id->bpp || e->phash != id->phash) return 0;
    if (!e->sprite && e->thash != id->thash) return 0;
    return id->box_x < e->bx + e->bw && id->box_x + id->box_w > e->bx &&
           id->box_y < e->by + e->bh && id->box_y + id->box_h > e->by;
}

/** @brief Body of texture_pack_overlaps; the caller holds the registry lock.
 *
 * Returns 0 for a NULL id or an inactive pack. Otherwise it returns 1 when
 * an enabled symbolic file has the id's asset name, or an enabled block or
 * sprite file touches the id's box (tp_file_touches) and, for a sprite
 * file, the upload holds its texels at its box or cannot be checked on
 * this thread's image, the conservative answer. */
static int texture_pack_overlaps_locked(const texture_pack_id *id) OP_REQUIRES_CAP(s_reg_lock) {
    if (!id) return 0;
    tp_poll_modset(); /* a late root / toggle can activate the pack */
    if (!s_repl_active) return 0;
    tp_upload_view v;
    tp_view_open(&v, id);
    int hit = tp_pick_symbolic(id) >= 0;
    tp_ix_walk w;
    tp_ix_open_boxes(&w, id);
    for (int i; !hit && (i = tp_ix_next(&w)) >= 0;) {
        const tp_pack_entry *e = pack_at(i);
        if (tp_file_touches(e, id)) hit = !e->sprite || tp_sprite_holds(&v, e) != 0;
    }
    tp_view_close(&v);
    return hit;
}
int texture_pack_overlaps(const texture_pack_id *id) { reg_lock(); int r_ = texture_pack_overlaps_locked(id); reg_unlock(); return r_; }


/* ---- pack fog shift (see header) ------------------------------------------ */

static int   s_fogshift_on;
static float s_fogshift_s[3], s_fogshift_o[3];

void texture_pack_fog_shift_set(const float scale_rgb[3], const float offset_rgb[3])
{
    if (!scale_rgb || !offset_rgb) { s_fogshift_on = 0; return; }
    for (int c = 0; c < 3; c++) {
        s_fogshift_s[c] = scale_rgb[c];
        s_fogshift_o[c] = offset_rgb[c];
    }
    s_fogshift_on = 1;
}

int texture_pack_fog_shift_get(float scale_rgb[3], float offset_rgb[3])
{
    if (!s_fogshift_on) return 0;
    for (int c = 0; c < 3; c++) {
        scale_rgb[c] = s_fogshift_s[c];
        offset_rgb[c] = s_fogshift_o[c];
    }
    return 1;
}

/* ---- terrain fog-ladder ramp (see header) --------------------------------- */

static int   s_fogladder_on;
static float s_fogladder_ts, s_fogladder_tb;

void texture_pack_fog_ladder_set(float t_scale, float t_bias)
{
    s_fogladder_ts = t_scale;
    s_fogladder_tb = t_bias;
    s_fogladder_on = (t_scale != 0.0f || t_bias != 0.0f);
}

int texture_pack_fog_ladder_get(float *t_scale, float *t_bias)
{
    if (!s_fogladder_on) return 0;
    *t_scale = s_fogladder_ts;
    *t_bias  = s_fogladder_tb;
    return 1;
}

unsigned texture_pack_generation(void) {
    /* Poll here too: generation-latched callers (the terrain cache's claim
     * scopes) may see no resolve/match traffic at all while everything is
     * unclaimed, so without this a mid-session mod toggle would never fold
     * into the generation they key on. */
    reg_lock();
    tp_poll_modset();
    const unsigned gen = s_gen;
    reg_unlock();
    return gen;
}

/* ---- per-texture stock->pack grade fit (see header) ----------------------- */

typedef struct {
    uint64_t key; unsigned gen;
    uint32_t ver;                        /* VRAM image version (openpete_vram_read_view) */
    float p[3], q[3];
    uint8_t state;                       /* 0 empty, 1 fit, 2 no-signal */
} tp_fit_slot;
#define TP_FIT_SLOTS 512
static tp_fit_slot s_fit[2][TP_FIT_SLOTS];   /* per VRAM image, as s_cache */

/** @brief Return the 16-bit VRAM word a texel (u, v) of a texture page samples.
 *
 * 16bpp reads the page word directly; 8bpp and 4bpp unpack the index from
 * the page word and read the CLUT entry at (clut_x + index, clut_y). Page
 * row and column wrap at 512 and 1024. The CLUT address is not wrapped.
 * @param vr VRAM model, OPENPETE_VRAM_W halfwords per row.
 * @param tpage_x Page origin X in halfwords.
 * @param tpage_y Page origin Y.
 * @param clut_x CLUT X in halfwords.
 * @param clut_y CLUT row.
 * @param bpp 4, 8 or 16.
 * @param u Texel X within the page.
 * @param v Texel Y within the page.
 * @return The texel's 15-bit colour word. */
static inline uint16_t tp_vram_texel(const uint16_t *vr, int tpage_x, int tpage_y,
                              int clut_x, int clut_y, int bpp, int u, int v)
{
    int row = (tpage_y + v) & 0x1FF;
    uint16_t w;
    if (bpp == 16)
        return vr[(size_t)row * OPENPETE_VRAM_W + ((tpage_x + u) & 0x3FF)];
    if (bpp == 8) {
        w = vr[(size_t)row * OPENPETE_VRAM_W + ((tpage_x + (u >> 1)) & 0x3FF)];
        return vr[(size_t)clut_y * OPENPETE_VRAM_W + clut_x + ((w >> (8 * (u & 1))) & 0xFF)];
    }
    w = vr[(size_t)row * OPENPETE_VRAM_W + ((tpage_x + (u >> 2)) & 0x3FF)];
    return vr[(size_t)clut_y * OPENPETE_VRAM_W + clut_x + ((w >> (4 * (u & 3))) & 0xF)];
}

/** @brief Find a fit memo slot for a key: its live entry, else the slot to overwrite.
 *
 * Probes eight consecutive slots from the key's hash. A slot is live when
 * its generation is s_gen and its version is @p ver. The first live slot
 * holding the key is returned; failing that, the first empty slot, then a
 * stale slot, preferring the key's own. Stale slots must be reusable:
 * s_gen bumps on every VRAM upload, so each epoch would otherwise strand a
 * fresh slot per live key, and once all eight filled every call re-ran
 * the per-texel fit.
 * @param memo The calling thread's VRAM image's memo.
 * @param key Memo key.
 * @param ver The image version.
 * @return The slot, or NULL when all eight hold other live keys. */
static tp_fit_slot *tp_fit_probe(tp_fit_slot *memo, uint64_t key, uint32_t ver)
{
    tp_fit_slot *empty = NULL, *stale = NULL;
    const uint64_t base = key * 0xff51afd7ed558ccdull >> 32;
    for (int pr = 0; pr < 8; pr++) {
        tp_fit_slot *c = &memo[(base + (uint64_t)pr) & (TP_FIT_SLOTS - 1)];
        const int cur = c->gen == s_gen && c->ver == ver;
        if (c->key == key && cur) return c;
        if (c->state == 0) { if (!empty) empty = c; }
        /* Prefer evicting this key's own stale slot - it is the one entry in
         * the window guaranteed not to be some other texture's live fit. */
        else if (!cur && (!stale || c->key == key)) stale = c;
    }
    return empty ? empty : stale;
}

/* Fits by the content of their inputs, shared by both VRAM images and kept
 * for the session. The per-image memo above answers repeat calls within one
 * generation and image version; every VRAM upload ends both, and a level
 * load re-asks for every fit it had. An entry here answers any call whose
 * inputs hash equal (tp_fit_content_key), so a texture fitted on one thread
 * or before an upload is not regressed again. */
typedef struct {
    uint64_t ck;                         /* tp_fit_content_key; 0 = empty */
    float p[3], q[3];
    uint8_t state;                       /* 1 fit, 2 no-signal */
} tp_fitc_slot;
#define TP_FITC_SLOTS 4096
static tp_fitc_slot s_fitc[TP_FITC_SLOTS] OP_GUARDED_BY_CAP(s_reg_lock);

/** @brief Hash every input of the grade-fit regression into a nonzero key.
 *
 * The inputs are the replacement (its pixel pointer, which addresses one
 * decode that stays unchanged until texture_pack_shutdown, and its size),
 * the file box size, the VRAM halfwords the box's texels occupy row by row
 * with the same wraps the regression applies, the box's texel phase within
 * a halfword, and for 4 and 8 bpp the CLUT entries from (clut_x, clut_y).
 * Calls with equal keys read equal inputs with 64-bit hash odds, whatever
 * their page position, thread, VRAM image or generation.
 * @param vr The VRAM image the regression reads.
 * @param repl Match result.
 * @param tpage_x Texture page X in VRAM halfwords.
 * @param tpage_y Texture page Y in VRAM rows.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y The base CLUT row.
 * @param bpp 4, 8 or 16.
 * @param pu0 File box origin U in page texels.
 * @param pv0 File box origin V in page texels.
 * @return The key. */
static uint64_t tp_fit_content_key(const uint16_t *vr, const texture_pack_repl *repl,
                                   int tpage_x, int tpage_y, int clut_x, int clut_y,
                                   int bpp, int pu0, int pv0)
{
    const int sh = bpp == 16 ? 0 : bpp == 8 ? 1 : 2;
    const int64_t head[6] = { bpp, pu0 & ((1 << sh) - 1), repl->box_w, repl->box_h, repl->w, repl->h };
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    XXH3_64bits_update(&st, head, sizeof head);
    XXH3_64bits_update(&st, &repl->pixels, sizeof repl->pixels);
    const int c0 = tpage_x + (pu0 >> sh), c1 = tpage_x + ((pu0 + repl->box_w - 1) >> sh);
    for (int ty = 0; ty < repl->box_h; ty++) {
        const uint16_t *row = vr + (size_t)((tpage_y + pv0 + ty) & 0x1FF) * OPENPETE_VRAM_W;
        if ((c0 & ~0x3FF) == (c1 & ~0x3FF))          /* the run does not wrap */
            XXH3_64bits_update(&st, row + (c0 & 0x3FF), (size_t)(c1 - c0 + 1) * 2);
        else
            for (int c = c0; c <= c1; c++) XXH3_64bits_update(&st, row + (c & 0x3FF), 2);
    }
    if (bpp != 16)
        XXH3_64bits_update(&st, vr + (size_t)clut_y * OPENPETE_VRAM_W + clut_x,
                           (size_t)(bpp == 8 ? 256 : 16) * 2);
    return XXH3_64bits_digest(&st) | 1u;
}

/** @brief Empty the content cache: its keys name pixel buffers that texture_pack_shutdown frees. */
static void tp_fitc_reset(void) OP_REQUIRES_CAP(s_reg_lock)
{
    memset(s_fitc, 0, sizeof s_fitc);
}

/** @brief Return the content-cache slot holding a key, else the slot to fill: the first empty slot of its eight-slot window, else the window's first slot.
 * @param ck A tp_fit_content_key key.
 * @return The slot. */
static tp_fitc_slot *tp_fitc_probe(uint64_t ck) OP_REQUIRES_CAP(s_reg_lock)
{
    const uint64_t base = ck >> 32;
    tp_fitc_slot *empty = NULL;
    for (int pr = 0; pr < 8; pr++) {
        tp_fitc_slot *c = &s_fitc[(base + (uint64_t)pr) & (TP_FITC_SLOTS - 1)];
        if (c->ck == ck) return c;
        if (!c->ck && !empty) empty = c;
    }
    return empty ? empty : &s_fitc[base & (TP_FITC_SLOTS - 1)];
}

/* The regression's per-value conversions, tabulated: x = k/31 for a 5-bit
 * stock channel, y = b/255 for a pack byte, and the replacement column of
 * each of the first TP_FIT_HX_MAX file-box columns. Each entry is the value
 * the expression it replaces computes, so the sums are bit-identical to
 * evaluating it per texel. */
#define TP_FIT_HX_MAX 4096
static double s_fit_xs[32] OP_GUARDED_BY_CAP(s_reg_lock);
static double s_fit_ys[256] OP_GUARDED_BY_CAP(s_reg_lock);
static int    s_fit_tabs OP_GUARDED_BY_CAP(s_reg_lock);
static int    s_fit_hx[TP_FIT_HX_MAX] OP_GUARDED_BY_CAP(s_reg_lock);

/* One channel's regression sums: stock x, pack y, x*x and x*y. */
typedef struct { double sx, sy, sxx, sxy; } tp_fit_sums;

/** @brief Add one (stock, pack) pair to a channel's sums.
 * @param s The channel's sums.
 * @param x Stock value, 0..1.
 * @param y Pack value, 0..1. */
static inline void tp_fit_add(tp_fit_sums *s, double x, double y)
{
    s->sx += x; s->sy += y; s->sxx += x * x; s->sxy += x * y;
}

/** @brief Return the replacement column nearest the centre of file-box column tx.
 * @param repl Match result.
 * @param tx File-box column.
 * @return The column. */
static inline int tp_fit_col(const texture_pack_repl *repl, int tx)
{
    return (int)(((float)tx + 0.5f) * (float)repl->w / (float)repl->box_w);
}

/** @brief Solve one channel's least-squares affine pack = p*stock + q from its sums.
 *
 * A channel whose stock values are constant (denominator at most 1e-6)
 * gets p = 1 and the mean offset.
 * @param cnt The number of pairs, at least 64.
 * @param s The channel's sums.
 * @param p Receives the slope.
 * @param q Receives the offset. */
static void tp_fit_solve(int cnt, const tp_fit_sums *s, float *p, float *q)
{
    double den = cnt * s->sxx - s->sx * s->sx;
    if (den > 1e-6) {
        double a = (cnt * s->sxy - s->sx * s->sy) / den;
        *p = (float)a;
        *q = (float)((s->sy - a * s->sx) / cnt);
    } else {                                     /* flat stock: offset model */
        *p = 1.0f;
        *q = (float)((s->sy - s->sx) / cnt);
    }
}

/** @brief Run the per-texel grade-fit regression over a file box; the caller holds the registry lock.
 *
 * Each texel of the box reads its stock word (tp_vram_texel) and the
 * replacement pixel nearest the texel centre; a 0x0000 word and a pixel
 * with alpha below 128 are skipped. The conversions come from tables
 * (s_fit_xs, s_fit_ys, s_fit_hx) filled with the expressions they replace,
 * and each channel's sums accumulate in raster order, so the result is
 * bit-identical to converting per texel. Columns past TP_FIT_HX_MAX compute
 * their replacement column per texel.
 * @param vr The VRAM image to read.
 * @param repl Match result.
 * @param tpage_x Texture page X in VRAM halfwords.
 * @param tpage_y Texture page Y in VRAM rows.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y The base CLUT row.
 * @param bpp 4, 8 or 16.
 * @param pu0 File box origin U in page texels.
 * @param pv0 File box origin V in page texels.
 * @param p Receives the per-channel slope on a fit.
 * @param q Receives the per-channel offset on a fit.
 * @return 1 on a fit from at least 64 pairs, else 0. */
static int tp_fit_regress(const uint16_t *vr, const texture_pack_repl *repl, int tpage_x,
                          int tpage_y, int clut_x, int clut_y, int bpp, int pu0, int pv0,
                          float p[3], float q[3]) OP_REQUIRES_CAP(s_reg_lock)
{
    if (!s_fit_tabs) {
        for (int k = 0; k < 32; k++) s_fit_xs[k] = (double)k / 31.0;
        for (int b = 0; b < 256; b++) s_fit_ys[b] = (double)b / 255.0;
        s_fit_tabs = 1;
    }
    const int ntab = repl->box_w < TP_FIT_HX_MAX ? repl->box_w : TP_FIT_HX_MAX;
    for (int tx = 0; tx < ntab; tx++) s_fit_hx[tx] = tp_fit_col(repl, tx);
    /* Three named accumulators rather than an array indexed per channel:
     * the compiler keeps them in registers, and the additions are the same. */
    tp_fit_sums r = {0}, g = {0}, b = {0};
    int cnt = 0;
    for (int ty = 0; ty < repl->box_h; ty++) {
        const int v = pv0 + ty;
        const int hy = (int)(((float)ty + 0.5f) * (float)repl->h / (float)repl->box_h);
        const unsigned char *hrow = repl->pixels + (size_t)hy * repl->w * 4;
        for (int tx = 0; tx < repl->box_w; tx++) {
            const uint16_t word = tp_vram_texel(vr, tpage_x, tpage_y, clut_x, clut_y,
                                                bpp, pu0 + tx, v);
            if (word == 0) continue;                 /* transparency sentinel */
            const int hx = tx < ntab ? s_fit_hx[tx] : tp_fit_col(repl, tx);
            const unsigned char *hp = hrow + (size_t)hx * 4;
            if (hp[3] < 128) continue;               /* pack cut this texel out */
            tp_fit_add(&r, s_fit_xs[word & 0x1F], s_fit_ys[hp[0]]);
            tp_fit_add(&g, s_fit_xs[(word >> 5) & 0x1F], s_fit_ys[hp[1]]);
            tp_fit_add(&b, s_fit_xs[(word >> 10) & 0x1F], s_fit_ys[hp[2]]);
            cnt++;
        }
    }
    if (cnt < 64) return 0;
    tp_fit_solve(cnt, &r, &p[0], &q[0]);
    tp_fit_solve(cnt, &g, &p[1], &q[1]);
    tp_fit_solve(cnt, &b, &p[2], &q[2]);
    return 1;
}

/** @brief Body of texture_pack_grade_fit; the caller holds the registry lock.
 *
 * Looks the key (pixel buffer, phash) up in the calling thread's VRAM
 * image's fit memo (tp_fit_probe). On a miss the content cache answers a
 * call whose inputs were fitted before (tp_fit_content_key); otherwise the
 * regression runs (tp_fit_regress) and fills the content cache. Either way
 * the result is stored in the probed memo slot.
 * @param id Resolved identity.
 * @param repl Match result.
 * @param tpage_x Texture page X in VRAM halfwords.
 * @param tpage_y Texture page Y in VRAM rows.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y The base CLUT row.
 * @param bpp 4, 8 or 16.
 * @param pu0 File box origin U in page texels.
 * @param pv0 File box origin V in page texels.
 * @param p Receives the per-channel slope.
 * @param q Receives the per-channel offset.
 * @return 1 on a fit, 0 otherwise (texture_pack_grade_fit). */
static int texture_pack_grade_fit_locked(const texture_pack_id *id, const texture_pack_repl *repl,
                                         int tpage_x, int tpage_y, int clut_x, int clut_y,
                                         int bpp, int pu0, int pv0, float p[3], float q[3])
    OP_REQUIRES_CAP(s_reg_lock)
{
    if (!repl->pixels || repl->box_w <= 0 || repl->box_h <= 0) return 0;
    uint64_t key = (uint64_t)(uintptr_t)repl->pixels
                 ^ (id->phash * 0x9E3779B97F4A7C15ull);
    uint32_t ver;
    /* The view call writes ver, so it is sequenced before ver is read. */
    const int view = openpete_vram_read_view(&ver);
    tp_fit_slot *sl = tp_fit_probe(s_fit[view], key, ver);
    if (sl && sl->key == key && sl->gen == s_gen && sl->ver == ver && sl->state) {
        if (sl->state != 1) return 0;
        for (int c = 0; c < 3; c++) { p[c] = sl->p[c]; q[c] = sl->q[c]; }
        return 1;
    }
    const uint16_t *vr = openpete_vram_read();
    if (!vr) return 0;
    /* Memo miss: the content cache, then the regression, which a level's
     * worth of first-use fits runs in one tick. */
    OP_PROF_ACCUM_SCOPE("tex.gradefit");
    const uint64_t ck = tp_fit_content_key(vr, repl, tpage_x, tpage_y, clut_x, clut_y, bpp, pu0, pv0);
    tp_fitc_slot *cs = tp_fitc_probe(ck);
    if (cs->ck != ck) {
        float fp[3], fq[3];
        cs->ck = ck;
        cs->state = tp_fit_regress(vr, repl, tpage_x, tpage_y, clut_x, clut_y, bpp, pu0, pv0, fp, fq) ? 1 : 2;
        if (cs->state == 1) for (int c = 0; c < 3; c++) { cs->p[c] = fp[c]; cs->q[c] = fq[c]; }
    }
    const int ok = cs->state == 1;
    if (ok) for (int c = 0; c < 3; c++) { p[c] = cs->p[c]; q[c] = cs->q[c]; }
    if (sl) {
        sl->key = key; sl->gen = s_gen; sl->ver = ver; sl->state = ok ? 1 : 2;
        if (ok) for (int c = 0; c < 3; c++) { sl->p[c] = p[c]; sl->q[c] = q[c]; }
    }
    return ok;
}
int texture_pack_grade_fit(const texture_pack_id *id, const texture_pack_repl *repl,
                           int tpage_x, int tpage_y, int clut_x, int clut_y,
                           int bpp, int pu0, int pv0, float p[3], float q[3])
{
    reg_lock();
    const int r = texture_pack_grade_fit_locked(id, repl, tpage_x, tpage_y, clut_x, clut_y,
                                                bpp, pu0, pv0, p, q);
    reg_unlock();
    return r;
}

/* ---- identity/provenance census (temporary instrument) -------------------- */

#define TP_CENSUS_SLOTS 16384

typedef struct {
    uint64_t key;          /* full identity (tp_id_key) */
    uint64_t thash, phash;
    int      bx, by, bw, bh, bpp;
    uint32_t cat_mask;     /* bit per OPENPETE_SCENE_* category */
    uint32_t tag;          /* first provenance tag seen */
    int      tag_mixed;    /* a second distinct tag was seen */
    uint64_t draws;
} tp_census_ent;

static tp_census_ent *s_census;
static int s_census_on = -1;
static int s_census_full;

/** @brief Return the name of scene category c, or a placeholder outside the table.
 *
 * The placeholder is the string "?". */
static const char *tp_cat_name(int c)
{
    static const char *n[] = { "WORLD", "ACTOR", "HUD", "PLAYER", "OVERLAY",
                               "HUD_PANEL", "HUD3D", "PORTAL_CYCLORAMA",
                               "PORTAL_MASK", "PORTAL_GUARD", "SKY",
                               "WORLD_FILL", "SHADOW", "ACTOR_FRONT" };
    return (c >= 0 && c < (int)(sizeof n / sizeof *n)) ? n[c] : "?";
}

/** @brief Key a census entry by its texel box, ignoring the CLUT.
 *
 * XORs the texel hash with a shifted mix of the box origin, size and bpp.
 * tp_census_report groups entries with equal keys to count how many
 * distinct palettes (fog ladder rows) share one texture. Distinct boxes
 * can collide under the XOR mix; the census is an instrument and tolerates
 * a merged group.
 * @param e Census entry.
 * @return The box key. */
static uint64_t tp_box_key(const tp_census_ent *e)
{
    return e->thash ^ ((uint64_t)(uint32_t)((e->bx << 20) ^ (e->by << 8) ^
                                            (e->bw << 26) ^ e->bh ^ e->bpp) << 1);
}

/** @brief Print the category-census summary to stderr; registered with atexit.
 *
 * Reports the identity count, per-category identity and draw counts, the
 * identities drawn under more than one category or tag (first 20 listed),
 * and the CLUT fan-out: distinct palettes per texel box, with the first 20
 * boxes that have more than one. Does nothing when the census table was
 * never allocated. */
static void tp_census_report(void)
{
    OP_ROLE_ASSERT(sim);
    if (!s_census) return;
    int n = 0, multi_cat = 0, multi_tag = 0;
    for (int i = 0; i < TP_CENSUS_SLOTS; i++) if (s_census[i].key) n++;
    fprintf(stderr, "\n[texpack/census] %d distinct identities%s\n",
            n, s_census_full ? " (TABLE FULL - counts truncated)" : "");

    /* Per-category coverage. Without this a "0 multi-category" result is
     * ambiguous: it can mean no overlap, or that only one category ever ran. */
    {
        int cat_ids[32] = {0};
        uint64_t cat_draws[32] = {0};
        for (int i = 0; i < TP_CENSUS_SLOTS; i++) {
            tp_census_ent *e = &s_census[i];
            if (!e->key) continue;
            for (int c = 0; c < 32; c++)
                if (e->cat_mask & (1u << c)) { cat_ids[c]++; cat_draws[c] += e->draws; }
        }
        fprintf(stderr, "[texpack/census] category coverage:\n");
        for (int c = 0; c < 32; c++)
            if (cat_ids[c])
                fprintf(stderr, "    %-18s %4d identities, %llu draws\n",
                        tp_cat_name(c), cat_ids[c], (unsigned long long)cat_draws[c]);
    }

    /* Is any single identity drawn under more than one category? */
    for (int i = 0; i < TP_CENSUS_SLOTS; i++) {
        tp_census_ent *e = &s_census[i];
        if (!e->key) continue;
        int bits = 0;
        for (int c = 0; c < 32; c++) if (e->cat_mask & (1u << c)) bits++;
        if (bits > 1) {
            multi_cat++;
            if (multi_cat <= 20) {
                char line[128 + 32 * 20];   /* header, then at most 32 category names */
                size_t ln = 0;
                op_appendf(line, sizeof line, &ln, "  MULTI-CAT %016llx %dx%d+%dx%d %dbpp draws=%llu cats:",
                        (unsigned long long)e->thash, e->bx, e->by, e->bw, e->bh,
                        e->bpp, (unsigned long long)e->draws);
                for (int c = 0; c < 32; c++)
                    if (e->cat_mask & (1u << c)) op_appendf(line, sizeof line, &ln, " %s", tp_cat_name(c));
                op_appendf(line, sizeof line, &ln, "\n");
                fprintf(stderr, "%s", line);
            }
        }
        if (e->tag_mixed) multi_tag++;
    }
    fprintf(stderr, "[texpack/census] identities drawn under >1 category: %d\n", multi_cat);
    fprintf(stderr, "[texpack/census] identities drawn under >1 tag:      %d\n", multi_tag);

    /* CLUT fan-out - distinct palettes per texel box, and whether the
     * variants of one box ever span categories. */
    int boxes = 0, worst = 0, fan_total = 0;
    for (int i = 0; i < TP_CENSUS_SLOTS; i++) {
        if (!s_census[i].key) continue;
        uint64_t bk = tp_box_key(&s_census[i]);
        int seen_earlier = 0, fan = 0;
        uint32_t union_cat = 0;
        for (int j = 0; j < TP_CENSUS_SLOTS; j++) {
            if (!s_census[j].key || tp_box_key(&s_census[j]) != bk) continue;
            if (j < i) { seen_earlier = 1; break; }
            fan++; union_cat |= s_census[j].cat_mask;
        }
        if (seen_earlier) continue;
        boxes++; fan_total += fan;
        if (fan > worst) worst = fan;
        if (fan > 1 && boxes <= 20) {
            char line[128 + 32 * 20];   /* header, then at most 32 category names */
            size_t ln = 0;
            op_appendf(line, sizeof line, &ln, "  CLUT-FANOUT %016llx %dx%d+%dx%d %dbpp -> %d palettes cats:",
                    (unsigned long long)s_census[i].thash, s_census[i].bx, s_census[i].by,
                    s_census[i].bw, s_census[i].bh, s_census[i].bpp, fan);
            for (int c = 0; c < 32; c++)
                if (union_cat & (1u << c)) op_appendf(line, sizeof line, &ln, " %s", tp_cat_name(c));
            op_appendf(line, sizeof line, &ln, "\n");
            fprintf(stderr, "%s", line);
        }
    }
    fprintf(stderr, "[texpack/census] %d distinct texel boxes, %d identities "
                    "(avg %.2f palettes/box, worst %d)\n",
            boxes, n, boxes ? (double)fan_total / boxes : 0.0, worst);
}

void texture_pack_cat_census(const texture_pack_id *id, int category, unsigned tag)
{
    if (s_census_on < 0) {
        const char *e = op_envrow_get("OPENPETE_TEXPACK_CATCENSUS");
        s_census_on = (e && *e && *e != '0');
        if (s_census_on) {
            s_census = calloc(TP_CENSUS_SLOTS, sizeof *s_census);
            if (!s_census) s_census_on = 0;
            else atexit(tp_census_report);
        }
    }
    if (!s_census_on || !id) return;

    uint64_t key = tp_id_key(id);
    uint64_t base = key * 0xff51afd7ed558ccdull >> 32;
    for (int p = 0; p < 32; p++) {
        tp_census_ent *e = &s_census[(base + (uint64_t)p) & (TP_CENSUS_SLOTS - 1)];
        if (e->key == 0) {
            e->key = key; e->thash = id->thash; e->phash = id->phash;
            e->bx = id->box_x; e->by = id->box_y;
            e->bw = id->box_w; e->bh = id->box_h; e->bpp = id->bpp;
            e->tag = tag;
        } else if (e->key != key) {
            continue;
        }
        if (category >= 0 && category < 32) e->cat_mask |= 1u << category;
        if (tag != e->tag) e->tag_mixed = 1;
        e->draws++;
        return;
    }
    s_census_full = 1;
}

/* ---- dump tool ------------------------------------------------------------ */


/* Dump granularity: per-tri query boxes explode into clipped variants
 * (11k files/run measured), so boxes accumulate rather than dumping per draw.
 * Accumulation is per CLUSTER, not per (thash, phash, bpp): a single bounding
 * box over everything sharing a palette spans DISJOINT tiles and swallows
 * whatever page content lies between them (a 160x64 dump holding grass +
 * foliage + rock). Boxes therefore merge only on strict OVERLAP, transitively
 * as new ones arrive, and each connected component writes its own file.
 * Clipped fragments of one tile still coalesce - they all overlap the eventual
 * full-tile draw - and the LP full-tile box still absorbs its HP 2x2 sub-quad
 * boxes, which containment matching depends on. Adjacent-but-disjoint tiles
 * stay separate. */
#define TP_UNION_SLOTS 16384   /* power of 2 */
#define TP_UNION_PROBE 32      /* clusters sharing a key live within this window */
typedef struct {
    uint64_t key;
    int bx, by, bw, bh;        /* cluster box, upload-relative texels */
    char sprite[96];           /* the file written for the box, sprite form */
    char block[96];            /* its block-form name: the index.tsv key */
    uint64_t fhash;            /* hash of the dump's own bytes in that file; 0 = the file is not the dump's */
} tp_union;
static tp_union s_union[TP_UNION_SLOTS];

/* index.tsv: one row per cluster, `<sprite name>\t<block name>`, kept
 * across sessions. The rows a session finds at its first write stay while
 * their sprite file exists. */
typedef struct { char sprite[96], block[96]; } tp_index_row;
static tp_index_row *s_index OP_GUARDED_BY_CAP(s_dump_lock);
static int s_index_n OP_GUARDED_BY_CAP(s_dump_lock), s_index_cap OP_GUARDED_BY_CAP(s_dump_lock), s_index_loaded OP_GUARDED_BY_CAP(s_dump_lock);

/** @brief Return the part of a dump file name after its `<label>-`.
 * @param name The name.
 * @return The text after the first '-', or name when it has none. */
static const char *tp_after_label(const char *name)
{
    const char *d = strchr(name, '-');
    return d ? d + 1 : name;
}

/** @brief Return the row of index.tsv keyed by a block name, or NULL.
 * @param block The block name. */
static tp_index_row *tp_index_find(const char *block) OP_REQUIRES_CAP(s_dump_lock)
{
    for (int i = 0; i < s_index_n; i++)
        if (strcmp(s_index[i].block, block) == 0) return &s_index[i];
    return NULL;
}

/** @brief Set the row of a block name to a sprite name, appending the row when none holds the block name.
 * @param sprite The sprite name.
 * @param block The block name. */
static void tp_index_put(const char *sprite, const char *block) OP_REQUIRES_CAP(s_dump_lock)
{
    tp_index_row *r = tp_index_find(block);
    if (!r) {
        if (s_index_n == s_index_cap) {
            const int cap = s_index_cap ? s_index_cap * 2 : 256;
            tp_index_row *g = (tp_index_row *)realloc(s_index, (size_t)cap * sizeof *g);
            if (!g) return;
            s_index = g; s_index_cap = cap;
        }
        r = &s_index[s_index_n++];
    }
    snprintf(r->sprite, sizeof r->sprite, "%s", sprite);
    snprintf(r->block, sizeof r->block, "%s", block);
}

/** @brief Delete the row of a block name, when one exists.
 * @param block The block name. */
static void tp_index_del(const char *block) OP_REQUIRES_CAP(s_dump_lock)
{
    tp_index_row *r = block[0] ? tp_index_find(block) : NULL;
    if (r) *r = s_index[--s_index_n];
}

/** @brief Return 1 when a row of index.tsv names a sprite file equal to sprite after the label.
 * @param sprite The sprite name. */
static int tp_index_names(const char *sprite) OP_REQUIRES_CAP(s_dump_lock)
{
    const char *id = tp_after_label(sprite);
    for (int i = 0; i < s_index_n; i++)
        if (strcmp(tp_after_label(s_index[i].sprite), id) == 0) return 1;
    return 0;
}

/** @brief Read dir/index.tsv into the rows once per session, keeping the rows whose sprite file exists in dir.
 * @param dir The dump directory. */
static void tp_index_load(const char *dir) OP_REQUIRES_CAP(s_dump_lock)
{
    if (s_index_loaded) return;
    s_index_loaded = 1;
    char path[640], line[256];
    snprintf(path, sizeof path, "%s/index.tsv", dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char sprite[96], block[96], file[740];
        if (sscanf(line, "%95[^\t\n]\t%95[^\t\n]", sprite, block) != 2) continue;
        snprintf(file, sizeof file, "%s/%s", dir, sprite);
        FILE *g = fopen(file, "rb");
        if (!g) continue;
        fclose(g);
        tp_index_put(sprite, block);
    }
    fclose(f);
}

/** @brief Rewrite dir/index.tsv whole from the rows, through a temporary file renamed over it.
 * @param dir The dump directory. */
static void tp_index_write(const char *dir) OP_REQUIRES_CAP(s_dump_lock)
{
    char path[640];
    op_atomic_file_t af;
    snprintf(path, sizeof path, "%s/index.tsv", dir);
    if (op_atomic_file_open_ex(&af, path, OP_ATOMIC_NOSYNC) != 0) return;
    for (int i = 0; i < s_index_n; i++)
        fprintf(af.f, "%s\t%s\n", s_index[i].sprite, s_index[i].block);
    (void)op_atomic_file_commit(&af);
}

/** @brief Log, once per process, that a file of the dump directory holds content the dump did not write and stays.
 * @param path The file. */
static void tp_dump_kept(const char *path) OP_REQUIRES_CAP(s_dump_lock)
{
    static int logged OP_GUARDED_BY_CAP(s_dump_lock);
    if (logged) return;
    logged = 1;
    OPL_WARN_F("texpack", "dump: %s is not as the dump writes it (edited?) and stays as it is, like every such "
               "file in the folder; delete a file to have it dumped again", path);
}

/** @brief Write a PNG into the dump directory when no file has its name; an existing file is never written to.
 * @param path The file.
 * @param px RGBA8 pixels.
 * @param W Their width.
 * @param H Their height.
 * @return The hash of the PNG when the file now holds it, from this call or
 *         an earlier session's; 0 when the file holds other content or the
 *         write failed. */
static uint64_t tp_dump_file(const char *path, const unsigned char *px, int W, int H) OP_REQUIRES_CAP(s_dump_lock)
{
    int n = 0;
    unsigned char *png = openpete_encode_png_rgba(px, W, H, &n);
    if (!png) return 0;
    char *old = NULL;
    size_t old_n = 0;
    const op_file_read_t st = op_file_read_whole(path, &old, &old_n);
    int ours;
    if (st == OP_FILE_ABSENT) {
        ours = op_atomic_write_file_ex(path, png, (size_t)n, OP_ATOMIC_NOSYNC) == 0;
    } else {
        ours = st == OP_FILE_READ && old_n == (size_t)n && memcmp(old, png, old_n) == 0;
        if (!ours) tp_dump_kept(path);
    }
    const uint64_t h = ours ? XXH3_64bits(png, (size_t)n) : 0;
    free(old);
    free(png);
    return h;
}

/** @brief Retire the file and the index.tsv row a cluster has: the row goes, and the file with it when it is the dump's own and no other row names it.
 *
 * The rows cover earlier sessions' clusters, which the cluster slots do not,
 * so a file another level's upload also holds survives. A file whose bytes
 * are not those the dump wrote was edited: it stays, and so does its row.
 * @param c The cluster; one without a file yet is left alone.
 * @param dir The dump directory. */
static void tp_dump_retire(const tp_union *c, const char *dir) OP_REQUIRES_CAP(s_dump_lock)
{
    tp_index_del(c->block);
    if (!c->sprite[0] || tp_index_names(c->sprite)) return;
    char path[740], *old = NULL;
    size_t n = 0;
    snprintf(path, sizeof path, "%s/%s", dir, c->sprite);
    const op_file_read_t st = op_file_read_whole(path, &old, &n);
    if (st == OP_FILE_READ && c->fhash && XXH3_64bits(old, n) == c->fhash) {
        remove(path);
    } else if (st != OP_FILE_ABSENT) {
        tp_index_put(c->sprite, c->block);
        tp_dump_kept(path);
    }
    free(old);
}

/** @brief Retire a cluster's file and row (tp_dump_retire) and free its slot.
 *
 * Freeing a slot mid-window is safe because every lookup scans the whole
 * TP_UNION_PROBE window instead of stopping at the first empty slot.
 * @param c The cluster.
 * @param dir The dump directory. */
static void tp_union_drop(tp_union *c, const char *dir) OP_REQUIRES_CAP(s_dump_lock)
{
    tp_dump_retire(c, dir);
    c->key = 0; c->sprite[0] = 0; c->block[0] = 0;
}

/** @brief Return the file-name label for a scene category, or "other" outside the table.
 *
 * The label is organisational; the pack parser skips it by starting after
 * the first '-', so the labels are hyphen-free. They are lowercase. */
static const char *tp_cat_slug(int c)
{
    static const char *n[] = { "world", "actor", "hud", "player", "overlay",
                               "hudpanel", "hud3d", "cyclorama", "portalmask",
                               "portalguard", "sky", "worldfill", "shadow",
                               "actorfront" };
    return (c >= 0 && c < (int)(sizeof n / sizeof *n)) ? n[c] : "other";
}

/** @brief Grow the cluster of a draw's query box: merge every same-key cluster it strictly overlaps, or start one.
 *
 * Absorbed clusters are dropped (tp_union_drop).
 * @param id The draw's identity.
 * @param key The cluster key (thash, phash, bpp).
 * @param dir The dump directory.
 * @param grew Receives 1 when the cluster's box changed or a cluster was started or absorbed.
 * @return The cluster, or NULL when the probe window is full. */
static tp_union *tp_union_grow(const texture_pack_id *id, uint64_t key, const char *dir, int *grew) OP_REQUIRES_CAP(s_dump_lock)
{
    const uint64_t base = key * 0xff51afd7ed558ccdull >> 32;
    tp_rect r = { id->box_x, id->box_y, id->box_x + id->box_w, id->box_y + id->box_h };
    tp_union *hit[TP_UNION_PROBE], *freeslot = NULL;
    int nhit = 0;
    for (int p = 0; p < TP_UNION_PROBE; p++) {
        tp_union *c = &s_union[(base + (uint64_t)p) & (TP_UNION_SLOTS - 1)];
        if (c->key == 0 && !freeslot) freeslot = c;
        if (c->key == key && r.x0 < c->bx + c->bw && c->bx < r.x1 && r.y0 < c->by + c->bh && c->by < r.y1)
            hit[nhit++] = c;
    }
    *grew = 1;
    if (nhit == 0) {
        if (freeslot) *freeslot = (tp_union){ key, r.x0, r.y0, id->box_w, id->box_h, "", "", 0 };
        return freeslot;                        /* NULL: neighbourhood full */
    }
    tp_union *u = hit[0];
    for (int k = 0; k < nhit; k++) tp_rect_join(&r, hit[k]->bx, hit[k]->by, hit[k]->bw, hit[k]->bh);
    for (int k = 1; k < nhit; k++) tp_union_drop(hit[k], dir);   /* absorb the bridged clusters */
    *grew = nhit > 1 || r.x0 != u->bx || r.y0 != u->by || r.x1 - r.x0 != u->bw || r.y1 - r.y0 != u->bh;
    u->bx = r.x0; u->by = r.y0; u->bw = r.x1 - r.x0; u->bh = r.y1 - r.y0;
    return u;
}

/** @brief Decode a box of a texture page to RGBA8 from the calling thread's VRAM image.
 *
 * Alpha: a 0x0000 texel writes 0, an STP-set texel 128 (on the HD alpha
 * pipe, src-over at 0.5 reproduces the PSX (B+F)/2; the cutout pipe keeps
 * it: 128 passes its 0.5 discard), any other 255. u may walk beyond the
 * page's 256-texel window: pages are x-offsets into the same VRAM rows.
 * @param bpp 4, 8 or 16.
 * @param tpage_x Texture page X in VRAM halfwords.
 * @param tpage_y Texture page Y in VRAM rows.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y CLUT row.
 * @param pu0 Page U of the box origin.
 * @param pv0 Page V of the box origin.
 * @param W Box width in texels.
 * @param H Box height in rows.
 * @return The pixels (malloc), or NULL when the allocation fails. */
static unsigned char *tp_dump_decode(int bpp, int tpage_x, int tpage_y, int clut_x, int clut_y,
                                     int pu0, int pv0, int W, int H)
{
    const uint16_t *vr = openpete_vram_read();
    unsigned char *px = malloc((size_t)W * H * 4);
    if (!px) return NULL;
    const uint16_t *clut = vr + (size_t)clut_y * OPENPETE_VRAM_W + clut_x;
    for (int y = 0; y < H; y++) {
        const uint16_t *row = vr + (size_t)(tpage_y + pv0 + y) * OPENPETE_VRAM_W + tpage_x;
        for (int x = 0; x < W; x++) {
            const int uu = pu0 + x;
            const uint16_t p = bpp == 16 ? row[uu]
                             : bpp == 8  ? clut[(row[uu >> 1] >> (8 * (uu & 1))) & 0xFFu]
                                         : clut[(row[uu >> 2] >> (4 * (uu & 3))) & 0xFu];
            unsigned char *o = px + ((size_t)y * W + x) * 4;
            const unsigned r5 = p & 31u, g5 = (p >> 5) & 31u, b5 = (p >> 10) & 31u;
            o[0] = (unsigned char)((r5 << 3) | (r5 >> 2));
            o[1] = (unsigned char)((g5 << 3) | (g5 >> 2));
            o[2] = (unsigned char)((b5 << 3) | (b5 >> 2));
            o[3] = (p == 0) ? 0 : ((p & 0x8000u) ? 128 : 255);
        }
    }
    return px;
}

/** @brief Replicate each texel of an RGBA8 image into an sx-by-sy block (screen-space 2D pixel-aspect correction; see the header).
 *
 * Whole texels are replicated, so no source texel is lost and block edges
 * stay on texel edges, which keeps the dump-and-replace round trip exact.
 * On an allocation failure the image is returned unscaled.
 * @param px The image; freed when a scaled copy replaces it.
 * @param W Its width; receives the output width.
 * @param H Its height; receives the output height.
 * @param sx Horizontal factor.
 * @param sy Vertical factor.
 * @return The output image. */
static unsigned char *tp_dump_scale(unsigned char *px, int *W, int *H, int sx, int sy)
{
    if (sx <= 1 && sy <= 1) return px;
    const int Wout = *W * sx, Hout = *H * sy;
    unsigned char *sp = malloc((size_t)Wout * Hout * 4);
    if (!sp) return px;                         /* out of memory: write raw */
    for (int y = 0; y < Hout; y++) {
        const unsigned char *srow = px + (size_t)(y / sy) * *W * 4;
        unsigned char *drow = sp + (size_t)y * Wout * 4;
        for (int x = 0; x < Wout; x++)
            memcpy(drow + (size_t)x * 4, srow + (size_t)(x / sx) * 4, 4);
    }
    free(px);
    *W = Wout; *H = Hout;
    return sp;
}

/** @brief Name a grown cluster in both forms, write its file and its index.tsv row, and retire the names it had.
 * @param u The cluster.
 * @param id The draw's identity.
 * @param dir The dump directory.
 * @param category The draw's scene category (the label).
 * @param px The cluster's RGBA8 pixels.
 * @param W Their width.
 * @param H Their height. */
static void tp_dump_write(tp_union *u, const texture_pack_id *id, const char *dir, int category,
                          const unsigned char *px, int W, int H) OP_REQUIRES_CAP(s_dump_lock)
{
    tp_dump_retire(u, dir);                     /* superseded smaller union */
    const uint16_t *up = openpete_vram_read() + (size_t)id->up_y * OPENPETE_VRAM_W + id->up_x;
    const uint64_t chash = tp_box_chash(up, OPENPETE_VRAM_W, id->bpp, u->bx, u->by, u->bw, u->bh);
    const char *label = tp_cat_slug(category);
    snprintf(u->sprite, sizeof u->sprite, "%s-s%016llx-%dx%d+%dx%d-%016llx-%dbpp.png", label,
             (unsigned long long)chash, u->bx, u->by, u->bw, u->bh,
             (unsigned long long)id->phash, id->bpp);
    snprintf(u->block, sizeof u->block, "%s-%016llx-%dx%d+%dx%d-%016llx-%dbpp.png", label,
             (unsigned long long)id->thash, u->bx, u->by, u->bw, u->bh,
             (unsigned long long)id->phash, id->bpp);
    char path[740];
    snprintf(path, sizeof path, "%s/%s", dir, u->sprite);
    u->fhash = tp_dump_file(path, px, W, H);
    tp_index_put(u->sprite, u->block);
    tp_index_write(dir);
}

/** @brief Body of texture_pack_dump_draw; the caller holds the dump lock.
 * @param id Resolved identity.
 * @param dir The dump directory.
 * @param tpage_x Texture page X in VRAM halfwords.
 * @param tpage_y Texture page Y in VRAM rows.
 * @param clut_x CLUT X in VRAM halfwords.
 * @param clut_y CLUT row the draw samples.
 * @param u0 Page U of the query box origin.
 * @param v0 Page V of the query box origin.
 * @param category Scene category of the draw.
 * @param sx Horizontal replication factor.
 * @param sy Vertical replication factor. */
static void tp_dump_draw_locked(const texture_pack_id *id, const char *dir,
                                int tpage_x, int tpage_y, int clut_x, int clut_y,
                                int u0, int v0, int category, int sx, int sy) OP_REQUIRES_CAP(s_dump_lock)
{
    uint64_t key = id->thash ^ (id->phash * 0x9E3779B97F4A7C15ull) ^ (uint64_t)id->bpp;
    if (!key) key = 1;
    tp_index_load(dir);
    int grew;
    tp_union *u = tp_union_grow(id, key, dir, &grew);
    if (!u || !grew) return;
    /* This draw anchors page and upload coordinates: the page coordinate of
     * the cluster origin is the query's page origin less the box offset. */
    int W = u->bw, H = u->bh;
    unsigned char *px = tp_dump_decode(id->bpp, tpage_x, tpage_y, clut_x, clut_y,
                                       u0 - (id->box_x - u->bx), v0 - (id->box_y - u->by), W, H);
    if (!px) return;
    px = tp_dump_scale(px, &W, &H, sx, sy);
    tp_dump_write(u, id, dir, category, px, W, H);
    free(px);
}

void texture_pack_dump_draw(const texture_pack_id *id,
                            int tpage_x, int tpage_y, int clut_x, int clut_y,
                            int u0, int v0, int category, int sx, int sy)
{
    static const char *dir = NULL;
    static int checked = 0;
    if (!checked) { checked = 1; dir = op_envrow_get("OPENPETE_TEXPACK_DUMP_DIR"); }
    if (!dir || !*dir || !id) return;
    dump_lock();
    tp_dump_draw_locked(id, dir, tpage_x, tpage_y, clut_x, clut_y, u0, v0, category, sx, sy);
    dump_unlock();
}

void texture_pack_debug_dump(void)
{
    int live = 0;
    for (int i = 0; i < s_ent_n; i++) {
        const tp_entry *e = &s_ent[i];
        if (!e->alive) continue;
        live++;
        fprintf(stderr, "[texpack] entry %d,%d %dx%d thash=%016llx%s%s",
                e->x, e->y, e->w, e->h, (unsigned long long)e->thash,
                e->asset ? " asset=" : "", e->asset ? e->asset : "");
        if (tp_damaged(e))
            fprintf(stderr, " overwritten=%d,%d %dx%d", e->dmg.x0, e->dmg.y0,
                    e->dmg.x1 - e->dmg.x0, e->dmg.y1 - e->dmg.y0);
        fputc('\n', stderr);
    }
    fprintf(stderr, "[texpack] registry: %d live / %d slots, gen %u\n",
            live, s_ent_n, s_gen);
}
