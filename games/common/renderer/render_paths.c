/* render_paths.c - per-path render isolation registry. See render_paths.h. */

#include "renderer/render_paths.h"
#include "renderer/ui_game.h"      /* retained freeze backdrop commit */
#include "feature_registry.h"
#include "psx_runtime_internal.h"   /* CPUState, read_word - for the path brackets */
#include "openpete.h"
#include "openpete_knobs.h"          /* dev-overlay row bind */
#include "openpete_native_render.h"  /* isolation toggle */
#include "openpete_str.h"      /* op_appendf: census lines built whole */
#include "openpete_tile_census.h"    /* the tile census names paths through tag_kind_path */
#include "renderer/orchestrator.h"  /* canonical-render epoch commit */
#include "renderer/cut_guard.h"     /* cut_canon_commit */
#include "renderer/terrain.h"       /* deferred terrain feed fallback */
#include "renderer/moby.h"          /* held overlay-pass feed */
#include "psyq/psyq_game_hooks.h"   /* the OT walk's view of this filter */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "openpete_fiber.h"   /* openpete_frame: interval and mark VBLs, the ivdump probe */
#include "openpete_psx.h"     /* openpete_loop_anchor_ticks: interval and mark ticks */
#include "renderer/env_knob.h"
#include "game_layout.h"             /* level_id: the level push */
#include "openpete_mods.h"           /* openpete_mods_set_level */
#include "openpete_thread_roles.h"
#include "openpete_log.h"            /* table-full warning */
#include "openpete_env_rows.h"       /* op_envrow_get: the sprite census directory */
#include <SDL3/SDL_mutex.h>           /* spc_table_t.lock: the sprite census table's lock */
#include <SDL3/SDL_timer.h>           /* SDL_Delay: the exit write's bounded wait */

static const char* const k_names[RP_COUNT] = {
    "cyclorama", "spyro", "moby", "terrain", "shadow", "flame", "particles", "tracer",
    "transition", "portal", "glow", "sparkle", "moby_shadow", "ui",
};

static uint32_t s_mask   = 0;      /* bit per selected path */
static bool     s_active = false;  /* a selection is in effect */

void render_paths_init(const char* spec) {
    s_mask = 0;
    s_active = false;
    if (!spec || !*spec) return;   /* unset = all paths, no filtering */
    s_active = true;

    const char* p = spec;
    char tok[32];
    while (*p) {
        while (*p == ',' || *p == ' ') p++;
        if (!*p) break;
        int n = 0;
        while (*p && *p != ',' && *p != ' ' && n < (int)sizeof(tok) - 1) tok[n++] = *p++;
        tok[n] = '\0';
        int matched = -1;
        for (int i = 0; i < RP_COUNT; i++)
            if (strcmp(tok, k_names[i]) == 0) { matched = i; break; }
        if (matched >= 0) s_mask |= (1u << matched);
        else if (strcmp(tok, "none") == 0) { /* selects no path */ }
        else OPL_WARN_F("render-paths", "unknown path '%s' (known: "
                             "cyclorama,spyro,moby,terrain,shadow,flame,particles,"
                             "tracer,transition,portal,glow,sparkle,moby_shadow,ui)", tok);
    }

    fprintf(stderr, "[render-paths] isolating:");
    for (int i = 0; i < RP_COUNT; i++)
        if (s_mask & (1u << i)) fprintf(stderr, " %s", k_names[i]);
    fprintf(stderr, "%s\n", s_mask ? "" : " (none matched - nothing will render)");
}

bool render_paths_active(void) { return s_active; }

void render_paths_set(const char* spec) {
    render_paths_init(spec);
    /* In isolation an empty native scene must show the background, not the
     * unfiltered PSX VRAM framebuffer - same sync as boot. */
    openpete_native_set_isolation(render_paths_active());
}

void render_paths_current(char* buf, size_t cap) {
    if (!s_active) { snprintf(buf, cap, "(all)"); return; }
    if (!s_mask)   { snprintf(buf, cap, "none"); return; }
    size_t off = 0;
    if (cap) buf[0] = '\0';
    for (int i = 0; i < RP_COUNT; i++) {
        if (!(s_mask & (1u << i))) continue;
        off += (size_t)snprintf(buf + off, cap > off ? cap - off : 0,
                                "%s%s", off ? "," : "", k_names[i]);
    }
}

bool render_path_enabled(render_path_t p) {
    if (!s_active) return true;                 /* no selection = all on */
    if (p < 0 || p >= RP_COUNT) return false;
    return (s_mask & (1u << (unsigned)p)) != 0;
}

/* Per-frame intervals. Sized generously: mobys can emit many separate dispatch
 * intervals per frame.
 *
 * Two banks: the game submits DrawOTag at the START of a VBL, before that
 * VBL's render functions record any intervals - so at walk time the current
 * table describes the OT being BUILT, not the one being DRAWN. The commit
 * (once per canonical present) rolls current -> previous instead of
 * discarding, and the OT-walk filter consults current first, then previous.
 * The polybuf double-buffers per frame, so the two tables cover disjoint
 * address banks and cannot false-match each other. */
#define MAX_INTERVALS 1024
/* vbl and tick: openpete_frame and openpete_loop_anchor_ticks() at the record. */
typedef struct { uint32_t start, end; render_path_t path; unsigned vbl; uint32_t tick; } interval_t;
static interval_t s_iv[MAX_INTERVALS];
static int        s_iv_n = 0;
static interval_t s_iv_prev[MAX_INTERVALS];
static int        s_iv_prev_n = 0;
/* Ranges render_path_record refused because the table was full, since the
 * last frame reset. The first refusal of each such run prints a warning and
 * the reset prints the run's total. */
static unsigned   s_iv_dropped = 0;

/* Interval-less canon-drawn marks (render_path_mark_drawn). Kept separate from
 * the intervals so they can never leak into the OT-walk addr filter. */
static uint32_t s_pending_marks = 0;
static unsigned s_mark_vbl[RP_COUNT];   /* VBL of each path's pending mark */
static uint32_t s_mark_tick[RP_COUNT];  /* loop-anchor count at each path's pending mark */

void render_paths_frame_reset(void) {
    if (s_iv_dropped) {
        OPL_WARN_F("render-paths", "interval table full: %u ranges dropped since the last "
                   "present commit (vbl %u)", s_iv_dropped, openpete_frame);
        s_iv_dropped = 0;
    }
    if (s_iv_n) {   /* roll into the drawn-OT bank; keep it across idle VBLs */
        memcpy(s_iv_prev, s_iv, (size_t)s_iv_n * sizeof(s_iv[0]));
        s_iv_prev_n = s_iv_n;
    }
    s_iv_n = 0; s_pending_marks = 0;
}

void render_path_mark_drawn(render_path_t p) {
    if (p < 0 || p >= RP_COUNT) return;
    s_pending_marks |= (1u << (unsigned)p);
    s_mark_vbl[p] = openpete_frame;
    s_mark_tick[p] = openpete_loop_anchor_ticks();
}

/* Sprite census (harness variable OPENPETE_TEXCENSUS_DIR=<dir>): every
 * textured primitive a 2D path (any path but terrain, moby, Spyro and
 * cyclorama) writes into the polybuf, counted by (path, class, axis-aligned,
 * U span, V span, screen size minus UV span per axis), written to
 * <dir>/sprites.tsv every SPC_WRITE_EVERY recorded ranges and at exit. An
 * instrument: it reads the game's primitives, never draws from them. */
#define SPC_SLOTS 65536
#define SPC_WRITE_EVERY 500

/* The guest CPU the crash report prints (crash.c); the polybuf reads go through it. */
extern CPUState* openpete_psx_diag_cpu(void);

/* One textured primitive as the census keys it: class (3 FT3, 4 FT4, 5 GT3,
 * 6 GT4, 7 SPRT, 8 SPRT8, 9 SPRT16), vertex count, and per vertex U, V and
 * screen X, Y; four-vertex primitives in TL, TR, BL, BR order. */
typedef struct { int cls, n, u[4], v[4], x[4], y[4]; } spc_prim_t;

/* The census table, allocated when the census arms; written on the thread
 * that records the paths and read there and at exit, each under lock. */
typedef struct {
    SDL_Mutex* lock;              /* held while a thread updates or writes the table */
    char path[512];               /* OPENPETE_TEXCENSUS_DIR */
    long prims, calls;
    uint64_t key[SPC_SLOTS], cnt[SPC_SLOTS];
    uint64_t uv0[SPC_SLOTS];      /* low 5 bits of u0 (bits 0-31) and v0 (bits 32-63) seen */
} spc_table_t;
static spc_table_t* _Atomic s_spc;
/* 1 when the census is armed, 0 when not, -1 before the first recorded range. */
static OP_ONCE_INT s_spc_on = -1;

/** @brief Write the sprite census table to sprites.tsv; the caller holds its lock.
 * @param t The table. */
static void spc_write(const spc_table_t* t) {
    char fn[600]; snprintf(fn, sizeof fn, "%s/sprites.tsv", t->path);
    FILE* f = fopen(fn, "w");
    if (!f) return;
    fprintf(f, "path\tcls\taligned\tuspan\tvspan\trelu\trelv\tcount\tu0mod32set\tv0mod32set\n");
    for (int i = 0; i < SPC_SLOTS; i++) {
        if (!t->cnt[i]) continue;
        const uint64_t k = t->key[i];
        const int path = (int)(k & 0xFF);
        fprintf(f, "%s\t%d\t%d\t%d\t%d\t%d\t%d\t%llu\t%08x\t%08x\n", path < RP_COUNT ? k_names[path] : "?",
                (int)((k >> 8) & 0xFF), (int)((k >> 16) & 1), (int)(int16_t)((k >> 17) & 0xFFFF),
                (int)(int16_t)((k >> 33) & 0xFFFF), (int)((k >> 49) & 0x7F) - 64, (int)((k >> 56) & 0x7F) - 64,
                (unsigned long long)t->cnt[i], (unsigned)(t->uv0[i] & 0xFFFFFFFFu),
                (unsigned)(t->uv0[i] >> 32));
    }
    fprintf(f, "#prims\t%ld\n#calls\t%ld\n", t->prims, t->calls);
    fclose(f);
}

/** @brief Write the sprite census table at process exit, once the recording thread is between ranges.
 *
 * Takes the table's lock, trying for up to 500 ms while the recording
 * thread counts a range; past that it skips the write with a log line, and
 * sprites.tsv keeps the table's last periodic write (SPC_WRITE_EVERY). The
 * wait is bounded because exit handlers can run while the recording thread
 * is stopped inside a range, holding the lock. */
static void spc_write_at_exit(void) {
    const spc_table_t* t = s_spc;
    if (!t) return;
    for (int ms = 0; !SDL_TryLockMutex(t->lock); ms++) {
        if (ms >= 500) {
            fprintf(stderr, "[texcensus] sprites.tsv at exit skipped: the table stayed busy\n");
            return;
        }
        SDL_Delay(1);
    }
    spc_write(t);
    SDL_UnlockMutex(t->lock);
}

/** @brief Return whether the sprite census is armed, reading OPENPETE_TEXCENSUS_DIR at the first call and latching the answer.
 * @return 1 when armed. */
static int spc_armed(void) {
    const int v = op_once_int_get(&s_spc_on);
    if (v >= 0) return v;
    const char* d = op_envrow_get("OPENPETE_TEXCENSUS_DIR");
    spc_table_t* t = (d && *d) ? calloc(1, sizeof *t) : NULL;
    if (t && !(t->lock = SDL_CreateMutex())) {
        free(t);
        t = NULL;
    }
    if (t) {
        snprintf(t->path, sizeof t->path, "%s", d);
        s_spc = t;
        atexit(spc_write_at_exit);
    }
    return op_once_int_fill(&s_spc_on, t ? 1 : 0);
}

/** @brief Store the U and V spans of a primitive's bounding box in us and vs.
 * @param p The primitive.
 * @param us Receives the U span.
 * @param vs Receives the V span. */
static void spc_span(const spc_prim_t* p, int* us, int* vs) {
    int a = p->u[0], b = p->u[0], c = p->v[0], d = p->v[0];
    for (int k = 1; k < p->n; k++) {
        a = p->u[k] < a ? p->u[k] : a; b = p->u[k] > b ? p->u[k] : b;
        c = p->v[k] < c ? p->v[k] : c; d = p->v[k] > d ? p->v[k] : d;
    }
    *us = b - a; *vs = d - c;
}

/** @brief Return whether a four-vertex primitive is an axis-aligned rectangle in both screen and UV.
 * @param p The primitive.
 * @return 1 when aligned. */
static int spc_aligned(const spc_prim_t* p) {
    return p->n == 4 && p->u[0] == p->u[2] && p->u[1] == p->u[3] && p->v[0] == p->v[1] && p->v[2] == p->v[3] &&
           p->x[0] == p->x[2] && p->x[1] == p->x[3] && p->y[0] == p->y[1] && p->y[2] == p->y[3];
}

/** @brief Return a screen-minus-UV size difference as the census keys it: the difference within 8, else 50.
 * @param d The difference.
 * @return The keyed value. */
static int spc_rel(int d) {
    return (d >= -8 && d <= 8) ? d : 50;
}

/** @brief Count one textured primitive of path in the census table.
 * @param path The path.
 * @param p The primitive. */
static void spc_add(int path, const spc_prim_t* p) {
    spc_table_t* t = s_spc;
    const int al = spc_aligned(p);
    int us, vs, ru = 99, rv = 99;
    if (al) {
        us = p->u[1] - p->u[0]; vs = p->v[2] - p->v[0];
        ru = spc_rel(abs(p->x[1] - p->x[0]) - abs(us));
        rv = spc_rel(abs(p->y[2] - p->y[0]) - abs(vs));
    } else {
        spc_span(p, &us, &vs);
    }
    const uint64_t k = (uint64_t)(path & 0xFF) | ((uint64_t)(p->cls & 0xFF) << 8) | ((uint64_t)al << 16)
                     | ((uint64_t)(uint16_t)us << 17) | ((uint64_t)(uint16_t)vs << 33)
                     | ((uint64_t)((ru + 64) & 0x7F) << 49) | ((uint64_t)((rv + 64) & 0x7F) << 56);
    const uint64_t h = (k * 0x9E3779B97F4A7C15ull) >> 48;
    for (int q = 0; q < SPC_SLOTS; q++) {
        const uint64_t i = (h + (uint64_t)q) & (SPC_SLOTS - 1);
        if (t->cnt[i] && t->key[i] != k) continue;
        t->key[i] = k; t->cnt[i]++;
        t->uv0[i] |= (1ull << (p->u[0] & 31)) | (1ull << (32 + (p->v[0] & 31)));
        break;
    }
    t->prims++;
}

/** @brief Set vertex k of p from the primitive word pair at q[xy] (screen) and q[uv] (texture).
 * @param p The primitive.
 * @param k The vertex.
 * @param q The primitive's words from its command word.
 * @param xy The screen word's index.
 * @param uv The texture word's index. */
static void spc_vert(spc_prim_t* p, int k, const uint32_t* q, int xy, int uv) {
    p->x[k] = (int)(int16_t)(q[xy] & 0xFFFF); p->y[k] = (int)(int16_t)(q[xy] >> 16);
    p->u[k] = (int)(q[uv] & 0xFF); p->v[k] = (int)((q[uv] >> 8) & 0xFF);
}

/** @brief Complete a rectangle primitive from its top-left vertex and its width and height.
 * @param p The primitive; vertex 0 set.
 * @param w The width.
 * @param h The height. */
static void spc_rect(spc_prim_t* p, int w, int h) {
    p->n = 4;
    p->x[1] = p->x[0] + w; p->y[1] = p->y[0]; p->u[1] = p->u[0] + w; p->v[1] = p->v[0];
    p->x[2] = p->x[0]; p->y[2] = p->y[0] + h; p->u[2] = p->u[0]; p->v[2] = p->v[0] + h;
    p->x[3] = p->x[1]; p->y[3] = p->y[2]; p->u[3] = p->u[1]; p->v[3] = p->v[2];
}

/** @brief Decode a textured GPU primitive from its words; return its class, 0 for an untextured or short one.
 * @param q The primitive's words from its command word.
 * @param rem The words available.
 * @param p Receives the primitive.
 * @return The class. */
static int spc_decode(const uint32_t* q, uint32_t rem, spc_prim_t* p) {
    const uint32_t op = (q[0] >> 24) & 0xFC;
    static const int k_poly[4][4][2] = {   /* per class 3 to 6: the screen and UV word per vertex */
        { {1, 2}, {3, 4}, {5, 6}, {0, 0} }, { {1, 2}, {3, 4}, {5, 6}, {7, 8} },
        { {1, 2}, {4, 5}, {7, 8}, {0, 0} }, { {1, 2}, {4, 5}, {7, 8}, {10, 11} },
    };
    static const uint32_t k_op[4] = { 0x24, 0x2C, 0x34, 0x3C }, k_len[4] = { 7, 9, 9, 12 };
    memset(p, 0, sizeof *p);
    for (int c = 0; c < 4; c++) {
        if (op != k_op[c] || rem < k_len[c]) continue;
        p->cls = 3 + c; p->n = (c & 1) ? 4 : 3;
        for (int k = 0; k < p->n; k++) spc_vert(p, k, q, k_poly[c][k][0], k_poly[c][k][1]);
        return p->cls;
    }
    if (op == 0x64 && rem >= 4) {
        spc_vert(p, 0, q, 1, 2);
        spc_rect(p, (int)(q[3] & 0x3FF), (int)((q[3] >> 16) & 0x1FF));
        p->cls = 7;
    } else if ((op == 0x74 || op == 0x7C) && rem >= 3) {
        spc_vert(p, 0, q, 1, 2);
        spc_rect(p, op == 0x74 ? 8 : 16, op == 0x74 ? 8 : 16);
        p->cls = op == 0x74 ? 8 : 9;
    }
    return p->cls;
}

/** @brief Count the textured primitive of one polybuf packet: skip its leading draw-mode words (E1 to E6) and decode the rest.
 * @param cpu The guest CPU state.
 * @param path The path.
 * @param a The packet's tag word address.
 * @param len The packet's word count. */
static void spc_packet(CPUState* cpu, int path, uint32_t a, uint32_t len) {
    uint32_t w[16];
    const uint32_t nw = len < 15u ? len : 15u;
    for (uint32_t i = 0; i < nw; i++) w[i] = cpu->read_word(a + 4u + i * 4u);
    uint32_t j = 0;
    while (j < nw && (w[j] >> 24) >= 0xE1u && (w[j] >> 24) <= 0xE6u) j++;
    spc_prim_t p;
    if (j < nw && spc_decode(&w[j], nw - j, &p)) spc_add(path, &p);
}

/** @brief Walk a 2D path's polybuf range and count every textured primitive in it; rewrite the table every SPC_WRITE_EVERY ranges.
 * @param p The path.
 * @param start The range start.
 * @param end The range end. */
static void spc_walk(render_path_t p, uint32_t start, uint32_t end) {
    if (p == RP_TERRAIN || p == RP_MOBY || p == RP_SPYRO || p == RP_CYCLORAMA) return;
    CPUState* cpu = openpete_psx_diag_cpu();
    if (!cpu || end - start > 0x100000u) return;
    spc_table_t* t = s_spc;
    SDL_LockMutex(t->lock);
    t->calls++;
    int guard = 0;
    for (uint32_t a = start; a + 8u <= end && guard++ < 100000;) {
        const uint32_t len = cpu->read_word(a) >> 24;
        if (len == 0) { a += 4u; continue; }
        spc_packet(cpu, (int)p, a, len);
        a += 4u + len * 4u;
    }
    if (t->calls % SPC_WRITE_EVERY == 0) spc_write(t);
    SDL_UnlockMutex(t->lock);
}

void render_path_record(render_path_t p, uint32_t start, uint32_t end) {
    if (end <= start) return;
    if (spc_armed()) spc_walk(p, start, end);
    /* OPENPETE_RENDER_PATH_IVDUMP=frame: print every recorded polybuf interval
     * on that openpete_frame with its path name (OT-prim producer attribution). */
    {
        static int s_ivdump = -2;
        ENV_INT_LATCH(s_ivdump, "OPENPETE_RENDER_PATH_IVDUMP", -1);
        if (s_ivdump >= 0 && (int)openpete_frame == s_ivdump)
            fprintf(stderr, "[render-paths] ivdump f=%u path=%s [0x%08X,0x%08X)\n",
                    openpete_frame, k_names[p], start, end);
    }
    /* A range that continues the previous one of the same path extends it:
     * the 2D layer records one range per primitive, and the polybuf allocates
     * them back to back. */
    const uint32_t tick = openpete_loop_anchor_ticks();
    if (s_iv_n > 0 && s_iv[s_iv_n - 1].path == p && s_iv[s_iv_n - 1].end == start &&
        s_iv[s_iv_n - 1].vbl == openpete_frame && s_iv[s_iv_n - 1].tick == tick) {
        s_iv[s_iv_n - 1].end = end;
        return;
    }
    if (s_iv_n >= MAX_INTERVALS) {
        if (!s_iv_dropped++)
            OPL_WARN_F("render-paths", "interval table full (%d ranges) at vbl %u: dropping "
                       "%s [0x%08X,0x%08X) and later ranges until the next present commit; "
                       "the OT-walk filter hides their prims", MAX_INTERVALS, openpete_frame,
                       k_names[p], start, end);
        return;
    }
    s_iv[s_iv_n].start = start;
    s_iv[s_iv_n].end   = end;
    s_iv[s_iv_n].path  = p;
    s_iv[s_iv_n].vbl   = openpete_frame;
    s_iv[s_iv_n].tick  = tick;
    s_iv_n++;
}

/* "Canon drawn" mask - latched from the per-frame intervals once per canonical
 * render (before frame_reset clears them). A path is "drawn" iff it recorded at
 * least one non-empty polybuf interval this frame; render_path_record already
 * drops empty ranges, so a path that ran its render fn but emitted nothing (fully
 * culled / suppressed during a transition) reads as NOT drawn - which is what the
 * spine wants (reproduce only what the canonical frame actually painted). */
static uint32_t s_canon_mask = 0;
static uint32_t s_canon_mask_prev = 0;   /* the render before it */

void render_paths_canon_snapshot(void) {
    uint32_t m = s_pending_marks;
    for (int i = 0; i < s_iv_n; i++) m |= (1u << (unsigned)s_iv[i].path);
    s_canon_mask_prev = s_canon_mask;
    s_canon_mask = m;
}

/** @brief Drops what a render superseded before any canonical present recorded, when the game's next render first captures or opens its scene.
 *
 * Registered with openpete_native_scene_register_superseded. The canonical
 * present that follows shows only the newest scene, so the polybuf
 * intervals and drawn marks recorded on VBLs before that scene's VBL leave
 * the pending set, and the canonical-render epoch moves past the captures
 * the superseded render stamped (spyro_native_canon_epoch_supersede). A
 * render never spans a VBL boundary or a loop-anchor entry, so a path the
 * new scene's render recorded before its first feed opened the scene stays:
 * an interval or mark of the new scene's VBL stays when its loop-anchor
 * count is the current one, and one of an earlier tick rendered at the same
 * VBL (a render that skipped its VSync wait) leaves. Its producer
 * captures stay with it because the callback runs at the render's first
 * capture, before any is stamped (openpete_native_scene_note_game_capture).
 *
 * A scene a runahead speculation opens drops the intervals and marks but
 * keeps the epoch: one canonical present closes it over the committed render
 * and the speculated ones. Producers that capture on every render replace
 * their set within the epoch. One gated to the committed tick's render
 * (spyro_native_canon_capture_open) stamps no speculative capture, so a new
 * epoch would leave its committed capture stale at that present and the
 * re-extract would drop it.
 * @param frame The VBL stamp of the scene being opened. */
static void render_paths_superseded(unsigned frame) {
    int w = 0;
    const uint32_t tick = openpete_loop_anchor_ticks();
    for (int i = 0; i < s_iv_n; i++)
        if (openpete_native_render_stamp_current(s_iv[i].vbl, s_iv[i].tick, frame, tick)) s_iv[w++] = s_iv[i];
    s_iv_n = w;
    for (int p = 0; p < RP_COUNT; p++)
        if (!openpete_native_render_stamp_current(s_mark_vbl[p], s_mark_tick[p], frame, tick))
            s_pending_marks &= ~(1u << (unsigned)p);
    if (spyro_native_canon_capture_open()) spyro_native_canon_epoch_supersede();
}

bool render_path_canon_drawn_prev(render_path_t p) {
    if (p < 0 || p >= RP_COUNT) return false;
    return (s_canon_mask_prev & (1u << (unsigned)p)) != 0;
}

bool render_path_canon_drawn(render_path_t p) {
    if (p < 0 || p >= RP_COUNT) return false;
    return (s_canon_mask & (1u << (unsigned)p)) != 0;
}

/* Per-canonical-present commit, registered with the core host present loop
 * (openpete_native_register_commit). Runs once per canonical render, after the
 * game fiber's render + DrawOTag, before the sub-tick re-extract: latch the
 * canon-drawn mask, then clear the intervals for the next frame. */
/* Feed audit: every native tri carries a provenance tag whose family (bits
 * 31:28) and kind within the family (openpete_tag_kind) name the render path
 * that emitted it. A path that fed geometry this canonical frame but recorded
 * no polybuf interval and no mark_drawn reads as not canon-drawn, so the
 * sub-tick spine drops it on every intermediate present: geometry on the
 * canonical present, gone between ticks. Detected here, at the commit,
 * instead of by watching the screen at a high present rate. Untagged tris
 * (family 0) and families without a path are not auditable. Reported per
 * path on first occurrence and in the exit census;
 * OPENPETE_RENDER_PATH_FEED_ASSERT=1 aborts on the first one. */
/* The path that emits each tag family's tris, -1 for none. The particle and
 * shadow families hold kinds of more than one path (tag_kind_path). */
static const int k_tag_family_path[16] = {
    -1, RP_MOBY, RP_TERRAIN, RP_SPYRO, RP_FLAME, RP_PARTICLES, RP_CYCLORAMA,
    RP_SHADOW, RP_TRACER, RP_PORTAL, -1, -1, -1, -1, -1, -1
};
/** @brief The render path that emits the tris of one tag family and kind.
 *
 * The particle family's glow rings are RP_GLOW's and its sparkle flares and
 * lines RP_SPARKLE's (each its own .s renderer); the shadow family's moby
 * casters are RP_MOBY_SHADOW's. Every other kind is its family's path.
 * @param f The tag family, tag bits 31:28.
 * @param k The kind, openpete_tag_kind.
 * @return The path index, or -1 when the family has no path. */
static int tag_kind_path(int f, int k) {
    if (f == 5 && k == (int)OPENPETE_TAG_PART_GLOW) return RP_GLOW;
    if (f == 5 && (k == (int)OPENPETE_TAG_PART_FLARE || k == (int)OPENPETE_TAG_PART_SPARK)) return RP_SPARKLE;
    if (f == 7 && k == (int)OPENPETE_TAG_SHADOW_MOBY) return RP_MOBY_SHADOW;
    return k_tag_family_path[f];
}
/** @brief The render path of a tag family and kind, or of the family itself, for the tile census.
 *
 * @param f The tag family, tag bits 31:28; outside 0 to 15 maps to no path.
 * @param k The kind (openpete_tag_kind), or -1 for the family's own path.
 * @return The path index, or -1 when there is none. */
static int tag_census_path(int f, int k) {
    if (f < 0 || f > 15) return -1;
    return k < 0 ? k_tag_family_path[f] : tag_kind_path(f, k);
}
/** @brief Sums the scene's tagged tris per render path.
 *
 * Reads openpete_native_scene_tag_kind_counts and adds each family kind's
 * count to its path (tag_kind_path); untagged tris and families without a
 * path are left out.
 * @param out Receives RP_COUNT counts. */
static void scene_path_tris(uint32_t out[RP_COUNT]) {
    uint32_t n[16][OPENPETE_TAG_KINDS];
    openpete_native_scene_tag_kind_counts(n);
    memset(out, 0, RP_COUNT * sizeof out[0]);
    for (int f = 1; f < 16; f++)
        for (int k = 0; k < (int)OPENPETE_TAG_KINDS; k++) {
            const int p = tag_kind_path(f, k);
            if (p >= 0) out[p] += n[f][k];
        }
}
static uint32_t s_feed_audit_frames[RP_COUNT];   /* frames with unmarked feed, per path */
static uint32_t s_feed_audit_tris[RP_COUNT];     /* tris fed on those frames, per path */
static uint32_t s_feed_audit_fed_frames[RP_COUNT]; /* frames the path fed at all (engagement) */
static int      s_feed_audit_registered = 0;

/** @brief Prints the exit summary of the feed audit to stderr.
 *
 * One line: the path-frames that fed at all, the path-frames that fed with no
 * polybuf interval and no mark, then each path that fed with its fed frames
 * and, when nonzero, its unmarked frames and their triangle total.
 * Registered with atexit by the first audited scene. */
static void render_paths_feed_audit_census(void) {
    OP_ROLE_ASSERT(sim);
    uint32_t fed = 0, bad = 0;
    for (int p = 0; p < RP_COUNT; p++) { fed += s_feed_audit_fed_frames[p]; bad += s_feed_audit_frames[p]; }
    char line[96 + RP_COUNT * 72];   /* totals, then one entry per path */
    size_t ln = 0;
    op_appendf(line, sizeof line, &ln, "render-paths: feed audit: fed_path_frames=%u unmarked_path_frames=%u",
            fed, bad);
    for (int p = 0; p < RP_COUNT; p++) {
        if (!s_feed_audit_fed_frames[p]) continue;
        op_appendf(line, sizeof line, &ln, " %s=%u", k_names[p], s_feed_audit_fed_frames[p]);
        if (s_feed_audit_frames[p])
            op_appendf(line, sizeof line, &ln, "/unmarked=%u(%u tris)", s_feed_audit_frames[p], s_feed_audit_tris[p]);
    }
    op_appendf(line, sizeof line, &ln, "\n");
    fprintf(stderr, "%s", line);
}

/** @brief Audits the canonical scene's tagged triangles per render path against the canon-drawn mask.
 *
 * Runs once per built scene. For each path with tagged triangles
 * (scene_path_tris), counts the path as fed, and when the path is not
 * canon-drawn counts an unmarked frame and its triangles, printing a DEFECT
 * line on the path's first occurrence. With OPENPETE_RENDER_PATH_FEED_ASSERT
 * set it prints every occurrence and aborts on the first. */
static void render_paths_feed_audit(void) OP_REQUIRES_SHARED(sim) {
    /* One audit per canonical scene. The commit runs on every canonical
     * present; when the game stops rendering (a level-exit freeze, a
     * transition) the presents continue and the scene keeps the last frame's
     * counts while the intervals were already cleared, so a scene is audited
     * only on the first commit after it was built. */
    static unsigned s_last_scene = 0xFFFFFFFFu;
    const unsigned sf = openpete_native_scene_frame();
    if (sf == 0xFFFFFFFFu || sf == s_last_scene) return;
    s_last_scene = sf;
    if (!s_feed_audit_registered) { s_feed_audit_registered = 1; atexit(render_paths_feed_audit_census); }
    static int s_assert = -1;
    ENV_FLAG_LATCH(s_assert, "OPENPETE_RENDER_PATH_FEED_ASSERT");
    uint32_t n[RP_COUNT];
    scene_path_tris(n);
    for (int p = 0; p < RP_COUNT; p++) {
        if (n[p] == 0) continue;
        s_feed_audit_fed_frames[p]++;
        if (render_path_canon_drawn((render_path_t)p)) continue;
        if (s_feed_audit_frames[p]++ == 0 || s_assert)
            fprintf(stderr, "[render-paths] DEFECT f=%u path=%s fed %u native tris with no polybuf "
                    "interval and no render_path_mark_drawn; sub-tick presents drop it\n",
                    openpete_frame, k_names[p], n[p]);
        s_feed_audit_tris[p] += n[p];
        if (s_assert) abort();
    }
}

/** @brief Prints the canon-drawn paths and the native scene's per-path triangle counts under OPENPETE_RP_CENSUS.
 *
 * OPENPETE_RP_CENSUS=LO-HI, or a single value, selects an openpete_frame
 * range, read on the first call. The per-canonical-present commit calls this
 * after latching the canon-drawn mask, so each line separates a producer that
 * fed the canonical scene from one that did not; the tris are attributed to
 * paths as the feed audit attributes them (scene_path_tris), and untagged
 * tris are counted apart. */
static void render_paths_census(void) OP_REQUIRES_SHARED(sim) {
    static env_frame_range_t s_range = ENV_FRAME_RANGE_INIT;
    if (!env_frame_range_active(&s_range, "OPENPETE_RP_CENSUS", openpete_frame)) return;
    uint32_t fam[16], n[RP_COUNT];
    openpete_native_scene_tag_family_counts(fam);
    scene_path_tris(n);
    char line[1024];
    size_t ln = 0;
    op_appendf(line, sizeof line, &ln, "[rp-census f=%u CANON] drawn:", openpete_frame);
    for (int i = 0; i < RP_COUNT; i++)
        if (s_canon_mask & (1u << (unsigned)i)) op_appendf(line, sizeof line, &ln, " %s", k_names[i]);
    op_appendf(line, sizeof line, &ln, " | tris:");
    for (int p = 0; p < RP_COUNT; p++)
        if (n[p]) op_appendf(line, sizeof line, &ln, " %s=%u", k_names[p], n[p]);
    if (fam[0]) op_appendf(line, sizeof line, &ln, " untagged=%u", fam[0]);
    op_appendf(line, sizeof line, &ln, " scene=%u\n", openpete_native_scene_frame());
    fprintf(stderr, "%s", line);
}

/** @brief The per-canonical-present commit: latches the canon-drawn mask and rolls the frame state.
 *
 * In order: runs a terrain feed still held for a portal draw that did not
 * release it, feeds the held menu overlay moby pass rebuilt from the moby's
 * current state, turns a repeat present the game cleared into an empty one
 * (cyclorama_native_repeat_resolve), latches the canon-drawn mask, prints the census, audits the feed,
 * rolls the intervals, commits the canonical-render epoch and records the render
 * for the camera-cut hold (cut_canon_commit) (none of these six on
 * a repeat present, openpete_native_scene_canon_repeat), then syncs the
 * native background clear and the retained freeze backdrop from the draw
 * environment the next DrawOTag applies. */
static void render_paths_commit(void) OP_REQUIRES(sim) {
    terrain_native_flush_deferred_late();   /* a feed held past its portal draw */
    moby_native_overlay_commit();           /* the menu overlay pass, at the moby's present state */
    /* A present with no game render where the game cleared the screen shows
     * an empty frame: it becomes a fresh present of an empty scene. */
    cyclorama_native_repeat_resolve();
    /* A present with no game render since the last one shows the previous
     * scene: the drawn mask and the fresh epoch stay those of the render that
     * built it, so the sub-tick re-extracts keep replaying it. */
    if (!openpete_native_scene_canon_repeat()) {
        render_paths_canon_snapshot();
        render_paths_census();
        render_paths_feed_audit();
        render_paths_frame_reset();
        /* Same anchor drives the canonical-render epoch: captures taken during
         * the present that just committed become the (only) fresh set for the
         * sub-tick re-extracts that follow. */
        spyro_native_canon_epoch_commit();
        cut_canon_commit();                  /* the render a held camera cut reads */
    }
    if (!render_path_canon_drawn(RP_TERRAIN)) terrain_native_joins_settle();
    /* Sync the native background clear from g_CurDB->m_DrawEnv (the env the
     * game's DrawOTag will apply to the scene being presented) - the PutDrawEnv
     * thunk latch trails the OT build by one VSync and flashed the stale
     * homeworld clear at the portal-entry transition boundary. */
    cyclorama_native_env_clear_commit();
    /* Same DRAWENV, same instant: isbg decides whether that clear happens at
     * all, and a suppressed clear is how some games hold the last rendered
     * frame behind a menu screen. */
    ui_freeze_retain_commit();
}

bool render_path_addr_visible(uint32_t addr) {
    for (int i = 0; i < s_iv_n; i++) {
        if (addr >= s_iv[i].start && addr < s_iv[i].end)
            return render_path_enabled(s_iv[i].path);
    }
    /* The walked OT was built on the PREVIOUS render VBL (DrawOTag submits at
     * the start of a VBL, before this VBL's records) - its intervals live in
     * the rolled bank. */
    for (int i = 0; i < s_iv_prev_n; i++) {
        if (addr >= s_iv_prev[i].start && addr < s_iv_prev[i].end)
            return render_path_enabled(s_iv_prev[i].path);
    }
    return false;   /* untracked geometry: dropped while a selection is active */
}

/* The OT walk's filter hooks (psyq_game_hooks.h), defined once for every game. */
int psyq_game_render_paths_active(void) { return render_paths_active(); }

/* Documented at its declaration in psyq_game_hooks.h. */
int psyq_game_render_path_addr_visible(uint32_t addr) {
    return render_path_addr_visible(addr);
}

/* This module holds no polybuf bracket of its own: each path's feature module
 * records its RP_* range through render_path_record (directly, or through
 * hook_bracket_run). This module is the --render-paths parser, the OT-walk
 * filter above and the per-canonical-present commit below. */

static const feature_dispatch_entry_t render_paths_dispatch[] = {
    { 0u, NULL, 0u },
};

/* Dev-overlay adapters: the registry row lives in core, which cannot link
 * against this game module, so apply-options binds the live channel. */
/** @brief The render_paths row's getter: writes render_paths_current() into `buf`.
 *
 * @param k Unused.
 * @param buf Receives the text.
 * @param cap The capacity of `buf`. */
static void rp_knob_get(const knob_desc_t* k, char* buf, size_t cap) {
    (void)k;
    render_paths_current(buf, cap);
}
/** @brief The render_paths row's setter: applies the text through render_paths_set().
 *
 * A value starting with '(' is the getter's "(all)" placeholder and clears
 * the selection; "none" selects no path.
 * @param k Unused.
 * @param v The new selection text, or NULL.
 * @return 0. */
static int rp_knob_set(knob_desc_t* k, const char* v) {
    (void)k;
    if (v && *v == '(') v = NULL;   /* "(all)" placeholder = clear */
    render_paths_set(v);
    return 0;
}

/** @brief Parses --render-paths, syncs the native isolation background, and registers the per-canonical-present commit.
 *
 * Also binds the dev overlay's render_paths row and its path vocabulary,
 * and hands the tile census the tag-to-path mapping.
 * The module hooks no guest address: each path's own feature module records
 * its polybuf interval.
 * @param opts The parsed options; NULL leaves every path rendering. */
static void render_paths_apply_options(const openpete_options_t* opts) {
    OP_ROLE_ASSERT(sim);
    render_paths_init(opts ? opts->render_paths : NULL);
    /* In isolation, an empty native scene must show the background, not the
     * unfiltered PSX VRAM framebuffer (which would show every path). */
    openpete_native_set_isolation(render_paths_active());
    /* Drive the per-frame canon-mask latch + interval reset from the host present
     * loop (renderer-agnostic), not psyq_DrawOTag (future-removed). */
    openpete_native_register_commit(render_paths_commit);
    openpete_native_scene_register_superseded(render_paths_superseded);
    openpete_native_register_tag_paths(tag_census_path, k_names, RP_COUNT);
    /* Attach the live channel to the dev overlay's row. */
    (void)openpete_knob_bind_str("render_paths", rp_knob_get, rp_knob_set);
    (void)openpete_knob_bind_vocab("render_paths", k_names, RP_COUNT);
}

const feature_module_t render_paths_module = {
    .name           = "render_paths",
    .apply_options  = render_paths_apply_options,
    .dispatch_table = render_paths_dispatch,
};

void render_material_level_push(struct CPUState* cpu) {
    if (cpu) openpete_mods_set_level((int)cpu->read_word(game_layout.level_id));
}
