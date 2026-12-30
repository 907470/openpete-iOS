/* tests/unit/texture_pack_game_dir_test.c - the default texture pack folders
 * are read per game, and sprite-form pack files serve by the texels of their
 * box.
 *
 * A symbolic file name (`ui_atlas.png`) names a game layer's
 * texture_pack_annotate asset, and Spyro 2 and Spyro 3 both name their title
 * atlas `ui_atlas`, so the default folder `assets/textures` is read as its
 * `<game id>/` subfolder, and the folder's own files are read on Spyro 1
 * only (its packs predate the subfolders).
 *
 * texture_pack.c is compiled into this TU so its static scan runs over a
 * scratch data directory holding `assets/textures/ui_atlas.png` and
 * `assets/textures/title_ui.png` (the shared folder),
 * `assets/textures/spyro-1/title_ui.png` and
 * `assets/textures/spyro-3/hud.png`. The scan reads file names only; no
 * image is decoded (OPENPETE_TEXPACK_PREFETCH is set to "0", and
 * OPENPETE_TEXPACK_DIR is unset so the default folders are read).
 *
 * Pass: spyro-3 admits hud alone; spyro-2 and no registered game admit
 * nothing; spyro-1 admits ui_atlas and both title_ui files, the per-game one
 * last so it wins the tie; --texpack-dir naming the shared folder admits its
 * two files on spyro-3, read as given.
 *
 * Sprite cases (sprite_cases): synthetic 4 bpp uploads land in stub VRAM
 * images (the PsyX mirror, the model and the composed image) and in the
 * registry; pack files are named in the test from the texels it wrote, with
 * the hash computed here, not by texture_pack.c. Covered: the name parser;
 * one sprite file serving two uploads with different thash; a composed
 * image that lags the registry failing, re-hashed once per version, then
 * serving after the version steps; the block form winning at the same box
 * and source; a later-source sprite file beating an earlier-source block
 * file; uploads with equal box, palette and depth and different texels not
 * cross-served; a box off the halfword grid; a MoveImage copy, and a failed
 * copy that does not block its twin; the query box with dropped axes and the
 * contest's joined-box ranking; a mirror that fails the check then passes
 * after the generation steps; block-only ranking outside the 2D feed; the
 * dump's sprite names and index.tsv rows across uploads and sessions; the
 * dump leaving an edited file alone (case_dump_edited); one
 * end-to-end match counted as a sprite serve in the served census.
 *
 * Pause cases (case_pause): the uploads Spyro 1 and Spyro 2 make over a
 * level's 512x256 texture block when a pause opens and closes. The part of
 * the block the pause leaves alone keeps its identity, the whole block has
 * it back after the bytes return, bytes that differ in one texel give
 * nothing back, and the state section carries a block overwritten in part. */
#include "../../core/host/texture_pack.c"

/* Stub VRAM images: the PsyX mirror, the model and the composed image, and
 * the view the calling thread reads (1 = composed, as a present thread). */
static uint16_t s_mirror[OPENPETE_VRAM_W * OPENPETE_VRAM_H];
static uint16_t s_model[OPENPETE_VRAM_W * OPENPETE_VRAM_H];
static uint16_t s_comp[OPENPETE_VRAM_W * OPENPETE_VRAM_H];
static int      s_bound;
static uint32_t s_comp_ver;

/** @brief PsyCross stub: the mirror's size. */
unsigned int PsyX_VRAM_GetSize(void) { return (unsigned)sizeof s_mirror; }
/** @brief PsyCross stub: copies the mirror. */
int PsyX_VRAM_Snapshot(void *dst, unsigned int dst_size) {
    if (dst_size != sizeof s_mirror) return -1;
    memcpy(dst, s_mirror, sizeof s_mirror);
    return 0;
}
static int s_reads;   /* GR_ReadVRAM calls */
/** @brief PsyCross stub: copies a rect of the mirror tightly and counts the call. */
void GR_ReadVRAM(unsigned short *dst, int x, int y, int dst_w, int dst_h) {
    s_reads++;
    for (int r = 0; r < dst_h; r++)
        memcpy(dst + (size_t)r * dst_w, s_mirror + (size_t)(y + r) * OPENPETE_VRAM_W + x, (size_t)dst_w * 2);
}

/* Stub mod roots: s_mod_root[i] is the asset root of mod "m<i>", enabled. */
static char s_mod_root[2][700];
static int  s_mod_n;
/** @brief Mod registry stub: mods "m0" and "m1" are enabled. */
int openpete_mods_is_enabled(const char *id) { return id && id[0] == 'm'; }
/** @brief Mod registry stub: the toggle epoch never moves. */
unsigned openpete_mods_toggle_epoch(void) { return 0; }
/** @brief Mod registry stub: the roots set by the current case. */
int openpete_mods_asset_root_count(void) { return s_mod_n; }
/** @brief Mod registry stub: every root set by the case serves. */
int openpete_mods_asset_root_serves(int i) { return i >= 0 && i < s_mod_n; }
/** @brief Mod registry stub: root i, owned by mod "m<i>". */
const char *openpete_mods_asset_root(int i, const char **owner) {
    static const char *const ids[2] = { "m0", "m1" };
    if (i < 0 || i >= s_mod_n || i >= 2) { if (owner) *owner = NULL; return NULL; }
    if (owner) *owner = ids[i];
    return s_mod_root[i];
}
/** @brief Profiler stub: off. */
int op_prof_on(void) { return 0; }
/** @brief Profiler stub. */
uint64_t op_prof_now_us(void) { return 0; }
/** @brief Profiler stub. */
int op_prof_intern(const char *name) { (void)name; return -1; }
/** @brief Profiler stub. */
int op_prof_enter(int name_id, unsigned flags) { (void)name_id; (void)flags; return 0; }
/** @brief Profiler stub. */
void op_prof_exit(int token, int name_id, uint64_t us) { (void)token; (void)name_id; (void)us; }
/** @brief Crash handler stub. */
void openpete_crash_thread_attach(void) {}
/** @brief Discontinuity registry stub. */
int openpete_on_guest_discontinuity(openpete_discontinuity_fn fn) { (void)fn; return 0; }
/** @brief Native VRAM stub: the composed image when bound, else the model. */
const uint16_t *openpete_vram_read(void) { return s_bound ? s_comp : s_model; }
/** @brief Native VRAM stub: the bound view and the composed image's version. */
int openpete_vram_read_view(uint32_t *version) { *version = s_bound ? s_comp_ver : 0u; return s_bound; }
/** @brief Encoder stub: "png", the size and the pixels, so equal images give equal files. */
unsigned char *openpete_encode_png_rgba(const void *pixels, int w, int h, int *len) {
    const int n = w * h * 4;
    unsigned char *p = (unsigned char *)malloc((size_t)n + 5);
    *len = p ? n + 5 : 0;
    if (!p) return NULL;
    memcpy(p, "png", 3);
    p[3] = (unsigned char)w; p[4] = (unsigned char)h;
    memcpy(p + 5, pixels, (size_t)n);
    return p;
}
/** @brief Decoder stub: a 1x1 opaque image for any path. */
stbi_uc *stbi_load(char const *filename, int *x, int *y, int *comp, int req) {
    (void)filename; (void)req;
    stbi_uc *p = (stbi_uc *)malloc(4);
    if (p) { memset(p, 255, 4); *x = 1; *y = 1; *comp = 4; }
    return p;
}
/** @brief Decoder stub. */
void stbi_image_free(void *p) { free(p); }

/* The scratch data directory and the game the stubs report. */
static char        s_data[512];
static const char *s_game = "";

/** @brief Paths stub: `<scratch>/<leaf>`.
 * @param leaf The leaf under the data directory.
 * @param out Receives the path.
 * @param cap Capacity of out.
 * @param create Ignored.
 * @return 0, or -1 when the path does not fit. */
int openpete_paths_data_dir(const char *leaf, char *out, size_t cap, int create) {
    (void)create;
    return snprintf(out, cap, "%s/%s", s_data, leaf) < (int)cap ? 0 : -1;
}
/** @brief Game identity stub: the game the current case runs.
 * @return The game id; "" for no registered game. */
const char *game_get_id(void) { return s_game; }

/** @brief Make directory path, accepting one that exists. */
static void make_dir(const char *path) {
    if (!SDL_CreateDirectory(path)) { fprintf(stderr, "cannot make %s: %s\n", path, SDL_GetError()); exit(2); }
}

/** @brief Create an empty file at path. */
static void touch(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); exit(2); }
    fclose(f);
}

/** @brief Return the index of the last pack entry with symbolic name name, or -1. */
static int last_entry(const char *name) {
    int hit = -1;
    for (int i = 0; i < pack_count(); i++)
        if (pack_at(i)->symbolic && strcmp(pack_at(i)->name, name) == 0) hit = i;
    return hit;
}

/** @brief Count the pack entries with symbolic name name. */
static int count_entry(const char *name) {
    int n = 0;
    for (int i = 0; i < pack_count(); i++)
        if (pack_at(i)->symbolic && strcmp(pack_at(i)->name, name) == 0) n++;
    return n;
}

/** @brief Rescan as game and check the admitted entries.
 * @param tag The case name for failure lines.
 * @param game The game id the stub reports.
 * @param want_n The expected entry count.
 * @param want Names that must be present, NULL-terminated, or NULL.
 * @param absent A name that must be absent, or NULL.
 * @return The number of failed checks. */
static int check_case(const char *tag, const char *game, int want_n,
                      const char *const *want, const char *absent) {
    int fail = 0;
    s_game = game;
    tp_repl_scan();
    if (pack_count() != want_n) {
        fprintf(stderr, "FAIL %s: %d entries, want %d\n", tag, pack_count(), want_n);
        fail++;
    }
    for (; want && *want; want++)
        if (last_entry(*want) < 0) { fprintf(stderr, "FAIL %s: %s not admitted\n", tag, *want); fail++; }
    if (absent && last_entry(absent) >= 0) {
        fprintf(stderr, "FAIL %s: %s admitted from the shared folder\n", tag, absent);
        fail++;
    }
    return fail;
}

/* ---- sprite-form cases -------------------------------------------------- */

static int s_fail, s_checks;
/** @brief Count a check, and count and report it when it fails. */
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { fprintf(stderr, "FAIL "); fprintf(stderr, __VA_ARGS__); \
                                             fputc('\n', stderr); s_fail++; } } while (0)

/* The synthetic upload: 16 halfwords (64 texels at 4 bpp) by 16 rows, and
 * the CLUT row every case draws with. */
#define UPW 16
#define UPH 16
#define UPX 512
#define UPY 256
#define CLX 0
#define CLY 480
static uint16_t s_up[UPH][UPW];
static char s_packdir[700], s_mod_tex[2][720], s_dump[700];

/** @brief Set texel (x, y) of the upload source to a 4-bit index.
 * @param x Texel column.
 * @param y Row.
 * @param idx Index 0..15. */
static void up_set(int x, int y, int idx) {
    uint16_t *w = &s_up[y][x >> 2];
    *w = (uint16_t)((*w & ~(0xFu << (4 * (x & 3)))) | ((unsigned)(idx & 15) << (4 * (x & 3))));
}
/** @brief Return texel (x, y)'s index from the upload source. */
static int up_get(int x, int y) { return (s_up[y][x >> 2] >> (4 * (x & 3))) & 15; }

/** @brief Fill every texel of the upload source from a seed. */
static void up_fill(unsigned seed) {
    for (int y = 0; y < UPH; y++)
        for (int x = 0; x < UPW * 4; x++) up_set(x, y, (int)((seed * 2654435761u + (unsigned)(x * 31 + y * 17) * 40503u) >> 13));
}
/** @brief Paint a box of the upload source with a pattern keyed by seed.
 * @param bx Left texel. @param by Top row. @param bw Width. @param bh Height. @param seed Pattern. */
static void up_paint(int bx, int by, int bw, int bh, int seed) {
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++) up_set(x, y, seed + x * 7 + y * 13);
}

/* Image mask bits for up_load. */
#define IMG_MIRROR 1
#define IMG_MODEL  2
#define IMG_COMP   4
/** @brief Copy the upload source into the masked VRAM images at (x, y), then record the upload in the registry.
 * @param x VRAM halfword column. @param y Row. @param mask IMG_* bits. */
static void up_load(int x, int y, int mask) {
    uint16_t *img[3] = { s_mirror, s_model, s_comp };
    for (int i = 0; i < 3; i++)
        if (mask & (1 << i))
            for (int r = 0; r < UPH; r++) memcpy(img[i] + (size_t)(y + r) * OPENPETE_VRAM_W + x, s_up[r], sizeof s_up[r]);
    texture_pack_on_load(x, y, UPW, UPH, &s_up[0][0], UPW);
}
/** @brief Copy the upload source into one VRAM image at (x, y) without touching the registry. */
static void up_place(uint16_t *img, int x, int y) {
    for (int r = 0; r < UPH; r++) memcpy(img + (size_t)(y + r) * OPENPETE_VRAM_W + x, s_up[r], sizeof s_up[r]);
}

/** @brief Hash a box of the upload source as the sprite form names it: one byte per index, row by row. */
static uint64_t want_chash(int bx, int by, int bw, int bh) {
    uint8_t b[64 * UPH];
    size_t n = 0;
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++) b[n++] = (uint8_t)up_get(x, y);
    return XXH3_64bits(b, n);
}
/** @brief Return the palette hash of the test CLUT row. */
static uint64_t want_phash(void) { return XXH3_64bits(s_model + (size_t)CLY * OPENPETE_VRAM_W + CLX, 32); }

/** @brief Write an empty pack file named in the sprite form for a box of the current upload source.
 * @param dir The source directory. @param bx Left. @param by Top. @param bw Width. @param bh Height.
 * @param name Receives the file name (96 bytes). */
static void put_sprite(const char *dir, int bx, int by, int bw, int bh, char *name) {
    char p[900];
    snprintf(name, 96, "hud-s%016llx-%dx%d+%dx%d-%016llx-4bpp.png", (unsigned long long)want_chash(bx, by, bw, bh),
             bx, by, bw, bh, (unsigned long long)want_phash());
    snprintf(p, sizeof p, "%s/%s", dir, name);
    touch(p);
}
/** @brief Write an empty pack file named in the block form for an upload hash and box.
 * @param dir The source directory. @param thash The upload hash.
 * @param bx Left. @param by Top. @param bw Width. @param bh Height. @param name Receives the file name. */
static void put_block(const char *dir, uint64_t thash, int bx, int by, int bw, int bh, char *name) {
    char p[900];
    snprintf(name, 96, "hud-%016llx-%dx%d+%dx%d-%016llx-4bpp.png", (unsigned long long)thash,
             bx, by, bw, bh, (unsigned long long)want_phash());
    snprintf(p, sizeof p, "%s/%s", dir, name);
    touch(p);
}
/** @brief Remove every file of a directory (flat). */
static void empty_dir(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    char p[1200];
    if (!d) return;
    while ((de = readdir(d)))
        if (de->d_name[0] != '.') { snprintf(p, sizeof p, "%s/%s", dir, de->d_name); remove(p); }
    closedir(d);
}
/** @brief Empty every pack source, then set the mod root count and rescan. */
static void pack_reset(int mods) {
    empty_dir(s_packdir); empty_dir(s_mod_tex[0]); empty_dir(s_mod_tex[1]);
    s_mod_n = mods;
}
/** @brief Rescan the pack sources with mods mod roots. */
static void rescan(int mods) { s_mod_n = mods; tp_repl_scan(); }

/** @brief Return the index of the pack entry whose stored name is name, or -1. */
static int entry_named(const char *name) {
    for (int i = 0; i < pack_count(); i++)
        if (!pack_at(i)->symbolic && strcmp(pack_at(i)->name, name) == 0) return i;
    return -1;
}
/** @brief Resolve a box of the upload whose page origin is (x, UPY).
 * @param x The upload's VRAM column. @param bx Left. @param by Top. @param bw Width. @param bh Height.
 * @param id Receives the identity. @return 1 on a hit. */
static int resolve_at(int x, int bx, int by, int bw, int bh, texture_pack_id *id) {
    return texture_pack_resolve(x, UPY, CLX, CLY, 4, bx, by, bx + bw - 1, by + bh - 1, id);
}
/** @brief Run the containment contest for an identity on the stub thread's current view.
 * @return The winner's index, -1 none, -2 unknown. */
static int pick(const texture_pack_id *id) {
    tp_upload_view v;
    reg_lock();
    tp_view_open(&v, id);
    const int r = tp_pick_contest(id, &v);
    tp_view_close(&v);
    reg_unlock();
    return r;
}
/** @brief Return the composed image's count of upload rect re-hashes. */
static uint64_t composed_rehashes(void) {
    reg_lock();
    const uint64_t n = s_scost[1].rect_n;
    reg_unlock();
    return n;
}
/** @brief Return the guest thread's count of upload rect re-hashes, and through boxes its count of box hashes. */
static uint64_t mirror_rehashes(uint64_t *boxes) {
    reg_lock();
    const uint64_t n = s_scost[0].rect_n;
    *boxes = s_scost[0].box_n;
    reg_unlock();
    return n;
}
/** @brief The contest before the sprite form: smallest containing box, the later pack index on a tie. */
static int pick_block_only_reference(const texture_pack_id *id) {
    int ei = -1; long best = 0;
    for (int i = 0; i < pack_count(); i++) {
        const tp_pack_entry *e = pack_at(i);
        if (e->symbolic || !tp_src_enabled(e->src)) continue;
        if (e->thash != id->thash || e->bpp != id->bpp || e->phash != id->phash) continue;
        if (id->box_x < e->bx || id->box_y < e->by || id->box_x + id->box_w > e->bx + e->bw ||
            id->box_y + id->box_h > e->by + e->bh) continue;
        const long area = (long)e->bw * e->bh;
        if (ei < 0 || area < best || (area == best && i > ei)) { ei = i; best = area; }
    }
    return ei;
}

/** @brief The name parser's sprite, block and symbolic forms. */
static void case_parse(void) {
    tp_pack_entry e;
    const char *a = "hud-s0123456789abcdef-8x4+16x8-fedcba9876543210-4bpp.png";
    tp_parse_name(a, strrchr(a, '.'), &e);
    CHECK(e.sprite && !e.symbolic && e.chash == 0x0123456789abcdefull && e.phash == 0xfedcba9876543210ull &&
          e.bx == 8 && e.by == 4 && e.bw == 16 && e.bh == 8 && e.bpp == 4 && e.thash == 0, "parse: labelled sprite name");
    const char *b = "s0123456789abcdef-8x4+16x8-fedcba9876543210-4bpp.png";
    tp_parse_name(b, strrchr(b, '.'), &e);
    CHECK(e.sprite && e.chash == 0x0123456789abcdefull && e.bw == 16, "parse: label-less sprite name");
    const char *c = "shadow-0123456789abcdef-8x4+16x8-fedcba9876543210-8bpp.png";
    tp_parse_name(c, strrchr(c, '.'), &e);
    CHECK(!e.sprite && !e.symbolic && e.thash == 0x0123456789abcdefull && e.bpp == 8, "parse: block name with an s label");
    const char *d = "hud-S0123456789abcdef-8x4+16x8-fedcba9876543210-4bpp.png";
    tp_parse_name(d, strrchr(d, '.'), &e);
    CHECK(e.symbolic, "parse: upper-case S is not the sprite marker");
}

/** @brief One sprite file serves two uploads; other texels at the box are not served; a box off the halfword grid. */
static void case_serve(void) {
    char spr[96], off[96];
    texture_pack_id id, id2;
    pack_reset(0);
    up_fill(1); up_paint(8, 4, 16, 8, 5); up_load(UPX, UPY, 7);
    put_sprite(s_packdir, 8, 4, 16, 8, spr);
    up_paint(5, 12, 10, 3, 9); up_load(UPX, UPY, 7);
    put_sprite(s_packdir, 5, 12, 10, 3, off);
    rescan(0);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == entry_named(spr), "serve: sprite file at its own box");
    CHECK(resolve_at(UPX, 10, 5, 4, 4, &id2) && pick(&id2) == entry_named(spr), "serve: sprite file contains a sub-box");
    const uint64_t ta = id.thash;
    up_fill(2); up_paint(8, 4, 16, 8, 5); up_load(UPX, UPY, 7);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && id.thash != ta && pick(&id) == entry_named(spr),
          "serve: one sprite file serves a second upload with another thash");
    up_fill(3); up_paint(8, 4, 16, 8, 6); up_load(UPX, UPY, 7);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == -1,
          "serve: other texels at the same box, palette and depth are not served");
    /* Off the grid: texels 4 and 15 of row 12 share halfwords with the box
     * (5..14) and differ between the two uploads. */
    up_fill(4); up_paint(5, 12, 10, 3, 9);
    const int n4 = up_get(4, 12), n15 = up_get(15, 12);
    up_set(4, 12, n4 ^ 1); up_set(15, 12, n15 ^ 1); up_load(UPX, UPY, 7);
    CHECK(resolve_at(UPX, 5, 12, 10, 3, &id) && pick(&id) == entry_named(off),
          "serve: a 4 bpp box off the halfword grid hashes its own texels");
}

/** @brief Precedence: block wins at the same box and source; a later-source sprite beats an earlier block; dropped axes rank by the joined box; block-only packs rank as before. */
static void case_precedence(void) {
    char spr[96], blk[96], old[96], b2[96];
    texture_pack_id id;
    pack_reset(1);
    up_fill(1); up_paint(8, 4, 16, 8, 5); up_load(UPX, UPY, 7);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id), "precedence: resolve");
    put_sprite(s_packdir, 8, 4, 16, 8, spr);
    put_block(s_packdir, id.thash, 8, 4, 16, 8, blk);
    rescan(1);
    CHECK(pick(&id) == entry_named(blk), "precedence: the block form wins at the same box and source");
    pack_reset(1);
    put_block(s_packdir, id.thash, 8, 4, 16, 8, blk);
    put_sprite(s_mod_tex[0], 8, 4, 16, 8, spr);
    rescan(1);
    CHECK(pick(&id) == entry_named(spr) && pack_at(entry_named(spr))->src > pack_at(entry_named(blk))->src,
          "precedence: a later-source sprite file beats an earlier-source block file");
    /* A 2D draw re-dumped one texel smaller: the old inclusive-box block
     * file in the later source keeps winning the dropped query; without the
     * drop the smaller sprite box would win by area. */
    pack_reset(1);
    put_sprite(s_packdir, 8, 4, 16, 8, spr);
    put_block(s_mod_tex[0], id.thash, 8, 4, 17, 9, old);
    rescan(1);
    id.drop = TEXTURE_PACK_DROP_U | TEXTURE_PACK_DROP_V;
    CHECK(pick(&id) == entry_named(old), "precedence: dropped axes rank by the joined box, then the later source");
    id.drop = 0;
    CHECK(pick(&id) == entry_named(spr), "precedence: without a drop the smaller box wins");
    int box[4];
    CHECK(texture_pack_query_box(10.0001f, 4.0001f, 26.0001f, 12.0001f, TEXTURE_PACK_DROP_U | TEXTURE_PACK_DROP_V, box) == 3 &&
          box[0] == 10 && box[1] == 4 && box[2] == 25 && box[3] == 11, "query box: both axes dropped");
    CHECK(texture_pack_query_box(10.0001f, 4.0001f, 26.0001f, 12.0001f, 0, box) == 0 && box[2] == 26 && box[3] == 12,
          "query box: no axis marked");
    CHECK(texture_pack_query_box(10.2f, 4.0f, 10.9f, 12.0f, TEXTURE_PACK_DROP_U, box) == 0 && box[2] == 10,
          "query box: a one-texel axis keeps its texel");
    /* Block-only packs: the contest picks what the earlier rule picked. */
    pack_reset(2);
    put_block(s_packdir, id.thash, 8, 4, 16, 8, blk);
    put_block(s_packdir, id.thash, 0, 0, 32, 16, b2);
    put_block(s_mod_tex[0], id.thash, 8, 4, 16, 8, blk);
    put_block(s_mod_tex[1], id.thash, 4, 4, 32, 12, b2);
    put_block(s_mod_tex[1], id.thash, 0, 0, 64, 16, b2);
    rescan(2);
    int same = 0, total = 0;
    for (int bx = 0; bx < 40; bx += 3)
        for (int bw = 1; bw < 24; bw += 5) {
            texture_pack_id q;
            if (!resolve_at(UPX, bx, 5, bw, 6, &q)) continue;
            total++;
            same += pick(&q) == pick_block_only_reference(&q);
        }
    CHECK(total > 20 && same == total, "precedence: block-only contest equals the earlier rule (%d of %d)", same, total);
}

/** @brief A lagging composed image, a lagging mirror, and MoveImage copies. */
static void case_verify(void) {
    char spr[96];
    texture_pack_id id;
    pack_reset(0);
    /* Composed image behind the registry: fails, re-hashed once per version. */
    up_fill(7); up_paint(8, 4, 16, 8, 5);
    put_sprite(s_packdir, 8, 4, 16, 8, spr);
    rescan(0);
    up_load(UPX, UPY, IMG_MIRROR | IMG_MODEL);
    s_bound = 1; s_comp_ver = 10;
    const uint64_t r0 = composed_rehashes();
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == -2, "verify: a lagging composed image cannot serve");
    CHECK(pick(&id) == -2 && composed_rehashes() == r0 + 1, "verify: re-hashed once per version (%llu)",
          (unsigned long long)(composed_rehashes() - r0));
    texture_pack_repl repl;
    CHECK(!texture_pack_match(&id, &repl), "verify: match serves nothing while the image lags");
    up_place(s_comp, UPX, UPY); s_comp_ver = 11;
    CHECK(pick(&id) == entry_named(spr) && composed_rehashes() == r0 + 2, "verify: serves after the version steps");
    s_bound = 0;
    /* Mirror behind the registry: fails, then passes after the generation steps. */
    up_fill(8); up_paint(8, 4, 16, 8, 5);
    up_load(UPX, UPY, IMG_MODEL | IMG_COMP);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == -2, "verify: a mirror holding other bytes cannot serve");
    up_place(s_mirror, UPX, UPY);
    texture_pack_on_clear(0, 0, 1, 1);
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == entry_named(spr), "verify: serves after the generation steps");
    /* MoveImage: a copy whose bytes never landed fails at its origin without
     * blocking its twin; a copy that landed serves. */
    up_fill(9); up_paint(8, 4, 16, 8, 5); up_load(UPX, UPY, 7);
    texture_pack_on_move(UPX, UPY, UPW, UPH, 600, UPY);
    CHECK(resolve_at(600, 8, 4, 16, 8, &id) && pick(&id) == -2, "move: a copy whose bytes did not land cannot serve");
    CHECK(resolve_at(UPX, 8, 4, 16, 8, &id) && pick(&id) == entry_named(spr), "move: the twin at the source serves");
    up_place(s_mirror, 700, UPY);
    texture_pack_on_move(UPX, UPY, UPW, UPH, 700, UPY);
    CHECK(resolve_at(700, 8, 4, 16, 8, &id) && id.up_x == 700 && pick(&id) == entry_named(spr), "move: a landed copy serves");
}

/** @brief A passed verification is not repeated at the same image version, and a registry or upload change repeats it. */
static void case_pass_memo(void) {
    char a[96], b[96], c[96], d[96];
    texture_pack_id id;
    uint64_t bx0, bx1;
    pack_reset(0);
    s_bound = 0;
    up_fill(21);
    up_paint(0, 0, 8, 4, 1); up_paint(9, 5, 11, 6, 2); up_paint(24, 8, 8, 4, 3); up_paint(40, 2, 6, 6, 4);
    put_sprite(s_packdir, 0, 0, 8, 4, a);
    put_sprite(s_packdir, 9, 5, 11, 6, b);   /* off the halfword grid: the box copy starts mid-halfword */
    put_sprite(s_packdir, 24, 8, 8, 4, c);
    put_sprite(s_packdir, 40, 2, 6, 6, d);
    rescan(0);
    up_load(UPX, UPY, IMG_MIRROR | IMG_MODEL | IMG_COMP);
    const uint64_t r0 = mirror_rehashes(&bx0);
    CHECK(resolve_at(UPX, 0, 0, 8, 4, &id) && pick(&id) == entry_named(a) && mirror_rehashes(&bx1) == r0 + 1,
          "pass memo: the first box re-hashes the upload once (%llu)", (unsigned long long)(mirror_rehashes(&bx1) - r0));
    const uint64_t b1 = bx1;
    CHECK(pick(&id) == entry_named(a) && mirror_rehashes(&bx1) == r0 + 1 && bx1 == b1,
          "pass memo: a second resolve of the passed box re-hashes nothing and hashes no box");
    CHECK(resolve_at(UPX, 9, 5, 11, 6, &id) && pick(&id) == entry_named(b) && mirror_rehashes(&bx1) == r0 + 1 &&
          bx1 == b1 + 1, "pass memo: another box of the passed upload is hashed from its own copy without a re-hash");
    texture_pack_on_clear(0, 0, 1, 1);
    CHECK(resolve_at(UPX, 24, 8, 8, 4, &id) && pick(&id) == entry_named(c) && mirror_rehashes(&bx1) == r0 + 2,
          "pass memo: a registry change makes the next new box re-hash the upload");
    up_load(UPX, UPY, IMG_MIRROR | IMG_MODEL | IMG_COMP);
    CHECK(resolve_at(UPX, 40, 2, 6, 6, &id) && pick(&id) == entry_named(d) && mirror_rehashes(&bx1) == r0 + 3,
          "pass memo: a new upload makes the next new box re-hash the upload");
    (void)bx0;
}

/** @brief Return 1 when dir/name exists. */
static int file_exists(const char *dir, const char *name) {
    char p[900];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}
/** @brief Count the rows of dir/index.tsv, and of them those naming sprite as the sprite and holding thash in the block name. */
static int index_rows(const char *sprite, uint64_t thash, int *match) {
    char p[900], line[256], th[20];
    snprintf(p, sizeof p, "%s/index.tsv", s_dump);
    snprintf(th, sizeof th, "-%016llx-", (unsigned long long)thash);
    FILE *f = fopen(p, "r");
    int n = 0;
    *match = 0;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        n++;
        char *tab = strchr(line, '\t');
        if (tab && (size_t)(tab - line) == strlen(sprite) && !strncmp(line, sprite, strlen(sprite)) && strstr(tab, th)) (*match)++;
    }
    fclose(f);
    return n;
}
/** @brief Dump a box of the upload at (UPX, UPY) as a HUD draw. */
static void dump_box(int bx, int by, int bw, int bh) {
    texture_pack_id id;
    if (resolve_at(UPX, bx, by, bw, bh, &id))
        texture_pack_dump_draw(&id, UPX, UPY, CLX, CLY, bx, by, 2, 1, 1);
}
/** @brief Forget the session's dump state, as a new process would. */
static void dump_new_session(void) {
    dump_lock();
    memset(s_union, 0, sizeof s_union);
    s_index_n = 0; s_index_loaded = 0;
    dump_unlock();
}

/** @brief The dump's sprite names and index.tsv rows across uploads, growth, absorption and sessions. */
static void case_dump(void) {
    char s16[96], s24[96], tmp[96];
    int m;
    texture_pack_id ia, ib;
    up_fill(1); up_paint(8, 4, 24, 8, 5); up_load(UPX, UPY, 7);
    resolve_at(UPX, 8, 4, 16, 8, &ia);
    snprintf(s16, sizeof s16, "hud-s%016llx-8x4+16x8-%016llx-4bpp.png", (unsigned long long)want_chash(8, 4, 16, 8),
             (unsigned long long)want_phash());
    snprintf(s24, sizeof s24, "hud-s%016llx-8x4+24x8-%016llx-4bpp.png", (unsigned long long)want_chash(8, 4, 24, 8),
             (unsigned long long)want_phash());
    dump_box(8, 4, 16, 8);
    CHECK(file_exists(s_dump, s16) && index_rows(s16, ia.thash, &m) == 1 && m == 1, "dump: sprite file and its row");
    up_fill(2); up_paint(8, 4, 24, 8, 5); up_load(UPX, UPY, 7);
    resolve_at(UPX, 8, 4, 16, 8, &ib);
    dump_box(8, 4, 16, 8);
    CHECK(index_rows(s16, ib.thash, &m) == 2 && m == 1, "dump: a second upload adds its row to the one file");
    dump_new_session();
    /* A row naming a missing file is dropped at the next session's first write. */
    char p[900];
    snprintf(p, sizeof p, "%s/index.tsv", s_dump);
    FILE *f = fopen(p, "a");
    if (f) { fputs("hud-s0000000000000001-0x0+1x1-0000000000000000-4bpp.png\thud-x\n", f); fclose(f); }
    up_fill(1); up_paint(8, 4, 24, 8, 5); up_load(UPX, UPY, 7);
    dump_box(8, 4, 16, 8);
    dump_box(8, 4, 24, 8);
    CHECK(file_exists(s_dump, s24) && index_rows(s24, ia.thash, &m) == 2 && m == 1,
          "dump: growth replaces the row; the missing file's row is dropped");
    CHECK(file_exists(s_dump, s16) && index_rows(s16, ib.thash, &m) == 2 && m == 1,
          "dump: a file an earlier session's row names survives the growth");
    /* Absorption: two clusters bridged by a third box leave one row. */
    up_fill(11); up_load(UPX, UPY, 7);
    texture_pack_id id;
    resolve_at(UPX, 0, 0, 4, 4, &id);
    dump_box(0, 0, 4, 4);
    dump_box(10, 10, 4, 4);
    snprintf(tmp, sizeof tmp, "hud-s%016llx-0x0+4x4-%016llx-4bpp.png", (unsigned long long)want_chash(0, 0, 4, 4),
             (unsigned long long)want_phash());
    dump_box(2, 2, 10, 10);
    int rows = index_rows("", 0, &m), mine = 0;
    char line[256];
    f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f)) {
        char th[20];
        snprintf(th, sizeof th, "-%016llx-", (unsigned long long)id.thash);
        mine += strstr(line, th) != NULL;
    }
    if (f) fclose(f);
    CHECK(rows == 3 && mine == 1 && !file_exists(s_dump, tmp), "dump: absorbed clusters leave one row and no file (%d rows, %d of this upload)",
          rows, mine);
}

/** @brief Replace a dumped file's content, as an image editor saving over it does. */
static void edit_file(const char *name) {
    char p[900];
    snprintf(p, sizeof p, "%s/%s", s_dump, name);
    FILE *f = fopen(p, "wb");
    if (f) { fputs("edited", f); fclose(f); }
}
/** @brief Return 1 when a dumped file holds what edit_file wrote. */
static int is_edited(const char *name) {
    char p[900], got[16] = "";
    snprintf(p, sizeof p, "%s/%s", s_dump, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    got[fread(got, 1, sizeof got - 1, f)] = 0;
    fclose(f);
    return strcmp(got, "edited") == 0;
}
/** @brief Name the dump's sprite file of a box of the current upload. */
static void dump_name(char out[96], int bx, int by, int bw, int bh) {
    snprintf(out, 96, "hud-s%016llx-%dx%d+%dx%d-%016llx-4bpp.png", (unsigned long long)want_chash(bx, by, bw, bh),
             bx, by, bw, bh, (unsigned long long)want_phash());
}

/** @brief An edited file of the dump folder is neither overwritten nor removed, in the session that wrote it and in a later one; untouched files still go. */
static void case_dump_edited(void) {
    char a[96], b[96], c[96], d[96], e[96];
    texture_pack_id id;
    int m;
    up_fill(21); up_load(UPX, UPY, 7);
    resolve_at(UPX, 0, 0, 4, 4, &id);
    dump_name(a, 0, 0, 4, 4); dump_name(b, 0, 0, 8, 4); dump_name(c, 0, 0, 12, 4);
    dump_name(d, 0, 8, 4, 4); dump_name(e, 0, 0, 12, 12);

    dump_new_session();
    dump_box(0, 0, 4, 4);
    dump_box(0, 0, 8, 4);
    CHECK(!file_exists(s_dump, a) && file_exists(s_dump, b), "dump: growth removes the dump's own smaller file");
    edit_file(b);
    dump_box(0, 0, 12, 4);
    CHECK(is_edited(b) && file_exists(s_dump, c), "dump: growth in the same session keeps the edited file and writes beside it");
    CHECK(index_rows(b, id.thash, &m) > 0 && m == 1, "dump: the edited file keeps its row");

    edit_file(c);
    dump_new_session();
    dump_box(0, 0, 12, 4);
    CHECK(is_edited(c), "dump: a later session does not overwrite the edited file");
    dump_box(0, 8, 4, 4);
    edit_file(d);
    dump_box(0, 2, 12, 10);
    CHECK(is_edited(c) && is_edited(d) && file_exists(s_dump, e), "dump: absorption keeps both edited files");

    dump_new_session();
    dump_box(0, 0, 4, 4);
    dump_box(0, 0, 12, 12);
    CHECK(!file_exists(s_dump, a), "dump: a file of the dump's own still goes");
    dump_new_session();
    dump_box(0, 0, 12, 12);
    dump_box(0, 0, 16, 12);
    CHECK(!file_exists(s_dump, e), "dump: an untouched file of an earlier session is known as the dump's own");
}

/** @brief End to end: texture_pack_match serves a sprite file and the served census records it. */
static void case_served(void) {
    char spr[96], path[760], line[256];
    texture_pack_id id;
    texture_pack_repl repl;
    pack_reset(0);
    up_fill(1); up_paint(8, 4, 16, 8, 5); up_load(UPX, UPY, 7);
    put_sprite(s_packdir, 8, 4, 16, 8, spr);
    rescan(0);
    const uint64_t before = s_served[TP_FORM_SPRITE];
    int ok = 0;
    for (int t = 0; t < 400 && !ok; t++) {
        ok = resolve_at(UPX, 8, 4, 16, 8, &id) && texture_pack_match(&id, &repl);
        if (!ok) SDL_Delay(5);
    }
    CHECK(ok && s_served[TP_FORM_SPRITE] == before + 1 && repl.box_w == 16 && repl.box_h == 8, "served: match serves the sprite file");
    reg_lock();
    tp_served_census_write();
    reg_unlock();
    snprintf(path, sizeof path, "%s/served.tsv", s_data);
    FILE *f = fopen(path, "r");
    int seen = 0;
    char want[160];
    snprintf(want, sizeof want, "%s\t%016llx\tsim\t1", spr, (unsigned long long)id.thash);
    while (f && fgets(line, sizeof line, f)) seen += strncmp(line, want, strlen(want)) == 0;
    if (f) fclose(f);
    CHECK(seen == 1, "served: the census names the file, the upload and the thread");
}

/* The level block of the pause cases, 512x256 halfwords, and a scratch rect. */
#define BLKW 512
#define BLKH 256
static uint16_t s_blk[BLKW * BLKH], s_rect[BLKW * BLKH];

/** @brief Announce a load to the registry and then write it into the three VRAM images, the order PsyCross keeps.
 * @param x Left column. @param y Top row. @param w Width. @param h Height. @param src The rows, tight. */
static void vram_load(int x, int y, int w, int h, const uint16_t *src) {
    uint16_t *img[3] = { s_mirror, s_model, s_comp };
    texture_pack_on_load(x, y, w, h, src, w);
    for (int i = 0; i < 3; i++)
        for (int r = 0; r < h; r++) memcpy(img[i] + (size_t)(y + r) * OPENPETE_VRAM_W + x, src + (size_t)r * w, (size_t)w * 2);
}
/** @brief Load a rect filled from a seed. */
static void vram_junk(int x, int y, int w, int h, unsigned seed) {
    for (int i = 0; i < w * h; i++) s_rect[i] = (uint16_t)((seed + (unsigned)i) * 2654435761u >> 9);
    vram_load(x, y, w, h, s_rect);
}
/** @brief Announce a MoveImage to the registry and then make it in the three VRAM images. */
static void vram_move(int sx, int sy, int w, int h, int dx, int dy) {
    uint16_t *img[3] = { s_mirror, s_model, s_comp };
    texture_pack_on_move(sx, sy, w, h, dx, dy);
    for (int i = 0; i < 3; i++)
        for (int r = 0; r < h; r++)
            memmove(img[i] + (size_t)(dy + r) * OPENPETE_VRAM_W + dx, img[i] + (size_t)(sy + r) * OPENPETE_VRAM_W + sx, (size_t)w * 2);
}
/** @brief Load the level block's own bytes back on a part of it, one halfword changed when flip is set. */
static void vram_give_back(int w, int h, int flip) {
    for (int r = 0; r < h; r++) memcpy(s_rect + (size_t)r * w, s_blk + (size_t)r * BLKW, (size_t)w * 2);
    s_rect[(size_t)w * h / 2] ^= (uint16_t)flip;
    vram_load(512, 0, w, h, s_rect);
}
/** @brief Return the upload hash an 8x8 texel box at VRAM column px (of a 4 bpp page there) and row y resolves to, 0 for none. */
static uint64_t hash_at(int px, int u, int y) {
    texture_pack_id id;
    return texture_pack_resolve(px, 0, CLX, CLY, 4, u, y, u + 7, y + 7, &id) ? id.thash : 0;
}
/** @brief Make Spyro 1's pause uploads: four quarter-width screen copies and a grey palette row. */
static void s1_pause(unsigned seed) {
    for (int i = 0; i < 4; i++) vram_junk(512 + 64 * i, 0, 64, 224, seed + (unsigned)i * 77u);
    vram_junk(512, 224, 32, 1, seed + 5u);
}

/** @brief A pause's uploads over a level's texture block, and the bytes put back. */
static void case_pause(void) {
    static uint8_t sec[4096], old[4096];
    s_bound = 0;
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    for (int i = 0; i < BLKW * BLKH; i++) s_blk[i] = (uint16_t)((unsigned)i * 40503u >> 3);
    const uint64_t t = XXH3_64bits(s_blk, sizeof s_blk);
    vram_load(512, 0, BLKW, BLKH, s_blk);
    CHECK(hash_at(512, 0, 0) == t && hash_at(960, 0, 100) == t, "pause: the block resolves before the pause");
    const unsigned whole = texture_pack_state_size();
    CHECK(texture_pack_state_save(old, sizeof old) == whole, "pause: section of the whole block");
    for (unsigned round = 0; round < 2; round++) {
        s1_pause(round * 1000u + 1u);
        CHECK(hash_at(768, 0, 0) == t && hash_at(960, 0, 100) == t && hash_at(512, 0, 230) == t,
              "pause %u: the part no upload touched keeps the block's identity", round);
        CHECK(hash_at(512, 0, 0) != t && hash_at(512, 0, 0) != 0 && hash_at(704, 252, 10) == 0,
              "pause %u: the overwritten part does not", round);
        vram_give_back(256, 225, 0);
        CHECK(hash_at(512, 0, 0) == t && hash_at(704, 252, 10) == t && hash_at(512, 0, 220) == t && hash_at(960, 0, 100) == t,
              "pause %u: the bytes put back give the block its identity back", round);
        CHECK(texture_pack_state_size() == whole, "pause %u: the block is the one live entry again", round);
    }
    s1_pause(9u);
    vram_give_back(256, 225, 1);
    CHECK(hash_at(512, 0, 0) != t && hash_at(960, 0, 100) == t, "pause: one other texel put back gives nothing back");
    vram_give_back(256, 225, 0);
    CHECK(hash_at(512, 0, 0) == t, "pause: the right bytes after the wrong ones do");
    /* Spyro 2: a panel upload, a window copied out of the framebuffer, and
     * the restore in a third rect. */
    vram_junk(0, 0, 512, 256, 3u);
    vram_junk(512, 128, 192, 64, 4u);
    vram_move(0, 100, 256, 108, 512, 12);
    CHECK(hash_at(768, 0, 0) == t && hash_at(512, 0, 30) != t, "pause, copied window: only the overwritten part is lost");
    vram_give_back(256, 224, 0);
    CHECK(hash_at(512, 0, 30) == t && hash_at(768, 0, 0) == t, "pause, copied window: the block is whole again");
    /* The bytes return by a MoveImage from where they were put aside. */
    vram_move(512, 0, 64, 64, 0, 256);
    vram_junk(512, 0, 64, 64, 6u);
    CHECK(hash_at(512, 0, 0) != t, "pause, moved back: overwritten");
    vram_move(0, 256, 64, 64, 512, 0);
    CHECK(hash_at(512, 0, 0) == t, "pause, moved back: whole");
    /* A state taken inside the pause, loaded into a registry that holds none of it. */
    texture_pack_on_clear(0, 0, 512, 512);
    s1_pause(11u);
    const uint64_t shot = hash_at(512, 0, 0);
    const unsigned n = texture_pack_state_save(sec, sizeof sec);
    CHECK(n == texture_pack_state_size() && n > whole, "pause state: section written (%u bytes)", n);
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    CHECK(hash_at(960, 0, 100) == 0 && texture_pack_state_apply(sec, n) == 0, "pause state: applied");
    texture_pack_on_restore();
    CHECK(hash_at(960, 0, 100) == t && hash_at(512, 0, 0) == shot && shot != 0, "pause state: both identities are back");
    vram_give_back(256, 225, 0);
    CHECK(hash_at(512, 0, 0) == t && hash_at(960, 0, 100) == t, "pause state: the pause closes after the load");
    /* A state without the section proves nothing about a part overwritten in
     * another timeline; a section of whole entries reads as before. */
    s1_pause(12u);
    CHECK(texture_pack_state_apply(NULL, 0) == 0, "no section: accepted");
    texture_pack_on_restore();
    CHECK(hash_at(960, 0, 100) == 0, "no section: a block that fails its re-hash is dropped");
    vram_load(512, 0, BLKW, BLKH, s_blk);
    s1_pause(13u);
    CHECK(texture_pack_state_apply(old, whole) == 0 && hash_at(512, 0, 0) == t, "whole section: the block is whole");
    texture_pack_on_restore();
    CHECK(hash_at(512, 0, 0) == 0, "whole section: a block whose bytes are not there is dropped");
}

/** @brief Return the upload hash the four texels of VRAM halfword (x, y) resolve to, x below 64 and y below 256, 0 for none. */
static uint64_t hash_px(int x, int y) {
    texture_pack_id id;
    return texture_pack_resolve(0, 0, CLX, CLY, 4, 4 * x, y, 4 * x + 3, y, &id) ? id.thash : 0;
}
/** @brief MoveImage programs: a rect that overlaps itself, and a damaged entry that travels. */
static void case_move(void) {
    const uint16_t ab[2] = { 11, 22 }, row[4] = { 1, 2, 3, 4 }, other = 9;
    const uint64_t t = XXH3_64bits(ab, sizeof ab), one = XXH3_64bits(ab, 2), tr = XXH3_64bits(row, sizeof row);
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    /* Row 1 is written before it is read as the source of row 2. */
    vram_load(0, 0, 1, 2, ab);
    vram_move(0, 0, 1, 2, 0, 1);
    CHECK(s_mirror[2 * OPENPETE_VRAM_W] == 11 && hash_px(0, 2) != t && hash_px(0, 1) != t,
          "move down onto itself: no texel resolves to an upload it does not hold");
    /* The first copy takes the slot of the entry the destination killed,
     * which the walk has yet to reach. */
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    vram_load(0, 2, 1, 1, &ab[0]);
    vram_load(0, 1, 1, 1, &ab[1]);
    vram_move(0, 1, 1, 2, 0, 0);
    CHECK(s_mirror[0] == 22 && hash_px(0, 0) != one, "move up onto itself: no entry is copied twice");
    CHECK(hash_px(0, 2) == one, "move up onto itself: the source row the copy left alone keeps its identity");
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    vram_load(0, 10, 4, 1, row);
    s_reads = 0;
    vram_move(0, 10, 4, 1, 16, 20);
    CHECK(s_reads == 0 && hash_px(16, 20) == tr, "move: nothing damaged at the destination, no VRAM read (%d)", s_reads);
    vram_load(1, 10, 1, 1, &other);
    vram_move(0, 10, 4, 1, 32, 30);
    CHECK(hash_px(32, 30) == tr && hash_px(33, 30) != tr && hash_px(34, 30) == tr, "move of a damaged entry: its box travels with it");
    vram_load(33, 30, 1, 1, &row[1]);
    CHECK(hash_px(33, 30) == tr && hash_px(1, 10) != tr, "move of a damaged entry: the copy heals by itself");
}

/** @brief Apply a section to an empty registry over the VRAM as it is, run the restore check, and count the four halfwords of row 10 that resolve to t.
 * @param sec The section. @param n Its length. @param t The upload hash. @return The count, -1 when the section was refused. */
static int restored_px(const uint8_t *sec, unsigned n, uint64_t t) {
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    if (texture_pack_state_apply(sec, n) != 0) return -1;
    texture_pack_on_restore();
    int c = 0;
    for (int i = 0; i < 4; i++) c += hash_px(i, 10) == t;
    return c;
}
/** @brief A section's box record is believed only when it describes the VRAM restored with it. */
static void case_state_box(void) {
    /* Halfword 1 is overwritten with halfword 2's value: a box moved from
     * one onto the other leaves the same texels in the same order. */
    const uint16_t row[4] = { 1, 7, 8, 4 }, hole = 8;
    const uint64_t t = XXH3_64bits(row, sizeof row);
    /* The entry record and the box record as x, y, w, h. */
    static const struct { const char *what; uint16_t r[8]; } bad[] = {
        { "box shifted one halfword", { 0, 10, 4, 1, 0x8000, 10, 1, 1 } },
        { "box moved over equal texels", { 0, 10, 4, 1, 0x8000 + 2, 10, 1, 1 } },
        { "box outside the entry",    { 0, 10, 4, 1, 0x8000 + 100, 10, 1, 1 } },
        { "box in part outside",      { 0, 10, 4, 1, 0x8000 + 3, 10, 2, 1 } },
        { "empty box",                { 0, 10, 4, 1, 0x8000 + 1, 10, 0, 1 } },
        { "box without rows",         { 0, 10, 4, 1, 0x8000 + 1, 10, 1, 0 } },
        { "box over the whole entry", { 0, 10, 4, 1, 0x8000, 10, 4, 1 } },
        { "empty entry",              { 0, 10, 0, 1, 0x8000 + 1, 10, 1, 1 } },
        { "entry past the last column", { 0, 10, 2000, 1, 0x8000 + 1, 10, 1, 1 } },
        { "entry past the last row",  { 0, 10, 4, 600, 0x8000 + 1, 10, 1, 1 } },
    };
    uint8_t sec[128], b[128];
    texture_pack_on_clear(0, 0, OPENPETE_VRAM_W, OPENPETE_VRAM_H);
    vram_load(0, 10, 4, 1, row);
    vram_load(1, 10, 1, 1, &hole);
    texture_pack_on_clear(1, 10, 1, 1);      /* leaves the damaged entry alone */
    const unsigned n = texture_pack_state_save(sec, sizeof sec);
    CHECK(n == 40 && restored_px(sec, n, t) == 3, "box record: as saved, the texels outside the box resolve");
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memcpy(b, sec, n);
        memcpy(b + 8, bad[i].r, 8);
        memcpy(b + 24, bad[i].r + 4, 8);
        restored_px(b, n, t);
        CHECK(texture_pack_state_size() == 8, "box record: %s, the entry is dropped", bad[i].what);
    }
    memcpy(b, sec, n);
    b[16] ^= 1;
    restored_px(b, n, t);
    CHECK(texture_pack_state_size() == 8, "box record: another upload hash, the entry is dropped");
    /* The section as saved beside a VRAM with one other surviving texel. */
    s_mirror[10 * OPENPETE_VRAM_W + 3] ^= 1;
    CHECK(restored_px(sec, n, t) == 0, "box record: over other VRAM, no texel resolves");
    CHECK(texture_pack_state_size() == 8, "box record: over other VRAM, the entry is dropped");
}

/** @brief Runs the sprite-form cases in a scratch tree under s_data.
 * @return The number of failed checks. */
static int sprite_cases(void) {
    static const char *const sub[] = { "/pack", "/mod0", "/mod0/textures", "/mod1", "/mod1/textures", "/dump" };
    char p[760];
    for (size_t i = 0; i < sizeof sub / sizeof sub[0]; i++) { snprintf(p, sizeof p, "%s%s", s_data, sub[i]); make_dir(p); }
    snprintf(s_packdir, sizeof s_packdir, "%s/pack", s_data);
    snprintf(s_mod_root[0], sizeof s_mod_root[0], "%s/mod0", s_data);
    snprintf(s_mod_root[1], sizeof s_mod_root[1], "%s/mod1", s_data);
    snprintf(s_mod_tex[0], sizeof s_mod_tex[0], "%s/mod0/textures", s_data);
    snprintf(s_mod_tex[1], sizeof s_mod_tex[1], "%s/mod1/textures", s_data);
    snprintf(s_dump, sizeof s_dump, "%s/dump", s_data);
    snprintf(p, sizeof p, "%s/served.tsv", s_data);
    SDL_setenv_unsafe("OPENPETE_TEXPACK_DUMP_DIR", s_dump, 1);
    SDL_setenv_unsafe("OPENPETE_TEXPACK_SERVED_CENSUS", p, 1);
    for (int i = 0; i < 16; i++) {
        const uint16_t c = (uint16_t)(0x0421u * (unsigned)(i + 1));
        s_mirror[CLY * OPENPETE_VRAM_W + CLX + i] = s_model[CLY * OPENPETE_VRAM_W + CLX + i] = s_comp[CLY * OPENPETE_VRAM_W + CLX + i] = c;
    }
    texture_pack_set_dir_override(s_packdir);
    s_mod_n = 0;
    texture_pack_init();
    case_parse();
    case_serve();
    case_precedence();
    case_verify();
    case_pass_memo();
    case_dump();
    case_dump_edited();
    case_served();
    case_pause();
    case_move();
    case_state_box();
    texture_pack_shutdown();
    texture_pack_set_dir_override(NULL);
    s_mod_n = 0;
    pack_reset(0);
    empty_dir(s_dump);
    remove(p);
    for (size_t i = sizeof sub / sizeof sub[0]; i-- > 0;) { snprintf(p, sizeof p, "%s%s", s_data, sub[i]); SDL_RemovePath(p); }
    return s_fail;
}

/** @brief Runs the spyro-3, spyro-2, spyro-1, no-game and explicit-folder cases, then the sprite-form cases, over one scratch tree.
 * @return 0 when all pass. */
int main(void) {
    const char *tmp = getenv("TMPDIR");
    char p[700];
    SDL_setenv_unsafe("OPENPETE_TEXPACK_PREFETCH", "0", 1);
    SDL_unsetenv_unsafe("OPENPETE_TEXPACK_DIR");
    snprintf(s_data, sizeof s_data, "%s/texture_pack_game_dir_test.%llu",
             tmp && *tmp ? tmp : "/tmp", (unsigned long long)SDL_GetTicksNS());
    static const char *const dirs[] = { "", "/assets", "/assets/textures",
                                        "/assets/textures/spyro-1", "/assets/textures/spyro-3" };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        snprintf(p, sizeof p, "%s%s", s_data, dirs[i]);
        make_dir(p);
    }
    static const char *const files[] = { "ui_atlas.png", "title_ui.png",
                                         "spyro-1/title_ui.png", "spyro-3/hud.png" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        snprintf(p, sizeof p, "%s/assets/textures/%s", s_data, files[i]);
        touch(p);
    }

    static const char *const s3[] = { "hud", NULL };
    static const char *const s1[] = { "ui_atlas", "title_ui", NULL };
    static const char *const ov[] = { "ui_atlas", "title_ui", NULL };
    int fail = 0;
    fail += check_case("spyro-3", "spyro-3", 1, s3, "ui_atlas");
    fail += check_case("spyro-2", "spyro-2", 0, NULL, "ui_atlas");
    fail += check_case("spyro-1", "spyro-1", 3, s1, NULL);
    if (count_entry("title_ui") != 2) {
        fprintf(stderr, "FAIL spyro-1: %d title_ui entries, want 2\n", count_entry("title_ui"));
        fail++;
    } else {
        const char *dir = src_at(pack_at(last_entry("title_ui"))->src)->dir;
        size_t n = strlen(dir);
        if (n < 8 || strcmp(dir + n - 8, "/spyro-1") != 0) {
            fprintf(stderr, "FAIL spyro-1: the winning title_ui comes from %s\n", dir);
            fail++;
        }
    }
    fail += check_case("no game", "", 0, NULL, "ui_atlas");
    snprintf(p, sizeof p, "%s/assets/textures", s_data);
    texture_pack_set_dir_override(p);
    fail += check_case("--texpack-dir on spyro-3", "spyro-3", 2, ov, "hud");
    texture_pack_set_dir_override(NULL);
    fail += sprite_cases();

    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        snprintf(p, sizeof p, "%s/assets/textures/%s", s_data, files[i]);
        remove(p);
    }
    for (size_t i = sizeof dirs / sizeof dirs[0]; i-- > 0;) {
        snprintf(p, sizeof p, "%s%s", s_data, dirs[i]);
        SDL_RemovePath(p);
    }
    if (fail) return 1;
    if (s_checks == 0) { fprintf(stderr, "texture_pack_game_dir_test: no sprite check ran\n"); return 1; }
    printf("texture_pack_game_dir_test: OK (%d sprite checks)\n", s_checks);
    return 0;
}
