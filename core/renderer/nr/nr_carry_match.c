/* core/renderer/nr/nr_carry_match.c - pairs the entries of one 2D capture with
 * those of the previous one (nr_carry_match.h).
 *
 * Of the scene it reads the two captures it is handed, and the widescreen
 * factor; its scratch is one static struct. Simulation thread only. */

#include "nr_carry_match.h"
#include "nr_carry.h"
#include "mod_vec.h"
#include "openpete_fb_snapshot.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

/* --- pairing the 2D carry across two canonical captures --------------------
 * The sub-tick position lerp must slide one element from where it stood last
 * tick to where it stands this tick, so each entry of the current capture has
 * to be matched with the entry of the previous capture that is the same
 * element. Matching by array index under equal counts is not that: a primitive
 * appearing anywhere in the list shifts every later entry, and a shifted pair
 * of two identical sprites (a dialogue box's top and bottom corner quads are
 * the same 12x8 quad 58 px apart) passes a shape test and lerps one corner
 * onto the other for the length of the tick. Matching by the primitive's
 * address is the same fault at byte scale: the game allocates its 2D
 * primitives from a per-tick arena in emission order at a fixed per-type
 * stride, so one primitive inserted earlier in the run shifts every later
 * address by a whole stride and the key space re-aligns onto neighbours.
 *
 * A 2D body moves as one. A line of text and the tiles of a dialogue panel are
 * emitted consecutively and translate together, so the unit of identity is the
 * run: a maximal contiguous span of carried entries, in feed order, sharing a
 * draw layer, texturing and CLUT. A run pairs with the previous
 * run holding the same multiset of content keys - the same glyphs and tiles, in
 * any arrangement - nearest by centroid inside the move bound, and its entries
 * pair by ordinal. That pairing is admitted only when it is a rigid
 * translation: every entry's every vertex displaces by the run's centroid
 * displacement within half a pixel. A run that scrolls displaces all its glyphs
 * alike and glides; a run that re-flows (a page of text relaid, a word moving
 * past its neighbour) displaces them by different amounts, fails the test, and
 * snaps whole. The pairing is all or nothing: interpolating part of a body and
 * snapping the rest tears the body.
 *
 * Identity for a single entry is its content: draw layer, texture page and
 * CLUT, colour depth, blend mode, the three vertices' texture coordinates, and
 * the screen width and height quantized to the pixel. A content key only names
 * an element when it names one element, so an entry that is a whole run on its
 * own pairs with the previous capture's sole holder of its key inside the move
 * bound, and a key held by two or more entries on either side snaps every one
 * of them: whichever a nearest rule picks is a guess. An entry with no partner
 * snaps to its current position - a sprite that appeared this tick, or one
 * whose content changed, is discrete and has nothing to slide from.
 *
 * Between the two, position. An entry standing exactly where an entry of its
 * own layer stood last tick is that slot's occupant and is paired with it
 * whatever its content, a pairing that moves nothing: a screen slot whose
 * content changed (a countdown timer's digit, a glyph swapped in a re-laid-out
 * line of text) is a discrete change, and pairing it by content instead would
 * find the same glyph in the slot it came from and sweep it across the line.
 *
 * The three passes run rigid run, then occupancy, then single entry. The run
 * pass leads because a body translating by exactly one of its own tile periods
 * would otherwise have every tile claimed by the neighbour standing where it
 * lands and read as static; the rigid test over the whole body is the evidence
 * that separates that slide from a body that did not move, and an entry a run
 * did not take still reaches the occupancy pass. The converse case is a body
 * whose content shifted by one period while it stood still or moved less (a
 * row of identical sprites animated out of phase): the previous run of its
 * shape nearest by one rigid translation is its body, and it takes precedence
 * over a farther content partner (carry_run_pick).
 *
 * The content key of a tri fed with no primitive address (the fade overlay,
 * the letterbox bars) is its ordinal among the other address-less tris: that
 * set does not change composition, and its members are untextured full-width
 * bars whose content is identical.
 *
 * Two carve-outs, both visible in the census as a snap rather than a sweep:
 * a single-triangle element whose texture frame advances every tick while it
 * translates changes content key each tick and has no run to carry it, so it
 * snaps (a multi-triangle body carries by its geometric body); and a body
 * whose members displace by different amounts - a re-flow, or a scroll that
 * reveals one more glyph - snaps whole rather than tearing.
 */
#define CARRY_KEY_SLOTS 2048            /* hash buckets; a capture of any size chains in them */
#define CARRY_MOVE_MAX  64.0f           /* per-tick move bound, px (billboard interp's) */
#define CARRY_RIGID_TOL 0.5f            /* a run entry's agreement with the run's translation, px */
/* Open-address table for the per-key multiplicities: a power of two at least
 * twice the entry count, so one capture loads it at most half. */
#define CARRY_COUNT_SLOTS 4096          /* the table's size for up to 2048 entries */

/* The per-entry arrays below point into runs that carry_scratch_fit grows to
 * the larger capture before a present pairs them. */
typedef struct {
    uint32_t* key;                      /* per prev entry */
    int32_t*  next;                     /* chain within a bucket, -1 end */
    int32_t   head[CARRY_KEY_SLOTS];
    /* Same entries bucketed by the integer cell of their first vertex and their
     * layer, for the occupancy pass. */
    int32_t*  pnext;
    int32_t   phead[CARRY_KEY_SLOTS];
} carry_key_map_t;

/** @brief Fold one 32-bit word into a 32-bit FNV-1a hash state.
 *
 * The word is xored in whole, then the state is multiplied by the FNV prime.
 * @param h Hash state.
 * @param w Word to fold.
 * @return The new hash state. */
static uint32_t carry_hash(uint32_t h, uint32_t w) { h ^= w; return h * 16777619u; }

/** @brief Round a float to the nearest pixel as a hash word.
 *
 * @param f Value in pixels.
 * @return lrintf(f) as a uint32_t. */
static uint32_t carry_qpx(float f) { return (uint32_t)(int32_t)lrintf(f); }

/** @brief Return the content key of a carried 2D entry.
 *
 * The key is an FNV-1a hash of the draw layer, texturing, blend mode, colour
 * depth, texture page, CLUT, the three vertices' texture coordinates, and the
 * screen box's width and height quantized to the pixel, with the top bit
 * cleared. An address-less entry (prim NULL) is keyed by its ordinal among
 * the address-less entries with the top bit set, so the two key spaces never
 * meet. A hash collision merges two content groups; a merged key is held more
 * than once, so the single-entry pass (carry_pair_content) pairs none of its
 * holders.
 * @param tri Entry to key.
 * @param zero_ord Running ordinal of the address-less entries; incremented
 *        for each one keyed.
 * @return The content key. */
static uint32_t carry_key_of(const scene_tri_t* tri, int* zero_ord) {
    if (!tri->prim) return (1u << 31) | (uint32_t)(*zero_ord)++;
    uint32_t h = 2166136261u;
    h = carry_hash(h, (uint32_t)tri->category);
    h = carry_hash(h, (uint32_t)tri->textured);
    h = carry_hash(h, (uint32_t)tri->blend);
    h = carry_hash(h, (uint32_t)tri->bpp);
    h = carry_hash(h, (uint32_t)(tri->tpage_x & 0xFFFF) | ((uint32_t)tri->tpage_y << 16));
    h = carry_hash(h, (uint32_t)(tri->clut_x & 0xFFFF) | ((uint32_t)tri->clut_y << 16));
    float x0 = tri->v[0].sx, x1 = x0, y0 = tri->v[0].sy, y1 = y0;
    for (int k = 0; k < 3; k++) {
        h = carry_hash(h, carry_qpx(tri->v[k].u));
        h = carry_hash(h, carry_qpx(tri->v[k].v));
        if (tri->v[k].sx < x0) x0 = tri->v[k].sx;
        if (tri->v[k].sx > x1) x1 = tri->v[k].sx;
        if (tri->v[k].sy < y0) y0 = tri->v[k].sy;
        if (tri->v[k].sy > y1) y1 = tri->v[k].sy;
    }
    h = carry_hash(h, carry_qpx(x1 - x0));
    h = carry_hash(h, carry_qpx(y1 - y0));
    return h & 0x7FFFFFFFu;
}

/** @brief Return the occupancy bucket of a screen cell on one layer.
 *
 * Entries within 0.5 px of each other can fall in adjacent cells, so a
 * lookup (carry_slot_take) probes the 3x3 block around the cell.
 * @param cx Cell x, the floor of the first vertex's screen x plus any probe offset.
 * @param cy Cell y, the floor of the first vertex's screen y plus any probe offset.
 * @param cat Draw layer.
 * @param textured Nonzero for a textured entry.
 * @return A bucket index below CARRY_KEY_SLOTS. */
static uint32_t carry_pos_slot(int cx, int cy, int cat, int textured) {
    uint32_t h = 2166136261u;
    h = carry_hash(h, (uint32_t)cx);
    h = carry_hash(h, (uint32_t)cy);
    h = carry_hash(h, (uint32_t)cat);
    h = carry_hash(h, (uint32_t)textured);
    return h & (CARRY_KEY_SLOTS - 1);
}

/** @brief Return the occupancy bucket of an entry's first vertex, offset by whole cells.
 *
 * The cell is the floor of the first vertex's screen position plus the
 * offset; the layer and texturing come from the entry.
 * @param tri Entry.
 * @param dx Cell offset x, -1 to 1 for a 3x3 probe.
 * @param dy Cell offset y.
 * @return A bucket index below CARRY_KEY_SLOTS. */
static uint32_t carry_pos_slot_of(const scene_tri_t* tri, int dx, int dy) {
    return carry_pos_slot((int)floorf(tri->v[0].sx) + dx, (int)floorf(tri->v[0].sy) + dy,
                          tri->category, tri->textured);
}

/** @brief Compute the content keys of one capture in feed order.
 *
 * @param tris Capture entries.
 * @param n Entry count.
 * @param key Receives carry_key_of of each entry; the address-less entries
 *        are numbered from 0. */
static void carry_keys_build(const scene_tri_t* tris, int n, uint32_t* key) {
    int zero_ord = 0;
    for (int t = 0; t < n; t++) key[t] = carry_key_of(&tris[t], &zero_ord);
}

/** @brief Build the key and position chains of the previous capture.
 *
 * Computes the content key of each entry (carry_keys_build), then chains the
 * entries into m->head by key bucket and into m->phead by position bucket
 * (carry_pos_slot_of at zero offset). Each chain is built in reverse, so a
 * walk visits entries in feed order.
 * @param m Map to fill; every bucket is reset first.
 * @param prev Previous capture, at most the entries carry_scratch_fit sized.
 * @param prev_n Entry count. */
static void carry_map_build(carry_key_map_t* m, const scene_tri_t* prev, int prev_n) {
    for (int i = 0; i < CARRY_KEY_SLOTS; i++) { m->head[i] = -1; m->phead[i] = -1; }
    carry_keys_build(prev, prev_n, m->key);
    /* Chain each bucket in reverse so a walk visits entries in feed order. */
    for (int t = prev_n - 1; t >= 0; t--) {
        uint32_t b = m->key[t] & (CARRY_KEY_SLOTS - 1);
        m->next[t] = m->head[b];
        m->head[b] = t;
        uint32_t p = carry_pos_slot_of(&prev[t], 0, 0);
        m->pnext[t] = m->phead[p];
        m->phead[p] = t;
    }
}

float nr_tri_pos_dist(const scene_tri_t* a, const scene_tri_t* b) {
    float w = 0.0f;
    for (int k = 0; k < 3; k++) {
        float dx = a->v[k].sx - b->v[k].sx, dy = a->v[k].sy - b->v[k].sy;
        float d = sqrtf(dx * dx + dy * dy);
        if (d > w) w = d;
    }
    return w;
}

/* One slot of the multiplicity table. */
typedef struct { uint32_t key; uint16_t n; int8_t used; } carry_count_slot_t;

static void carry_key_counts(const uint32_t* key, int n, uint16_t* out);

/* The runs of one capture. `of[t]` is entry t's run; `lo` and `len` the run's
 * span in feed order; `sig` an order-independent hash of its entries' content
 * keys, so two runs sign alike exactly when they hold the same multiset;
 * `cx`/`cy` the mean of its entries' vertex positions; `taken` whether a
 * current run has already claimed this one. */
typedef struct {
    int32_t*  lo;
    int32_t*  len;
    uint32_t* sig;
    float*    cx;
    float*    cy;
    int32_t*  of;
    int8_t*   taken;
    int       n;
} carry_runs_t;

/* The pairing scratch of one present: the previous capture's key map, the
 * match, both captures' runs, the per-entry key multiplicities and the
 * multiplicity table, with the runs backing each array. */
enum { CARRY_ARR_MAP_KEY, CARRY_ARR_MAP_NEXT, CARRY_ARR_MAP_PNEXT,
       CARRY_ARR_MATCH, CARRY_ARR_CKEY, CARRY_ARR_OCCUPIED, CARRY_ARR_PREV_TAKEN,
       CARRY_ARR_ANCHORED, CARRY_ARR_AMBIG,
       CARRY_ARR_RUN_LO, CARRY_ARR_RUN_LEN = CARRY_ARR_RUN_LO + 2,
       CARRY_ARR_RUN_SIG = CARRY_ARR_RUN_LEN + 2, CARRY_ARR_RUN_CX = CARRY_ARR_RUN_SIG + 2,
       CARRY_ARR_RUN_CY = CARRY_ARR_RUN_CX + 2, CARRY_ARR_RUN_OF = CARRY_ARR_RUN_CY + 2,
       CARRY_ARR_RUN_TAKEN = CARRY_ARR_RUN_OF + 2,
       CARRY_ARR_PCOUNT = CARRY_ARR_RUN_TAKEN + 2, CARRY_ARR_CCOUNT, CARRY_ARR_SLOT_OF,
       CARRY_ARR_N };
static struct {
    carry_key_map_t map;
    carry_match_t   mt;
    carry_runs_t    prun, crun;
    uint16_t       *pcount, *ccount;
    int32_t        *slot_of;
    carry_count_slot_t *slots;
    int             nslots;
    mod_fvec        arr[CARRY_ARR_N];
    mod_fvec        slots_v;
} s_carry;

/** @brief Grow one scratch array to hold n elements and return its base.
 *
 * @param i Index of the array's run in s_carry.arr.
 * @param elem Element size in bytes.
 * @param n Elements required.
 * @param ok Cleared when the run cannot hold @p n.
 * @return The run's base, which moves on growth. */
static void* carry_arr(int i, size_t elem, int n, int* ok) {
    if (!nr_carry_side_fit(&s_carry.arr[i], elem, n)) *ok = 0;
    return s_carry.arr[i].data;
}

/** @brief Point a run set's arrays at runs grown to n entries.
 *
 * @param r The run set.
 * @param base Index in s_carry.arr of its first array; the set uses every second index from it.
 * @param n Entries required.
 * @param ok Cleared when a run cannot hold @p n. */
static void carry_runs_fit(carry_runs_t* r, int base, int n, int* ok) {
    const int d = base - CARRY_ARR_RUN_LO;
    r->lo    = carry_arr(CARRY_ARR_RUN_LO + d,    sizeof *r->lo, n, ok);
    r->len   = carry_arr(CARRY_ARR_RUN_LEN + d,   sizeof *r->len, n, ok);
    r->sig   = carry_arr(CARRY_ARR_RUN_SIG + d,   sizeof *r->sig, n, ok);
    r->cx    = carry_arr(CARRY_ARR_RUN_CX + d,    sizeof *r->cx, n, ok);
    r->cy    = carry_arr(CARRY_ARR_RUN_CY + d,    sizeof *r->cy, n, ok);
    r->of    = carry_arr(CARRY_ARR_RUN_OF + d,    sizeof *r->of, n, ok);
    r->taken = carry_arr(CARRY_ARR_RUN_TAKEN + d, sizeof *r->taken, n, ok);
}

/** @brief Size every pairing scratch array for captures of up to n entries.
 *
 * The multiplicity table takes the smallest power of two that is at least
 * CARRY_COUNT_SLOTS and at least 2n.
 * @param n Entries of the larger capture.
 * @return 1 when every array holds @p n entries, 0 when an allocation fell short. */
static int carry_scratch_fit(int n) {
    int ok = 1;
    carry_key_map_t* m = &s_carry.map;
    carry_match_t* mt = &s_carry.mt;
    m->key   = carry_arr(CARRY_ARR_MAP_KEY,   sizeof *m->key, n, &ok);
    mt->prev_key = m->key;
    m->next  = carry_arr(CARRY_ARR_MAP_NEXT,  sizeof *m->next, n, &ok);
    m->pnext = carry_arr(CARRY_ARR_MAP_PNEXT, sizeof *m->pnext, n, &ok);
    mt->match      = carry_arr(CARRY_ARR_MATCH,      sizeof *mt->match, n, &ok);
    mt->ckey       = carry_arr(CARRY_ARR_CKEY,       sizeof *mt->ckey, n, &ok);
    mt->occupied   = carry_arr(CARRY_ARR_OCCUPIED,   sizeof *mt->occupied, n, &ok);
    mt->prev_taken = carry_arr(CARRY_ARR_PREV_TAKEN, sizeof *mt->prev_taken, n, &ok);
    mt->anchored   = carry_arr(CARRY_ARR_ANCHORED,   sizeof *mt->anchored, n, &ok);
    mt->ambig      = carry_arr(CARRY_ARR_AMBIG,      sizeof *mt->ambig, n, &ok);
    carry_runs_fit(&s_carry.prun, CARRY_ARR_RUN_LO, n, &ok);
    carry_runs_fit(&s_carry.crun, CARRY_ARR_RUN_LO + 1, n, &ok);
    s_carry.pcount  = carry_arr(CARRY_ARR_PCOUNT,  sizeof *s_carry.pcount, n, &ok);
    s_carry.ccount  = carry_arr(CARRY_ARR_CCOUNT,  sizeof *s_carry.ccount, n, &ok);
    s_carry.slot_of = carry_arr(CARRY_ARR_SLOT_OF, sizeof *s_carry.slot_of, n, &ok);
    int slots = CARRY_COUNT_SLOTS;
    while (slots < 2 * n) slots *= 2;
    if (nr_carry_side_fit(&s_carry.slots_v, sizeof(carry_count_slot_t), slots))
        s_carry.nslots = slots;
    else
        ok = 0;
    s_carry.slots = (carry_count_slot_t*)s_carry.slots_v.data;
    return ok;
}

/** @brief Count, for each entry of a capture, the entries holding its content key.
 *
 * The count uses the open-address table in s_carry.slots with linear
 * probing, sized by carry_scratch_fit, so the function is not reentrant.
 * @param key Content keys, one per entry.
 * @param n Entry count.
 * @param out Receives, at index i, the number of entries whose key equals key[i]. */
static void carry_key_counts(const uint32_t* key, int n, uint16_t* out) {
    carry_count_slot_t* slot = s_carry.slots;
    int32_t* slot_of = s_carry.slot_of;
    const uint32_t mask = (uint32_t)s_carry.nslots - 1u;
    for (int i = 0; i < s_carry.nslots; i++) slot[i].used = 0;
    for (int i = 0; i < n; i++) {
        uint32_t s = key[i] & mask;
        while (slot[s].used && slot[s].key != key[i]) s = (s + 1) & mask;
        if (!slot[s].used) { slot[s].used = 1; slot[s].key = key[i]; slot[s].n = 0; }
        slot[s].n++;
        slot_of[i] = (int32_t)s;
    }
    for (int i = 0; i < n; i++) out[i] = slot[slot_of[i]].n;
}

/** @brief Return whether two adjacent entries belong to one run.
 *
 * They join when they draw on the same layer, with the same texturing,
 * through the same CLUT. The texture page is not compared: a font's glyphs
 * are spread over several pages, so one line of text steps through three or
 * four of them, and keying on the page would cut the line into single
 * glyphs. The page is part of each entry's content key, so it still
 * separates the run's members.
 * @param a Earlier entry in feed order.
 * @param b The entry after it.
 * @return 1 when they join, else 0. */
static int carry_run_joins(const scene_tri_t* a, const scene_tri_t* b) {
    return a->category == b->category && a->textured == b->textured &&
           a->clut_x == b->clut_x && a->clut_y == b->clut_y;
}

/** @brief Partition a capture into runs of adjacent joinable entries and total each run.
 *
 * A new run opens at entry 0 and wherever carry_run_joins refuses the pair
 * of adjacent entries. Each run records its first entry, length, order-
 * independent content signature (the sum of the entries' hashed keys) and
 * the mean of all its vertex positions.
 * @param tris Capture entries, at most the entries carry_scratch_fit sized.
 * @param key Content keys of the entries.
 * @param n Entry count.
 * @param r Receives the runs. */
static void carry_runs_build(const scene_tri_t* tris, const uint32_t* key, int n,
                             carry_runs_t* r) {
    r->n = 0;
    for (int t = 0; t < n; t++) {
        if (t == 0 || !carry_run_joins(&tris[t - 1], &tris[t])) {
            int s = r->n++;
            r->lo[s] = t; r->len[s] = 0; r->sig[s] = 0u;
            r->cx[s] = 0.0f; r->cy[s] = 0.0f; r->taken[s] = 0;
        }
        int s = r->n - 1;
        r->of[t] = s;
        r->len[s]++;
        r->sig[s] += carry_hash(2166136261u, key[t]);   /* summed: order-independent */
        for (int k = 0; k < 3; k++) {
            r->cx[s] += tris[t].v[k].sx;
            r->cy[s] += tris[t].v[k].sy;
        }
    }
    for (int s = 0; s < r->n; s++) {
        float m = 3.0f * (float)r->len[s];
        r->cx[s] /= m; r->cy[s] /= m;
    }
}

/** @brief Find the content partner of a current run: the nearest previous run of its length and content multiset.
 *
 * The partner's centroid lies inside CARRY_MOVE_MAX of the current run's. A
 * nearest run that another current run has already claimed yields -1 rather
 * than the next one out: a body emitted twice in one capture would otherwise
 * send its second copy to a partner elsewhere and sweep it across the screen,
 * while the first copy already draws where it belongs.
 * @param pr Runs of the previous capture.
 * @param cr Runs of the current capture.
 * @param ci Index of the current run.
 * @return The previous run's index, or -1. */
static int carry_run_partner(const carry_runs_t* pr, const carry_runs_t* cr, int ci) {
    int best = -1;
    float bd = CARRY_MOVE_MAX;
    for (int q = 0; q < pr->n; q++) {
        if (pr->len[q] != cr->len[ci] || pr->sig[q] != cr->sig[ci]) continue;
        float dx = cr->cx[ci] - pr->cx[q], dy = cr->cy[ci] - pr->cy[q];
        float d = sqrtf(dx * dx + dy * dy);
        if (d < bd) { bd = d; best = q; }
    }
    return (best >= 0 && pr->taken[best]) ? -1 : best;
}

/** @brief Return whether one translation carries every vertex of a previous span onto its ordinal partner in a current span.
 *
 * Each vertex must land within CARRY_RIGID_TOL of its partner.
 * @param prev Previous capture.
 * @param plo First entry of the previous span.
 * @param curr Current capture.
 * @param clo First entry of the current span.
 * @param len Entries in each span.
 * @param dx Translation x, px.
 * @param dy Translation y, px.
 * @return 1 when every vertex agrees, else 0. */
static int carry_run_rigid(const scene_tri_t* prev, int plo,
                           const scene_tri_t* curr, int clo, int len,
                           float dx, float dy) {
    for (int k = 0; k < len; k++)
        for (int j = 0; j < 3; j++) {
            float ex = curr[clo + k].v[j].sx - prev[plo + k].v[j].sx - dx;
            float ey = curr[clo + k].v[j].sy - prev[plo + k].v[j].sy - dy;
            if (ex * ex + ey * ey > CARRY_RIGID_TOL * CARRY_RIGID_TOL) return 0;
        }
    return 1;
}

/** @brief Compute the mean of an entry's three vertex displacements from its ordinal partner.
 *
 * @param p Previous entry.
 * @param c Current entry.
 * @param dx Receives the mean x displacement, c minus p.
 * @param dy Receives the mean y displacement, c minus p. */
static void carry_entry_delta(const scene_tri_t* p, const scene_tri_t* c,
                              float* dx, float* dy) {
    float sx = 0.0f, sy = 0.0f;
    for (int j = 0; j < 3; j++) {
        sx += c->v[j].sx - p->v[j].sx;
        sy += c->v[j].sy - p->v[j].sy;
    }
    *dx = sx / 3.0f; *dy = sy / 3.0f;
}

/** @brief Return whether a span of ordinal pairs is contested: one of its current entries has a previous entry of its own shape nearer than its ordinal partner.
 *
 * The ordinal pairing of a run assumes the run's members keep their order
 * from tick to tick. A run that inserts or drops an entry in the middle (a
 * sprite whose frame straddles a texture page is emitted as two quads, so
 * the split moves along a row of sprites animating out of phase) shifts
 * every later ordinal onto the neighbouring sprite, and the shifted members
 * agree on one translation, the row's pitch. The sprite itself is then the
 * nearer same-shape entry (nr_carry_nearer_twin), standing where it stood, and
 * the nearer entry names the partner, the rule carry_run_pick applies to
 * whole runs.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param plo First previous entry of the span.
 * @param curr Current capture.
 * @param clo First current entry of the span.
 * @param len Entries in the span.
 * @return 1 when contested, else 0. */
static int carry_span_contested(const scene_tri_t* prev, int prev_n, int plo,
                                const scene_tri_t* curr, int clo, int len) {
    for (int i = 0; i < len; i++)
        if (nr_carry_nearer_twin(prev, prev_n, &curr[clo + i], plo + i)) return 1;
    return 0;
}

/** @brief Pair an ordinal-paired run that no single translation carries, span by span.
 *
 * The run is partitioned into maximal contiguous spans whose every vertex
 * displaces by the span's own translation within CARRY_RIGID_TOL, and each
 * span is paired whole by ordinal and marked anchored. A span's translation
 * is the mean vertex displacement of its first ordinal pair, and every later
 * member is admitted only against that same translation, so a span is one
 * displacement by construction. An entry whose own three vertices disagree
 * with their mean opens no span and joins none: it takes no pairing and
 * falls through to the occupancy and single-entry passes. A body carried by
 * one translation gives all its members the same displacement and lands in
 * one span, so two members of one contiguous body never take different
 * treatment, while a body sharing a run with a body that moves differently
 * keeps its own glide instead of both snapping.
 *
 * A span that a nearer previous entry contests takes no pairing either
 * (carry_span_contested): its members fall through to the occupancy pass.
 *
 * carry_pair_runs calls this only after the whole-run test has failed, so a
 * run carried by one translation reaches none of this code.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param plo First entry of the previous run.
 * @param curr Current capture.
 * @param clo First entry of the current run.
 * @param len Entries in each run.
 * @param mt Match under construction; match, prev_taken and anchored are written.
 * @param segs Incremented once per span carried.
 * @return The number of entries paired. */
static int carry_pair_run_segments(const scene_tri_t* prev, int prev_n, int plo,
                                   const scene_tri_t* curr, int clo, int len,
                                   carry_match_t* mt, int* segs) {
    int paired = 0;
    for (int k = 0; k < len; ) {
        float dx, dy;
        carry_entry_delta(&prev[plo + k], &curr[clo + k], &dx, &dy);
        if (!carry_run_rigid(prev, plo + k, curr, clo + k, 1, dx, dy)) { k++; continue; }
        int e = k + 1;
        while (e < len && carry_run_rigid(prev, plo + e, curr, clo + e, 1, dx, dy)) e++;
        if (carry_span_contested(prev, prev_n, plo + k, curr, clo + k, e - k)) { k = e; continue; }
        for (int i = k; i < e; i++) {
            mt->match[clo + i] = plo + i;
            mt->prev_taken[plo + i] = 1;
            mt->anchored[clo + i] = 1;
        }
        paired += e - k;
        (*segs)++;
        k = e;
    }
    return paired;
}

/** @brief Find a current run's body by geometry alone: the unclaimed previous run one translation carries onto it, displaced least.
 *
 * The candidates are the unclaimed previous runs of the current run's layer,
 * texturing and length that carry onto it by one translation
 * (carry_run_rigid under their centroid displacement) inside CARRY_MOVE_MAX.
 *
 * Content alone misnames a body whose sprites animate out of phase: a row of
 * spinning eggs, each one frame behind its neighbour, hands each egg's frame to
 * its neighbour every tick, so the same-multiset partner is the neighbour one
 * egg-width away and every egg would slide one period sideways, whether the row
 * stands still or rises. The frame can live in the CLUT as well as the texture
 * coordinates, so the CLUT is no part of this match. The run of the same shape
 * nearest by a rigid translation is the row itself: a row that stands still is
 * displaced by zero, a row that rises by its rise, and both are nearer than one
 * period.
 * @param prev Previous capture.
 * @param pr Runs of the previous capture.
 * @param curr Current capture.
 * @param cr Runs of the current capture.
 * @param ci Index of the current run.
 * @param out_d Receives the chosen run's centroid displacement, or
 *        CARRY_MOVE_MAX when none qualifies.
 * @param out_unique Receives 0 when a second candidate lies within
 *        CARRY_RIGID_TOL of the chosen one's displacement, since two equally
 *        near bodies name neither; else 1 when a run was chosen.
 * @return The previous run's index, or -1. */
static int carry_run_body(const scene_tri_t* prev, const carry_runs_t* pr,
                          const scene_tri_t* curr, const carry_runs_t* cr, int ci,
                          float* out_d, int* out_unique) {
    const scene_tri_t* c0 = &curr[cr->lo[ci]];
    int best = -1;
    float bd = CARRY_MOVE_MAX, second = CARRY_MOVE_MAX;
    for (int q = 0; q < pr->n; q++) {
        const scene_tri_t* p0 = &prev[pr->lo[q]];
        if (pr->taken[q] || pr->len[q] != cr->len[ci] ||
            p0->category != c0->category || p0->textured != c0->textured) continue;
        float dx = cr->cx[ci] - pr->cx[q], dy = cr->cy[ci] - pr->cy[q];
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= second) continue;
        if (!carry_run_rigid(prev, pr->lo[q], curr, cr->lo[ci], cr->len[ci], dx, dy)) continue;
        if (d < bd) { second = bd; bd = d; best = q; }
        else second = d;
    }
    *out_d = bd;
    *out_unique = best >= 0 && second - bd > CARRY_RIGID_TOL;
    return best;
}

/** @brief Return the smaller side of a current run's screen bounding box.
 *
 * @param curr Current capture.
 * @param cr Runs of the current capture.
 * @param ci Index of the run.
 * @return min(width, height) of the box over every vertex of the run, px. */
static float carry_run_extent(const scene_tri_t* curr, const carry_runs_t* cr, int ci) {
    const scene_tri_t* t0 = &curr[cr->lo[ci]];
    float x0 = t0->v[0].sx, x1 = x0, y0 = t0->v[0].sy, y1 = y0;
    for (int t = cr->lo[ci]; t < cr->lo[ci] + cr->len[ci]; t++)
        for (int k = 0; k < 3; k++) {
            x0 = fminf(x0, curr[t].v[k].sx); x1 = fmaxf(x1, curr[t].v[k].sx);
            y0 = fminf(y0, curr[t].v[k].sy); y1 = fmaxf(y1, curr[t].v[k].sy);
        }
    return fminf(x1 - x0, y1 - y0);
}

enum { CARRY_PICK_SNAP = 0, CARRY_PICK_BODY, CARRY_PICK_CONTENT };

/** @brief Decide how the run pass carries a current run: by its geometric body, by its content partner, or not at all.
 *
 * The geometric body (carry_run_body) is taken when it is unique and either
 * is the content partner or lies nearer than the run's own smaller side: two
 * sprites of one shape that close overlap, so the
 * nearer one is the sprite itself, whatever frame it shows. A body farther than
 * that with a different frame is some other sprite (an inventory egg above the
 * HUD row the moment the row appears), and does not name the run. The content
 * partner is taken only when no body, tied or not, lies as near as it: a row
 * whose layout jumps (eggs stacked two to a slot spread to one each) holds the
 * same frame one slot over at the same distance as the stacked twin, and the
 * pairing is a guess. Every other case snaps.
 * @param prev Previous capture.
 * @param pr Runs of the previous capture.
 * @param curr Current capture.
 * @param cr Runs of the current capture.
 * @param ci Index of the current run.
 * @param q The run's content partner (carry_run_partner), or -1.
 * @param out Receives the previous run for CARRY_PICK_BODY; untouched otherwise.
 * @return CARRY_PICK_BODY, CARRY_PICK_CONTENT (carry by @p q) or CARRY_PICK_SNAP. */
static int carry_run_pick(const scene_tri_t* prev, const carry_runs_t* pr,
                          const scene_tri_t* curr, const carry_runs_t* cr, int ci,
                          int q, int* out) {
    float gd, dq = CARRY_MOVE_MAX;
    int unique;
    const int g = carry_run_body(prev, pr, curr, cr, ci, &gd, &unique);
    if (q >= 0) dq = hypotf(cr->cx[ci] - pr->cx[q], cr->cy[ci] - pr->cy[q]);
    if (g >= 0 && unique && (g == q || gd <= carry_run_extent(curr, cr, ci))) {
        *out = g;
        return CARRY_PICK_BODY;
    }
    if (q < 0 || (g >= 0 && gd <= dq + CARRY_RIGID_TOL)) return CARRY_PICK_SNAP;
    return CARRY_PICK_CONTENT;
}

/** @brief Pair a current run with a previous run by ordinal, whole.
 *
 * Marks the previous run taken, and each pair's previous entry taken and
 * current entry anchored.
 * @param pr Runs of the previous capture; taken[q] is set.
 * @param q Index of the previous run.
 * @param cr Runs of the current capture.
 * @param ci Index of the current run.
 * @param mt Match under construction.
 * @return The number of entries paired, the run's length. */
static int carry_take_run(carry_runs_t* pr, int q, const carry_runs_t* cr, int ci,
                          carry_match_t* mt) {
    pr->taken[q] = 1;
    for (int k = 0; k < cr->len[ci]; k++) {
        mt->match[cr->lo[ci] + k] = pr->lo[q] + k;
        mt->prev_taken[pr->lo[q] + k] = 1;
        mt->anchored[cr->lo[ci] + k] = 1;
    }
    return cr->len[ci];
}

/** @brief Run the rigid-run pass, pairing each multi-entry current run whole with the previous run carry_run_pick names.
 *
 * The named run is the current run's geometric body, or its content partner
 * when one translation carries it. A run for which none is named takes no
 * pairing and every one of its entries falls through to the occupancy and
 * single-entry passes; a content partner whose entries displace by more than
 * one amount goes to the segment pass (carry_pair_run_segments), and only
 * the entries of it that no span carried fall through. Single-entry runs are
 * skipped.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param pr Runs of the previous capture; taken is written.
 * @param curr Current capture.
 * @param cr Runs of the current capture.
 * @param mt Match under construction.
 * @param st Receives the pass's run tallies for the census.
 * @return The number of entries paired. */
static int carry_pair_runs(const scene_tri_t* prev, int prev_n, carry_runs_t* pr,   /* pr->taken is written */
                           const scene_tri_t* curr, const carry_runs_t* cr,
                           carry_match_t* mt, carry_run_stats_t* st) {
    int paired = 0;
    st->runs = cr->n; st->lerped = 0; st->disagree = 0;
    st->segmented = 0; st->segs = 0;
    for (int i = 0; i < cr->n; i++) {
        int len = cr->len[i];
        if (len < 2) continue;
        int q = carry_run_partner(pr, cr, i), g = -1;
        int pick = carry_run_pick(prev, pr, curr, cr, i, q, &g);
        if (pick == CARRY_PICK_BODY) {
            paired += carry_take_run(pr, g, cr, i, mt); st->lerped++;
            continue;
        }
        if (pick == CARRY_PICK_SNAP) continue;
        float dx = cr->cx[i] - pr->cx[q], dy = cr->cy[i] - pr->cy[q];
        if (!carry_run_rigid(prev, pr->lo[q], curr, cr->lo[i], len, dx, dy)) {
            int segs = 0;
            int got = carry_pair_run_segments(prev, prev_n, pr->lo[q], curr, cr->lo[i], len,
                                              mt, &segs);
            if (got == 0) { st->disagree++; continue; }
            pr->taken[q] = 1;
            paired += got; st->segmented++; st->segs += segs;
            continue;
        }
        paired += carry_take_run(pr, q, cr, i, mt); st->lerped++;
    }
    return paired;
}

/** @brief Claim the unclaimed previous entry of a current entry's layer and texturing standing on its slot.
 *
 * A previous entry stands on the slot when every vertex lies within 0.5 px
 * of the current entry's; the 3x3 block of occupancy buckets around the
 * first vertex's cell is probed. *occupied is set when the slot was occupied
 * at all, claimed or not: the same element emitted twice in one capture
 * leaves the second copy occupied and unmatched, which holds it still rather
 * than letting the content pass sweep it to a partner elsewhere.
 * @param m Previous capture's key map.
 * @param prev Previous capture.
 * @param curr Current entry.
 * @param prev_taken Per previous entry claim flags; the claimed entry's is set.
 * @param occupied Set to 1 when any previous entry stands on the slot.
 * @return The claimed previous entry's index, or -1. */
static int carry_slot_take(const carry_key_map_t* m, const scene_tri_t* prev,
                           const scene_tri_t* curr, int8_t* prev_taken,
                           int8_t* occupied) {
    for (int c = 0; c < 9; c++) {
        uint32_t b = carry_pos_slot_of(curr, c % 3 - 1, c / 3 - 1);
        for (int j = m->phead[b]; j >= 0; j = m->pnext[j]) {
            if (prev[j].category != curr->category ||
                prev[j].textured != curr->textured) continue;
            if (nr_tri_pos_dist(&prev[j], curr) > 0.5f) continue;
            *occupied = 1;
            if (prev_taken[j]) continue;
            prev_taken[j] = 1;
            return j;
        }
    }
    return -1;
}

/** @brief Run the occupancy pass, pairing each entry no run took with the previous entry of its layer standing on its slot.
 *
 * Writes occupied for every current entry and marks each pair anchored.
 * @param m Previous capture's key map.
 * @param prev Previous capture.
 * @param curr Current capture.
 * @param curr_n Current entry count.
 * @param mt Match under construction.
 * @return The number of entries paired. */
static int carry_pair_occupancy(const carry_key_map_t* m, const scene_tri_t* prev,
                                const scene_tri_t* curr, int curr_n,
                                carry_match_t* mt) {
    int paired = 0;
    for (int t = 0; t < curr_n; t++) {
        mt->occupied[t] = 0;
        if (mt->match[t] >= 0) continue;
        mt->match[t] = carry_slot_take(m, prev, &curr[t], mt->prev_taken,
                                       &mt->occupied[t]);
        if (mt->match[t] >= 0) { mt->anchored[t] = 1; paired++; }
    }
    return paired;
}

/** @brief Run the single-entry pass, pairing each unmatched lone entry on an empty slot with the previous sole holder of its content key.
 *
 * An entry qualifies when it is a whole run on its own, stands on an empty
 * slot, and its key is held once in the current capture; its partner is the
 * previous capture's sole holder of the key, unclaimed and inside
 * CARRY_MOVE_MAX. This is where a lone 2D element that slid is matched; a
 * key held more than once on either side pairs nothing. The pass then writes
 * ambig for every current entry: its key is held more than once in the
 * current capture, or its partner's key more than once in the previous one.
 * @param m Previous capture's key map.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param curr Current capture.
 * @param curr_n Current entry count.
 * @param cr Runs of the current capture.
 * @param mt Match under construction.
 * @return The number of entries paired. */
static int carry_pair_content(const carry_key_map_t* m,
                              const scene_tri_t* prev, int prev_n,
                              const scene_tri_t* curr, int curr_n,
                              const carry_runs_t* cr, carry_match_t* mt) {
    uint16_t* pcount = s_carry.pcount;
    uint16_t* ccount = s_carry.ccount;
    carry_key_counts(m->key, prev_n, pcount);
    carry_key_counts(mt->ckey, curr_n, ccount);
    int paired = 0;
    for (int t = 0; t < curr_n; t++) {
        if (mt->match[t] >= 0 || mt->occupied[t]) continue;
        if (cr->len[cr->of[t]] != 1 || ccount[t] != 1) continue;
        for (int j = m->head[mt->ckey[t] & (CARRY_KEY_SLOTS - 1)]; j >= 0; j = m->next[j]) {
            if (m->key[j] != mt->ckey[t] || pcount[j] != 1) continue;
            if (mt->prev_taken[j]) break;   /* the one holder of the key is claimed */
            if (nr_tri_pos_dist(&prev[j], &curr[t]) > CARRY_MOVE_MAX) break;
            mt->match[t] = j; mt->prev_taken[j] = 1; paired++;
            break;
        }
    }
    for (int t = 0; t < curr_n; t++)
        mt->ambig[t] = (int8_t)(ccount[t] != 1 ||
                                (mt->match[t] >= 0 && pcount[mt->match[t]] != 1));
    return paired;
}

/** @brief Return whether a carry entry belongs to a framebuffer copy: a stored snapshot image, a draw buffer's texels or a border drawn with them.
 *
 * @param t Entry.
 * @return 1 for a snapshot entry or an entry with a framebuffer cell key, else 0. */
static int carry_fb_entry(const scene_tri_t* t) {
    return t->bpp == OPENPETE_FB_SNAPSHOT_BPP || t->fb_cell != 0;
}

/** @brief Return whether two framebuffer-copy entries sample the same cell of the same image.
 *
 * Two snapshot entries agree on the snapshot index and the three vertices'
 * rect texel coordinates: the coordinates name the cell of the copied
 * image, which a shrinking or moving copy keeps from tick to tick while its
 * screen box changes size. Two entries that sample a draw buffer through the
 * VRAM path, or two borders drawn around such a copy, agree on the cell key
 * the feeder stamped (scene_tri_t::fb_cell: from the primitive's own texture
 * page and coordinates, or from a border's emission order), on the layer
 * and on the STP half; a cell's fed coordinates are adjusted to the screen
 * box and differ between ticks.
 * @param a One entry.
 * @param b The other.
 * @return 1 when both sample one cell, else 0. */
static int carry_snapshot_same_cell(const scene_tri_t* a, const scene_tri_t* b) {
    if (a->fb_cell || b->fb_cell)
        return a->fb_cell == b->fb_cell && a->category == b->category &&
               a->stp_sel == b->stp_sel;
    if (a->bpp != OPENPETE_FB_SNAPSHOT_BPP || b->bpp != OPENPETE_FB_SNAPSHOT_BPP) return 0;
    if (a->tpage_x != b->tpage_x || a->category != b->category) return 0;
    for (int k = 0; k < 3; k++)
        if (a->v[k].u != b->v[k].u || a->v[k].v != b->v[k].v) return 0;
    return 1;
}

/** @brief Run the snapshot pass, pairing each unmatched framebuffer-copy entry with the previous entry of its image cell.
 *
 * A copied image is drawn as quads whose texels stay fixed while their
 * screen box scales (the game shrinking a frozen frame into a window, or
 * growing a draw buffer's frame back to full size), so the content key,
 * which holds the box size, never matches across ticks. The cell
 * identifies it instead (carry_snapshot_same_cell);
 * the first unclaimed previous holder within CARRY_MOVE_MAX of every vertex
 * is taken, and the per-vertex lerp then scales the box with the image held.
 * The bound is scaled by the widescreen factor, since a framebuffer copy is
 * placed in the widened frame and its x moves that much farther per tick.
 * The pair is anchored.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param curr Current capture.
 * @param curr_n Current entry count.
 * @param mt Match under construction.
 * @return The number of entries paired. */
static int carry_pair_snapshot(const scene_tri_t* prev, int prev_n,
                               const scene_tri_t* curr, int curr_n, carry_match_t* mt) {
    int paired = 0;
    const float bound = CARRY_MOVE_MAX * openpete_native_widescreen_factor();
    for (int t = 0; t < curr_n; t++) {
        if (mt->match[t] >= 0 || !carry_fb_entry(&curr[t])) continue;
        for (int j = 0; j < prev_n; j++) {
            if (mt->prev_taken[j] || !carry_snapshot_same_cell(&prev[j], &curr[t])) continue;
            if (nr_tri_pos_dist(&prev[j], &curr[t]) > bound) continue;
            mt->match[t] = j; mt->prev_taken[j] = 1; mt->anchored[t] = 1; paired++;
            break;
        }
    }
    return paired;
}

/** @brief Match one capture against the previous one through the rigid-run, occupancy, single-entry and snapshot passes.
 *
 * Resets the match, computes the current content keys into mt->ckey, builds
 * both captures' runs, then runs the four passes in that order.
 * @param m Previous capture's key map, built by carry_map_build.
 * @param prev Previous capture.
 * @param prev_n Previous entry count.
 * @param curr Current capture.
 * @param curr_n Current entry count.
 * @param mt Receives the match.
 * @param st Receives the rigid-run pass's tallies.
 * @return The number of entries paired. */
static int carry_pair_all(const carry_key_map_t* m,
                          const scene_tri_t* prev, int prev_n,
                          const scene_tri_t* curr, int curr_n,
                          carry_match_t* mt, carry_run_stats_t* st) {
    carry_runs_t* prun = &s_carry.prun;
    carry_runs_t* crun = &s_carry.crun;
    for (int j = 0; j < prev_n; j++) mt->prev_taken[j] = 0;
    for (int t = 0; t < curr_n; t++) { mt->match[t] = -1; mt->anchored[t] = 0; }
    carry_keys_build(curr, curr_n, mt->ckey);
    carry_runs_build(prev, m->key, prev_n, prun);
    carry_runs_build(curr, mt->ckey, curr_n, crun);
    int paired = carry_pair_runs(prev, prev_n, prun, curr, crun, mt, st);
    paired += carry_pair_occupancy(m, prev, curr, curr_n, mt);
    paired += carry_pair_content(m, prev, prev_n, curr, curr_n, crun, mt);
    return paired + carry_pair_snapshot(prev, prev_n, curr, curr_n, mt);
}

const carry_match_t* nr_carry_match_captures(const scene_tri_t* prev, int prev_n,
                                             const scene_tri_t* curr, int curr_n,
                                             carry_run_stats_t* st, int* paired) {
    *paired = 0;
    if (!carry_scratch_fit(prev_n > curr_n ? prev_n : curr_n)) return NULL;
    carry_map_build(&s_carry.map, prev, prev_n);
    *paired = carry_pair_all(&s_carry.map, prev, prev_n, curr, curr_n, &s_carry.mt, st);
    return &s_carry.mt;
}

int nr_carry_nearer_twin(const scene_tri_t* prev, int prev_n,
                         const scene_tri_t* curr, int self) {
    const float d0 = nr_tri_pos_dist(&prev[self], curr);
    for (int j = 0; j < prev_n; j++) {
        if (j == self || prev[j].category != curr->category ||
            prev[j].textured != curr->textured) continue;
        int same_shape = 1;
        for (int k = 1; k < 3 && same_shape; k++) {
            float ex = (prev[j].v[k].sx - prev[j].v[0].sx) - (curr->v[k].sx - curr->v[0].sx);
            float ey = (prev[j].v[k].sy - prev[j].v[0].sy) - (curr->v[k].sy - curr->v[0].sy);
            same_shape = ex * ex + ey * ey <= 0.25f;
        }
        if (same_shape && nr_tri_pos_dist(&prev[j], curr) + 0.5f < d0) return 1;
    }
    return 0;
}
