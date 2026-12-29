/* mod_deps_test - the dependency list of a mod's compile
 * (core/mods/mod_deps.c): make rules as GCC and clang print them, and the
 * build key's fold over a list and over src/.
 *
 * Usage: mod_deps_test <scratch dir>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_deps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

static int s_fail;
static char s_dir[1024];

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_fail = 1;
}

/** @brief Parse a scan's output and compare the list and the rule count.
 * @param text The output.
 * @param mod The mod's directory.
 * @param sdk The SDK directory.
 * @param rules The rules wanted.
 * @param want The list wanted.
 * @param what What is checked. */
static void parses(const char* text, const char* mod, const char* sdk, int rules, const char* want, const char* what) {
    int n = -1;
    char* got = openpete_mod_deps_parse(text, mod, sdk, &n);
    const int ok = got && n == rules && !strcmp(got, want);
    check(ok, what);
    if (!ok) printf("  %d rules, list:\n%s  want %d rules:\n%s", n, got ? got : "(null)\n", rules, want);
    free(got);
}

/** @brief Write a file of the scratch directory.
 * @param name The file's name.
 * @param text Its content, or NULL to remove the file. */
static void put(const char* name, const char* text) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", s_dir, name);
    if (!text) {
        remove(path);
        return;
    }
    FILE* f = fopen(path, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) { perror(path); exit(1); }
}

/** @brief Create a directory; one that exists is kept.
 * @param path The directory. */
static void make_dir(const char* path) {
#ifdef _WIN32
    (void)_mkdir(path);
#else
    (void)mkdir(path, 0755);
#endif
}

/** @brief Compute the key of the scratch list.
 * @param hex Receives the key.
 * @return openpete_mod_deps_hash's result. */
static int key(char hex[65]) {
    char list[1200];
    uint8_t digest[32];
    openpete_sha256_ctx hc;
    snprintf(list, sizeof list, "%s/m.deps", s_dir);
    openpete_sha256_init(&hc);
    const int n = openpete_mod_deps_hash(list, s_dir, &hc);
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, hex);
    return n;
}

/** @brief The rules of both compilers, with their escapes, noise and spellings. */
static void check_parse(void) {
    parses("clang: warning: argument unused during compilation: '-shared'\n"
           "op_dep: /m/a/src/a.c /m/a/src/h1.h \\\n  /m/a/src/sub/h2.inc\n"
           "/m/a/src/e.c:1:2: error: nope\n"
           "op_dep: /m/a/src/e.c /m/a/src/h1.h\n",
           "/m/a", "/sdk", 2, "files 2\n<mod>/src/h1.h\n<mod>/src/sub/h2.inc\n",
           "continued rules between diagnostics; each file once, no source");
    parses("op_dep: /m/a/src/a.c /m/a/src/sp\\ ace$$\\#.h /m/a/src/../../b/api.h /opt/x.h\n", "/m/a", "/sdk", 1,
           "files 3\n<mod>/src/sp ace$#.h\n<mod>/src/../../b/api.h\n/opt/x.h\n",
           "escaped names, a header of another mod, a header outside");
    parses("op_dep: C:/m/a/src/a.c C:\\m\\a\\src\\h1.h \\\r\n  D:\\x\\y.h\r\n", "C:\\m/a", "C:\\sdk", 1,
           "files 2\n<mod>/src/h1.h\nD:/x/y.h\n", "Windows paths and line ends");
    parses("op_dep: mods/a/src/a.c mods/a/src/h1.h\n", "./mods/a", "/sdk", 1, "files 1\n<mod>/src/h1.h\n",
           "a mod directory spelled with ./");
    parses("op_dep: /m/a/src/a.c /m/a/src/parts/p.c /sdk/api.h /sdk/games/spyro-1/game.h gone.h\n"
           "op_dep: /sdk/openpete_mod_abi.c /sdk/api.h\n", "/m/a", "/sdk", 2,
           "files 7\n<mod>/src/parts/p.c\n<mod>/src/api.h\n<mod>/src/game.h\n<mod>/src/gone.h\n"
           "<mod>/src/parts/api.h\n<mod>/src/parts/game.h\n<mod>/src/parts/gone.h\n",
           "SDK headers and a missing one are looked for beside the includers");
    parses("cc: error: unrecognized option\n", "/m/a", "/sdk", 0, "files 0\n", "no rules");
}

/** @brief The key moves with the content and the presence of each listed file alone. */
static void check_hash(void) {
    char a[65], b[65];
    put("m.deps", NULL);
    check(key(a) == -1, "no list");
    put("m.deps", "files 3\n<mod>/h1.h\n");
    check(key(a) == -1, "a list cut short");
    put("m.deps", "files 2\n<mod>/h1.h\n<mod>/h2.h\n");
    put("h1.h", "one");
    put("h2.h", NULL);
    check(key(a) == 2, "two names, one of them absent");
    put("h1.h", "one");
    check(key(b) == 2 && !strcmp(a, b), "an equal rewrite keeps the key");
    put("h1.h", "two");
    check(key(b) == 2 && strcmp(a, b) != 0, "an edit moves the key");
    put("h1.h", "one");
    put("h2.h", "");
    check(key(b) == 2 && strcmp(a, b) != 0, "a file that appears moves the key");
    put("h2.h", NULL);
    check(key(b) == 2 && !strcmp(a, b), "both undone, the key is back");
}

/** @brief Compute the key of the scratch directory's src/.
 * @param hex Receives the key. */
static void src_key(char hex[65]) {
    uint8_t digest[32];
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    openpete_mod_src_hash(s_dir, &hc);
    openpete_sha256_final(&hc, digest);
    openpete_sha256_hex(digest, hex);
}

/** @brief Change one file of src/, compare the key with the one before, and undo the change.
 * @param name The file.
 * @param was Its text before, or NULL when it is absent.
 * @param now Its text after, or NULL to remove it.
 * @param moves 1 when the key must change.
 * @param what What is checked. */
static void src_change(const char* name, const char* was, const char* now, int moves, const char* what) {
    char a[65], b[65];
    put(name, was);
    src_key(a);
    put(name, now);
    src_key(b);
    check((strcmp(a, b) != 0) == moves, what);
    put(name, was);
    src_key(b);
    check(!strcmp(a, b), "  undone, the key is back");
}

/** @brief The key moves with every file under src/ but an editor's own. */
static void check_src(void) {
    char dir[1200], a[65], b[65];
    src_key(a);
    snprintf(dir, sizeof dir, "%s/src", s_dir);
    make_dir(dir);
    src_key(b);
    check(!strcmp(a, b), "an empty src/ adds nothing");
    snprintf(dir, sizeof dir, "%s/src/sub", s_dir);
    make_dir(dir);
    put("src/a.c", "int a;");
    put("src/z.h", "z");
    src_change("src/a.c", "int a;", "int b;", 1, "a source edited");
    src_change("src/table.bin", "1", "2", 1, "a file no source includes edited");
    src_change("src/opt.h", NULL, "", 1, "an empty header added");
    src_change("src/sub/part.c", "1", "2", 1, "a file of a subdirectory edited");
    src_change("src/.a.c.swp", NULL, "x", 0, "a swap file added");
    src_change("src/a.c~", NULL, "x", 0, "a backup file added");
    src_change("src/.b.c", NULL, "x", 1, "a source that starts with a dot added");
    src_key(a);
    put("src/z.h", NULL);
    put("src/y.h", "z");
    src_key(b);
    check(strcmp(a, b) != 0, "a file renamed");
    put("src/y.h", NULL);
    put("src/a.c", NULL);
    put("src/table.bin", NULL);
    put("src/sub/part.c", NULL);
}

/** @brief Entry point; see the file comment. */
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    snprintf(s_dir, sizeof s_dir, "%s", argv[1]);
    check_parse();
    check_hash();
    check_src();
    return s_fail;
}
