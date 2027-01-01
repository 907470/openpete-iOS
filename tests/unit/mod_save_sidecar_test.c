/* tests/unit/mod_save_sidecar_test.c - a card's save-record file
 * (core/mods/mod_save.c) on disk.
 *
 *   unreadable  a sidecar that exists but cannot be read (mode 0200) at
 *               the mount and at the save: a save leaves it byte-identical;
 *               once readable again, the next save merges the file's
 *               snapshots with the ones made meanwhile.
 *   saved again five saves of one index while the file cannot be read, one
 *               record saved twice: the next write keeps the four last saved.
 *   sequence    two processes mount one card's sidecar; A saves index 1,
 *               then B saves index 2: the file holds both, and index 0
 *               from before. Both save index 3 (A, then B): B's snapshot
 *               first, then A's.
 *   two games   two games on one card, in both orders and turn about: a file
 *               creation (three drops) and five saves of one leave the
 *               other's records as they were.
 *   carried     a section of a game this program does not know, a chunk it
 *               does not know in the file and in a section, a save index past
 *               its table and bytes behind a snapshot stand in the file after
 *               both games saved, once and unchanged.
 *   names       the file of an image: its .mcr is taken off, any other image
 *               keeps its whole name; no two share one, none is the earlier
 *               programs' name of the image.
 *   foreign     a file at the name without the magic, an earlier program's of
 *               another image included, is neither written nor moved.
 *   newer       a file of another format number is neither written nor moved.
 *   damaged     a damaged file is moved aside; one damaged during a session
 *               is replaced with the other game's section as last read.
 *   shared      "<image>.modsave", which every game wrote before, holds both
 *               games' snapshots: each game takes those whose hash its own
 *               record on the card has, no other; the file is not changed,
 *               and an older copy of the card finds its snapshot there.
 *   due         the shared file cannot be read at the mount: no seed stands
 *               for the records it holds, and they are taken once it can be.
 *   older again a program that knows only the shared file saved to the card
 *               after the game's own file existed: its snapshot is taken,
 *               first in the list, and survives the next write.
 *   same bytes  an earlier program saved the same game bytes with newer mod
 *               data: its snapshot goes ahead; one read before does not, also
 *               when that program has written its file since for the other game;
 *               several of one hash keep their order.
 *   mount       what a mount took is in the file at once and outlives an
 *               earlier program's drop; a movie, a rewind and a speculative
 *               tick write nothing, the last until the speculation ends; the
 *               records arm the module.
 *   key         a savestate's key is found in the shared file, on the card
 *               or not, and only when it is exact.
 *   section     a section that does not parse costs its game alone, the
 *               file copied aside at the write; a tag of any length is read
 *               back; a format clears the running game's lists in the file; a
 *               chunk another program changed is not put back; a bug report's
 *               bytes are the file's.
 *   late file   the game took from the shared file while the card had no file
 *               of its own; another game writes one before its first save.
 *   concurrent  two processes each save 40 snapshots to their own index
 *               at once: each index holds its process's newest MS_CAP. Then the
 *               same with a game each, both saving index 0.
 *
 * The module is included whole so the cases build ops and read tables with
 * its own helpers; the atomic write and the lock are the real ones, other
 * host services are stubs. Usage: mod_save_sidecar_test <scratch dir>. */

#include "../../core/mods/mod_save.c"

#include <stddef.h>
#include <sys/stat.h>
#include <sys/wait.h>

int      openpete_speculative = 0;
int      openpete_replaying = 0;
unsigned openpete_frame = 0u;

int openpete_memcard_file_offset(int slot, const char* name) { (void)slot; (void)name; return -1; }
/* The card: per game one file of three 8-byte records; a record is empty when its first byte is 0. */
#define REC 8
static const char* const k_games[2] = { "game-a", "game-b" };
static uint8_t s_file[2][3 * REC];
static int     s_play;      /* the running game */
static int     s_has_files; /* 0: the card holds no game's file */
/** @brief The running game's id. */
const char* game_get_id(void) { return k_games[s_play]; }
int openpete_memcard_file_view(int slot, const char* name, const uint8_t** out, size_t* len) {
    (void)slot; (void)name;
    if (!s_has_files) return -1;
    *out = s_file[s_play];
    *len = sizeof s_file[0];
    return 0;
}
/** @brief 1 when a record's first byte is 0. */
static int rec_empty(const uint8_t* rec) { return rec[0] == 0; }
/** @brief Every record passes. */
static int rec_ok(const uint8_t* rec) { (void)rec; return 1; }
int openpete_memcard_held_path(int slot, char* out, size_t cap) { (void)slot; (void)out; (void)cap; return 0; }
int openpete_memcard_mismatch_toast(void) { return 0; }
const char* openpete_memcard_modset_tag(int slot) { (void)slot; return ""; }
int openpete_mods_bypass_pending(uint32_t addr) { (void)addr; return 0; }
int openpete_mods_chain_has_owner(uint32_t addr, const char* owner_id) { (void)addr; (void)owner_id; return 0; }
int openpete_mods_count(void) { return 0; }
/* A save descriptor with three records: card_mounted reads sidecars only for a game that has one. */
static const char* const k_names[] = { "BASLUS-00000", NULL };
static openpete_save_desc_t s_desc = { .record_count = 3, .record_size = REC, .hash_len = REC,
    .is_empty = rec_empty, .checksum_ok = rec_ok, .file_names = k_names };
static game_mod_desc_t s_game = { .save_desc = &s_desc };
const game_mod_desc_t* openpete_mods_game_desc(void) { return &s_game; }
void openpete_mods_guard_enter(const char* mod_id) { (void)mod_id; }
void openpete_mods_guard_leave(void) {}
/** @brief Stub: open a dispatch site.
 * @param ctx the site's kind.
 * @return the enclosing site, always NONE here. */
openpete_mods_site_t openpete_mods_site_open(openpete_mods_ctx ctx) {
    (void)ctx;
    const openpete_mods_site_t none = {OPENPETE_MODS_CTX_NONE, 0, 0, 0};
    return none;
}
/** @brief Stub: close a dispatch site.
 * @param prev the value the open returned. */
void openpete_mods_site_close(openpete_mods_site_t prev) { (void)prev; }
const char* openpete_mods_id(int i) { (void)i; return ""; }
const char* openpete_mods_id_of(openpete_mod_t* self) { (void)self; return ""; }
int openpete_mods_is_enabled(const char* id) { (void)id; return 0; }
const char* openpete_mods_modset_tag(void) { return ""; }
void openpete_osd_notify(const char* source, const char* key, uint32_t timeout_ms, const char* fmt, ...) {
    (void)source; (void)key; (void)timeout_ms; (void)fmt;
}
void* openpete_psx_to_host_ptr(uint32_t addr) { (void)addr; return NULL; }

static int s_fail;
static char s_card[1024], s_side[1100], s_shared[1100];

#define CHECK(cond, ...) do {                                             \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);  \
                   fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); s_fail = 1; } \
} while (0)

/** @brief Commit a snapshot at card slot 0, save @p idx: hash bytes @p tag, lineage bytes @p who, one record of mod @p who's id. */
static void save(int idx, uint8_t tag, uint8_t who) {
    uint8_t h[32], lin[16];
    memset(h, tag, sizeof h);
    memset(lin, who, sizeof lin);
    ms_snap_t* sn = snap_new(h, lin, "");
    const char id[] = { 'm', 'o', 'd', (char)('A' + who), '\0' };
    snap_add(sn, id, 1u, 0u, &tag, 1u);
    const ms_qop_t op = { Q_SNAP, 0, idx, sn };
    commit_op(&op);
}

/** @brief Mount the test card in slot 0 (reads its sidecar). */
static void mount(void) { openpete_modsave_card_mounted(0, s_card, 0); }

/** @brief The sidecar file's bytes; NULL when it cannot be read. */
static uint8_t* file_bytes(size_t* len) {
    uint8_t* p = NULL;
    return sidecar_read(s_side, &p, len) == 1 ? p : NULL;
}

/** @brief The hash tags of the sidecar file's snapshots at @p idx, newest first, as a string ("" for none, "?" when unreadable or unparseable); eight calls' results stay valid at once. */
static const char* tags_at(int idx) {
    static char ring[8][MS_CAP + 1];
    static int next;
    char* out = ring[next++ & 7];
    size_t len = 0;
    uint8_t* p = file_bytes(&len);
    ms_table_t* d = (ms_table_t*)calloc(1, sizeof *d);
    if (!p || !d || sidecar_parse(d, p, len) != SF_READ) { free(p); if (d) table_clear(d); free(d); return "?"; }
    uint32_t n = 0;
    for (; n < d->idx[idx].n; n++) out[n] = (char)d->idx[idx].s[n]->hash[0];
    out[n] = '\0';
    table_clear(d);
    free(d);
    free(p);
    return out;
}

/** @brief The path of the sidecar with a suffix; one result at a time. */
static const char* side_as(const char* suffix) {
    static char p[1200];
    snprintf(p, sizeof p, "%s%s", s_side, suffix);
    return p;
}

/** @brief Remove the sidecar, its lock file, the one moved aside and the shared file. */
static void reset_files(void) {
    remove(s_side);
    remove(side_as(".lock"));
    remove(side_as(".bad-1"));
    remove(s_shared);
}

/** @brief Block until one byte arrives on @p fd. */
static void wait_on(int fd) { char c; if (read(fd, &c, 1) != 1) _exit(3); }
/** @brief Send one byte on @p fd. */
static void signal_on(int fd) { if (write(fd, "x", 1) != 1) _exit(3); }

/** @brief Start a game on the card: the running game changes and slot 0 is mounted. */
static void play(int game) { s_play = game; mount(); }

/** @brief Put a record of @p v bytes on the card at (game, idx). */
static void put_rec(int game, int idx, uint8_t v) { memset(&s_file[game][idx * REC], v, REC); }

/** @brief A snapshot of a record of @p v bytes under a lineage of @p who bytes, holding one record "mod" with the byte @p data. */
static ms_snap_t* snap_with(uint8_t v, uint8_t who, uint8_t data) {
    uint8_t rec[REC], h[32], lin[16];
    memset(rec, v, sizeof rec);
    memset(lin, who, sizeof lin);
    sha(rec, sizeof rec, h);
    ms_snap_t* sn = snap_new(h, lin, "");
    snap_add(sn, "mod", 1u, 0u, &data, 1u);
    return sn;
}

/** @brief snap_with under one lineage, the mod's byte being the record's. */
static ms_snap_t* snap_of(uint8_t v) { return snap_with(v, 7, v); }

/** @brief The running game saves a record of @p v bytes at @p idx: the card first, then the snapshot. */
static void game_save(int idx, uint8_t v) {
    put_rec(s_play, idx, v);
    const ms_qop_t op = { Q_SNAP, 0, idx, snap_of(v) };
    commit_op(&op);
}

/** @brief The mod bytes of the mounted table's snapshots at @p idx, newest first; '-' for one with no mod record (a seed). */
static const char* held(int idx) {
    static char ring[8][MS_CAP + 1];
    static int next;
    char* out = ring[next++ & 7];
    const ms_list_t* l = &s_sc[0].idx[idx];
    for (uint32_t k = 0; k < l->n; k++) out[k] = l->s[k]->n_rec ? (char)l->s[k]->rec[0].data[0] : '-';
    out[l->n] = '\0';
    return out;
}

/** @brief Close a file's bytes with their SHA-256. */
static void seal(ms_buf_t* b) {
    uint8_t h[32];
    sha(b->p, b->len, h);
    buf_put(b, h, 32);
}

/** @brief Write the shared file of a table, as an earlier program does, and free the table's snapshots. */
static void write_shared_table(ms_table_t* t) {
    ms_buf_t b = { 0 };
    buf_put(&b, k_shared_magic, 8);
    buf_u32(&b, MS_SHARED_VER);
    buf_u32(&b, MS_MAX_IDX);
    for (int i = 0; i < MS_MAX_IDX; i++) {
        buf_u32(&b, t->idx[i].n);
        for (uint32_t k = 0; k < t->idx[i].n; k++) put_snap(&b, t->idx[i].s[k]);
    }
    seal(&b);
    CHECK(op_atomic_write_file(s_shared, b.p, b.len) == 0, "cannot write %s", s_shared);
    free(b.p);
    table_clear(t);
}

/** @brief Write the shared file holding, per index, a snapshot of each byte of a string, newest first. */
static void write_shared(const char* const at[3]) {
    ms_table_t* t = (ms_table_t*)calloc(1, sizeof *t);
    for (int i = 0; i < 3; i++)
        for (const char* c = at[i]; *c; c++) list_append(t, (uint32_t)i, snap_of((uint8_t)*c));
    write_shared_table(t);
    free(t);
}

/** @brief SHA-256 of the shared file, zeros when absent. */
static void shared_sum(uint8_t h[32]) {
    uint8_t* p = NULL;
    size_t len = 0;
    memset(h, 0, 32);
    if (sidecar_read(s_shared, &p, &len) == 1) sha(p, len, h);
    free(p);
}

/** @brief Check the three lists of the mounted table. */
static void want(const char* what, const char* a, const char* b, const char* c) {
    CHECK(!strcmp(held(0), a) && !strcmp(held(1), b) && !strcmp(held(2), c),
          "%s: holds \"%s\" \"%s\" \"%s\", want \"%s\" \"%s\" \"%s\"", what, held(0), held(1), held(2), a, b, c);
}

/** @brief An empty card with both games' files. */
static void fresh_card(void) {
    reset_files();
    memset(s_file, 0, sizeof s_file);
    s_has_files = 1;
}

/** @brief The running game creates its save file: every index is dropped. */
static void create_file(void) {
    for (int i = 0; i < 3; i++) { const ms_qop_t drop = { Q_DROP, 0, i, NULL }; commit_op(&drop); }
}

/** @brief One game's file creation and saves leave another game's records alone, whichever plays first and turn about. */
static void case_two_games(void) {
    for (int first = 0; first < 2; first++) {
        fresh_card();
        play(first);
        game_save(0, 'a');
        game_save(1, 'b');
        play(!first);
        want("two games: the second before its first save", "", "", "");
        create_file();
        for (int k = 0; k < 5; k++) game_save(0, (uint8_t)('v' + k));
        want("two games: the second", "zyxw", "", "");
        play(first);
        want("two games: the first after the second's creation and five saves", "a", "b", "");
        for (int k = 0; k < 5; k++) {
            play(first);
            game_save(0, (uint8_t)('c' + k));
            play(!first);
            game_save(1, (uint8_t)('p' + k));
        }
        want("two games: the second, turn about", "zyxw", "tsrq", "");
        play(first);
        want("two games: the first, turn about", "gfed", "b", "");
    }
    printf("two games: checked\n");
}

/** @brief Count a byte string's occurrences in the sidecar file. */
static int in_file(const uint8_t* what, size_t n) {
    size_t len = 0;
    int hits = 0;
    uint8_t* p = file_bytes(&len);
    for (size_t i = 0; p && i + n <= len; i++) hits += !memcmp(p + i, what, n);
    free(p);
    return hits;
}

/** @brief What this program does not know stands in the file, once and unchanged, after both games saved. */
static void case_carried(void) {
    fresh_card();
    ms_buf_t part[4] = { { 0 } }, b = { 0 };
    size_t at = chunk_begin(&part[0], MS_CHUNK_GAME);           /* a game this program does not know */
    buf_str(&part[0], "game-x");
    size_t in = chunk_begin(&part[0], MS_CHUNK_SNAP);
    buf_u32(&part[0], 0);
    ms_snap_t* sn = snap_of('x');
    put_snap(&part[0], sn);
    chunk_end(&part[0], in);
    chunk_end(&part[0], at);
    at = chunk_begin(&part[1], 0x31313131u);                    /* a chunk of the file */
    buf_str(&part[1], "file chunk");
    chunk_end(&part[1], at);
    at = chunk_begin(&part[2], 0x32323232u);                    /* a chunk of game-a's section */
    buf_str(&part[2], "section chunk");
    chunk_end(&part[2], at);
    at = chunk_begin(&part[3], MS_CHUNK_SNAP);                  /* a save index past the table */
    buf_u32(&part[3], MS_MAX_IDX + 24u);
    put_snap(&part[3], sn);
    chunk_end(&part[3], at);
    snap_free(sn);
    buf_put(&b, k_file_magic, 8);
    buf_u32(&b, MS_FILE_VER);
    buf_put(&b, part[0].p, part[0].len);
    at = chunk_begin(&b, MS_CHUNK_GAME);
    buf_str(&b, k_games[0]);
    buf_put(&b, part[2].p, part[2].len);
    in = chunk_begin(&b, MS_CHUNK_SNAP);
    buf_u32(&b, 0);
    sn = snap_of('a');
    put_snap(&b, sn);
    snap_free(sn);
    buf_put(&b, "behind the snapshot", 19);
    chunk_end(&b, in);
    buf_put(&b, part[3].p, part[3].len);
    chunk_end(&b, at);
    buf_put(&b, part[1].p, part[1].len);
    seal(&b);
    CHECK(op_atomic_write_file(s_side, b.p, b.len) == 0, "cannot write %s", s_side);
    free(b.p);
    for (int g = 0; g < 4; g++) {
        play(g & 1);
        game_save(1, (uint8_t)('b' + g));
        for (int k = 0; k < 4; k++) CHECK(in_file(part[k].p, part[k].len) == 1, "carried: part %d after save %d", k, g);
        CHECK(in_file((const uint8_t*)"behind the snapshot", 19) == 1, "carried: the snapshot's tail after save %d", g);
    }
    play(0);
    want("carried: A", "a", "db", "");
    for (int k = 0; k < 4; k++) free(part[k].p);
    printf("carried: checked\n");
}

/** @brief A sound file of another format number is left as it is, at the mount and at a save. */
static void case_newer(void) {
    fresh_card();
    ms_buf_t b = { 0 };
    buf_put(&b, k_file_magic, 8);
    buf_u32(&b, MS_FILE_VER + 1u);
    buf_str(&b, "whatever a later format holds");
    seal(&b);
    CHECK(op_atomic_write_file(s_side, b.p, b.len) == 0, "cannot write %s", s_side);
    play(0);
    game_save(0, 'a');
    want("newer: in memory", "a", "", "");
    CHECK(in_file(b.p, b.len) == 1, "newer: the file changed");
    CHECK(access(side_as(".bad-1"), F_OK) != 0, "newer: the file was moved aside");
    free(b.p);
    printf("newer: checked\n");
}

/** @brief The name rule and its odd cases: each file as wanted, all different, none the earlier programs' for the image. */
static void case_names(void) {
    static const char* const k_name[][2] = {
        { "d/card1.mcr", "d/card1.modsave" },         { "d/card1", "d/card1.card.modsave" },
        { "d/card1.mcd", "d/card1.mcd.card.modsave" }, { "d/card1.mcr.mcr", "d/card1.mcr.mcr.card.modsave" },
        { "d/card1.card.mcr", "d/card1.card.mcr.card.modsave" }, { "d/card1.card", "d/card1.card.card.modsave" },
        { "d/card1.mcd.card.mcr", "d/card1.mcd.card.mcr.card.modsave" }, { "d/card1.mcr.bak", "d/card1.mcr.bak.card.modsave" },
        { "d/.mcr", "d/.mcr.card.modsave" },          { "d.mcr/x", "d.mcr/x.card.modsave" },
        { "mcr", "mcr.card.modsave" },                { "card1.mcr", "card1.modsave" },
        { "d/card1.modsave", "d/card1.modsave.card.modsave" },
    };
    enum { N = sizeof k_name / sizeof k_name[0] };
    char got[N][64], earlier[64];
    for (int i = 0; i < N; i++) {
        openpete_modsave_path(got[i], sizeof got[i], k_name[i][0]);
        openpete_modsave_earlier_path(earlier, sizeof earlier, k_name[i][0]);
        CHECK(!strcmp(got[i], k_name[i][1]), "names: %s has %s, want %s", k_name[i][0], got[i], k_name[i][1]);
        CHECK(strcmp(got[i], earlier) != 0, "names: %s has the earlier programs' name", k_name[i][0]);
        for (int k = 0; k < i; k++) CHECK(strcmp(got[i], got[k]) != 0, "names: %s and %s share %s", k_name[i][0], k_name[k][0], got[i]);
    }
    printf("names: checked\n");
}

/** @brief A file without the magic is left as it is, at the mount and at a save. */
static void case_foreign(void) {
    for (int k = 0; k < 2; k++) {
        static const char* const old[3] = { "q", "", "" };
        fresh_card();
        write_shared(old);                                      /* the earlier format, or a text */
        if (k == 0) CHECK(rename(s_shared, s_side) == 0, "cannot place %s", s_side);
        else CHECK(op_atomic_write_file(s_side, "my notes", 8) == 0, "cannot write %s", s_side);
        size_t n0 = 0, n1 = 0;
        uint8_t* before = file_bytes(&n0);
        play(0);
        game_save(0, 'a');
        want("foreign: in memory", "a", "", "");
        uint8_t* after = file_bytes(&n1);
        CHECK(before && after && n0 == n1 && !memcmp(before, after, n0), "foreign: the file changed");
        CHECK(access(side_as(".bad-1"), F_OK) != 0, "foreign: the file was moved aside");
        free(before);
        free(after);
    }
    printf("foreign: checked\n");
}

/** @brief Flip one byte in the middle of the sidecar file. */
static void damage(void) {
    size_t len = 0;
    uint8_t* p = file_bytes(&len);
    CHECK(p != NULL, "damaged: no file to damage");
    if (!p) return;
    p[len / 2] ^= 1;
    CHECK(op_atomic_write_file(s_side, p, len) == 0, "cannot write %s", s_side);
    free(p);
}

/** @brief A damaged file is kept beside the new one; damaged during a session, it loses no game's records. */
static void case_damaged(void) {
    for (int in_session = 0; in_session < 2; in_session++) {
        fresh_card();
        play(0);
        game_save(0, 'a');
        play(1);
        if (!in_session) damage();
        play(1);
        if (in_session) damage();
        game_save(0, 'z');
        CHECK(access(side_as(".bad-1"), F_OK) == 0, "damaged: not moved aside");
        play(1);
        want("damaged: B", "z", "", "");
        play(0);
        want("damaged: A", in_session ? "a" : "", "", "");
    }
    printf("damaged: checked\n");
}

/** @brief Each game takes exactly its own records from the shared file and leaves the file as it is. */
static void case_shared(void) {
    fresh_card();
    static const char* const old[3] = { "zaq", "b", "y" };
    write_shared(old);
    put_rec(0, 0, 'a'); put_rec(0, 1, 'b'); put_rec(0, 2, 'n');
    put_rec(1, 0, 'z');
    uint8_t h0[32], h1[32];
    shared_sum(h0);
    play(1);
    want("shared: B", "z", "", "");
    play(0);
    want("shared: A", "a", "b", "");
    game_save(0, 'c');
    want("shared: A after a save", "ca", "b", "");
    play(0);
    want("shared: A in the next run", "ca", "b", "");
    put_rec(0, 0, 'q');
    play(0);
    want("shared: A with an older copy of the card", "qca", "b", "");
    shared_sum(h1);
    CHECK(!memcmp(h0, h1, 32), "shared: the shared file changed");
    printf("shared: checked\n");
}

/** @brief A shared file that cannot be read at the mount is taken from later, no seed standing for its records. */
static void case_due(void) {
    static const char* const old[3] = { "a", "b", "" };
    for (int late = 0; late < 2; late++) {
        fresh_card();
        write_shared(old);
        put_rec(0, 0, 'a'); put_rec(0, 1, 'b');
        chmod(s_shared, 0200);
        play(0);
        want("due: unreadable at the mount", "", "", "");
        if (late) chmod(s_shared, 0600);
        game_save(2, 'c');
        want("due: after a save", late ? "a" : "", late ? "b" : "", "c");
        chmod(s_shared, 0600);
        play(0);
        want("due: in the next run", "a", "b", "c");
    }
    printf("due: checked\n");
}

/** @brief Of equal game bytes the newer mod data is served: an earlier program's when made since the last read, else the section's own. */
static void case_same_bytes(void) {
    fresh_card();
    put_rec(0, 0, 'a');
    ms_table_t* t = (ms_table_t*)calloc(1, sizeof *t);
    list_append(t, 0, snap_with('a', 7, '1'));
    write_shared_table(t);
    play(0);
    want("same bytes: taken", "1", "", "");
    list_append(t, 0, snap_with('a', 7, '2'));
    write_shared_table(t);
    play(0);
    want("same bytes: the earlier program saved again", "2", "", "");
    const ms_qop_t op = { Q_SNAP, 0, 0, snap_with('a', 7, '3') };
    commit_op(&op);
    play(0);
    want("same bytes: this program saved again", "3", "", "");
    list_append(t, 0, snap_with('z', 9, '9'));                  /* the other game saved there */
    list_append(t, 0, snap_with('a', 7, '2'));
    write_shared_table(t);
    play(0);
    want("same bytes: only the other game saved there since", "3", "", "");
    list_append(t, 0, snap_with('a', 8, '5'));
    list_append(t, 0, snap_with('a', 7, '4'));
    list_append(t, 0, snap_with('z', 9, '9'));
    write_shared_table(t);
    play(0);
    want("same bytes: two of one hash, newest first", "54", "", "");

    /* Another process of this game reads the shared file after this one's mount. */
    fresh_card();
    put_rec(0, 0, 'a');
    play(0);
    list_append(t, 0, snap_with('a', 7, '1'));
    write_shared_table(t);
    const pid_t kid = fork();
    if (kid == 0) {
        play(0);
        const ms_qop_t newer = { Q_SNAP, 0, 0, snap_with('a', 7, '3') };
        commit_op(&newer);
        _exit(0);
    }
    int st = 0;
    waitpid(kid, &st, 0);
    game_save(1, 'b');
    play(0);
    want("same bytes: read there by another process", "3", "b", "");
    free(t);
    printf("same bytes: checked\n");
}

/** @brief 1 when the sidecar file exists. */
static int side_exists(void) { return access(s_side, F_OK) == 0; }

/** @brief A mount writes what it took, and only then and there. */
static void case_mount(void) {
    static const char* const old[3] = { "a", "", "" };
    static const char* const none[3] = { "", "", "" };
    fresh_card();
    write_shared(old);
    put_rec(0, 0, 'a');
    openpete_modsave_armed = 0;
    play(1);
    CHECK(!side_exists() && !openpete_modsave_armed, "mount: wrote or armed for a game the file holds nothing of");
    openpete_modsave_set_mount_quiet(1);
    play(0);
    openpete_modsave_set_mount_quiet(0);
    CHECK(openpete_modsave_armed, "mount: the shared file's records do not arm");
    want("mount: in a movie", "a", "", "");
    openpete_replaying = 1;
    play(0);
    openpete_replaying = 0;
    CHECK(!side_exists(), "mount: a movie's or a rewind's wrote");
    for (int end = 0; end < 3; end++) {     /* rolled back, adopted, adopted with a failed flush */
        remove(s_side);
        openpete_speculative = 1;
        play(0);
        CHECK(!side_exists(), "mount: a speculative tick's wrote");
        if (end == 2) host_op(Q_SNAP, 0, 1, snap_of('f'));
        openpete_speculative = 0;
        if (end) openpete_modsave_spec_commit(end == 1);
        else openpete_modsave_spec_discard();
        CHECK(side_exists(), "mount: not written when the speculation ended (way %d)", end);
        want("mount: after the speculation", "a", "", "");
    }
    remove(s_side);
    play(0);
    write_shared(none);                                         /* an earlier program made a new save file */
    play(1);
    game_save(0, 'z');
    play(0);
    want("mount: after the earlier program's drop", "a", "", "");
    CHECK(op_atomic_write_file(s_shared, "garbage", 7) == 0, "cannot write %s", s_shared);
    play(0);
    uint8_t* p = NULL;
    size_t len = 0;
    CHECK(sidecar_read(s_shared, &p, &len) == 1 && len == 7, "mount: a damaged shared file was moved or changed");
    free(p);
    printf("mount: checked\n");
}

/** @brief Set the live key to a record of @p v bytes at index 0 under a lineage of @p who bytes, as a savestate does; returns the status source's kind and its mod byte. */
static int key_source(uint8_t v, uint8_t who, char* data) {
    uint8_t rec[REC];
    const ms_snap_t* sn = NULL;
    memset(rec, v, sizeof rec);
    memset(&s_blk, 0, sizeof s_blk);
    s_blk.key = KEY_SET;
    sha(rec, sizeof rec, s_blk.hash);
    memset(s_blk.lineage, who, 16);
    const int kind = status_source(&sn);
    *data = kind ? (char)sn->rec[0].data[0] : '-';
    memset(&s_blk, 0, sizeof s_blk);
    return kind;
}

/** @brief A savestate's key finds its own snapshot in the shared file and no other there. */
static void case_key(void) {
    static const char* const old[3] = { "ba", "", "" };
    char d;
    fresh_card();
    write_shared(old);
    put_rec(0, 0, 'b');
    play(0);
    want("key: the card's record alone is taken", "b", "", "");
    CHECK(key_source('a', 7, &d) == 2 && d == 'a', "key: an older save's is not served from the shared file");
    CHECK(key_source('q', 7, &d) == 1 && d == 'b', "key: an unknown hash is not the lineage's newest");
    CHECK(key_source('a', 9, &d) == 0, "key: another lineage's was served");
    put_rec(0, 0, 0);
    remove(s_side);
    play(0);
    CHECK(key_source('a', 7, &d) == 2 && d == 'a', "key: not served with no record on the card");
    printf("key: checked\n");
}

/** @brief Write a sidecar holding game-b's snapshot 'z' and game-a's section of @p body bytes. */
static void write_sections(const ms_buf_t* body) {
    ms_buf_t b = { 0 };
    ms_snap_t* sn = snap_of('z');
    buf_put(&b, k_file_magic, 8);
    buf_u32(&b, MS_FILE_VER);
    size_t at = chunk_begin(&b, MS_CHUNK_GAME);
    buf_str(&b, k_games[0]);
    buf_put(&b, body->p, body->len);
    chunk_end(&b, at);
    at = chunk_begin(&b, MS_CHUNK_GAME);
    buf_str(&b, k_games[1]);
    const size_t in = chunk_begin(&b, MS_CHUNK_SNAP);
    buf_u32(&b, 0);
    put_snap(&b, sn);
    chunk_end(&b, in);
    chunk_end(&b, at);
    seal(&b);
    CHECK(op_atomic_write_file(s_side, b.p, b.len) == 0, "cannot write %s", s_side);
    snap_free(sn);
    free(b.p);
}

/** @brief One unknown chunk holding a string. */
static ms_buf_t unknown_chunk(const char* text) {
    ms_buf_t b = { 0 };
    const size_t at = chunk_begin(&b, 0x33333333u);
    buf_str(&b, text);
    chunk_end(&b, at);
    return b;
}

/** @brief The section's own rules: a bad one, a long tag, a format, a chunk changed by another program, a report's bytes. */
static void case_section(void) {
    fresh_card();
    ms_buf_t bad = { 0 };
    const size_t at = chunk_begin(&bad, MS_CHUNK_SNAP);
    buf_u32(&bad, 0);
    buf_str(&bad, "no snapshot");
    chunk_end(&bad, at);
    write_sections(&bad);
    size_t n0 = 0, n1 = 0;
    uint8_t* f0 = file_bytes(&n0);
    play(0);
    want("section: a bad one", "", "", "");
    CHECK(in_file(f0, n0) == 1 && access(side_as(".bad-1"), F_OK) != 0, "section: the mount changed or moved the file");
    game_save(1, 'a');
    uint8_t* f1 = NULL;
    CHECK(sidecar_read(side_as(".bad-1"), &f1, &n1) == 1 && n0 == n1 && !memcmp(f0, f1, n0),
          "section: the file was not copied aside whole");
    free(f0);
    free(f1);
    play(1);
    want("section: B beside A's bad one", "z", "", "");
    play(0);
    want("section: A after its bad one", "", "a", "");
    write_sections(&bad);
    game_save(2, 'c');
    want("section: gone bad during the session", "", "a", "c");

    free(bad.p);
    char tag[5001];
    memset(tag, 't', sizeof tag - 1);
    tag[sizeof tag - 1] = '\0';
    ms_snap_t* sn = snap_of('l');
    free(sn->tag);
    sn->tag = strdup(tag);
    const ms_qop_t op = { Q_SNAP, 0, 0, sn };
    commit_op(&op);
    play(0);
    want("section: a snapshot with a long tag", "l", "a", "c");
    CHECK(s_sc[0].idx[0].n == 1 && !strcmp(s_sc[0].idx[0].s[0]->tag, tag), "section: the long tag changed");

    size_t rn = 0;
    uint8_t* rep = NULL;
    CHECK(openpete_modsave_sidecar_bytes(0, &rep, &rn) == 1 && in_file(rep, rn) == 1, "section: a report's bytes are not the file's");
    free(rep);
    const ms_qop_t fmt = { Q_FORMAT, 0, 0, NULL };
    commit_op(&fmt);
    play(0);
    want("section: A after a format", "", "", "");
    play(1);
    want("section: B after A's format", "z", "", "");

    ms_buf_t was = unknown_chunk("was"), is = unknown_chunk("is now");
    write_sections(&was);
    play(0);
    write_sections(&is);
    game_save(0, 'a');
    CHECK(in_file(is.p, is.len) == 1 && in_file(was.p, was.len) == 0, "section: a chunk another program changed was put back");
    free(was.p);
    free(is.p);
    printf("section: checked\n");
}

/** @brief Snapshots taken from the shared file survive a sidecar another game, or an unreadable moment, put before the first save. */
static void case_late_file(void) {
    static const char* const old[3] = { "az", "b", "" };
    fresh_card();
    write_shared(old);
    put_rec(0, 0, 'a'); put_rec(0, 1, 'b');
    put_rec(1, 0, 'z');
    int go[2], done[2];
    if (pipe(go) || pipe(done)) { CHECK(0, "pipe"); return; }
    const pid_t b = fork();
    if (b == 0) {
        wait_on(go[0]);
        play(1);
        game_save(1, 'y');
        signal_on(done[1]);
        _exit(s_fail);
    }
    openpete_modsave_set_mount_quiet(1);
    play(0);                            /* no sidecar yet, and none written */
    openpete_modsave_set_mount_quiet(0);
    signal_on(go[1]);
    wait_on(done[0]);                   /* game-b's process wrote one */
    int st = 0;
    waitpid(b, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "late file: game-b's process failed");
    game_save(2, 'c');
    want("late file: A after its save", "a", "b", "c");
    play(1);
    want("late file: B", "z", "y", "");
    close(go[0]); close(go[1]); close(done[0]); close(done[1]);

    fresh_card();
    write_shared(old);
    put_rec(0, 0, 'a'); put_rec(0, 1, 'b');
    play(1);
    game_save(1, 'y');
    chmod(s_side, 0200);
    play(0);
    chmod(s_side, 0600);
    game_save(2, 'c');
    game_save(2, 'd');
    want("late file: A, the sidecar unreadable at the mount", "a", "b", "dc");
    printf("late file: checked\n");
}

/** @brief A save made by a program that writes the shared file, after the game's own file existed, is taken and kept. */
static void case_older_again(void) {
    fresh_card();
    play(0);
    game_save(0, 'a');
    static const char* const old[3] = { "da", "", "" };
    write_shared(old);
    put_rec(0, 0, 'd');
    play(0);
    want("older again: mounted", "da", "", "");
    game_save(1, 'e');
    want("older again: after a save elsewhere", "da", "e", "");
    reset_files();
    s_has_files = 0;
    printf("older again: checked\n");
}

/** @brief An unreadable sidecar is never written over and is merged into once readable. */
static void case_unreadable(void) {
    reset_files();
    mount();
    save(0, 'a', 0);
    size_t len0 = 0;
    uint8_t* before = file_bytes(&len0);
    CHECK(before != NULL, "unreadable: no sidecar after the first save");
    chmod(s_side, 0200);
    mount();
    CHECK(s_sc[0].state == SC_UNREADABLE, "unreadable: mount state %d, want SC_UNREADABLE", s_sc[0].state);
    save(1, 'b', 0);
    chmod(s_side, 0600);
    size_t len1 = 0;
    uint8_t* after = file_bytes(&len1);
    CHECK(before && after && len0 == len1 && !memcmp(before, after, len0),
          "unreadable: the sidecar changed under a save (%zu -> %zu bytes)", len0, len1);
    free(before);
    free(after);
    /* Unreadable at the save only: mounted readable, then made unreadable. */
    mount();
    chmod(s_side, 0200);
    save(2, 'c', 0);
    chmod(s_side, 0600);
    CHECK(!strcmp(tags_at(0), "a") && !strcmp(tags_at(2), ""),
          "unreadable at the save: index 0 \"%s\" index 2 \"%s\", want \"a\" and \"\"", tags_at(0), tags_at(2));
    /* Readable again: the next save merges the file's index 0 with this process's saves. */
    save(1, 'd', 0);
    CHECK(!strcmp(tags_at(0), "a"), "recovered: index 0 \"%s\", want \"a\"", tags_at(0));
    CHECK(!strcmp(tags_at(1), "d"), "recovered: index 1 \"%s\", want \"d\"", tags_at(1));
    CHECK(!strcmp(tags_at(2), "c"), "recovered: index 2 \"%s\", want \"c\"", tags_at(2));
    printf("unreadable: file unchanged by a save while unreadable; merged once readable "
           "(index 0 \"%s\", 1 \"%s\", 2 \"%s\")\n", tags_at(0), tags_at(1), tags_at(2));
}

/** @brief Saves made while the file cannot be written are merged in the order of their last save: one saved again is newer than those between. */
static void case_saved_again(void) {
    reset_files();
    mount();
    save(0, 'z', 0);
    chmod(s_side, 0200);
    for (const char* c = "abcda"; *c; c++) save(0, (uint8_t)*c, 0);
    chmod(s_side, 0600);
    save(0, 'e', 0);
    CHECK(!strcmp(tags_at(0), "eadc"), "saved again: index 0 \"%s\", want \"eadc\"", tags_at(0));
    printf("saved again: index 0 \"%s\"\n", tags_at(0));
}

/** @brief Two processes on one card in sequence: A saves index 1, then B saves index 2; both then save index 3. */
static void case_sequence(void) {
    reset_files();
    mount();
    save(0, 'a', 0);
    int to_b[2], to_a[2];
    if (pipe(to_b) || pipe(to_a)) { CHECK(0, "pipe"); return; }
    const pid_t b = fork();
    if (b == 0) {
        mount();                        /* B holds index 0 only */
        signal_on(to_a[1]);
        wait_on(to_b[0]);               /* A saved index 1 */
        save(2, 'c', 1);
        signal_on(to_a[1]);
        wait_on(to_b[0]);               /* A saved index 3 */
        save(3, 'f', 1);
        _exit(0);
    }
    wait_on(to_a[0]);                   /* B mounted */
    save(1, 'b', 0);
    signal_on(to_b[1]);
    wait_on(to_a[0]);                   /* B saved index 2 */
    save(3, 'e', 0);
    signal_on(to_b[1]);
    int st = 0;
    waitpid(b, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "sequence: process B failed");
    CHECK(!strcmp(tags_at(0), "a"), "sequence: index 0 \"%s\", want \"a\"", tags_at(0));
    CHECK(!strcmp(tags_at(1), "b"), "sequence: index 1 \"%s\", want \"b\" (A's save)", tags_at(1));
    CHECK(!strcmp(tags_at(2), "c"), "sequence: index 2 \"%s\", want \"c\" (B's save)", tags_at(2));
    CHECK(!strcmp(tags_at(3), "fe"), "sequence: index 3 \"%s\", want \"fe\" (B's, then A's)", tags_at(3));
    printf("sequence: index 0 \"%s\", 1 \"%s\", 2 \"%s\", 3 \"%s\"\n", tags_at(0), tags_at(1), tags_at(2), tags_at(3));
    close(to_b[0]); close(to_b[1]); close(to_a[0]); close(to_a[1]);
}

/** @brief Two processes each save 40 snapshots to their own index at once. */
static void case_concurrent(void) {
    reset_files();
    mount();
    save(0, 'a', 0);
    int go[2];
    if (pipe(go)) { CHECK(0, "pipe"); return; }
    pid_t kid[2];
    for (int w = 0; w < 2; w++) {
        kid[w] = fork();
        if (kid[w] == 0) {
            mount();
            char c;
            if (read(go[0], &c, 1) != 1) _exit(3);
            for (int k = 0; k < 40; k++) save(4 + w, (uint8_t)('A' + k), (uint8_t)(2 + w));
            _exit(0);
        }
    }
    if (write(go[1], "xx", 2) != 2) CHECK(0, "release");
    for (int w = 0; w < 2; w++) {
        int st = 0;
        waitpid(kid[w], &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "concurrent: process %d failed", w);
    }
    /* Each index: the newest MS_CAP of its process's 40 saves ('A' + 39 first). */
    char want[MS_CAP + 1];
    for (int k = 0; k < MS_CAP; k++) want[k] = (char)('A' + 39 - k);
    want[MS_CAP] = '\0';
    CHECK(!strcmp(tags_at(4), want), "concurrent: index 4 \"%s\", want \"%s\"", tags_at(4), want);
    CHECK(!strcmp(tags_at(5), want), "concurrent: index 5 \"%s\", want \"%s\"", tags_at(5), want);
    CHECK(!strcmp(tags_at(0), "a"), "concurrent: index 0 \"%s\", want \"a\"", tags_at(0));
    printf("concurrent: index 4 \"%s\", 5 \"%s\", 0 \"%s\"\n", tags_at(4), tags_at(5), tags_at(0));
    close(go[0]); close(go[1]);
}

/** @brief Two processes, a game each, each save 40 snapshots to index 0 at once. */
static void case_concurrent_games(void) {
    fresh_card();
    int go[2];
    if (pipe(go)) { CHECK(0, "pipe"); return; }
    pid_t kid[2];
    for (int g = 0; g < 2; g++) {
        kid[g] = fork();
        if (kid[g] == 0) {
            play(g);
            wait_on(go[0]);
            for (int k = 0; k < 40; k++) game_save(0, (uint8_t)('A' + k + g));
            _exit(s_fail);
        }
    }
    if (write(go[1], "xx", 2) != 2) CHECK(0, "release");
    for (int g = 0; g < 2; g++) {
        int st = 0;
        waitpid(kid[g], &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "concurrent games: process %d failed", g);
    }
    for (int g = 0; g < 2; g++) {
        const char w[MS_CAP + 1] = { (char)('h' + g), (char)('g' + g), (char)('f' + g), (char)('e' + g), '\0' };
        play(g);
        want(g ? "concurrent games: B" : "concurrent games: A", w, "", "");
    }
    close(go[0]); close(go[1]);
    printf("concurrent games: checked\n");
}

/** @brief Run the cases in the scratch directory argv[1]. */
int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: mod_save_sidecar_test <scratch dir>\n"); return 2; }
    if (getuid() == 0) { printf("mod_save_sidecar_test: SKIP (root reads a 0200 file)\n"); return 0; }
    mkdir(argv[1], 0755);
    snprintf(s_card, sizeof s_card, "%s/card1.mcr", argv[1]);
    openpete_modsave_path(s_side, sizeof s_side, s_card);
    openpete_modsave_earlier_path(s_shared, sizeof s_shared, s_card);
    case_names();
    case_foreign();
    case_two_games();
    case_carried();
    case_newer();
    case_damaged();
    case_concurrent_games();
    case_late_file();
    case_same_bytes();
    case_mount();
    case_key();
    case_section();
    case_shared();
    case_due();
    case_older_again();
    case_unreadable();
    case_saved_again();
    case_sequence();
    case_concurrent();
    reset_files();
    printf("mod_save_sidecar_test: %s\n", s_fail ? "FAIL" : "PASS");
    return s_fail;
}
