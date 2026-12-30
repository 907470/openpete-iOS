/* tests/unit/bk2_movie_test.c - exercises bk2_movie_parse_log on an
 * inline Octoshock-style Input Log. Avoids a real .bk2 in CI by skipping
 * the zip layer (bk2_movie_load just unwraps a zip into the same blob).
 *
 * test_record_path records two VBLs with bk2_record.c, over stubs of the
 * input log and the bk2 data folder, to a folder that takes no file, and
 * loads the movie back from where it went. */

#include "bk2_movie.h"
#include "bk2_record.h"
#include "openpete_atomic_file.h"
#include "openpete_discontinuity.h"
#include "openpete_input_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

#define CHECK(cond, msg) do {                                      \
    if (!(cond)) {                                                 \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                msg);                                              \
        return 1;                                                  \
    }                                                              \
} while (0)

/* Same convention as PsyX_Pad_UpdateKeyboardInput - released = bit set. */
#define BTN_SELECT  0x0001
#define BTN_L3      0x0002
#define BTN_R3      0x0004
#define BTN_START   0x0008
#define BTN_UP      0x0010
#define BTN_RIGHT   0x0020
#define BTN_DOWN    0x0040
#define BTN_LEFT    0x0080
#define BTN_L2      0x0100
#define BTN_R2      0x0200
#define BTN_L1      0x0400
#define BTN_R1      0x0800
#define BTN_TRI     0x1000
#define BTN_CIRCLE  0x2000
#define BTN_CROSS   0x4000
#define BTN_SQUARE  0x8000

static int test_basic_parse(void) {
    /* Hand-rolled minimal log: header, LogKey, 4 frames, [/Input].
     * Frame 0: no input.
     * Frame 1: Start + Cross.
     * Frame 2: D-pad Up.
     * Frame 3: every digital button down (lets us catch a bit-mask typo
     *          without writing 16 separate frames). */
    const char* log =
        "[Input]\r\n"
        "LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|P1 RStick Y|P1 Up|P1 Down|P1 Left|P1 Right|P1 Select|P1 Start|P1 Square|P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|P1 L3|P1 R3|P1 MODE|\r\n"
        "|    1,...|  128,  128,  128,  128,.................|\r\n"
        "|    1,...|  128,  128,  128,  128,.....S...X.......|\r\n"
        "|    1,...|  128,  128,  128,  128,U................|\r\n"
        "|    1,...|  128,  128,  128,  128,UDLRsSqTOX112233.|\r\n"
        "[/Input]\r\n";

    bk2_movie_t m;
    int rc = bk2_movie_parse_log(log, strlen(log), &m);
    CHECK(rc == 0, "parse failed");
    CHECK(m.frame_count == 4, "expected 4 frames");
    CHECK(m.first_input_frame == 1, "first_input_frame should be 1");

    /* Frame 0 - clean, sticks centred. */
    CHECK(m.frames[0].buttons == 0xFFFF, "frame 0 should be 0xFFFF");
    CHECK(m.frames[0].axes[0] == 128 && m.frames[0].axes[1] == 128 &&
          m.frames[0].axes[2] == 128 && m.frames[0].axes[3] == 128,
          "frame 0 axes should be centred");

    /* Frame 1 - Start + Cross. Bits cleared = pressed. */
    uint16_t f1 = m.frames[1].buttons;
    CHECK((f1 & BTN_START) == 0, "frame 1: Start should be pressed");
    CHECK((f1 & BTN_CROSS) == 0, "frame 1: Cross should be pressed");
    CHECK((f1 & BTN_UP) != 0,    "frame 1: Up should NOT be pressed");
    CHECK((f1 & BTN_SELECT) != 0,"frame 1: Select should NOT be pressed");

    /* Frame 2 - Up only. Catches Up/Down/Left/Right ordering. */
    uint16_t f2 = m.frames[2].buttons;
    CHECK((f2 & BTN_UP) == 0,   "frame 2: Up should be pressed");
    CHECK((f2 & BTN_DOWN) != 0, "frame 2: Down should NOT be pressed");
    CHECK((f2 & BTN_LEFT) != 0, "frame 2: Left should NOT be pressed");
    CHECK((f2 & BTN_RIGHT) != 0,"frame 2: Right should NOT be pressed");

    /* Frame 3 - all 16 digital buttons (MODE at index 16 ignored). */
    uint16_t f3 = m.frames[3].buttons;
    CHECK(f3 == 0x0000, "frame 3: all 16 digital should be pressed");

    bk2_movie_free(&m);
    return 0;
}

static int test_no_input(void) {
    /* All-released movie - first_input_frame should equal frame_count. */
    const char* log =
        "[Input]\r\n"
        "LogKey:...\r\n"
        "|    1,...|  128,  128,  128,  128,.................|\r\n"
        "|    1,...|  128,  128,  128,  128,.................|\r\n"
        "[/Input]\r\n";
    bk2_movie_t m;
    int rc = bk2_movie_parse_log(log, strlen(log), &m);
    CHECK(rc == 0, "parse failed");
    CHECK(m.frame_count == 2, "expected 2 frames");
    CHECK(m.first_input_frame == 2, "first_input_frame should equal count");
    CHECK(m.frames[0].buttons == 0xFFFF && m.frames[1].buttons == 0xFFFF, "frames clean");
    bk2_movie_free(&m);
    return 0;
}

static int test_lf_only(void) {
    /* Some hand-edited movies use bare LF. Make sure the parser is happy
     * with no CR. */
    const char* log =
        "[Input]\n"
        "LogKey:...\n"
        "|    1,...|  128,  128,  128,  128,.....S...........|\n"
        "[/Input]\n";
    bk2_movie_t m;
    int rc = bk2_movie_parse_log(log, strlen(log), &m);
    CHECK(rc == 0, "parse failed");
    CHECK(m.frame_count == 1, "expected 1 frame");
    CHECK((m.frames[0].buttons & BTN_START) == 0, "Start should be pressed");
    bk2_movie_free(&m);
    return 0;
}

static int test_analog_parse(void) {
    /* Axes column order is LX, LY, RX, RY. Distinct values catch a swap. */
    const char* log =
        "[Input]\r\n"
        "LogKey:...\r\n"
        "|    1,...|  128,  128,  128,  128,.................|\r\n"
        "|    1,...|    0,   64,  192,  255,.................|\r\n"
        "[/Input]\r\n";
    bk2_movie_t m;
    int rc = bk2_movie_parse_log(log, strlen(log), &m);
    CHECK(rc == 0, "parse failed");
    CHECK(m.frame_count == 2, "expected 2 frames");
    CHECK(m.frames[1].axes[0] == 0,   "LStick X should be 0");
    CHECK(m.frames[1].axes[1] == 64,  "LStick Y should be 64");
    CHECK(m.frames[1].axes[2] == 192, "RStick X should be 192");
    CHECK(m.frames[1].axes[3] == 255, "RStick Y should be 255");
    CHECK(m.frames[1].buttons == 0xFFFF, "no buttons on the analog frame");
    /* Off-centre sticks count as input for first-input offset detection. */
    CHECK(m.first_input_frame == 1, "first_input_frame should be 1 (analog)");
    bk2_movie_free(&m);
    return 0;
}

/* A consume-keyed movie's row at (g, j): row j of group g, the group's last
 * row past its count, the row before an empty group, the end past the last
 * group's last row. Groups {2, 0, 3}: rows 0-1, none, 2-4. */
static int test_group_row(void) {
    bk2_movie_t m;
    memset(&m, 0, sizeof m);
    int rows[3] = {2, 0, 3}, first[3] = {0, 2, 2};
    m.frame_count = 5;
    m.row_key = BK2_ROW_KEY_CONSUME;
    m.group_count = 3;
    m.group_rows = rows;
    m.group_first = first;
    CHECK(bk2_movie_group_row(&m, -1, 0) == -1, "before the movie");
    CHECK(bk2_movie_group_row(&m, 0, 0) == 0, "group 0 row 0");
    CHECK(bk2_movie_group_row(&m, 0, 1) == 1, "group 0 row 1");
    CHECK(bk2_movie_group_row(&m, 0, 7) == 1, "group 0 holds its last row");
    CHECK(bk2_movie_group_row(&m, 1, 0) == 1, "an empty group holds the row before it");
    CHECK(bk2_movie_group_row(&m, 2, 2) == 4, "group 2 row 2");
    CHECK(bk2_movie_group_row(&m, 2, 3) == 5, "past the last group's last row: ended");
    CHECK(bk2_movie_group_row(&m, 3, 0) == 5, "past the last group: ended");
    return 0;
}

static char s_root[600];                 /* the scratch directory; s_root/bk2 is the data folder */
static openpete_input_rec_t s_rec_row;   /* every entry of the stub input log */
static int  s_log_n;                     /* its entry count */
int openpete_cd_load_delay;
/** @brief Input log stub: an empty port. */
void input_port_clear(openpete_input_port_t* p) { memset(p, 0, sizeof *p); p->bits = 0xFFFF; memset(p->axes, 128, sizeof p->axes); }
/** @brief Input log stub: the entries record_to appended. */
int input_log_count(void) { return s_log_n; }
/** @brief Input log stub. */
const openpete_input_rec_t* input_log_get(int idx) { return idx >= 0 && idx < s_log_n ? &s_rec_row : NULL; }
/** @brief Input log stub: one thread. */
void input_log_lock(void) {}
/** @brief Input log stub: one thread. */
void input_log_unlock(void) {}
/** @brief Discontinuity registry stub: no savestate is loaded. */
int openpete_on_guest_discontinuity(openpete_discontinuity_fn fn) { (void)fn; return 0; }
/** @brief Paths stub: `<scratch>/<leaf>`. */
int openpete_paths_data_dir(const char* leaf, char* out, size_t cap, int create) {
    snprintf(out, cap, "%s/%s", s_root, leaf);
    if (create) (void)make_dir(out);
    return 0;
}
/** @brief Paths stub: `<dir>/<leaf>`. */
void openpete_paths_join(char* out, size_t cap, const char* dir, const char* leaf) {
    snprintf(out, cap, "%s/%s", dir, leaf);
}

/** @brief Return the frame count of the movie at s_root/rel, or -1 when none loads; the movie and its sidecar are deleted. */
static int take_movie(const char* rel) {
    char p[800];
    bk2_movie_t m;
    snprintf(p, sizeof p, "%s/%s", s_root, rel);
    const int n = bk2_movie_load(p, &m) == 0 ? (int)m.frame_count : -1;
    if (n >= 0) bk2_movie_free(&m);
    remove(p);
    snprintf(p, sizeof p, "%s/%s.args", s_root, rel);
    remove(p);
    return n;
}

/** @brief Record two entries of one pad write each to s_root/rel, removing the folder s_root/gone before the finalize when asked.
 * @param rel The path asked for, under s_root.
 * @param unplug Nonzero to remove s_root/gone between the begin and the finalize.
 * @param end Receives bk2_record_finalize's result.
 * @return bk2_record_begin's result. */
static int record_to(const char* rel, int unplug, int* end) {
    char p[800];
    bk2_pad_write_t pad = { .bits = 0xBFFF, .axes = { 128, 128, 128, 128 } };
    snprintf(p, sizeof p, "%s/%s", s_root, rel);
    const int rc = bk2_record_begin(p, "--mute 1\n");
    for (unsigned k = 0; rc >= 0 && k < 2; k++, s_log_n++) bk2_record_note(s_log_n, 1u, (unsigned)s_log_n, (unsigned)s_log_n, 0u, &pad);
    if (unplug) { char g[700]; snprintf(g, sizeof g, "%s/gone", s_root); (void)rmdir(g); }
    *end = rc < 0 ? -1 : bk2_record_finalize();
    (void)pad;
    return rc;
}

/** @brief A movie whose folder takes no file is announced at the begin and written to the bk2 data folder. */
static int test_record_path(void) {
    const char* tmp = getenv("TMPDIR");
    char p[800];
    int end;
    snprintf(s_root, sizeof s_root, "%s/bk2_movie_test.%ld", tmp && *tmp ? tmp : "/tmp", (long)getpid());
    CHECK(make_dir(s_root) == 0, "no scratch directory");
    snprintf(p, sizeof p, "%s/bk2", s_root);
    (void)make_dir(p);
    snprintf(p, sizeof p, "%s/gone", s_root);
    (void)make_dir(p);
    for (int i = 0; i < OPENPETE_PAD_SLOTS; i++) input_port_clear(&s_rec_row.port[i]);

    CHECK(record_to("run.bk2", 0, &end) == 0 && end == 0, "a path that can be written is kept");
    CHECK(take_movie("run.bk2") == 2, "the movie is at the path asked for");

    CHECK(record_to("missing/run.bk2", 0, &end) == 1, "a missing folder is not reported at the begin");
    CHECK(end == 0 && take_movie("bk2/run.bk2") == 2, "a movie to a missing folder is lost");

    snprintf(p, sizeof p, "%s/bk2/run.bk2", s_root);
    CHECK(op_atomic_write_file(p, "mine", 4) == 0, "no older movie");
    CHECK(record_to("missing/run.bk2", 0, &end) == 1 && end == 0 && take_movie("bk2/run-2.bk2") == 2,
          "the movie does not go beside the older one of its name");
    FILE* f = fopen(p, "rb");
    char got[8] = "";
    if (f) { (void)!fread(got, 1, sizeof got - 1, f); fclose(f); }
    CHECK(strcmp(got, "mine") == 0, "the older movie was replaced");
    remove(p);

    CHECK(record_to("bk2", 0, &end) == 1 && end == 0 && take_movie("bk2/bk2.bk2") == 2,
          "a path that is a directory loses the movie");
    CHECK(record_to("gone/late.bk2", 1, &end) == 0 && end == 0 && take_movie("bk2/late.bk2") == 2,
          "a folder that goes away during the recording loses the movie");

    snprintf(p, sizeof p, "%s/bk2", s_root);
    (void)rmdir(p);
    (void)rmdir(s_root);
    return 0;
}

int main(void) {
    int failures = 0;
    failures += test_group_row();
    failures += test_basic_parse();
    failures += test_no_input();
    failures += test_lf_only();
    failures += test_analog_parse();
    failures += test_record_path();
    if (failures) {
        fprintf(stderr, "bk2_movie_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("bk2_movie_test: ok\n");
    return 0;
}
