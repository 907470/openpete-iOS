/* memcard_test - the host memory card's persistence against failed and
 * interrupted writes and against card files it did not create.
 *
 * Cases, each on a fresh card directory under the path given as argv[1]
 * (default: a directory under /tmp):
 *   kill    a child process starts replacing a 128 KiB card through the
 *           atomic-file helper, writes half of the new image and is killed
 *           before the commit; the old card must be byte-identical after.
 *   fail    OPENPETE_WRITE_FAIL injects a failure after 65536 bytes into
 *           the card write; the game-facing calls must return the libmcrd
 *           error McErrCardInvalid (2), the file on disk must be unchanged
 *           and the in-memory card must still read the old contents.
 *           With the injection removed, the next save, creation and frame
 *           write reach the file, also on a card that could not be made at
 *           its first use. Frames lost at a runahead adoption refuse the
 *           next one, so the game writes the record again.
 *   lost    a directory frame lost at an adoption refuses every record
 *           frame until the game has written or read that frame; a lost save
 *           raises a notification; a loaded state ends the refusals.
 *   folder  a --card1 path in a folder that does not exist is refused by
 *           the startup check, and one in an existing folder passes. One
 *           that names a folder is refused, and the folder keeps its name
 *           and files, also when the card is used without the check.
 *   bad     a truncated card, an unknown 131200-byte file and a 131200-
 *           byte image with the PSP/PS3 .vmp magic: the first two are
 *           renamed to <name>.bad-1 with their bytes intact and a fresh
 *           card is provisioned; the .vmp is loaded read-only, never
 *           rewritten, and a save to it is refused with McErrCardInvalid.
 *   deleted a card whose free blocks all held deleted files takes a new
 *           file; a card full of files refuses it as full.
 *   frames  64 BIOS frame writes (one 8 KiB block); the card file must
 *           keep its inode (written in place) and hold the new frames.
 *           Run alone (`memcard_test DIR frames`) under strace to count
 *           the bytes written per frame.
 *   merge   two instances on one card file: a forked child stands for a
 *           second process that loaded the same card. Saves to different
 *           files and to different BIOS frames merge, each instance taking
 *           the other's frames; a save to the file or frame the other
 *           instance changed is refused (McErrCardInvalid, -1 for the
 *           frame) and its retry succeeds; a card lock held past the wait
 *           refuses the save without refusing the one after the release.
 *   unread  another program saves to the card, or replaces it by a file of
 *           another format, and this instance cannot read it at its own
 *           save: the save is refused and the file keeps its bytes. Once
 *           the card can be read, or the file is gone, the next save lands.
 *   backup  the copies in "backups" beside the card. A savestate load
 *           (openpete_memcard_state_loaded) stores the card as it stands,
 *           and the one from before a save the load fell into; a write into
 *           a block another program changed stores the card first. A file a
 *           player put or renamed in a backup's folder stays. The
 *           cases save whole Spyro 2 records frame by frame and ask which
 *           valid records the card and the backups hold afterwards.
 */

#include "openpete_atomic_file.h"
#include "openpete_memcard.h"
#include "openpete.h"
#include "openpete_paths.h"

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "openpete_mods.h"
#include "openpete_modsave.h"
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Link-time stand-ins for the runtime the card module reads. */
int openpete_speculative = 0;
unsigned openpete_frame = 0;

/* The notifications posted, and the text of the last. */
static int s_notices;
static char s_notice[128];
void openpete_osd_notify(const char* source, const char* key, uint32_t timeout_ms, const char* fmt, ...) {
    va_list ap;
    (void)source; (void)key; (void)timeout_ms;
    va_start(ap, fmt);
    vsnprintf(s_notice, sizeof s_notice, fmt, ap);
    va_end(ap);
    s_notices++;
}
const char* openpete_mods_modset_tag(void) { return ""; }
/* No game descriptor: the card-level .modset path runs, and the save-record
 * hooks the card module calls do nothing. */
static const game_mod_desc_t s_no_desc;
/** @brief Stand-in: a game with no mod-layer surfaces. */
const game_mod_desc_t* openpete_mods_game_desc(void) { return &s_no_desc; }
/** @brief Stand-in: no save records. */
void openpete_modsave_card_mounted(int slot, const char* image_path, int adopt) { (void)slot; (void)image_path; (void)adopt; }
/** @brief Stand-in: no save records. */
void openpete_modsave_card_write(int slot, const char* name, const uint8_t* file, size_t file_len,
                                 int ofs, int bytes, int flushed) {
    (void)slot; (void)name; (void)file; (void)file_len; (void)ofs; (void)bytes; (void)flushed;
}
/** @brief Stand-in: no save records. */
void openpete_modsave_card_frame_write(int slot, int frame) { (void)slot; (void)frame; }
/** @brief Stand-in: no save records. */
void openpete_modsave_card_format(int slot) { (void)slot; }
/** @brief Stand-in: no save records. */
void openpete_modsave_spec_discard(void) {}
/** @brief Stand-in: no save records. */
void openpete_modsave_spec_commit(int flushed) { (void)flushed; }

#define CARD_SIZE 131072
static char s_root[512];
static int  s_case = 0;

/** @brief Print a failure line and return 1. */
static int fail(const char* what) {
    fprintf(stderr, "FAIL: %s\n", what);
    return 1;
}

/** @brief Create a fresh card directory for the next case and point the card module at it with both slots reset.
 *
 * The module's per-slot state is static, so each case runs in its own
 * child process; this is called at the start of the child.
 * @param out Receives the directory path.
 * @param cap Capacity of out. */
static void fresh_dir(char* out, size_t cap) {
    snprintf(out, cap, "%s/case%d", s_root, ++s_case);
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s'", out, out);
    if (system(cmd) != 0) { perror("mkdir"); exit(2); }
    openpete_memcard_set_dir_override(out);
    openpete_memcard_set_presence(1, 0);
    openpete_memcard_init();
}

/** @brief Read a whole file into a malloc'd buffer.
 *
 * @param path File path.
 * @param len Receives its length.
 * @return The buffer, or NULL when the file cannot be read. */
static unsigned char* slurp(const char* path, long* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    rewind(f);
    unsigned char* b = malloc((size_t)*len + 1);
    if (b && fread(b, 1, (size_t)*len, f) != (size_t)*len) { free(b); b = NULL; }
    fclose(f);
    return b;
}

/** @brief Write a card-image fixture: header bytes, then a formatted raw card, cut to len bytes.
 *
 * The header is magic followed by 0x7E filler up to hdr bytes; the card
 * after it has the "MC" header frame and 15 free directory frames.
 * @return 0 on success. */
static int write_fixture(const char* path, long len, long hdr, const char* magic, size_t magic_len) {
    static unsigned char card[CARD_SIZE];
    memset(card, 0, sizeof card);
    card[0] = 'M'; card[1] = 'C';
    for (int i = 1; i <= 15; i++) {
        unsigned char* de = &card[i * 128];
        de[0] = 0xA0; de[8] = 0xFF; de[9] = 0xFF;
    }
    for (int i = 0; i <= 15; i++) {
        unsigned char x = 0;
        for (int k = 0; k < 127; k++) x ^= card[i * 128 + k];
        card[i * 128 + 127] = x;
    }
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    for (long i = 0; i < len; i++)
        fputc(i < (long)magic_len ? magic[i] : i < hdr ? 0x7E : card[i - hdr], f);
    return fclose(f);
}

/** @brief Provision card 1 and save one 1-block file "TESTFILE" holding 0x11 bytes through the libmcrd calls.
 * @return 0 when both calls succeeded. */
static int seed_card(void) {
    unsigned char buf[8192];
    memset(buf, 0x11, sizeof buf);
    if (openpete_memcard_create(0x00, "TESTFILE", 1) != 0) return -1;
    return openpete_memcard_write(0x00, "TESTFILE", buf, 0, sizeof buf);
}

/** @brief A replacement killed between its writes and its commit leaves the old card whole. */
static int case_kill(void) {
    char dir[600], path[700];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    if (seed_card() != 0) return fail("kill: seeding the card failed");
    long n0 = 0;
    unsigned char* before = slurp(path, &n0);
    if (!before || n0 != CARD_SIZE) return fail("kill: seeded card missing");

    pid_t pid = fork();
    if (pid == 0) {
        op_atomic_file_t af;
        static unsigned char img[CARD_SIZE];
        memset(img, 0x5A, sizeof img);
        if (op_atomic_file_open(&af, path) != 0) _exit(3);
        fwrite(img, 1, CARD_SIZE / 2, af.f);
        fflush(af.f);
        raise(SIGKILL);   /* killed mid-write: no commit, no cleanup */
        _exit(4);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (!WIFSIGNALED(st) || WTERMSIG(st) != SIGKILL) return fail("kill: child was not killed");

    long n1 = 0;
    unsigned char* after = slurp(path, &n1);
    int rc = 0;
    if (!after || n1 != CARD_SIZE || memcmp(before, after, CARD_SIZE) != 0)
        rc = fail("kill: the card changed under an uncommitted write");
    printf("kill: card after kill-at-65536-bytes: %ld bytes, %s\n", n1,
           rc ? "CHANGED" : "identical to before");
    free(before);
    free(after);
    return rc;
}

/** @brief An injected write failure reaches the game as McErrCardInvalid and leaves disk and memory on the old card. */
static int case_fail(void) {
    char dir[600], path[700];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    if (seed_card() != 0) return fail("fail: seeding the card failed");
    long n0 = 0;
    unsigned char* before = slurp(path, &n0);

    setenv("OPENPETE_WRITE_FAIL", "card1.mcr:65536", 1);
    unsigned char buf[8192];
    memset(buf, 0x22, sizeof buf);
    int w = openpete_memcard_write(0x00, "TESTFILE", buf, 0, sizeof buf);
    int cmds = -1, rslt = -1;
    openpete_memcard_sync(0, &cmds, &rslt);
    int c = openpete_memcard_create(0x00, "SECOND", 1);
    int f = openpete_memcard_format(0x00);
    unsigned char frame[128];
    memset(frame, 0x33, sizeof frame);
    int fw = openpete_memcard_write_frame(0, 70, frame);
    unsetenv("OPENPETE_WRITE_FAIL");
    printf("fail: write=%d sync rslt=%d create=%d format=%d write_frame=%d\n", w, rslt, c, f, fw);

    int rc = 0;
    if (w != 2 || rslt != 2) rc |= fail("fail: MemCardWriteFile did not report McErrCardInvalid");
    if (c != 2) rc |= fail("fail: MemCardCreateFile did not report McErrCardInvalid");
    if (f != 2) rc |= fail("fail: MemCardFormat did not report McErrCardInvalid");
    if (fw != -1) rc |= fail("fail: the BIOS frame write did not report failure");

    long n1 = 0;
    unsigned char* after = slurp(path, &n1);
    if (!after || n1 != n0 || memcmp(before, after, (size_t)n0) != 0)
        rc |= fail("fail: the card file changed");
    unsigned char back[8192];
    if (openpete_memcard_read(0x00, "TESTFILE", back, 0, sizeof back) != 0 || back[0] != 0x11)
        rc |= fail("fail: the in-memory card kept the failed write");
    free(before);
    free(after);

    /* The disk is freed: the player saves again. */
    w = openpete_memcard_write(0x00, "TESTFILE", buf, 0, sizeof buf);
    c = openpete_memcard_create(0x00, "SECOND", 1);
    fw = openpete_memcard_write_frame(0, 200, frame);
    after = slurp(path, &n1);
    const int landed = after && n1 == CARD_SIZE && after[8192] == 0x22 && after[2 * 128] == 0x51 && after[200 * 128] == 0x33;
    printf("fail: after the failure: write=%d create=%d write_frame=%d on disk=%d\n", w, c, fw, landed);
    if (w != 0 || c != 0 || fw != 0 || !landed) rc |= fail("fail: a save after a failed one was refused");
    free(after);
    return rc;
}

/** @brief A card whose file could not be made at its first use is made by the first save that can.
 * @return 0 when it is, once on a committed tick and once on a rolled-back one. */
static int case_fail_first(void) {
    int rc = 0;
    for (int spec = 0; spec < 2; spec++) {
        char dir[600], path[700];
        fresh_dir(dir, sizeof dir);
        snprintf(path, sizeof path, "%s/card%d.mcr", dir, spec + 1);
        openpete_memcard_set_presence(1, 1);
        setenv("OPENPETE_WRITE_FAIL", ".mcr", 1);
        openpete_speculative = spec;
        openpete_memcard_exist(spec << 4, NULL, NULL);
        openpete_speculative = 0;
        openpete_memcard_spec_rollback();
        unsetenv("OPENPETE_WRITE_FAIL");
        const int none = access(path, F_OK) != 0;
        const int c = openpete_memcard_create(spec << 4, "TESTFILE", 1);
        struct stat st;
        const int made = stat(path, &st) == 0 && st.st_size == CARD_SIZE;
        printf("fail: card not made at its first use (speculative=%d): absent=%d, create=%d made=%d\n", spec, none, c, made);
        if (!none || c != 0 || !made) rc |= fail("fail: a card that could not be made at first stays refused");
    }
    return rc;
}

/** @brief Load one card file of the given shape and report what the module made of it.
 *
 * @param label Case label for the output.
 * @param len File length.
 * @param hdr Header length before the card image.
 * @param magic Leading bytes, or NULL.
 * @param magic_len Their count.
 * @param want_aside 1 when the file must be moved to .bad-1, 0 when it must stay in place read-only.
 * @return 0 on the expected outcome. */
static int bad_one(const char* label, long len, long hdr, const char* magic, size_t magic_len, int want_aside) {
    char dir[600], path[700], aside[720];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    snprintf(aside, sizeof aside, "%s.bad-1", path);
    if (write_fixture(path, len, hdr, magic, magic_len) != 0) return fail("bad: fixture write");
    long n0 = 0;
    unsigned char* orig = slurp(path, &n0);

    int ex = openpete_memcard_exist(0x00, NULL, NULL);
    unsigned char buf[128] = {0};
    int save = openpete_memcard_create(0x00, "TESTFILE", 1);
    (void)buf;

    struct stat st_path, st_aside;
    int have_aside = stat(aside, &st_aside) == 0;
    int have_path = stat(path, &st_path) == 0;
    long na = 0;
    unsigned char* kept = slurp(want_aside ? aside : path, &na);
    int intact = kept && na == n0 && memcmp(kept, orig, (size_t)n0) == 0;
    printf("bad %-26s %6ld bytes: exist=%d create=%d aside=%s card=%ld bytes original %s\n",
           label, len, ex, save, have_aside ? "yes" : "no",
           have_path ? (long)st_path.st_size : -1L, intact ? "intact" : "LOST");
    int rc = 0;
    if (!intact) rc |= fail("bad: the original bytes were not kept");
    if (want_aside) {
        if (!have_aside) rc |= fail("bad: not moved aside");
        if (!have_path || st_path.st_size != CARD_SIZE) rc |= fail("bad: no fresh card provisioned");
        if (save != 0) rc |= fail("bad: the fresh card refused a save");
    } else {
        if (have_aside) rc |= fail("bad: a recognised image was moved aside");
        if (save != 2) rc |= fail("bad: a save to a read-only image was not refused");
    }
    free(orig);
    free(kept);
    return rc;
}

/** @brief A truncated card is moved aside and replaced. */
static int bad_truncated(void) { return bad_one("truncated .mcr", 70000, 0, NULL, 0, 1); }
/** @brief A 131200-byte file with no known header is moved aside and replaced. */
static int bad_unknown(void) { return bad_one("unknown header (.gme)", 131200, 128, "XXXX", 4, 1); }
/** @brief A PSP/PS3 .vmp image is loaded read-only in place. */
static int bad_vmp(void) { return bad_one(".vmp (\\0PMV header)", 131200, 128, "\0PMV", 4, 0); }
/** @brief A DexDrive .gme image is loaded read-only in place. */
static int bad_dexdrive(void) { return bad_one("DexDrive .gme", 3904 + CARD_SIZE, 3904, "123-456-STD", 11, 0); }

/** @brief 64 BIOS frame writes update the card in place and land on disk. */
static int case_frames(void) {
    char dir[600], path[700];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    if (openpete_memcard_exist(0x00, NULL, NULL) != 1) return fail("frames: no card");
    struct stat st0, st1;
    if (stat(path, &st0) != 0) return fail("frames: card not provisioned");
    unsigned char frame[128];
    for (int i = 0; i < 64; i++) {
        memset(frame, 0x40 + i, sizeof frame);
        if (openpete_memcard_write_frame(0, 64 + i, frame) != 0) return fail("frames: write failed");
    }
    long n = 0;
    unsigned char* img = slurp(path, &n);
    int rc = 0;
    if (!img || n != CARD_SIZE) rc |= fail("frames: card size changed");
    for (int i = 0; img && i < 64; i++)
        if (img[(64 + i) * 128] != 0x40 + i || img[(64 + i) * 128 + 127] != 0x40 + i) {
            rc |= fail("frames: a frame did not reach the file");
            break;
        }
    if (stat(path, &st1) != 0 || st1.st_ino != st0.st_ino)
        printf("frames: card file replaced (whole-image writes)\n");
    else
        printf("frames: card file updated in place (same inode)\n");
    free(img);
    return rc;
}

/** @brief Run fn in a forked child that stands for a second instance holding the same card state, and wait for it.
 * @return 0 when the child returned 0. */
static int other_instance(int (*fn)(void)) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) _exit(fn());
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/** @brief Fill an 8 KiB buffer with v and write it to the named file through MemCardWriteFile.
 * @return The libmcrd result. */
static int save_fill(const char* name, int v) {
    unsigned char buf[8192];
    memset(buf, v, sizeof buf);
    return openpete_memcard_write(0x00, name, buf, 0, sizeof buf);
}

/** @brief Second instance: create and fill "BFILE". */
static int b_new_file(void) {
    return openpete_memcard_create(0x00, "BFILE", 1) != 0 || save_fill("BFILE", 0x44) != 0;
}
/** @brief Second instance: overwrite "TESTFILE". */
static int b_same_file(void) { return save_fill("TESTFILE", 0x22) != 0; }
/* The fill byte the second instance writes to frame 200. */
static int s_b_fill = 0x55;
/** @brief Second instance: write BIOS frame 200 filled with s_b_fill. */
static int b_frame_200(void) {
    unsigned char fr[128];
    memset(fr, s_b_fill, sizeof fr);
    return openpete_memcard_write_frame(0, 200, fr) != 0;
}

/** @brief Read byte 0 of the named file through MemCardReadFile, or -1. */
static int first_byte(const char* name) {
    unsigned char b[1];
    return openpete_memcard_read(0x00, name, b, 0, 1) == 0 ? b[0] : -1;
}

/** @brief Write directory frame blk of the card with a state, its checksum right, and no file name. */
static int put_dir_frame(int blk, int state) {
    unsigned char de[128] = { 0 };
    de[0] = (unsigned char)state;
    de[8] = 0xFF; de[9] = 0xFF;
    for (int i = 0; i < 127; i++) de[127] ^= de[i];
    return openpete_memcard_write_frame(0, blk, de);
}

/** @brief A new file goes into blocks of deleted files and never into a block in use.
 * @return 0 when both hold. */
static int case_deleted(void) {
    char dir[600];
    fresh_dir(dir, sizeof dir);
    if (seed_card() != 0) return fail("deleted: seeding the card failed");
    /* Block 1 holds TESTFILE, 2 to 14 deleted files of each kind of block, 15 a file in use. */
    for (int blk = 2; blk <= 15; blk++)
        if (put_dir_frame(blk, blk == 15 ? 0x51 : 0xA1 + blk % 3) != 0) return fail("deleted: a frame was refused");
    const int full = openpete_memcard_create(0x00, "TOOLARGE", 14);
    const int made = openpete_memcard_create(0x00, "NEWFILE", 13);
    const int wrote = save_fill("NEWFILE", 0x44);
    unsigned char used[128];
    openpete_memcard_read_frame(0, 15, used);
    const int again = openpete_memcard_create(0x00, "ONEMORE", 1);
    printf("deleted: 14 blocks=%d, 13 blocks=%d write=%d, one more=%d, block in use=0x%02x\n", full, made, wrote, again, used[0]);
    return full == 7 && made == 0 && wrote == 0 && again == 7 && used[0] == 0x51 && first_byte("TESTFILE") == 0x11 &&
           first_byte("NEWFILE") == 0x44 ? 0 : fail("deleted: the blocks of deleted files do not count as free, or a file was overwritten");
}

/** @brief Two instances on one card: different files and frames merge, the same file or frame refuses then retries, a held lock refuses without poisoning.
 * @return 0 when every verdict holds. */
static int case_merge(void) {
    char dir[600], path[700], lockp[720];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    snprintf(lockp, sizeof lockp, "%s.lock", path);
    if (seed_card() != 0) return fail("merge: seeding the card failed");
    int rc = 0;
    unsigned fl0, ad, rf, lo;

    /* Different files: B creates BFILE, A then saves TESTFILE. */
    if (other_instance(b_new_file) != 0) return fail("merge: second instance save failed");
    const int a_diff = save_fill("TESTFILE", 0x33);
    long n = 0;
    unsigned char* img = slurp(path, &n);
    const int both = img && n == CARD_SIZE && img[8192] == 0x33 && img[2 * 8192] == 0x44;
    free(img);
    openpete_memcard_merge_counts(&fl0, &ad, &rf, &lo);
    printf("merge: different files: save=%d file holds both=%d read BFILE=0x%02x adopted=%u refused=%u\n",
           a_diff, both, first_byte("BFILE") & 0xFF, ad, rf);
    if (a_diff != 0 || !both || first_byte("BFILE") != 0x44 || ad == 0 || rf != 0)
        rc |= fail("merge: saves to different files did not merge");

    /* Same file: B overwrites TESTFILE, A's save of it is refused, the retry lands. */
    if (other_instance(b_same_file) != 0) return fail("merge: second instance same-file save failed");
    const int a_same = save_fill("TESTFILE", 0x66);
    const int seen = first_byte("TESTFILE");
    const int retry = save_fill("TESTFILE", 0x66);
    img = slurp(path, &n);
    const int landed = img && n == CARD_SIZE && img[8192] == 0x66 && img[2 * 8192] == 0x44;
    free(img);
    openpete_memcard_merge_counts(NULL, NULL, &rf, NULL);
    printf("merge: same file: save=%d then reads 0x%02x, retry=%d landed=%d refused frames=%u\n",
           a_same, seen & 0xFF, retry, landed, rf);
    if (a_same != 2 || seen != 0x22 || retry != 0 || !landed || rf == 0)
        rc |= fail("merge: a save to a file the other instance changed was not refused then retried");

    /* BIOS frames: B writes frame 200; A's frame 201 merges, A's frame 200 refuses then retries. */
    unsigned char fr[128], back[128];
    memset(fr, 0x77, sizeof fr);
    if (other_instance(b_frame_200) != 0) return fail("merge: second instance frame write failed");
    const int f201 = openpete_memcard_write_frame(0, 201, fr);
    openpete_memcard_read_frame(0, 200, back);
    const int took200 = back[0] == 0x55;
    s_b_fill = 0x56;
    if (other_instance(b_frame_200) != 0) return fail("merge: second instance frame write failed");
    fr[0] = 0x78;
    const int f200 = openpete_memcard_write_frame(0, 200, fr);
    const int f200r = openpete_memcard_write_frame(0, 200, fr);
    img = slurp(path, &n);
    const int frames_ok = img && n == CARD_SIZE && img[200 * 128] == 0x78 && img[201 * 128] == 0x77;
    free(img);
    printf("merge: frames: other frame=%d took B's frame=%d same frame=%d retry=%d on disk=%d\n",
           f201, took200, f200, f200r, frames_ok);
    if (f201 != 0 || !took200 || f200 != -1 || f200r != 0 || !frames_ok)
        rc |= fail("merge: BIOS frame writes did not merge, refuse and retry");

    /* A lock held past the wait refuses the save; after release the next save lands. */
    intptr_t held = 0;
    if (openpete_paths_lock(lockp, &held) != 0) return fail("merge: could not take the card lock");
    const int locked = save_fill("TESTFILE", 0x88);
    openpete_paths_unlock(held);
    const int after = save_fill("TESTFILE", 0x99);
    img = slurp(path, &n);
    const int after_ok = img && n == CARD_SIZE && img[8192] == 0x99;
    free(img);
    openpete_memcard_merge_counts(NULL, NULL, NULL, &lo);
    printf("merge: lock held: save=%d lock refusals=%u, after release save=%d on disk=%d\n",
           locked, lo, after, after_ok);
    if (locked != 2 || lo != 1 || after != 0 || !after_ok)
        rc |= fail("merge: a held lock did not refuse, or poisoned the next save");
    return rc;
}

/** @brief Report whether a file holds exactly the bytes given. */
static int file_is(const char* path, const unsigned char* want, long len) {
    long n = 0;
    unsigned char* got = slurp(path, &n);
    const int same = got && n == len && memcmp(got, want, (size_t)len) == 0;
    free(got);
    return same;
}

/** @brief Save through both card paths, the libmcrd write and a BIOS frame of the same block, with one byte value.
 * @return The number of the two that were refused. */
static int save_both(int v) {
    unsigned char fr[128];
    memset(fr, v, sizeof fr);
    return (save_fill("TESTFILE", v) != 0) + (openpete_memcard_write_frame(0, 70, fr) != 0);
}

/** @brief Report whether the slot's card counts as unreadable for a state from another folder, and has no copy made of it before the load. */
static int load_refused(void) {
    const uint8_t* image = NULL;
    return openpete_memcard_card_file(0, &image) == OPENPETE_CARD_UNREADABLE && !image &&
           openpete_memcard_backup_before_load(0) == -1;
}

/** @brief A save onto a card file that is there and cannot be read is refused and leaves the file alone.
 *
 * Both orders of two programs' writes: the other's before this one's,
 * where the file is unreadable when this one saves, and the other's after
 * it. The mode 0200 stands for a file another
 * program holds: opening it for reading fails while replacing it works.
 * @return 0 when no write replaced the other program's bytes. */
static int case_unread(void) {
    char dir[600], path[700];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    if (geteuid() == 0) { printf("unread: not run as root\n"); return 0; }
    if (seed_card() != 0) return fail("unread: seeding the card failed");
    int rc = 0;
    long n = 0;

    /* The other's save, then this one's, while the file cannot be read. */
    if (other_instance(b_same_file) != 0) return fail("unread: second instance save failed");
    unsigned char* theirs = slurp(path, &n);
    if (!theirs || chmod(path, 0200) != 0) return fail("unread: chmod failed");
    const int held = save_both(0x66), told = load_refused();
    if (chmod(path, 0644) != 0) return fail("unread: chmod failed");
    const int kept = file_is(path, theirs, n);
    free(theirs);
    /* It can be read again: refused once more for the change, then written. */
    const int first = save_fill("TESTFILE", 0x66), second = save_both(0x66);
    printf("unread: other's save, file held: refused=%d of 2, kept=%d; let go: save=%d, again refused=%d\n", held, kept, first, second);
    if (held != 2 || !kept) rc |= fail("unread: a card that could not be read was overwritten");
    if (!told) rc |= fail("unread: a state from another folder loads over a card that cannot be read");
    if (first != 2 || second != 0) rc |= fail("unread: the card did not take saves again");

    /* This one's save, then the other's: the other's stays. */
    if (other_instance(b_same_file) != 0) return fail("unread: second instance save failed");
    theirs = slurp(path, &n);
    const int after = theirs && theirs[8192] == 0x22;
    free(theirs);
    if (!after) rc |= fail("unread: the later save of the other instance is not on the card");
    return rc;
}

/** @brief A save onto a file another program made of the card, in another format or of no length, is refused; a card that is gone is made again.
 * @return 0 when both hold. */
static int case_replaced(void) {
    static const long k_len[] = { 3904 + CARD_SIZE, 0 };
    char dir[600], path[700];
    fresh_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/card1.mcr", dir);
    if (seed_card() != 0) return fail("unread: seeding the card failed");
    int rc = 0;
    long n = 0;
    for (int i = 0; i < 2; i++) {
        if (write_fixture(path, k_len[i], k_len[i] ? 3904 : 0, "123-456-STD", k_len[i] ? 11 : 0) != 0) return fail("unread: fixture write");
        unsigned char* theirs = slurp(path, &n);
        const int refused = save_both(0x77), same = theirs && file_is(path, theirs, n);
        free(theirs);
        printf("unread: file of %ld bytes: refused=%d of 2, kept=%d\n", k_len[i], refused, same);
        if (refused != 2 || !same) rc |= fail("unread: a file that is no raw card was written into");
        const uint8_t* image = NULL;
        if (openpete_memcard_card_file(0, &image) != OPENPETE_CARD_UNREADABLE)
            rc |= fail("unread: a file that is no raw card counts as a card for a state from another folder");
    }
    /* A card that was deleted is made again, with what it held. */
    if (remove(path) != 0) return fail("unread: remove failed");
    const int gone = save_both(0x88);
    unsigned char* img = slurp(path, &n);
    printf("unread: file gone: refused=%d, card of %ld bytes\n", gone, n);
    if (gone != 0 || !img || n != CARD_SIZE || img[8192] != 0x88) rc |= fail("unread: a deleted card was not made again");
    free(img);
    return rc;
}

/** @brief Another process: a save's creation is refused as an unusable card refuses it. */
static int b_create_refused(void) { return openpete_memcard_create(0x00, "TESTFILE", 1) != 2; }

/** @brief A --card1 path in a missing folder fails the startup check; one in an existing folder passes.
 * @return 0 when both verdicts hold. */
static int case_folder(void) {
    char dir[600], missing[700], present[700];
    fresh_dir(dir, sizeof dir);
    snprintf(missing, sizeof missing, "%s/no-such-folder/card1.mcr", dir);
    snprintf(present, sizeof present, "%s/card1.mcr", dir);
    openpete_memcard_set_paths(missing, NULL);
    openpete_memcard_set_presence(1, 0);
    int r_missing = openpete_memcard_startup_check();
    openpete_memcard_set_paths(present, NULL);
    openpete_memcard_set_presence(1, 0);
    int r_present = openpete_memcard_startup_check();
    printf("folder: missing=%d present=%d\n", r_missing, r_present);
    int rc = 0;
    if (r_missing != OPENPETE_EXIT_SETUP_ERROR)
        rc |= fail("folder: a card in a missing folder was not refused");
    if (r_present != 0) rc |= fail("folder: a card in an existing folder was refused");
    struct stat st;
    if (stat(missing, &st) == 0) rc |= fail("folder: the refused card was created");
    return rc;
}

/** @brief A --card1 path that is a folder, with or without a last separator, fails the startup check, refuses a save and stays as it is.
 * @return 0 when every verdict holds. */
static int case_folder_as_card(void) {
    char dir[600];
    struct stat st;
    int rc = 0;
    fresh_dir(dir, sizeof dir);
    for (int sep = 0; sep < 2; sep++) {
        char folder[700], named[720], inside[720];
        snprintf(folder, sizeof folder, "%s/my cards", dir);
        snprintf(named, sizeof named, "%s%s", folder, sep ? "/" : "");
        snprintf(inside, sizeof inside, "%s/other.txt", folder);
        (void)mkdir(folder, 0755);
        FILE* f = fopen(inside, "wb");
        if (!f || fclose(f) != 0) return fail("folder: setup failed");
        openpete_memcard_set_paths(named, NULL);
        openpete_memcard_set_presence(1, 0);
        const int start = openpete_memcard_startup_check();
        const int save = other_instance(b_create_refused);
        const int kept = stat(inside, &st) == 0;
        printf("folder: --card1 names a folder (separator=%d): check=%d save refused=%d folder kept=%d\n", sep, start, save == 0, kept);
        if (start != OPENPETE_EXIT_SETUP_ERROR) rc |= fail("folder: a folder was taken for a card file");
        if (save != 0) rc |= fail("folder: a save to a folder was not refused");
        if (!kept) rc |= fail("folder: the folder was renamed");
    }
    return rc;
}

/** @brief Run the startup check on one configuration and return its status.
 * @param guard OPENPETE_CARD_GUARD value, or NULL to unset it.
 * @param dir --card-dir value, or NULL for none.
 * @param card1 --card1 path, or NULL for card1.mcr in the card directory.
 * @param card2 --card2 path, or NULL for card2.mcr in the card directory.
 * @return The startup check's status. */
static int guard_leg(const char* guard, const char* dir, const char* card1, const char* card2) {
    if (guard) setenv("OPENPETE_CARD_GUARD", guard, 1);
    else unsetenv("OPENPETE_CARD_GUARD");
    openpete_memcard_set_dir_override(dir);
    openpete_memcard_set_paths(card1, card2);
    openpete_memcard_set_presence(0, 1);
    openpete_memcard_set_presence(1, 1);
    return openpete_memcard_startup_check();
}

/** @brief The card guard refuses a slot inside the per-user card directory, through a link or `..`, and admits scratch cards.
 *
 * XDG_STATE_HOME points at the case directory and the sandbox root is
 * cleared, so the per-user card directory is <case>/state/openpete/cards
 * whether or not the test runs under OPENPETE_SANDBOX (a sandbox places the
 * state base at <root>/state, outside XDG_STATE_HOME); OPENPETE_CARD_DIR is
 * unset. The case runs in its own child (run_case), so the cleared root
 * reaches no other case.
 * @return 0 when every verdict holds. */
static int case_guard(void) {
    char dir[600], state[700], def[760], link[700], up[800], a[700], b[700], c1[800], c2[800];
    fresh_dir(dir, sizeof dir);
    snprintf(state, sizeof state, "%s/state", dir);
    snprintf(def, sizeof def, "%s/openpete/cards", state);
    snprintf(link, sizeof link, "%s/link", dir);
    snprintf(up, sizeof up, "%s/scratch/../state/openpete/cards", dir);
    snprintf(a, sizeof a, "%s/scratch/a.mcr", dir);
    snprintf(b, sizeof b, "%s/scratch/b.mcr", dir);
    char cmd[4096];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s' '%s/scratch' && ln -s '%s' '%s'", def, dir, def, link);
    if (system(cmd) != 0) { perror("mkdir"); exit(2); }
    setenv("XDG_STATE_HOME", state, 1);
    unsetenv("OPENPETE_CARD_DIR");
    openpete_paths_set_sandbox(NULL);
    snprintf(c1, sizeof c1, "%s/card1.mcr", link);
    snprintf(c2, sizeof c2, "%s/card2.mcr", def);
    const struct { const char* name; const char* guard; const char* dir; const char* c1; const char* c2; int want; } legs[] = {
        { "no flags",              "1", NULL, NULL, NULL, OPENPETE_EXIT_CARD_GUARD },
        { "card1 only",            "1", NULL, a,    NULL, OPENPETE_EXIT_CARD_GUARD },
        { "card-dir default",      "1", def,  NULL, NULL, OPENPETE_EXIT_CARD_GUARD },
        { "card-dir via ..",       "1", up,   NULL, NULL, OPENPETE_EXIT_CARD_GUARD },
        { "card1 via link",        "1", NULL, c1,   b,    OPENPETE_EXIT_CARD_GUARD },
        { "card2 default path",    "1", NULL, a,    c2,   OPENPETE_EXIT_CARD_GUARD },
        { "both scratch",          "1", NULL, a,    b,    OPENPETE_EXIT_OK },
        { "guard 0, no flags",     "0", NULL, NULL, NULL, OPENPETE_EXIT_OK },
        { "guard unset, no flags", NULL, NULL, NULL, NULL, OPENPETE_EXIT_OK },
    };
    int rc = 0;
    for (size_t i = 0; i < sizeof legs / sizeof legs[0]; i++) {
        const int got = guard_leg(legs[i].guard, legs[i].dir, legs[i].c1, legs[i].c2);
        printf("guard: %s -> %d\n", legs[i].name, got);
        if (got != legs[i].want) rc |= fail("guard: a leg returned the wrong status");
    }
    return rc;
}

/* ---- backups ---------------------------------------------------------------- */

/* A Spyro 2 save record: 12 frames, whose first 0x5A8 bytes sum to the word
 * at 0x5A8 (games/spyro-2/mods/mod_save_desc.c). The backup cases write it
 * as the game does: a file opened, the frames in order, the file closed. */
#define REC_FIRST 68
#define REC_FRAMES 12
#define REC_SUM 0x5A8

/* The backup cases' card and its backups folders. */
static char s_bk_card[700], s_bk_dir[720], s_bk_shared[740];

/** @brief Compose the valid record of a seed: every checksummed byte, and so every frame, differs between seeds. */
static void rec_make(unsigned char* rec, int seed) {
    uint32_t sum = 0;
    memset(rec, seed, REC_FRAMES * 128);
    for (int i = 0; i < REC_SUM; i++) sum += rec[i] = (unsigned char)(seed + (i % 7));
    memcpy(rec + REC_SUM, &sum, 4);
}

/** @brief Report whether a card image holds the whole, valid record of a seed. */
static int rec_on(const unsigned char* card, int seed) {
    unsigned char want[REC_FRAMES * 128];
    const unsigned char* rec = card + REC_FIRST * 128;
    uint32_t sum = 0, word;
    for (int i = 0; i < REC_SUM; i++) sum += rec[i];
    memcpy(&word, rec + REC_SUM, 4);
    rec_make(want, seed);
    return sum == word && memcmp(rec, want, sizeof want) == 0;
}

/* The port the records go to. */
static int s_bk_port = 0;

/** @brief Write frames [from, to) of a seed's record.
 * @return 0, or -1 at the first refused frame. */
static int rec_frames(int seed, int from, int to) {
    unsigned char rec[REC_FRAMES * 128];
    rec_make(rec, seed);
    for (int i = from; i < to; i++, openpete_frame += 2)
        if (openpete_memcard_write_frame(s_bk_port, REC_FIRST + i, rec + i * 128) != 0) return -1;
    return 0;
}

/** @brief Save a seed's record whole, as one file opened and closed.
 * @return 0, or -1 when a frame was refused. */
static int rec_save(int seed) {
    openpete_memcard_save_boundary(s_bk_port);
    const int rc = rec_frames(seed, 0, REC_FRAMES);
    openpete_memcard_save_boundary(s_bk_port);
    return rc;
}

/* The seed the second instance saves. */
static int s_b_seed;
/** @brief Second instance: save s_b_seed's record. */
static int b_record(void) { return rec_save(s_b_seed) != 0; }
/** @brief Have a second instance, which holds this one's card state, save a seed's record. */
static int b_save(int seed) {
    s_b_seed = seed;
    return other_instance(b_record);
}

/** @brief Visit every regular file under a folder.
 * @param fn Called with the file's path; its results are summed. */
static int walk(const char* dir, int (*fn)(const char* path, int arg), int arg) {
    int sum = 0;
    DIR* d = opendir(dir);
    const struct dirent* e;
    while (d && (e = readdir(d)) != NULL) {
        char p[1400];
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p || stat(p, &st) != 0) continue;
        sum += S_ISDIR(st.st_mode) ? walk(p, fn, arg) : fn(p, arg);
    }
    if (d) closedir(d);
    return sum;
}

/** @brief 1 when a file is a card image with the valid record of a seed; with seed -1, when it is a card image. */
static int is_card_with(const char* path, int seed) {
    long n = 0;
    unsigned char* b = slurp(path, &n);
    const int ok = b && n == CARD_SIZE && (seed < 0 || rec_on(b, seed));
    free(b);
    return ok;
}

/** @brief Count the backups, of either folder, that hold a seed's record; -1 counts every backup. */
static int bk_with(int seed) { return walk(s_bk_dir, is_card_with, seed); }

/** @brief Start a backup case on a fresh card of the given file name: the record of seed 1 saved, no backup made. */
static int bk_start_named(const char* leaf) {
    char dir[600];
    fresh_dir(dir, sizeof dir);
    snprintf(s_bk_card, sizeof s_bk_card, "%s/%s", dir, leaf);
    snprintf(s_bk_dir, sizeof s_bk_dir, "%s/backups/%s", dir, leaf);
    openpete_memcard_set_paths(s_bk_card, NULL);
    snprintf(s_bk_shared, sizeof s_bk_shared, "%s/shared", s_bk_dir);
    openpete_frame = 1000;
    if (seed_card() != 0 || rec_save(1) != 0 || bk_with(-1) != 0 || !is_card_with(s_bk_card, 1)) {
        fail("backup: the first save failed or stored a backup");
        return -1;
    }
    openpete_frame += 80;
    return 0;
}

/** @brief bk_start_named for the default card. */
static int bk_start(void) { return bk_start_named("card1.mcr"); }

/** @brief Write a text file. */
static void bk_text(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) { perror(path); exit(2); }
}

/** @brief Make a folder and those above it. */
static void bk_mkdirs(const char* dir) {
    char cmd[1500];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", dir);
    if (system(cmd) != 0) { perror("mkdir"); exit(2); }
}

/** @brief Put a backup of the given name in the card's folder, holding an image. */
static void bk_seed(const char* name, const unsigned char* img) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", s_bk_dir, name);
    bk_mkdirs(p);
    snprintf(p, sizeof p, "%s/%s/card1.mcr", s_bk_dir, name);
    FILE* f = fopen(p, "wb");
    if (!f || fwrite(img, 1, CARD_SIZE, f) != CARD_SIZE || fclose(f) != 0) { perror(p); exit(2); }
}

/** @brief Report whether the card's folder holds an entry of the given name. */
static int bk_has(const char* name) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", s_bk_dir, name);
    return access(p, F_OK) == 0;
}

/* The contents the cases plant as save records. */
static const char* const k_words[] = { "records of save 1", "an orphan", "written since" };
/** @brief 1 when a file's content is the word of the given index. */
static int is_word(const char* path, int i) {
    long n = 0;
    unsigned char* b = slurp(path, &n);
    const int ok = b && (size_t)n == strlen(k_words[i]) && memcmp(b, k_words[i], (size_t)n) == 0;
    free(b);
    return ok;
}

/** @brief A load inside a save keeps the save from before it with no write after the load, whether the program ends or the next state loads.
 * @return 0 when the earlier save is in the backups whole. */
static int bk_mid_save(void) {
    if (bk_start() != 0) return 1;
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 5) != 0) return fail("mid-save: a frame was refused");
    openpete_memcard_state_loaded();
    openpete_frame = 77;          /* the loaded state's counter */
    const int one = bk_with(1), all = bk_with(-1);
    openpete_memcard_state_loaded();
    printf("backup: load in a save: with the earlier save=%d of %d, after a second load %d\n", one, all, bk_with(-1));
    if (one != 1 || all != 2 || bk_with(-1) != 2)
        return fail("mid-save: the save from before the load is not in the backups");
    /* The restored guest saves on: its save is one of its own. */
    if (rec_save(3) != 0 || bk_with(-1) != 2) return fail("mid-save: the save after the load failed or stored again");
    openpete_memcard_state_loaded();
    return bk_with(3) == 1 ? 0 : fail("mid-save: a completed save after the load was not stored at the next one");
}

/** @brief Two saves in quick succession are two: a load in the third keeps the second.
 * @return 0 when it does. */
static int bk_two_saves(void) {
    if (bk_start() != 0 || rec_save(2) != 0) return fail("two saves: a save failed");
    openpete_frame += 80;
    openpete_memcard_save_boundary(0);
    if (rec_frames(3, 0, 1) != 0) return fail("two saves: a frame was refused");
    openpete_memcard_state_loaded();
    printf("backup: load in the third save: with the second=%d\n", bk_with(2));
    return bk_with(2) == 1 ? 0 : fail("two saves: the last completed save is not in the backups");
}

/** @brief A card found among many backups survives the operation that relies on it, and the next one.
 * @return 0 when it does. */
static int bk_relied_on(void) {
    static unsigned char img[CARD_SIZE];
    char name[64];
    if (bk_start() != 0 || rec_save(2) != 0) return fail("relied on: a save failed");
    openpete_frame += 1000;
    long n = 0;
    unsigned char* two = slurp(s_bk_card, &n);
    if (!two || n != CARD_SIZE) return fail("relied on: no card");
    /* 65 backups of one day; the second oldest is the only one of save 2. */
    for (int i = 0; i < 65; i++) {
        memcpy(img, two, sizeof img);
        if (i != 1) img[300 * 128] = (unsigned char)(i + 1);
        snprintf(name, sizeof name, "2020-03-01-12%02d%02d-%d", i / 60, i % 60, i + 1);
        bk_seed(name, img);
    }
    free(two);
    if (rec_save(1) != 0) return fail("relied on: a save failed");
    openpete_frame += 1000;
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, REC_FRAMES) != 0) return fail("relied on: a save failed");
    openpete_memcard_state_loaded();
    if (rec_save(4) != 0) return fail("relied on: the save after the load failed");
    img[300 * 128] = 0;
    int kept = 0;
    DIR* d = opendir(s_bk_dir);
    const struct dirent* e;
    while (d && (e = readdir(d)) != NULL) {
        char p[1100];
        snprintf(p, sizeof p, "%s/%s/card1.mcr", s_bk_dir, e->d_name);
        unsigned char* b = slurp(p, &n);
        kept += b && n == CARD_SIZE && rec_on(b, 2) && b[300 * 128] == 0;
        free(b);
    }
    if (d) closedir(d);
    printf("backup: card found among 65 backups: kept=%d, with save 1=%d, backups=%d\n", kept, bk_with(1), bk_with(-1));
    openpete_memcard_state_loaded();
    return kept >= 1 && bk_with(1) >= 1 && bk_with(-1) <= 78 ? 0
         : fail("relied on: the only copy of a card a write relied on was deleted");
}

/** @brief A save over another program's stores that program's save before its first frame, right after a save of its own and in the middle of one.
 * @return 0 when every completed save is whole in the backups. */
static int bk_two_windows(void) {
    int rc = 0;
    if (bk_start() != 0) return 1;
    if (b_save(2) != 0) return fail("two windows: the second instance's save failed");
    int refused = rec_save(3) != 0;
    if (refused && rec_save(3) != 0) rc |= fail("two windows: the retried save failed");
    const int after = bk_with(2);
    openpete_memcard_save_boundary(0);
    if (rec_frames(4, 0, 2) != 0) rc |= fail("two windows: a frame was refused");
    if (b_save(5) != 0) return fail("two windows: the second instance's save failed");
    refused = rec_frames(4, 2, REC_FRAMES) != 0;
    if (refused && rec_frames(4, 0, REC_FRAMES) != 0) rc |= fail("two windows: the retried save failed");
    openpete_memcard_save_boundary(0);
    printf("backup: over another window's save: kept=%d; in the middle of a save: theirs=%d ours before=%d card=%d\n",
           after, bk_with(5), bk_with(3), is_card_with(s_bk_card, 4));
    if (after != 1 || bk_with(5) != 1 || bk_with(3) != 1 || !is_card_with(s_bk_card, 4))
        rc |= fail("two windows: a completed save is neither on the card nor in the backups");
    return rc;
}

/** @brief A save the game gives up half-written, its frame refused, leaves the save from before it in the backups.
 * @return 0 when it does. */
static int bk_given_up(void) {
    char lockp[720];
    intptr_t held = 0;
    if (bk_start() != 0) return 1;
    snprintf(lockp, sizeof lockp, "%s.lock", s_bk_card);
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 3) != 0 || openpete_paths_lock(lockp, &held) != 0) return fail("given up: setting up failed");
    const int refused = rec_frames(2, 3, 4);
    const int unlocked = bk_with(-1);
    openpete_paths_unlock(held);
    openpete_memcard_save_boundary(0);
    printf("backup: a save given up: frame=%d stored without the lock=%d with the earlier save=%d\n", refused, unlocked, bk_with(1));
    return refused == -1 && unlocked == 0 && bk_with(1) == 1 ? 0
         : fail("given up: the save from before it is not in the backups, or was stored without the lock");
}

/** @brief Second instance: change frame 69 of the record alone, with the checksum that makes it valid. */
static int b_one_frame(void) {
    unsigned char rec[REC_FRAMES * 128];
    uint32_t sum = 0;
    rec_make(rec, 1);
    rec[128] ^= 1;
    for (int i = 0; i < REC_SUM; i++) sum += rec[i];
    memcpy(rec + REC_SUM, &sum, 4);
    return openpete_memcard_write_frame(0, REC_FIRST + 1, rec + 128) != 0 ||
           openpete_memcard_write_frame(0, REC_FIRST + 11, rec + 11 * 128) != 0;
}

/** @brief The other program's save differs from ours in its second frame and last only; it is stored before our first frame, not at the frame that differs.
 * @return 0 when a backup equals the card it left. */
static int bk_block_rule(void) {
    if (bk_start() != 0) return 1;
    if (other_instance(b_one_frame) != 0) return fail("block rule: the second instance's write failed");
    long n = 0, m = 0;
    unsigned char* theirs = slurp(s_bk_card, &n);
    char cmd[1600];
    if (rec_save(3) != 0) return fail("block rule: the save failed");
    snprintf(cmd, sizeof cmd, "find '%s' -name card1.mcr | head -1", s_bk_shared);
    FILE* f = popen(cmd, "r");
    char p[1400] = "";
    if (f && fgets(p, sizeof p, f)) p[strcspn(p, "\n")] = '\0';
    if (f) pclose(f);
    unsigned char* b = slurp(p, &m);
    const int ok = theirs && b && n == CARD_SIZE && m == CARD_SIZE && memcmp(theirs, b, CARD_SIZE) == 0 && bk_with(-1) == 1;
    free(theirs);
    free(b);
    /* A change in one block does not make a save in another store. */
    if (other_instance(b_frame_200) != 0) return fail("block rule: the second instance's write failed");
    const int beside = rec_save(4) == 0 && bk_with(-1) == 1;
    printf("backup: another program's record: equal copy=%d, save beside another block stores nothing=%d\n", ok, beside);
    return ok && beside ? 0 : fail("block rule: the other program's save was not stored whole before the first frame");
}

/** @brief Two windows that save by turns keep the load's backup and fill only the shared folder, which stays bounded.
 * @return 0 when both hold. */
static int bk_by_turns(void) {
    if (bk_start() != 0) return 1;
    openpete_memcard_state_loaded();
    int rc = 0;
    for (int i = 0; i < 40; i++) {
        if (b_save(10 + 2 * i) != 0) return fail("by turns: the second instance's save failed");
        if (rec_save(11 + 2 * i) != 0 && rec_save(11 + 2 * i) != 0) return fail("by turns: the save failed twice");
        if (bk_with(10 + 2 * i) != 1) rc = 1;
    }
    const int shared = walk(s_bk_shared, is_card_with, -1);
    printf("backup: 40 turns: every turn's save kept=%d, the load's=%d, shared=%d, all=%d\n", !rc, bk_with(1), shared, bk_with(-1));
    return !rc && bk_with(1) == 1 && shared == 8 && bk_with(-1) == 9 ? 0
         : fail("by turns: a save was lost, or the load's backup was flushed");
}

/** @brief A backup that cannot be written at the load stays owed: saves are refused with the card as it was, frame 63 passes, and the first save that can store it does.
 * @return 0 when every verdict holds. */
static int bk_refuse(void) {
    char base[720];
    if (bk_start() != 0) return 1;
    int rc = 0;
    long n = 0;
    unsigned char t63[128];
    memset(t63, 9, sizeof t63);
    snprintf(base, sizeof base, "%.*s", (int)(strlen(s_bk_dir) - strlen("/card1.mcr")), s_bk_dir);
    bk_text(base, "a file in the folder's place");
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 3) != 0) return fail("refuse: a frame was refused");
    openpete_memcard_state_loaded();
    unsigned char* old = slurp(s_bk_card, &n);
    const int file = save_fill("TESTFILE", 0x31), frame = rec_save(5);
    openpete_speculative = 1;
    const int spec = rec_save(5);
    openpete_speculative = 0;
    openpete_memcard_spec_rollback();
    unsigned char* now = slurp(s_bk_card, &n);
    unsigned char seen[128] = { 0 };
    openpete_memcard_read_frame(0, REC_FIRST, seen);
    const int same = old && now && memcmp(old, now, CARD_SIZE) == 0 &&
                     memcmp(seen, old + REC_FIRST * 128, sizeof seen) == 0;
    const int test_frame = openpete_memcard_write_frame(0, 63, t63);
    remove(base);
    /* A speculative tick stores the backup before the guest is told of a success. */
    openpete_speculative = 1;
    const int led = rec_save(6), stored = bk_with(1);
    openpete_speculative = 0;
    openpete_memcard_spec_adopt();
    printf("backup: refused: file=%d record=%d speculative=%d card kept=%d frame 63=%d; then speculative=%d stored=%d "
           "adopted=%d backups=%d\n", file, frame, spec, same, test_frame, led, stored, is_card_with(s_bk_card, 6), bk_with(-1));
    if (file != 2 || frame != -1 || spec != -1 || !same || test_frame != 0)
        rc |= fail("refuse: a save whose backup failed was written, or frame 63 was refused");
    if (led != 0 || stored != 1 || !is_card_with(s_bk_card, 6) || bk_with(-1) != 2)
        rc |= fail("refuse: the save did not land with its backup once the folder could be made");
    free(old);
    free(now);
    return rc;
}

/** @brief Adopted speculative ticks that hold the start of a save leave it running: a load among its frames keeps the save before it.
 * @return 0 when it does; a rolled back tick stores nothing. */
static int bk_speculative(void) {
    if (bk_start() != 0) return 1;
    openpete_speculative = 1;
    openpete_memcard_save_boundary(0);
    (void)rec_frames(2, 0, 2);
    openpete_speculative = 0;
    openpete_memcard_spec_rollback();
    const int none = bk_with(-1);
    /* The end of a save on ticks that roll back does not end the save on the card. */
    openpete_memcard_save_boundary(0);
    if (rec_frames(8, 0, 2) != 0) return fail("speculative: a frame was refused");
    openpete_speculative = 1;
    (void)rec_frames(8, 2, REC_FRAMES);
    openpete_memcard_save_boundary(0);
    openpete_speculative = 0;
    openpete_memcard_spec_rollback();
    if (rec_frames(8, 2, 3) != 0) return fail("speculative: a frame was refused");
    openpete_memcard_state_loaded();
    const int led = bk_with(1);
    if (rec_save(3) != 0) return fail("speculative: a save failed");
    openpete_speculative = 1;
    openpete_memcard_save_boundary(0);
    (void)rec_frames(2, 0, 2);
    openpete_speculative = 0;
    openpete_memcard_spec_adopt();
    if (rec_frames(2, 2, 4) != 0) return fail("speculative: a frame was refused");
    openpete_memcard_state_loaded();
    printf("backup: rolled back=%d, load in a save whose end rolled back: with the earlier save=%d, in an adopted "
           "save: %d\n", none, led, bk_with(3));
    return none == 0 && led == 1 && bk_with(3) == 1 ? 0 : fail("speculative: the save from before an adopted one is not in the backups");
}

/** @brief An equal card is stored once, again when its save records differ; records that cannot be read refuse nothing, and a killed store's leftovers join no backup.
 * @return 0 when every count holds. */
static int bk_records(void) {
    char mods[720], p[1100];
    int n[5];
    if (bk_start() != 0) return 1;
    openpete_modsave_path(mods, sizeof mods, s_bk_card);
    bk_text(mods, k_words[0]);
    openpete_memcard_state_loaded();
    openpete_memcard_state_loaded();
    n[0] = bk_with(-1);
    n[1] = walk(s_bk_dir, is_word, 0);
    bk_text(mods, k_words[2]);
    openpete_memcard_state_loaded();
    n[2] = bk_with(-1);
    /* What a store killed before its card leaves: a folder with records alone. */
    snprintf(p, sizeof p, "%s/2020-01-01-000000-3", s_bk_dir);
    bk_mkdirs(p);
    snprintf(p, sizeof p, "%s/2020-01-01-000000-3/card1.modsave", s_bk_dir);
    bk_text(p, k_words[1]);
    remove(mods);
    if (rec_save(2) != 0) return fail("records: a save failed");
    openpete_memcard_state_loaded();
    n[3] = walk(s_bk_dir, is_word, 1);
    /* A folder in the records' place cannot be read. */
    if (mkdir(mods, 0755) != 0 || rec_save(3) != 0) return fail("records: a save failed");
    openpete_memcard_state_loaded();
    n[4] = rec_save(4);
    printf("backup: records: equal cards=%d copies=%d, other records %d, leftovers=%d, unreadable: stored=%d save=%d\n",
           n[0], n[1], n[2], n[3], bk_with(3), n[4]);
    return n[0] == 1 && n[1] == 1 && n[2] == 2 && n[3] == 0 && bk_with(2) == 1 && bk_with(3) == 1 && n[4] == 0 ? 0
         : fail("records: the save records were mixed up, or refused a save");
}

/** @brief The folder keeps the newest 64 by count, not by clock, and the first of each of the 14 latest days; other names stay, and another card's backups are apart.
 * @return 0 when the folder holds exactly those. */
static int bk_thin(void) {
    static unsigned char img[CARD_SIZE];
    char name[300], other[800];
    if (bk_start() != 0) return 1;
    int n = 1;
    for (int d = 1; d <= 20; d++)
        for (int k = 0; k < 2; k++) {
            snprintf(name, sizeof name, "2020-02-%02d-0800%02d-%d", d, k, n);
            img[0] = (unsigned char)n++;
            bk_seed(name, img);
        }
    /* A clock that stood in 2099. */
    for (int i = 0; i < 72; i++) {
        snprintf(name, sizeof name, "2099-03-01-12%02d%02d-%d", i / 60, i % 60, n);
        img[0] = (unsigned char)n++;
        bk_seed(name, img);
    }
    bk_seed("2020-02-01-080000-1 good", img);
    /* A backup past the kept ones in which the player left a note. */
    snprintf(other, sizeof other, "%s/2020-02-07-080000-13/note.txt", s_bk_dir);
    bk_text(other, k_words[1]);
    openpete_memcard_state_loaded();
    /* Stored now and 63 of 2099; the first of 2099; of 12 more days; the renamed one. */
    const int all = bk_with(-1);
    const int ok = all == 64 + 1 + 12 + 1 && bk_with(1) == 1 && bk_has("2099-03-01-120009-50") &&
                   !bk_has("2099-03-01-120008-49") && bk_has("2099-03-01-120000-41") &&
                   bk_has("2020-02-09-080000-17") && !bk_has("2020-02-08-080000-15") &&
                   !bk_has("2020-02-20-080001-40") && bk_has("2020-02-01-080000-1 good") &&
                   !bk_has("2020-02-07-080000-13/card1.mcr") && bk_has("2020-02-07-080000-13/note.txt");
    /* A card named "card1" beside "card1.mcr", in the other port. */
    snprintf(other, sizeof other, "%.*s", (int)(strlen(s_bk_card) - 4), s_bk_card);
    openpete_memcard_set_paths(NULL, other);
    s_bk_port = 1;
    if (rec_save(7) != 0) return fail("thin: the other card's save failed");
    openpete_memcard_state_loaded();
    snprintf(other, sizeof other, "%.*s", (int)(strlen(s_bk_dir) - 4), s_bk_dir);
    const int apart = walk(other, is_card_with, 7);
    printf("backup: thinned to %d, after another card's %d, that card's own %d\n", all, bk_with(-1), apart);
    return ok && bk_with(-1) == all && apart == 1 ? 0 : fail("thin: the kept backups are not those the rule names");
}

/** @brief A folder that cannot be listed stores nothing over what it may hold: the save is refused and lands once it can be read.
 * @return 0 when it holds. */
static int bk_unlisted(void) {
    if (geteuid() == 0) { printf("backup: unlisted folder: not run as root\n"); return 0; }
    if (bk_start() != 0) return 1;
    openpete_memcard_state_loaded();
    if (rec_save(2) != 0 || chmod(s_bk_dir, 0300) != 0) return fail("unlisted: a save failed");
    openpete_memcard_state_loaded();
    const int refused = rec_save(3);
    if (chmod(s_bk_dir, 0755) != 0) return fail("unlisted: chmod failed");
    const int kept = bk_with(1), landed = rec_save(3);
    printf("backup: unlisted folder: save=%d kept=%d, readable again: save=%d with 2=%d\n", refused, kept, landed, bk_with(2));
    return refused == -1 && kept == 1 && landed == 0 && bk_with(2) == 1 ? 0
         : fail("unlisted: a backup was overwritten, or the save did not recover");
}

/** @brief Adopted ticks that end one save and start the next keep both apart: a load among the second's frames finds the first in the backups.
 * @return 0 when it does. */
static int bk_adopted_boundary(void) {
    if (bk_start() != 0) return 1;
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 10) != 0) return fail("adopted boundary: a frame was refused");
    openpete_speculative = 1;
    (void)rec_frames(2, 10, REC_FRAMES);
    openpete_memcard_save_boundary(0);
    openpete_memcard_save_boundary(0);
    (void)rec_frames(3, 0, 1);
    openpete_speculative = 0;
    openpete_memcard_spec_adopt();
    if (rec_frames(3, 1, 3) != 0) return fail("adopted boundary: a frame was refused");
    openpete_memcard_state_loaded();
    const int one = bk_with(2);
    /* The end adopted alone, the next save on real ticks and unopened. */
    openpete_memcard_save_boundary(0);
    if (rec_frames(4, 0, 10) != 0) return fail("adopted boundary: a frame was refused");
    openpete_speculative = 1;
    (void)rec_frames(4, 10, REC_FRAMES);
    openpete_memcard_save_boundary(0);
    openpete_speculative = 0;
    openpete_memcard_spec_adopt();
    if (rec_frames(5, 0, 1) != 0) return fail("adopted boundary: a frame was refused");
    openpete_memcard_state_loaded();
    const int alone = bk_with(4);
    /* The file opened on a real tick, the first frames adopted. */
    if (rec_save(6) != 0) return fail("adopted boundary: a save failed");
    openpete_memcard_save_boundary(0);
    openpete_speculative = 1;
    (void)rec_frames(7, 0, 2);
    openpete_speculative = 0;
    openpete_memcard_spec_adopt();
    if (rec_frames(7, 2, 3) != 0) return fail("adopted boundary: a frame was refused");
    openpete_memcard_state_loaded();
    printf("backup: a save ended and the next begun on adopted ticks: with the ended=%d; ended alone: %d; first frames "
           "alone: %d\n", one, alone, bk_with(6));
    return one == 1 && alone == 1 && bk_with(6) == 1 ? 0 : fail("adopted boundary: the save ended on adopted ticks is not in the backups");
}

/** @brief Adopted frames that a held lock refuses leave the card half written: nothing is stored without the lock, and the save from before is once the lock is free.
 * @return 0 when both hold. */
static int bk_adoption_refused(void) {
    char lockp[720];
    intptr_t held = 0;
    if (bk_start() != 0) return 1;
    snprintf(lockp, sizeof lockp, "%s.lock", s_bk_card);
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 5) != 0) return fail("adoption refused: a frame was refused");
    openpete_speculative = 1;
    (void)rec_frames(2, 5, REC_FRAMES);
    openpete_speculative = 0;
    if (openpete_paths_lock(lockp, &held) != 0) return fail("adoption refused: could not take the card lock");
    openpete_memcard_spec_adopt();
    openpete_memcard_save_boundary(0);
    const int unlocked = bk_with(-1);
    openpete_paths_unlock(held);
    openpete_memcard_save_boundary(0);
    printf("backup: adopted frames refused: stored without the lock=%d, with the earlier save after=%d\n", unlocked, bk_with(1));
    return unlocked == 0 && bk_with(1) == 1 ? 0 : fail("adoption refused: stored without the lock, or the save from before is lost");
}

/** @brief A record whose first frames were lost at an adoption is refused once, so the game writes it again whole; a save begun after it is not.
 * @return 0 when both hold. */
static int case_adopt_hole(void) {
    if (bk_start() != 0) return 1;
    int got[2];
    for (int closed = 0; closed < 2; closed++) {
        openpete_memcard_save_boundary(0);
        openpete_speculative = 1;
        (void)rec_frames(2 + closed, 0, 5);
        openpete_speculative = 0;
        setenv("OPENPETE_WRITE_FAIL", "card1.mcr", 1);
        openpete_memcard_spec_adopt();
        unsetenv("OPENPETE_WRITE_FAIL");
        if (closed) openpete_memcard_save_boundary(0);
        openpete_speculative = 1;
        const int ahead = rec_frames(2 + closed, 5, 6);
        openpete_speculative = 0;
        openpete_memcard_spec_rollback();
        got[closed] = rec_frames(2 + closed, 5, REC_FRAMES);
        printf("fail: frames lost at an adoption, file closed=%d: the next frame ahead=%d, committed=%d\n", closed, ahead, got[closed]);
        if (ahead != got[closed]) return fail("adopt hole: the look-ahead and the tick disagree");
        if (rec_frames(2 + closed, 0, REC_FRAMES) != 0 || !is_card_with(s_bk_card, 2 + closed)) return fail("adopt hole: the record written again did not land");
    }
    return got[0] == -1 && got[1] == 0 ? 0 : fail("adopt hole: a save with a hole was taken, or the save after it refused");
}

/** @brief Adopt the speculative ticks' writes while the card file refuses them. */
static void adopt_failing(void) {
    setenv("OPENPETE_WRITE_FAIL", "card1.mcr", 1);
    openpete_memcard_spec_adopt();
    unsetenv("OPENPETE_WRITE_FAIL");
}

/** @brief Return the state byte of block 9's directory frame as the game reads it. */
static int read_dir9(void) {
    unsigned char fr[128] = { 0 };
    return openpete_memcard_read_frame(0, 9, fr) == 0 ? fr[0] : -1;
}

/** @brief Make a file's directory frame in block 9 on a speculative tick and lose it at the adoption, its file closed after it.
 * @return The state the game reads back before the adoption. */
static int lose_dir_frame(void) {
    openpete_memcard_save_boundary(0);
    openpete_speculative = 1;
    (void)put_dir_frame(9, 0x51);
    const int before = read_dir9();
    openpete_speculative = 0;
    adopt_failing();
    openpete_memcard_save_boundary(0);
    return before;
}

/** @brief Save the 64 frames of block 9 as one file opened and closed.
 * @return The number of frames refused. */
static int save_block9(void) {
    unsigned char fr[128];
    int refused = 0;
    memset(fr, 0x5A, sizeof fr);
    openpete_memcard_save_boundary(0);
    for (int i = 0; i < 64; i++) refused += openpete_memcard_write_frame(0, 9 * 64 + i, fr) != 0;
    openpete_memcard_save_boundary(0);
    return refused;
}

/** @brief After a lost directory frame no record is taken until the game has written that frame.
 * @return 0 when that holds. */
static int lost_dir_written(void) {
    if (bk_start() != 0) return 1;
    (void)lose_dir_frame();
    const int first = save_block9(), second = save_block9();
    const int made = put_dir_frame(9, 0x51), then = save_block9(), state = read_dir9();
    printf("lost: directory frame: refused %d and %d of 64; made again=%d, refused %d, on card=0x%02x\n", first, second, made, then, state);
    if (first != 64 || second != 64) return fail("lost: a record without its directory frame was taken");
    return made == 0 && then == 0 && state == 0x51 ? 0 : fail("lost: the file made again does not take its record");
}

/** @brief A read of the lost directory frame gives the card's own entry and ends the refusal; one before the adoption, or on a tick rolled back, does not.
 * @return 0 when each holds. */
static int lost_dir_read(void) {
    if (bk_start() != 0) return 1;
    const int before = lose_dir_frame(), held = rec_save(2);
    openpete_speculative = 1;
    const int ahead = read_dir9();
    openpete_speculative = 0;
    openpete_memcard_spec_rollback();
    const int rolled = rec_save(2), old = is_card_with(s_bk_card, 1);
    const int after = read_dir9(), saved = rec_save(2), on = is_card_with(s_bk_card, 2);
    printf("lost: entry read before the adoption=0x%02x, save of another file=%d; read on a rolled-back tick=0x%02x, save=%d; "
           "read=0x%02x, save=%d on card=%d\n", before, held, ahead, rolled, after, saved, on);
    if (before != 0x51 || held != -1) return fail("lost: a read before the adoption ended the refusal");
    if (rolled != -1 || !old) return fail("lost: a read on a rolled-back tick ended the refusal");
    if (ahead != 0xA0 || after != 0xA0) return fail("lost: the game reads an entry the card does not hold");
    return saved == 0 && on ? 0 : fail("lost: an existing file takes no save after the directory was read");
}

/** @brief With every tick adopted, a save after a lost one is refused once and then lands.
 * @return 0 when it does. */
static int lost_then_adopted(void) {
    if (bk_start() != 0) return 1;
    openpete_memcard_save_boundary(0);
    openpete_speculative = 1;
    (void)rec_frames(2, 0, 5);
    openpete_speculative = 0;
    adopt_failing();
    int told[2];
    for (int i = 0; i < 2; i++) {
        openpete_speculative = 1;
        told[i] = rec_frames(3, i ? 0 : 5, REC_FRAMES);
        openpete_speculative = 0;
        openpete_memcard_spec_adopt();
    }
    const int on = is_card_with(s_bk_card, 3);
    printf("lost: every tick adopted: the rest of the save=%d, written again=%d, on card=%d\n", told[0], told[1], on);
    return told[0] == -1 && told[1] == 0 && on ? 0 : fail("lost: with every tick adopted no save lands after a lost one");
}

/** @brief Save on a speculative tick and adopt it, with the card file refusing the write or taking it.
 * @param frames Nonzero for BIOS frames, 0 for a libmcrd write.
 * @param failing Nonzero when the file refuses.
 * @return The notifications posted, or -1 when the game was refused. */
static int adopted_save_notices(int frames, int failing) {
    const int before = s_notices;
    openpete_speculative = 1;
    const int w = frames ? rec_save(4 + failing) : save_fill("TESTFILE", 0x71 + failing);
    openpete_speculative = 0;
    if (failing) adopt_failing(); else openpete_memcard_spec_adopt();
    return w == 0 ? s_notices - before : -1;
}

/** @brief A lost save raises one notification that names its card, for both kinds of card write; one that lands raises none.
 * @return 0 when that holds. */
static int lost_is_told(void) {
    if (bk_start() != 0) return 1;
    int rc = 0;
    for (int i = 0; i < 4; i++) {
        const int frames = i / 2, failing = i % 2, n = adopted_save_notices(frames, failing);
        printf("lost: frames=%d failing=%d: notices=%d \"%s\"\n", frames, failing, n, s_notice);
        if (n != failing) rc |= fail("lost: a save lost after the game reported it is not told, or one that landed is");
    }
    if (!strstr(s_notice, "CARD 1")) rc |= fail("lost: the notification does not name the card");
    return rc;
}

/** @brief A lost test frame is no lost save, and a write the game sees refused needs no notification.
 * @return 0 when both hold. */
static int lost_test_frame(void) {
    unsigned char fr[128];
    if (bk_start() != 0) return 1;
    openpete_speculative = 1;
    memset(fr, 0x5A, sizeof fr);
    (void)openpete_memcard_write_frame(0, 63, fr);
    openpete_speculative = 0;
    adopt_failing();
    const int next = rec_frames(6, 0, 1);
    setenv("OPENPETE_WRITE_FAIL", "card1.mcr", 1);
    const int seen = rec_frames(6, 1, 2);
    unsetenv("OPENPETE_WRITE_FAIL");
    printf("lost: test frame: next frame=%d; a refused write=%d; notices=%d\n", next, seen, s_notices);
    return s_notices == 0 && next == 0 && seen == -1 ? 0 : fail("lost: a lost test frame counts as a lost save");
}

/** @brief A state loaded after a lost save ends every refusal the loss caused.
 * @return 0 when the first frame after the load lands. */
static int lost_then_loaded(void) {
    unsigned char fr[128];
    if (bk_start() != 0) return 1;
    (void)lose_dir_frame();
    openpete_speculative = 1;
    (void)rec_frames(2, 0, 5);
    openpete_speculative = 0;
    adopt_failing();
    openpete_memcard_state_loaded();
    memset(fr, 0x5A, sizeof fr);
    const int next = openpete_memcard_write_frame(0, 12 * 64, fr);
    printf("lost: a state loaded, the next frame=%d\n", next);
    return next == 0 ? 0 : fail("lost: a loaded state keeps the refusal of the save before it");
}

/* The frame of s_b_seed's record the second instance writes. */
static int s_b_frame;
/** @brief Second instance: write one frame of s_b_seed's record. */
static int b_rec_frame(void) { return rec_frames(s_b_seed, s_b_frame, s_b_frame + 1) != 0; }

/** @brief Another window writing between the frames of one save costs one shared backup in each window, of two images at most, and flushes none.
 * @return 0 when the completed save from before stays in the backups. */
static int bk_interleaved(void) {
    if (bk_start() != 0) return 1;
    if (b_save(2) != 0) return fail("interleaved: the second instance's save failed");
    if (rec_save(3) != 0 && rec_save(3) != 0) return fail("interleaved: the save failed twice");
    const int first = walk(s_bk_shared, is_card_with, -1);
    openpete_memcard_save_boundary(0);
    for (int k = 0; k < 10; k++) {
        if (rec_frames(4, 0, 2) != 0) return fail("interleaved: a frame was refused");
        s_b_seed = 60 + k;
        s_b_frame = 2 + k % 8;
        if (other_instance(b_rec_frame) != 0) return fail("interleaved: the second instance's frame was refused");
        (void)rec_frames(4, 2, REC_FRAMES);
    }
    const int landed = rec_frames(4, 0, REC_FRAMES) == 0 || rec_frames(4, 0, REC_FRAMES) == 0;
    openpete_memcard_save_boundary(0);
    const int stored = walk(s_bk_shared, is_card_with, -1) - first;
    printf("backup: ten frames of another window in one save: stored=%d with 2=%d with 3=%d landed=%d\n",
           stored, bk_with(2), bk_with(3), landed);
    return stored >= 1 && stored <= 4 && bk_with(2) == 1 && bk_with(3) >= 1 && landed ? 0
         : fail("interleaved: one save stored more than its share, or a completed save was flushed");
}

/** @brief The two ports are apart: a load stores both cards, and a file opened on one leaves the other's save running.
 * @return 0 when both hold. */
static int bk_ports(void) {
    if (bk_start() != 0) return 1;
    openpete_memcard_set_presence(1, 1);
    s_bk_port = 1;
    if (rec_save(2) != 0) return fail("ports: port B's save failed");
    openpete_memcard_save_boundary(1);
    if (rec_frames(3, 0, 2) != 0) return fail("ports: a frame was refused");
    openpete_memcard_save_boundary(0);
    openpete_memcard_state_loaded();
    const int a = bk_with(1);
    s_bk_dir[strlen(s_bk_dir) - strlen("1.mcr")] = '2';
    printf("backup: ports: A's card=%d, B's from before its save=%d of %d\n", a, bk_with(2), bk_with(-1));
    return a == 1 && bk_with(2) == 1 && bk_with(-1) == 2 ? 0
         : fail("ports: a port's card was not stored, or the other port ended its save");
}

/* What b_unread does: 0 loads a state over the card, 1 over the card made unreadable. */
static int s_unread_case;
/** @brief A program that has read no card yet loads a state, and saves when the card could not be read.
 * @return 0 when the card it found is in the backups whole. */
static int b_unread(void) {
    char path[700];
    snprintf(path, sizeof path, "%s", s_bk_card);
    if (s_unread_case == 0) {
        openpete_memcard_state_loaded();
        return bk_with(1) != 1;
    }
    if (chmod(path, 0) != 0) return 1;
    openpete_memcard_state_loaded();
    const int none = bk_with(-1);
    if (chmod(path, 0644) != 0) return 1;
    return none != 0 || rec_save(2) != 0 || bk_with(1) != 1 || !is_card_with(path, 2);
}

/** @brief Second instance: save the record of seed 1. */
static int b_back_to_one(void) { return rec_save(1) != 0; }

/** @brief A load stores a card that no game has read yet; one that cannot be read at the load is stored before the first save, and a missing one owes nothing.
 * @return 0 when each holds. */
static int bk_unread(void) {
    unsigned char zero[128] = { 0 };
    char dir[600];
    if (geteuid() == 0) { printf("backup: unread card: not run as root\n"); return 0; }
    fresh_dir(dir, sizeof dir);
    snprintf(s_bk_card, sizeof s_bk_card, "%s/card1.mcr", dir);
    snprintf(s_bk_dir, sizeof s_bk_dir, "%s/backups/card1.mcr", dir);
    /* This process never touches the card, so each child starts without one. */
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) _exit(seed_card() != 0 || rec_save(1) != 0);
    int st = 0, got[3];
    waitpid(pid, &st, 0);
    if (st != 0) return fail("unread: seeding the card failed");
    for (s_unread_case = 1; s_unread_case >= 0; s_unread_case--) {
        got[s_unread_case] = other_instance(b_unread);
        char cmd[900];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", s_bk_dir);
        if (system(cmd) != 0) return fail("unread: clearing the backups failed");
        /* The first child saved 2; the second expects 1 on the card. */
        if (s_unread_case == 1 && other_instance(b_back_to_one) != 0) return fail("unread: a save failed");
        if (s_unread_case == 1 && system(cmd) != 0) return fail("unread: clearing the backups failed");
    }
    if (remove(s_bk_card) != 0) return fail("unread: removing the card failed");
    openpete_memcard_state_loaded();
    got[2] = access(s_bk_card, F_OK) == 0 || bk_with(-1) != 0 || openpete_memcard_write_frame(0, 200, zero) != 0;
    printf("backup: unread card: stored=%d, unreadable then stored=%d, missing owes nothing=%d\n", !got[0], !got[1], !got[2]);
    return got[0] || got[1] || got[2] ? fail("unread: a card no game had read was not stored") : 0;
}

/** @brief A load stores the file, with what another window saved since, and takes the card lock for it.
 * @return 0 when both hold. */
static int bk_file_at_load(void) {
    char lockp[720];
    intptr_t held = 0;
    if (bk_start() != 0) return 1;
    snprintf(lockp, sizeof lockp, "%s.lock", s_bk_card);
    if (b_save(2) != 0) return fail("file at the load: the second instance's save failed");
    if (openpete_paths_lock(lockp, &held) != 0) return fail("file at the load: could not take the card lock");
    openpete_memcard_state_loaded();
    const int unlocked = bk_with(-1);
    openpete_paths_unlock(held);
    openpete_memcard_state_loaded();
    printf("backup: another window's save at a load: without the lock=%d, stored=%d\n", unlocked, bk_with(2));
    return unlocked == 0 && bk_with(2) == 1 ? 0 : fail("file at the load: the file's own bytes were not stored under the lock");
}

/** @brief The copy before a load that must not happen without one, and what the module tells of the slot's card.
 * @return 0 when a failed copy is reported and leaves nothing owed, a stored one is on disk, and the answers hold. */
static int bk_before_load(void) {
    char base[720];
    const uint8_t* image = NULL;
    if (bk_start() != 0) return 1;
    snprintf(base, sizeof base, "%.*s", (int)(strlen(s_bk_dir) - strlen("/card1.mcr")), s_bk_dir);
    bk_text(base, "a file in the folder's place");
    const int failed = openpete_memcard_backup_before_load(0), saved = rec_save(2);
    remove(base);
    const int kept = openpete_memcard_backup_before_load(0), copies = bk_with(2);
    const int none = openpete_memcard_backup_before_load(1);
    const int named = openpete_memcard_card_file(0, &image) == OPENPETE_CARD_IMAGE && rec_on(image, 2) &&
                      !openpete_memcard_is_ordinary(0);
    openpete_memcard_set_paths(NULL, NULL);
    const int found = openpete_memcard_card_file(0, &image), theirs = image && rec_on(image, 2) && openpete_memcard_is_ordinary(0);
    const int empty = openpete_memcard_card_file(1, &image) == OPENPETE_CARD_UNREADABLE && !openpete_memcard_is_ordinary(1);
    openpete_memcard_set_presence(1, 1);
    const int no_file = openpete_memcard_card_file(1, &image) == OPENPETE_CARD_NO_FILE && openpete_memcard_is_ordinary(1);
    printf("backup: before a load: failed=%d then a save=%d, kept=%d copies=%d, no card=%d; ordinary card %d (its save %d), "
           "empty slot %d, no file %d, named %d\n", failed, saved, kept, copies, none, found, theirs, empty, no_file, named);
    const int copy_ok = failed == -1 && saved == 0 && kept == 1 && copies == 1 && none == 0;
    const int card_ok = found == OPENPETE_CARD_IMAGE && theirs && empty && no_file && named;
    return copy_ok && card_ok ? 0 : fail("before a load: a copy or the ordinary card was told wrong");
}

/** @brief A backup whose card file cannot be written counts as failed, and replacing the card's image owes nothing more.
 * @return 0 when both hold. */
static int bk_write_fails(void) {
    if (bk_start() != 0) return 1;
    long n = 0;
    unsigned char* card = slurp(s_bk_card, &n);
    setenv("OPENPETE_WRITE_FAIL", "/backups/:4096", 1);
    openpete_memcard_state_loaded();
    const int refused = rec_save(2), left = bk_with(-1);
    const int restored = card ? openpete_memcard_image_restore(0, card, CARD_SIZE) : -1;
    const int after = rec_save(3);
    unsetenv("OPENPETE_WRITE_FAIL");
    free(card);
    printf("backup: writing the copy fails: save=%d copies=%d, image restored=%d, save=%d\n", refused, left, restored, after);
    return refused == -1 && left == 0 && restored == 0 && after == 0 && is_card_with(s_bk_card, 3) ? 0
         : fail("write fails: a failed backup passed for one, or an image put back still owed it");
}

/* The index of the save records is_pair asks for. */
static int s_pair_word;
/** @brief 1 when a file is a card with a seed's record and has the save records of s_pair_word beside it. */
static int is_pair(const char* path, int seed) {
    char m[1420];
    openpete_modsave_path(m, sizeof m, path);
    return is_card_with(path, seed) && is_word(m, s_pair_word);
}

/** @brief The card from before a save goes with the save records from before it, and cards that differ in their last block alone are two.
 * @return 0 when both hold. */
static int bk_pairs(void) {
    char mods[720];
    if (bk_start() != 0) return 1;
    openpete_modsave_path(mods, sizeof mods, s_bk_card);
    bk_text(mods, k_words[0]);
    openpete_memcard_save_boundary(0);
    if (rec_frames(2, 0, 3) != 0) return fail("pairs: a frame was refused");
    bk_text(mods, k_words[2]);
    openpete_memcard_state_loaded();
    s_pair_word = 0;
    const int before = walk(s_bk_dir, is_pair, 1), all = bk_with(-1);
    unsigned char last[128];
    memset(last, 5, sizeof last);
    if (openpete_memcard_write_frame(0, 1000, last) != 0) return fail("pairs: a frame was refused");
    openpete_memcard_save_boundary(0);
    openpete_memcard_state_loaded();
    printf("backup: card and records from before a save=%d, backups=%d, another last block %d\n", before, all, bk_with(-1));
    return before == 1 && all == 2 && bk_with(-1) == 3 ? 0
         : fail("pairs: the records from before a save were lost, or two cards passed for one");
}

/** @brief A backup's files, all of them copied beside the card in place of what stands there, bring back the card and the save records of its time.
 *
 * A card named without ".mcr" has the other form of the records' name.
 * @param leaf The card file's name.
 * @param records What the records' file is called beside it.
 * @return 0 when both are back. */
static int put_back(const char* leaf, const char* records) {
    char dir[600], mods[720], cmd[2400];
    if (bk_start_named(leaf) != 0) return 1;
    snprintf(dir, sizeof dir, "%.*s", (int)(strlen(s_bk_card) - strlen(leaf) - 1), s_bk_card);
    snprintf(mods, sizeof mods, "%s/%s", dir, records);
    if (rec_save(2) != 0) return fail("put back: a save failed");
    bk_text(mods, k_words[0]);
    openpete_memcard_state_loaded();
    if (rec_save(3) != 0) return fail("put back: a save failed");
    bk_text(mods, k_words[2]);
    const int later = is_card_with(s_bk_card, 3) && is_word(mods, 2);
    snprintf(cmd, sizeof cmd, "rm -f '%s' '%s' && cp '%s'/*/* '%s'", s_bk_card, mods, s_bk_dir, dir);
    const int copied = system(cmd) == 0;
    const int card = is_card_with(s_bk_card, 2), rec = is_word(mods, 0);
    printf("backup: put back by hand, %s: card=%d %s=%d\n", leaf, card, records, rec);
    return later && copied && card && rec ? 0 : fail("put back: the card or its save records did not come back");
}
/** @brief put_back for the default card. */
static int bk_put_back(void) { return put_back("card1.mcr", "card1.modsave"); }
/** @brief put_back for a card whose name does not end in ".mcr". */
static int bk_put_back_other(void) { return put_back("mine.mcd", "mine.mcd.card.modsave"); }

/** @brief Second instance: overwrite "TESTFILE" with bytes of s_b_seed. */
static int b_other_fill(void) { return save_fill("TESTFILE", s_b_seed) != 0; }

/* The image is_wanted compares with. */
static const unsigned char* s_want;
/** @brief 1 when a file is a card equal to s_want. */
static int is_wanted(const char* path, int arg) {
    long n = 0;
    (void)arg;
    unsigned char* b = slurp(path, &n);
    const int ok = b && n == CARD_SIZE && memcmp(b, s_want, CARD_SIZE) == 0;
    free(b);
    return ok;
}

/** @brief A file saved whole over another window's (MemCardWriteFile) is preceded by a shared backup of theirs, at each of two saves in a row.
 * @return 0 when both of theirs are in the backups. */
static int bk_whole_image(void) {
    if (bk_start() != 0) return 1;
    int kept = 0;
    for (int i = 0; i < 2; i++) {
        s_b_seed = 0x60 + i;
        if (other_instance(b_other_fill) != 0) return fail("whole image: the second instance's save failed");
        long n = 0;
        unsigned char* theirs = slurp(s_bk_card, &n);
        if (save_fill("TESTFILE", 0x30 + i) != 2 || save_fill("TESTFILE", 0x30 + i) != 0)
            return fail("whole image: the save was not refused and then written");
        s_want = theirs;
        kept += walk(s_bk_shared, is_wanted, 0) == 1;
        free(theirs);
    }
    printf("backup: whole-image saves over another window's: kept=%d of 2\n", kept);
    return kept == 2 ? 0 : fail("whole image: the other window's save was replaced without a backup");
}

/** @brief An entry whose card cannot be looked at for another reason than its absence is not deleted as one without a card.
 * @return 0 when it stays. */
static int bk_unknown_entry(void) {
    char p[1100];
    if (bk_start() != 0) return 1;
    snprintf(p, sizeof p, "%s/2020-01-01-000000-1", s_bk_dir);
    bk_mkdirs(p);
    snprintf(p, sizeof p, "%s/2020-01-01-000000-1/card1.mcr", s_bk_dir);
    if (symlink("card1.mcr", p) != 0) return fail("unknown entry: symlink failed");   /* stat gives ELOOP */
    openpete_memcard_state_loaded();
    printf("backup: an entry that cannot be looked at: stays=%d stored=%d\n", bk_has("2020-01-01-000000-1"), bk_with(1));
    return bk_has("2020-01-01-000000-1") && bk_with(1) == 1 ? 0 : fail("unknown entry: it was deleted");
}

/** @brief A backup's folder whose card the player renamed is left as it is, and what a killed store leaves is deleted.
 * @return 0 when both hold. */
static int bk_renamed(void) {
    static const char* const mine[] = { "2020-01-01-000000-1/card1.mcr.manual", "2020-01-01-000000-1/card1.modsave",
                                        "2020-01-01-000000-2/card1.modsave.manual", "2020-01-01-000000-3/card1.mcr.tmp-old",
                                        "2020-01-01-000000-6/card1.mcr.tmp-2026", "2020-01-01-000000-6/card1.modsave",
                                        "2020-01-01-000000-7/card1.mcr.tmp-2026-12-31" };
    static const char* const left[] = { "2020-01-01-000000-4/card1.mcr.tmp-4711-12", "2020-01-01-000000-4/card1.modsave",
                                        "2020-01-01-000000-5/card1.modsave.tmp-4711-11" };
    char p[1100];
    int kept = 0, gone = 0;
    if (bk_start() != 0) return 1;
    for (int i = 1; i <= 7; i++) {
        snprintf(p, sizeof p, "%s/2020-01-01-000000-%d", s_bk_dir, i);
        bk_mkdirs(p);
    }
    for (int i = 0; i < 10; i++) {
        snprintf(p, sizeof p, "%s/%s", s_bk_dir, i < 7 ? mine[i] : left[i - 7]);
        bk_text(p, k_words[0]);
    }
    openpete_memcard_state_loaded();
    for (int i = 0; i < 7; i++) kept += bk_has(mine[i]);
    gone = !bk_has("2020-01-01-000000-4") + !bk_has("2020-01-01-000000-5");
    printf("backup: a renamed card's folder: files kept=%d of 7, folders of killed stores deleted=%d of 2\n", kept, gone);
    return kept == 7 && gone == 2 ? 0 : fail("renamed: a player's file was deleted, or a killed store's stayed");
}

/** @brief Run one case in a child process, since the card module's slot state is process-wide.
 * @return The case's result. */
static int run_case(int (*fn)(void)) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        int r = fn();
        fflush(stdout);
        _exit(r);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    s_case += 10;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

int main(int argc, char** argv) {
    snprintf(s_root, sizeof s_root, "%s", argc > 1 ? argv[1] : "/tmp/openpete-memcard-test");
    if (argc > 2 && strcmp(argv[2], "frames") == 0) return case_frames();
    int rc = 0;
    rc |= run_case(case_kill);
    rc |= run_case(case_fail);
    rc |= run_case(case_fail_first);
    rc |= run_case(case_adopt_hole);
    rc |= run_case(lost_dir_written);
    rc |= run_case(lost_dir_read);
    rc |= run_case(lost_then_adopted);
    rc |= run_case(lost_is_told);
    rc |= run_case(lost_test_frame);
    rc |= run_case(lost_then_loaded);
    rc |= run_case(bad_truncated);
    rc |= run_case(bad_unknown);
    rc |= run_case(bad_vmp);
    rc |= run_case(bad_dexdrive);
    rc |= run_case(case_deleted);
    rc |= run_case(case_frames);
    rc |= run_case(case_folder);
    rc |= run_case(case_folder_as_card);
    rc |= run_case(case_guard);
    rc |= run_case(case_merge);
    rc |= run_case(case_unread);
    rc |= run_case(case_replaced);
    rc |= run_case(bk_mid_save);
    rc |= run_case(bk_two_saves);
    rc |= run_case(bk_relied_on);
    rc |= run_case(bk_two_windows);
    rc |= run_case(bk_given_up);
    rc |= run_case(bk_block_rule);
    rc |= run_case(bk_by_turns);
    rc |= run_case(bk_refuse);
    rc |= run_case(bk_speculative);
    rc |= run_case(bk_records);
    rc |= run_case(bk_thin);
    rc |= run_case(bk_unlisted);
    rc |= run_case(bk_adopted_boundary);
    rc |= run_case(bk_adoption_refused);
    rc |= run_case(bk_interleaved);
    rc |= run_case(bk_ports);
    rc |= run_case(bk_unread);
    rc |= run_case(bk_file_at_load);
    rc |= run_case(bk_before_load);
    rc |= run_case(bk_write_fails);
    rc |= run_case(bk_pairs);
    rc |= run_case(bk_put_back);
    rc |= run_case(bk_put_back_other);
    rc |= run_case(bk_whole_image);
    rc |= run_case(bk_unknown_entry);
    rc |= run_case(bk_renamed);
    printf(rc ? "memcard_test: FAILED\n" : "memcard_test: ok\n");
    return rc;
}
