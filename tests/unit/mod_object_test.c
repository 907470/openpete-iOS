/* mod_object_test - the stamp, the soundness test and the placement of a
 * mod's compiled object (core/mods/mod_object.c), over a real shared object.
 *
 * A published object is current; emptied, cut to every one of a range of
 * lengths or removed it is stale. A one-line stamp over a sound
 * object is unproven and over a cut one stale. A size recorded for the
 * other platform's extension counts as none. A publish whose object write
 * fails keeps the previous object and never leaves it stamped with the new
 * key; one whose stamp write fails leaves no stamp of another key.
 *
 * Usage: mod_object_test <shared object> <scratch dir>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_object.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_fail;
static char s_obj[1024], s_stamp[1024], s_built[1024];
static char* s_data;
static size_t s_len;

#define KEY_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define KEY_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_fail = 1;
}

/** @brief Write a whole file.
 * @param path The file.
 * @param data Its content.
 * @param n The content's length. */
static void put(const char* path, const void* data, size_t n) {
    FILE* f = fopen(path, "wb");
    if (!f || fwrite(data, 1, n, f) != n || fclose(f) != 0) { perror(path); exit(1); }
}

/** @brief Read a whole file into s_data and s_len.
 * @param path The file. */
static void slurp(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    if (fseek(f, 0, SEEK_END) != 0) { perror(path); exit(1); }
    s_len = (size_t)ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0) { perror(path); exit(1); }
    s_data = (char*)malloc(s_len + 1);
    if (!s_data || fread(s_data, 1, s_len, f) != s_len) { perror(path); exit(1); }
    fclose(f);
}

/** @brief Report whether a path opens for reading. */
static int exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/** @brief Classify the scratch object against a key. */
static openpete_mod_object_state_t state(const char* key) {
    return openpete_mod_object_state("test", s_obj, s_stamp, key);
}

/** @brief Compile stand-in: write the reference object as the compiler's output and publish it.
 * @param key The build key.
 * @return openpete_mod_object_publish's result. */
static int publish(const char* key) {
    put(s_built, s_data, s_len);
    return openpete_mod_object_publish(s_built, s_obj, s_stamp, key);
}

/** @brief Set or clear the write-failure injection.
 * @param spec A path substring, or "" for none. */
static void inject(const char* spec) {
#ifdef _WIN32
    _putenv_s("OPENPETE_WRITE_FAIL", spec);
#else
    setenv("OPENPETE_WRITE_FAIL", spec, 1);
#endif
}

/** @brief Check the recorded-size stamp against damage to the object. */
static void check_recorded(void) {
    check(publish(KEY_A) == 0 && state(KEY_A) == MOD_OBJECT_CURRENT, "published object is current");
    check(!exists(s_built), "the compiler's output is removed");
    check(state(KEY_B) == MOD_OBJECT_STALE, "another key is stale");
    put(s_obj, "", 0);
    check(state(KEY_A) == MOD_OBJECT_STALE, "emptied object is stale");
    int cuts = 0, caught = 0;
    for (size_t n = 1; n < s_len; n += s_len / 16 + 1, cuts++) {
        put(s_obj, s_data, n);
        caught += state(KEY_A) == MOD_OBJECT_STALE;
    }
    put(s_obj, s_data, s_len - 1);
    check(cuts > 8 && caught == cuts && state(KEY_A) == MOD_OBJECT_STALE,
          "an object cut anywhere, by one byte included, is stale");
    remove(s_obj);
    check(state(KEY_A) == MOD_OBJECT_STALE, "missing object is stale");
}

/** @brief Check the one-line stamp and the other platform's record. */
static void check_one_line(void) {
    char why[128];
    put(s_obj, s_data, s_len);
    check(!openpete_mod_object_damaged(s_obj, why, sizeof why), "a sound object is not damaged");
    put(s_stamp, KEY_A "\n", 65);
    check(state(KEY_A) == MOD_OBJECT_UNPROVEN, "one-line stamp, sound object: unproven");
    put(s_stamp, KEY_A "\nobject.other 12\n", 65 + 16);
    check(state(KEY_A) == MOD_OBJECT_UNPROVEN, "a size for another extension counts as none");
    put(s_obj, "", 0);
    check(state(KEY_A) == MOD_OBJECT_STALE, "one-line stamp, empty object: stale");
#ifdef __linux__
    put(s_obj, s_data, s_len / 3);
    check(state(KEY_A) == MOD_OBJECT_STALE, "one-line stamp, cut object: stale");
    char* zero = (char*)calloc(1, s_len);
    if (!zero) exit(1);
    put(s_obj, zero, s_len);
    free(zero);
    check(state(KEY_A) == MOD_OBJECT_STALE, "one-line stamp, zeroed object: stale");
#endif
}

/** @brief Check what a failed object write and a failed stamp write leave behind. */
static void check_failed_writes(void) {
    openpete_mod_stamp_t s;
    check(publish(KEY_A) == 0, "republish");
    inject("obj" MOD_DL_EXT);
    check(publish(KEY_B) != 0 && state(KEY_B) == MOD_OBJECT_STALE && !exists(s_built),
          "failed object write: reported, not current under the new key");
    char why[128];
    check(!openpete_mod_object_damaged(s_obj, why, sizeof why), "failed object write: previous object whole");
    inject("");
    check(publish(KEY_A) == 0, "republish");
    inject("obj" MOD_DL_EXT);
    check(publish(KEY_A) != 0 && state(KEY_A) == MOD_OBJECT_CURRENT,
          "failed rebuild under the same key: the previous object stays current");
    inject("obj.hash");
    check(publish(KEY_B) == 0, "failed stamp write: the object is in place");
    openpete_mod_stamp_read(s_stamp, &s);
    check(!s.key[0] && state(KEY_A) == MOD_OBJECT_STALE, "failed stamp write: no stamp of the old key");
    inject("");
}

/** @brief Run every check over the object named on the command line. */
int main(int argc, char** argv) {
    if (argc != 3) { fprintf(stderr, "usage: mod_object_test <object> <scratch dir>\n"); return 1; }
    slurp(argv[1]);
    snprintf(s_obj, sizeof s_obj, "%s/obj" MOD_DL_EXT, argv[2]);
    snprintf(s_stamp, sizeof s_stamp, "%s/obj.hash", argv[2]);
    snprintf(s_built, sizeof s_built, "%s/built" MOD_DL_EXT, argv[2]);
    remove(s_obj);
    remove(s_stamp);
    check_recorded();
    check_one_line();
    check_failed_writes();
    free(s_data);
    return s_fail;
}
