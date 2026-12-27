/* mod_unpack_test - a zip mod's unpacked tree against its zip
 * (core/mods/mod_unpack.c).
 *
 * A whole tree is not unpacked again. One whose file is empty, cut by a
 * byte or missing is, once, with one warning that names the file. A file of
 * the right size and other bytes is found once the stamp is two minutes old,
 * a tree that passes then is not read again, and a stamp of the older form
 * leads to that check and not to an unpack. The player's data and settings
 * outlive an unpack, and a longer file stays.
 *
 * Usage: mod_unpack_test <scratch dir>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_unpack.h"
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
#include <utime.h>
#endif

#define TOML   "[mod]\nid = \"zm\"\n"
#define SOURCE "int zm_tick(void) { return 1; }\n"
#define CONFIG "level = 1\n"

static int s_fail;
static int s_too_large;   /* log lines refusing a zip by its size */
static char s_dir[600];

/** @brief Report a path as no link; the scratch tree holds none.
 * @param path Unused.
 * @return 0. */
int openpete_paths_is_link(const char* path) { (void)path; return 0; }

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
    char buf[512];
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

/** @brief Damage the source, then check that one unpack and one line repair it and the next start does neither.
 * @param n Bytes left of the file, or -1 to remove it.
 * @param what The damage, for the verdict line. */
static void damaged(int n, const char* what) {
    int lines = 0, after = 0;
    if (n < 0) remove(at(".unpacked/zm/src/zm.c"));
    else put(".unpacked/zm/src/zm.c", SOURCE, (size_t)n);
    const int unpacks = unpack(&lines);
    check(unpacks == 1 && lines == 1 && holds(".unpacked/zm/src/zm.c", SOURCE), what);
    check(unpack(&after) == 0 && after == 0, "  and the next start keeps the tree");
}

/** @brief Write the zip: the manifest, a source, the settings and a data file.
 * @param rel The zip's path below the scratch directory. */
static void make_zip(const char* rel) {
    remove(at(rel));
    const char* const f[][2] = { { "mod.toml", TOML }, { "src/zm.c", SOURCE },
                                 { "config.toml", CONFIG }, { "data/seed.txt", "seed" } };
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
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

/** @brief Overwrite the source with as many zero bytes, as a file whose data never reached the device reads. */
static void zero_source(void) {
    static const char zero[sizeof SOURCE - 1];
    put(".unpacked/zm/src/zm.c", zero, sizeof zero);
}

/** @brief Check the player's files and an edit. */
static void check_kept(void) {
    put(".unpacked/zm/config.toml", "a = 1\n", 6);
    remove(at(".unpacked/zm/data/seed.txt"));
    check(unpack(NULL) == 0, "a shorter config.toml and a removed data file are the player's");
    put(".unpacked/zm/data/save.txt", "42", 2);
    damaged(0, "an empty file beside the player's own is unpacked again");
    check(holds(".unpacked/zm/config.toml", "a = 1\n") && holds(".unpacked/zm/data/save.txt", "42"),
          "the player's settings and data outlive the unpack");
    put(".unpacked/zm/src/zm.c", SOURCE "/* edited */\n", sizeof SOURCE "/* edited */\n" - 1);
    age_stamp(3600);
    check(unpack(NULL) == 0 && stamp_checked(), "a longer file is kept, also by the check of the bytes");
}

/** @brief Check the one start that reads the files. */
static void check_bytes(void) {
    int lines = 0;
    char stamp[65];
    damaged(-1, "a fresh tree for the check of the bytes");
    check(!stamp_checked(), "a fresh tree's stamp has no passed check");
    age_stamp(60);
    zero_source();
    check(unpack(NULL) == 0 && !stamp_checked(), "a stamp one minute old: sizes alone, nothing recorded");
    age_stamp(121);
    check(unpack(&lines) == 1 && lines == 1 && holds(".unpacked/zm/src/zm.c", SOURCE) && !stamp_checked(),
          "past two minutes a file of zeros is found and unpacked again");
    age_stamp(-3600);
    check(unpack(NULL) == 0 && stamp_checked(), "a stamp of a time to come is checked, and the whole tree recorded");
    age_stamp(3600);
    zero_source();
    check(unpack(NULL) == 0, "a recorded tree is not read again");

    FILE* f = fopen(at(".unpacked/zm.hash"), "rb");
    if (!f || fread(stamp, 1, 65, f) != 65) { perror("zm.hash"); exit(1); }
    fclose(f);
    put(".unpacked/zm/src/zm.c", SOURCE, sizeof SOURCE - 1);
    put(".unpacked/zm.hash", stamp, 65);
    age_stamp(3600);
    check(unpack(NULL) == 0 && stamp_checked(), "a stamp of the hash alone leads to the check, not to an unpack");
    put(".unpacked/zm/src/zm.c", "", 0);
    inject(".unpacked/zm");
    check(unpack(NULL) == -1, "a damaged tree whose unpack fails is refused");
    inject("");
}

/** @brief Check that one process looks at a zip once, and tries a failed one again. */
static void check_once(void) {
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
    make_zip("zm.zip");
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
    make_zip("zm.zip");
    remove(at(".unpacked/zm.hash"));
    check(unpack(NULL) == 1 && holds(".unpacked/zm/src/zm.c", SOURCE), "a new zip is unpacked");
    check(unpack(NULL) == 0, "an intact tree is kept");
    damaged(0, "an empty file is unpacked again");
    damaged((int)sizeof SOURCE - 2, "a file one byte short is unpacked again");
    damaged(-1, "a missing file is unpacked again");
    check_kept();
    check_bytes();
    check_once();
    check_too_large();
    printf("%s\n", s_fail ? "FAIL" : "PASS: mod_unpack_test");
    return s_fail;
}
