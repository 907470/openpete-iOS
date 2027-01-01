/* mod_unpack_test - a zip mod's unpacked tree against its zip
 * (core/mods/mod_unpack.c).
 *
 * A whole tree is not unpacked again. A file that a loss of power left empty,
 * cut at a sector's end or zero in whole sectors is written again, with one
 * warning that names it, and nothing else in the tree changes: not an edited,
 * a shortened or a removed file, nor one the mod made. Short files are looked
 * at until the stamp is two minutes old, then every file once, and a stamp of
 * the older form leads to that check and not to an unpack.
 *
 * A new zip brings a new tree. The player's data and settings come along when
 * the process stops at any file call of the unpack, or renames fail from any one
 * on, or the system once does not say what a path is, when the start after a
 * stop meets a fault too, and when two starts unpack at once. Settings that cannot be read hold the
 * previous tree, and a mod named like another's working folder keeps its own.
 *
 * Usage: mod_unpack_test <scratch dir>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_unpack.h"
#include "../host/remove_tree.h"
#include "miniz.h"
#include "openpete_log.h"
#include "openpete_paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utime.h>
#endif

#define TOML   "[mod]\nid = \"zm\"\n"
#define SOURCE "int zm_tick(void) { return 1; }\n"
#define SOURCE2 "int zm_tick(void) { return 2; }\n"
#define CONFIG "level = 1\n"
#define PLAYER_CONFIG "level = 7\n"
#define SECTOR 512
#define BLOB   1300 /* bytes of blob.bin: two sectors and a part, none zero */

static int s_fail;
static int s_too_large;   /* log lines refusing a zip by its size */
static char s_dir[600];
static char s_blob[BLOB + 1];

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_fail = 1;
}

/** @brief Format a path below the scratch mods directory. */
static const char* at(const char* rel) {
    static char p[4][800];
    static int n;
    n = (n + 1) & 3;
    snprintf(p[n], sizeof p[n], "%s/%s", s_dir, rel);
    return p[n];
}

/** @brief Write a whole file below the scratch directory. */
static void put(const char* rel, const char* text, size_t n) {
    FILE* f = fopen(at(rel), "wb");
    if (!f || fwrite(text, 1, n, f) != n || fclose(f) != 0) { perror(rel); exit(1); }
}

/** @brief Report whether a file below the scratch directory holds exactly a text. */
static int holds(const char* rel, const char* text) {
    char buf[2048];
    FILE* f = fopen(at(rel), "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return n == strlen(text) && memcmp(buf, text, n) == 0;
}

/** @brief Set or clear the write-failure injection. */
static void inject(const char* spec) {
#ifdef _WIN32
    _putenv_s("OPENPETE_WRITE_FAIL", spec);
#else
    setenv("OPENPETE_WRITE_FAIL", spec, 1);
#endif
}

/** @brief Unpack the mod, and count the unpacks and the damage lines the log gained.
 * @param damage Receives the damage lines; may be NULL.
 * @return The unpacks, or -1 when the call failed. */
static int unpack(int* damage) {
    static long seen;
    char line[2048];
    int unpacks = 0, lines = 0;
    const int rc = openpete_mod_unpack_zip(s_dir, "zm");
    fflush(stderr);
    FILE* f = fopen(at("log.txt"), "rb");
    if (!f) { perror("log.txt"); exit(1); }
    if (fseek(f, seen, SEEK_SET) != 0) { perror("log.txt"); exit(1); }
    while (fgets(line, sizeof line, f)) {
        unpacks += strstr(line, "zm: unpacked ") != NULL;
        lines += strstr(line, " is damaged: ") != NULL;
        s_too_large += strstr(line, "unpacks to more than") != NULL;
    }
    seen = ftell(f);
    fclose(f);
    if (damage) *damage = lines;
    return rc == 0 ? unpacks : -1;
}

/** @brief Write the zip: the manifest, a source, a file of several sectors, the settings and a data file.
 * @param rel The zip's path below the scratch directory.
 * @param next Nonzero for the version after: another source and a second data file. */
static void make_zip(const char* rel, int next) {
    remove(at(rel));
    const char* const f[][2] = { { "mod.toml", TOML }, { "src/zm.c", next ? SOURCE2 : SOURCE },
                                 { "blob.bin", s_blob }, { "config.toml", CONFIG },
                                 { "data/seed.txt", "seed" }, { "data/extra.txt", "extra" } };
    for (size_t i = 0; i < sizeof f / sizeof f[0] - (next ? 0 : 1); i++)
        if (!mz_zip_add_mem_to_archive_file_in_place(at(rel), f[i][0], f[i][1], strlen(f[i][1]), NULL, 0, 6)) {
            fprintf(stderr, "cannot write %s\n", rel);
            exit(1);
        }
}

/** @brief Set the stamp's time back.
 * @param seconds How far. */
static void age_stamp(int seconds) {
    struct utimbuf t;
    t.actime = t.modtime = time(NULL) - seconds;
    if (utime(at(".unpacked/zm.hash"), &t) != 0) { perror("zm.hash"); exit(1); }
}

/** @brief Report whether the stamp has the line of a passed check. */
static int stamp_checked(void) {
    char text[256];
    FILE* f = fopen(at(".unpacked/zm.hash"), "rb");
    if (!f) return 0;
    text[fread(text, 1, sizeof text - 1, f)] = '\0';
    fclose(f);
    return strstr(text, "\nchecked\n") != NULL;
}

/** @brief Put the tree back to a fresh unpack of the first zip, with a stamp of the given age. */
static void fresh(int age) {
    (void)op_remove_tree(at(".unpacked"));
    make_zip("zm.zip", 0);
    if (unpack(NULL) != 1) check(0, "a new zip is unpacked");
    age_stamp(age);
}

/** @brief Damage a file of a tree that also holds edits, and check that it alone is written again.
 * @param age The stamp's age in seconds.
 * @param rel The file.
 * @param text Its content, as the zip has it.
 * @param left What the loss of power left of it.
 * @param n The bytes left.
 * @param what The damage, for the verdict line. */
static void damaged(int age, const char* rel, const char* text, const char* left, size_t n, const char* what) {
    int lines = 0, after = 0;
    char path[200];
    snprintf(path, sizeof path, ".unpacked/zm/%s", rel);
    fresh(age);
    put(".unpacked/zm/made.bin", "made", 4);
    put(".unpacked/zm/mod.toml", TOML "# mine\n", sizeof TOML "# mine\n" - 1);
    put(path, left, n);
    const int unpacks = unpack(&lines);
    check(unpacks == 0 && lines == 1 && holds(path, text) && holds(".unpacked/zm/made.bin", "made") &&
          holds(".unpacked/zm/mod.toml", TOML "# mine\n"), what);
    check(unpack(&after) == 0 && after == 0, "  and the next start finds nothing");
}

/** @brief Check every form a loss of power leaves a file in. */
static void check_damage(void) {
    static const char zero[BLOB];
    char part[BLOB];
    damaged(0, "src/zm.c", SOURCE, "", 0, "an empty file is written again, alone");
    damaged(0, "blob.bin", s_blob, s_blob, SECTOR, "a file cut at a sector's end is written again");
    damaged(121, "src/zm.c", SOURCE, zero, sizeof SOURCE - 1, "past two minutes a file of zeros is written again");
    memcpy(part, s_blob, BLOB);
    memset(part + SECTOR, 0, SECTOR);
    damaged(121, "blob.bin", s_blob, part, BLOB, "  and one with a sector of zeros");
    memcpy(part, s_blob, BLOB);
    memset(part + 2 * SECTOR, 0, BLOB - 2 * SECTOR);
    damaged(121, "blob.bin", s_blob, part, BLOB, "  and one whose end is zeros");
    fresh(60);
    put(".unpacked/zm/src/zm.c", zero, sizeof SOURCE - 1);
    check(unpack(NULL) == 0 && !stamp_checked(), "a stamp one minute old: short files alone, nothing recorded");
}

/** @brief Check that an unchanged zip leaves what a player or the mod changed. */
static void check_edits(void) {
    int lines = 0;
    char stamp[65], part[BLOB];
    fresh(0);
    FILE* f = fopen(at(".unpacked/zm.hash"), "rb");
    if (!f || fread(stamp, 1, 65, f) != 65) { perror("zm.hash"); exit(1); }
    fclose(f);
    put(".unpacked/zm.hash", stamp, 65);
    age_stamp(3600);
    memcpy(part, s_blob, BLOB);
    part[700] = 0;
    put(".unpacked/zm/src/zm.c", "int zm;\n", 8);
    put(".unpacked/zm/blob.bin", part, BLOB);
    put(".unpacked/zm/config.toml", "a = 1\n", 6);
    put(".unpacked/zm/made.bin", "made", 4);
    remove(at(".unpacked/zm/data/seed.txt"));
    check(unpack(&lines) == 0 && lines == 0 && stamp_checked(),
          "a stamp of the hash alone leads to the check, not to an unpack");
    check(holds(".unpacked/zm/src/zm.c", "int zm;\n"), "  a shortened file is the player's");
    f = fopen(at(".unpacked/zm/blob.bin"), "rb");
    check(f && fseek(f, 700, SEEK_SET) == 0 && fgetc(f) == 0, "  and one of the same size with another byte");
    if (f) fclose(f);
    check(holds(".unpacked/zm/config.toml", "a = 1\n") && holds(".unpacked/zm/made.bin", "made"),
          "  and the settings and a file the mod made");

    fresh(3600);
    put(".unpacked/zm/config.toml", "", 0);
    put(".unpacked/zm/data/seed.txt", "", 0);
    check(unpack(&lines) == 0 && lines == 0 && stamp_checked() && holds(".unpacked/zm/config.toml", "") &&
          holds(".unpacked/zm/data/seed.txt", ""), "empty settings and an empty data file are no damage");

    fresh(-3600);
    remove(at(".unpacked/zm/blob.bin"));
    put(".unpacked/zm/src/zm.c", SOURCE "/* edited */\n", sizeof SOURCE "/* edited */\n" - 1);
    check(unpack(&lines) == 0 && lines == 0 && stamp_checked() && !holds(".unpacked/zm/blob.bin", s_blob) &&
          holds(".unpacked/zm/src/zm.c", SOURCE "/* edited */\n"), "a removed and a longer file stay as they are");
    put(".unpacked/zm/src/zm.c", "", 0);
    check(unpack(&lines) == 0 && lines == 0 && holds(".unpacked/zm/src/zm.c", ""), "a recorded tree is not read again");
    remove(at(".unpacked/zm/mod.toml"));
    check(unpack(NULL) == 1 && holds(".unpacked/zm/src/zm.c", SOURCE), "a tree without its manifest is unpacked anew");

    put(".unpacked/zm/src/zm.c", "", 0);
    inject(".unpacked/zm");
    check(unpack(NULL) == -1, "a damaged file that cannot be written refuses the mod");
    inject("");
}

/** @brief Put a tree of the first zip with the player's files in place, and the second zip beside it. */
static void before_update(void) {
    fresh(0);
    put(".unpacked/zm/data/save.txt", "42", 2);
    put(".unpacked/zm/config.toml", PLAYER_CONFIG, sizeof PLAYER_CONFIG - 1);
    make_zip("zm.zip", 1);
}

/** @brief Report whether the tree is the second zip's with the player's files. */
static int updated(void) {
    return holds(".unpacked/zm/src/zm.c", SOURCE2) && holds(".unpacked/zm/data/save.txt", "42") &&
           holds(".unpacked/zm/data/seed.txt", "seed") &&
           holds(".unpacked/zm/config.toml", PLAYER_CONFIG);
}

/** @brief Report whether no working folder is left. */
static int tidy(void) {
    struct stat st;
    return stat(at(".unpacked/zm/.zip-data"), &st) != 0 && stat(at(".unpacked/.zm.new"), &st) != 0 && stat(at(".unpacked/.zm.old"), &st) != 0;
}

/** @brief Check a new zip, settings that cannot be read, and the trees of mods named like a working folder. */
static void check_update(void) {
    before_update();
    check(unpack(NULL) == 1 && updated() && tidy(), "a new zip: a new tree with the player's data and settings");
    check(holds(".unpacked/zm/data/extra.txt", "extra"), "  and the data file only the new zip has");

    const char* const other[] = { "zm.new", "zm.old" };
    for (int i = 0; i < 2; i++) {
        char zip[32], tree[64];
        snprintf(zip, sizeof zip, "%s.zip", other[i]);
        snprintf(tree, sizeof tree, ".unpacked/%s/src/zm.c", other[i]);
        before_update();
        make_zip(zip, 0);
        check(openpete_mod_unpack_zip(s_dir, other[i]) == 0 && unpack(NULL) >= 1 && holds(tree, SOURCE) &&
              holds(".unpacked/zm/src/zm.c", SOURCE2), "  and the tree of a mod with a like name stays");
        remove(at(zip));
    }
#ifndef _WIN32
    before_update();
    if (chmod(at(".unpacked/zm/config.toml"), 0) != 0) { perror("config.toml"); exit(1); }
    if (access(at(".unpacked/zm/config.toml"), R_OK) == 0) {
        printf("SKIP: this user reads a file without permissions\n");
        return;
    }
    const int rc = unpack(NULL);
    (void)chmod(at(".unpacked/zm/config.toml"), 0644);
    check(rc == -1 && holds(".unpacked/zm/config.toml", PLAYER_CONFIG) && holds(".unpacked/zm/src/zm.c", SOURCE),
          "settings that cannot be read hold the previous tree");
    check(unpack(NULL) == 1 && updated(), "  and the next start that reads them takes the new zip");
#endif
}

#ifndef _WIN32
/* What a fault is, and the calls it counts. */
typedef enum {
    FAIL_RENAME, /* a rename fails, and each after it */
    STOP_RENAME, /* the process ends before a rename */
    STOP_ANY,    /* the process ends before any file call */
    PAUSE_RENAME, /* the process sleeps before a rename until it is woken */
    PAUSE_ANY,   /* the same before any file call */
    FAIL_STAT    /* one stat fails with EIO */
} fault_t;

static int s_fault_at;   /* the counted call the fault meets, from 1; 0 for none */
static fault_t s_fault;  /* the fault */
static int s_calls;      /* counted calls so far */

/* The kinds of file call. */
typedef enum { CALL_OTHER, CALL_RENAME, CALL_STAT } call_t;

/** @brief Count a file call, and end or pause the process when it is the one to do so before.
 * @param call The call's kind.
 * @return 1 when the call must fail, else 0. */
static int fault_here(call_t call) {
    const int any = s_fault == STOP_ANY || s_fault == PAUSE_ANY;
    const int counted = s_fault == FAIL_STAT ? call == CALL_STAT : any ? call != CALL_STAT : call == CALL_RENAME;
    if (!s_fault_at || !counted || ++s_calls < s_fault_at) return 0;
    if (s_fault == STOP_ANY || s_fault == STOP_RENAME) _exit(9);
    if (s_fault == FAIL_RENAME) return 1;
    if (s_calls != s_fault_at) return 0;
    if (s_fault != FAIL_STAT) raise(SIGSTOP);
    return s_fault == FAIL_STAT;
}

FILE* __real_fopen(const char* path, const char* mode);
int __real_rename(const char* from, const char* to);
int __real_mkdir(const char* path, mode_t mode);
int __real_remove(const char* path);
int __real_rmdir(const char* path);
int __real_stat(const char* path, struct stat* st);

/** @brief fopen, counted. */
FILE* __wrap_fopen(const char* path, const char* mode) { (void)fault_here(CALL_OTHER); return __real_fopen(path, mode); }
/** @brief rename, counted. */
/* The test ends processes, not the machine: nothing in it reads what a flush adds, and a thousand of them take minutes. */
int __wrap_fsync(int fd) { (void)fd; return 0; }

int __wrap_rename(const char* from, const char* to) { return fault_here(CALL_RENAME) ? -1 : __real_rename(from, to); }
/** @brief mkdir, counted. */
int __wrap_mkdir(const char* path, mode_t mode) { (void)fault_here(CALL_OTHER); return __real_mkdir(path, mode); }
/** @brief remove, counted. */
int __wrap_remove(const char* path) { (void)fault_here(CALL_OTHER); return __real_remove(path); }
/** @brief rmdir, counted. */
int __wrap_rmdir(const char* path) { (void)fault_here(CALL_OTHER); return __real_rmdir(path); }
/** @brief stat, counted. */
int __wrap_stat(const char* path, struct stat* st) {
    if (!fault_here(CALL_STAT)) return __real_stat(path, st);
    errno = EIO;
    return -1;
}

/** @brief Unpack in a child process that meets a fault.
 * @param call The counted call it meets it at.
 * @param fault The fault.
 * @return 1 when it met it, 0 when it ran to its end first. */
static int faulted(int call, fault_t fault) {
    int status = 0;
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        s_fault_at = call;
        s_fault = fault;
        (void)openpete_mod_unpack_zip(s_dir, "zm");
        _exit(s_calls >= call ? 9 : 0);
    }
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) { perror("fork"); exit(1); }
    return WEXITSTATUS(status) == 9;
}

/** @brief Check that the player's files outlive a fault at every call of an update that it counts.
 * @param fault The fault.
 * @param what The fault, for the verdict line. */
static void check_faults(fault_t fault, const char* what) {
    int lost = 0, first = 0, n = 1, met = 1;
    for (; met; n++) {
        before_update();
        met = faulted(n, fault);
        if (unpack(NULL) >= 0 && updated() && (fault == FAIL_STAT || tidy())) continue;
        if (!lost++) first = n;
    }
    printf("%d calls, %d lost the player's files or the update, the first at %d\n", n - 2, lost, first);
    check(n > 4 && !lost, what);
}

/** @brief Check that they outlive a stop before each rename, then a fault at every call of the next start that it counts.
 * @param fault The second fault.
 * @param what Both, for the verdict line. */
static void check_stopped_twice(fault_t fault, const char* what) {
    int lost = 0, runs = 0;
    for (int n = 1, met = 1; met; n++)
        for (int m = 1, again = 1; again; m++, runs++) {
            before_update();
            met = faulted(n, STOP_RENAME);
            again = faulted(m, fault);
            if (unpack(NULL) < 0 || !updated() || (fault != FAIL_STAT && !tidy())) lost++;
        }
    printf("%d pairs of faults, %d lost the player's files or the update\n", runs, lost);
    check(!lost, what);
}

/** @brief Start an unpack in a child process.
 * @param call The counted call it pauses before, 0 for none.
 * @param fault The pause.
 * @return The child. */
static pid_t start(int call, fault_t fault) {
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        s_fault = fault;
        s_fault_at = call;
        _exit(openpete_mod_unpack_zip(s_dir, "zm") != 0);
    }
    if (pid < 0) { perror("fork"); exit(1); }
    return pid;
}

/** @brief Run one start that pauses, a second beside it for a fifth of a second, and then both to their ends.
 * @param call The counted call the first pauses before.
 * @param fault The pause.
 * @param failed Receives nonzero when either start failed.
 * @return 1 when the first paused, 0 when it ran to its end first. */
static int two_starts(int call, fault_t fault, int* failed) {
    int first = 0, second = 0;
    const pid_t a = start(call, fault);
    if (waitpid(a, &first, WUNTRACED) != a) { perror("waitpid"); exit(1); }
    const int paused = WIFSTOPPED(first);
    const pid_t b = start(0, fault);
    usleep(200000);
    if (paused) {
        (void)kill(a, SIGCONT);
        (void)waitpid(a, &first, 0);
    }
    (void)waitpid(b, &second, 0);
    *failed = first || second;
    return paused;
}

/** @brief Check that they outlive a second start that begins while the first stands before a file call.
 * @param stopped The rename of an update that an earlier process stopped before, 0 for none.
 * @param locks Nonzero with a lock file, where the first stands before any call and neither start may fail; 0 where
 *              none can be made and it stands before a rename.
 * @param what The case, for the verdict line. */
static void check_together(int stopped, int locks, const char* what) {
    int lost = 0, n = 1;
    for (int paused = 1; paused; n++) {
        int failed = 0;
        before_update();
        if (stopped) (void)faulted(stopped, STOP_RENAME);
        remove(at(".unpacked/.zm.lock"));
        if (!locks) (void)mkdir(at(".unpacked/.zm.lock"), 0755);
        paused = two_starts(n, locks ? PAUSE_ANY : PAUSE_RENAME, &failed);
        if ((locks && failed) || unpack(NULL) < 0 || !updated() || !tidy()) lost++;
    }
    printf("%d pauses, %d lost the player's files or the update\n", n - 2, lost);
    check(n > 5 && !lost, what);
}
#endif

/** @brief Check that one process looks at a zip once, and tries a failed one again. */
static void check_once(void) {
    fresh(0);
    remove(at(".unpacked/zm/mod.toml"));
    inject(".unpacked/zm");
    check(openpete_mod_unpack_zip_once(s_dir, "zm") == -1, "a failed unpack is no answer");
    inject("");
    check(openpete_mod_unpack_zip_once(s_dir, "zm") == 0 && holds(".unpacked/zm/src/zm.c", SOURCE),
          "the next call unpacks");
    put(".unpacked/zm/src/zm.c", "", 0);
    check(openpete_mod_unpack_zip_once(s_dir, "zm") == 0 && holds(".unpacked/zm/src/zm.c", ""),
          "and a later one looks at nothing");
}

/** @brief A zip whose directory declares over 8 GiB is refused by that figure, and the tree of the version before stays.
 *
 * The declared sizes are patched into the central directory of a new zip:
 * three entries of just under 4 GiB, the most a plain zip states. */
static void check_too_large(void) {
    char* b = NULL;
    make_zip("zm.zip", 1);
    FILE* f = fopen(at("zm.zip"), "r+b");
    const long n = f && fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    b = n > 0 ? (char*)malloc((size_t)n) : NULL;
    if (!b || fseek(f, 0, SEEK_SET) != 0 || fread(b, 1, (size_t)n, f) != (size_t)n) { perror("zm.zip"); exit(1); }
    int patched = 0;
    for (long i = 0; i + 46 <= n && patched < 3; i++)
        if (!memcmp(b + i, "PK\1\2", 4)) { memcpy(b + i + 24, "\xF0\xFF\xFF\xFF", 4); patched++; }
    if (patched != 3 || fseek(f, 0, SEEK_SET) != 0 || fwrite(b, 1, (size_t)n, f) != (size_t)n) { perror("zm.zip"); exit(1); }
    fclose(f);
    free(b);
    put(".unpacked/zm/src/zm.c", SOURCE, sizeof SOURCE - 1);
    check(unpack(NULL) == -1 && s_too_large == 1, "a zip that declares over 8 GiB is refused by that figure");
    check(holds(".unpacked/zm/src/zm.c", SOURCE), "  and the previous tree stays");
}

/** @brief Run the checks in the scratch directory.
 * @param argc Two.
 * @param argv The scratch directory in argv[1].
 * @return 0 when every check passed, else 1. */
int main(int argc, char** argv) {
    if (argc != 2) { fprintf(stderr, "usage: mod_unpack_test <scratch dir>\n"); return 1; }
    snprintf(s_dir, sizeof s_dir, "%s", argv[1]);
    if (!freopen(at("log.txt"), "wb", stderr)) { perror("log.txt"); return 1; }
    for (int i = 0; i < BLOB; i++) s_blob[i] = (char)('A' + i % 23);
    fresh(0);
    check(unpack(NULL) == 0, "an intact tree is kept");
    check_damage();
    check_edits();
    check_update();
#ifndef _WIN32
    check_faults(STOP_ANY, "the player's files outlive a stop at any file call of an update");
    check_faults(FAIL_RENAME, "the player's files outlive renames that fail from any one on");
    check_faults(FAIL_STAT, "the player's files outlive a stat that once says nothing");
    check_stopped_twice(STOP_ANY, "the player's files outlive a stop in the start after a stop");
    check_stopped_twice(FAIL_RENAME, "  and renames that fail there");
    check_stopped_twice(FAIL_STAT, "  and a stat that once says nothing there");
    check_together(0, 1, "the player's files outlive two starts at once");
    check_together(4, 0, "  and where no lock can be made, after a stop");
    check_together(0, 0, "  and there without one");
#endif
    check_once();
    check_too_large();
    printf("%s\n", s_fail ? "FAIL" : "PASS: mod_unpack_test");
    return s_fail;
}
