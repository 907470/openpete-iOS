/* mod_shader_stamp_test - the mod shader compile cache's stamp
 * (core/mods/mod_shader_stamp.c) over real glslang compiles through the
 * compile-on-boot front end (core/mods/mod_glsl.c).
 *
 * Synthetic tree: an SDK include that includes a second SDK file (the
 * shape of terrain_shade.glsl including psx_hq_fog.glsl), a mod-local
 * include and an include from a subdirectory. After one compile the stamp
 * is current; an edit to each included file (the nested SDK one, the local
 * one, the subdirectory one) makes it stale and restoring the bytes makes it
 * current again; a file appearing in the SDK under a mod-local include's
 * name makes it stale; another key and a stamp without the files line are
 * never current.
 *
 * Installations: two shaders behind a stamp check and a compile, as the
 * engine runs them, counted by which compiled. A mod directory copied into,
 * or shared with, an installation whose SDK differs in one header compiles
 * exactly the shader that reads it, and an SDK or a mod directory that moved
 * unchanged compiles nothing; the files checked are those of the SDK and the
 * mod in use, for reads and for absent probes, through `..` and through a
 * linked SDK directory. A stamp in the older absolute form is rebuilt once.
 * A warm check opens the stamp and each file it lists, once.
 *
 * Own words: a stamp names the words of its own compile, whatever lies beside
 * them: an include edited and taken back, a compile that ended between its two
 * files, an include saved while the compile ran. An include read with two
 * contents in one compile leaves no stamp. A write deletes the older files of
 * its name and no others.
 *
 * Staged SDK (argv[1]) and a shipped material shader (argv[2]): the
 * shader's terrain profile compiled against a copy of the SDK records
 * psx_hq_fog.glsl, and an edit to that copy makes the stamp stale.
 *
 * Usage: mod_shader_stamp_test <sdk-dir> <material.frag>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_glsl.h"
#include "mod_shader_stamp.h"
#include "openpete_atomic_file.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int s_fail;

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_fail = 1;
}

/** @brief Write a whole file.
 * @param path The file.
 * @param text Its content. */
static void put(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

/** @brief Append text to a file.
 * @param path The file.
 * @param text The text. */
static void append(const char* path, const char* text) {
    FILE* f = fopen(path, "ab");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

/** @brief Read a whole file; exits on failure.
 * @param path The file.
 * @return The malloc'd content. */
static char* slurp(const char* path) {
    char* t = openpete_mod_glsl_read_file(path, NULL);
    if (!t) { fprintf(stderr, "cannot read %s\n", path); exit(1); }
    return t;
}

/** @brief Compile a source with its include probes recorded and write its stamp.
 * @param src_path The source file.
 * @param sdk The SDK root.
 * @param preamble The profile preamble, or NULL.
 * @param stamp The stamp path.
 * @param key The build key.
 * @param deps Receives the probed files.
 * @return 0 when the compile and the writes succeed. */
static int compile_stamp(const char* src_path, const char* sdk, const char* preamble, const char* stamp,
                         const char* key, openpete_mod_glsl_deps_t* deps) {
    char* src = slurp(src_path);
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, src, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, src_path, sdk);
    in.preamble = preamble;
    char log[1100];
    snprintf(log, sizeof log, "%s.log", stamp);
    uint32_t* words = NULL;
    const size_t n = openpete_mod_glsl_compile(&in, deps, log, &words);
    free(src);
    if (n == 0) { fprintf(stderr, "compile of %s failed, see %s\n", src_path, log); return -1; }
    const int rc = openpete_mod_shader_cache_store(stamp, key, sdk, deps, words, n, 1);
    free(words);
    return rc;
}

/** @brief Report whether a dependency list holds a path ending in a name with the given presence.
 * @param d The list.
 * @param tail The path's tail.
 * @param present 1 read, 0 probed absent.
 * @return 1 when listed. */
static int has_dep(const openpete_mod_glsl_deps_t* d, const char* tail, int present) {
    const size_t tl = strlen(tail);
    for (int i = 0; i < d->n; i++) {
        const size_t pl = strlen(d->path[i]);
        if (pl >= tl && !strcmp(d->path[i] + pl - tl, tail) && d->present[i] == present) return 1;
    }
    return 0;
}

/** @brief An edit to one file makes the stamp stale; restoring the bytes makes it current again.
 * @param stamp The stamp.
 * @param key Its key.
 * @param sdk The SDK root.
 * @param path The file edited.
 * @param what The check's name. */
static void edit_restore(const char* stamp, const char* key, const char* sdk, const char* path, const char* what) {
    char* orig = slurp(path);
    append(path, "\n// edited\n");
    char msg[256];
    snprintf(msg, sizeof msg, "edit to %s makes the stamp stale", what);
    check(!openpete_mod_shader_stamp_current(stamp, key, sdk, NULL, 0), msg);
    put(path, orig);
    free(orig);
    snprintf(msg, sizeof msg, "restoring %s makes it current again", what);
    check(openpete_mod_shader_stamp_current(stamp, key, sdk, NULL, 0), msg);
}

/** @brief Copy every regular file of one directory into another (existing) one.
 * @param from The source directory.
 * @param to The destination directory. */
static void copy_dir(const char* from, const char* to) {
    DIR* d = opendir(from);
    if (!d) { perror(from); exit(1); }
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char a[1400], b[1400];
        snprintf(a, sizeof a, "%.1100s/%.255s", from, e->d_name);
        snprintf(b, sizeof b, "%.1100s/%.255s", to, e->d_name);
        struct stat st;
        if (stat(a, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        char* t = slurp(a);
        put(b, t);
        free(t);
    }
    closedir(d);
}

static const char k_key[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

/** @brief The synthetic tree's checks.
 * @param root A fresh temporary directory. */
static void synthetic(const char* root) {
    char sdk[600], p[1100], src[1100], stamp[1100];
    snprintf(sdk, sizeof sdk, "%s/sdk", root);
    snprintf(p, sizeof p, "%s/sdk", root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sdk/shaders", root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/mod", root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/mod/shaders", root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/mod/shaders/lib", root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sdk/shaders/outer.glsl", root);
    put(p, "#include \"inner.glsl\"\nvec4 outer(vec4 c) { return inner(c); }\n");
    snprintf(p, sizeof p, "%s/sdk/shaders/inner.glsl", root);
    put(p, "vec4 inner(vec4 c) { return c * 0.5; }\n");
    snprintf(p, sizeof p, "%s/mod/shaders/local.glsl", root);
    put(p, "vec4 local(vec4 c) { return c + 0.25; }\n");
    snprintf(p, sizeof p, "%s/mod/shaders/lib/sub.glsl", root);
    put(p, "vec4 sub(vec4 c) { return c - 0.125; }\n");
    snprintf(src, sizeof src, "%s/mod/shaders/x.frag", root);
    put(src, "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
             "#include \"outer.glsl\"\n#include \"local.glsl\"\n#include \"lib/sub.glsl\"\n"
             "layout(location = 0) out vec4 o;\nvoid main() { o = sub(local(outer(vec4(1.0)))); }\n");
    snprintf(stamp, sizeof stamp, "%s/x.hash", root);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    check(compile_stamp(src, sdk, NULL, stamp, k_key, deps) == 0, "synthetic shader compiles and stamps");
    check(has_dep(deps, "/sdk/shaders/inner.glsl", 1), "nested SDK include recorded");
    check(has_dep(deps, "/mod/shaders/local.glsl", 1) && has_dep(deps, "/sdk/shaders/local.glsl", 0),
          "mod-local include recorded with its absent SDK probe");
    check(has_dep(deps, "/mod/shaders/lib/sub.glsl", 1), "subdirectory include recorded");
    free(deps);
    check(openpete_mod_shader_stamp_current(stamp, k_key, sdk, NULL, 0), "stamp current after the compile");
    check(!openpete_mod_shader_stamp_current(stamp, "ff" "23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", sdk, NULL, 0),
          "another key is not current");
    snprintf(p, sizeof p, "%s/sdk/shaders/inner.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the nested SDK include");
    snprintf(p, sizeof p, "%s/mod/shaders/local.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the mod-local include");
    snprintf(p, sizeof p, "%s/mod/shaders/lib/sub.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the subdirectory include");
    snprintf(p, sizeof p, "%s/sdk/shaders/local.glsl", root);
    put(p, "vec4 local(vec4 c) { return c; }\n");
    check(!openpete_mod_shader_stamp_current(stamp, k_key, sdk, NULL, 0), "an SDK file shadowing a local include makes it stale");
    unlink(p);
    check(openpete_mod_shader_stamp_current(stamp, k_key, sdk, NULL, 0), "removing the shadow makes it current again");
    char old[200];
    snprintf(old, sizeof old, "%s\n", k_key);
    put(stamp, old);
    check(!openpete_mod_shader_stamp_current(stamp, k_key, sdk, NULL, 0), "a stamp without the files line is not current");
}

/** @brief Create an SDK of three headers under a directory: outer.glsl including inner.glsl, and other.glsl.
 * @param dir The SDK root to create.
 * @param inner The body of inner.glsl. */
static void make_sdk(const char* dir, const char* inner) {
    char p[1100];
    mkdir(dir, 0755);
    snprintf(p, sizeof p, "%.900s/shaders", dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%.900s/shaders/outer.glsl", dir);
    put(p, "#include \"inner.glsl\"\nvec4 outer(vec4 c) { return inner(c); }\n");
    snprintf(p, sizeof p, "%.900s/shaders/inner.glsl", dir);
    put(p, inner);
    snprintf(p, sizeof p, "%.900s/shaders/other.glsl", dir);
    put(p, "vec4 other(vec4 c) { return c * 0.75; }\n");
}

/** @brief Create a mod of two shaders under a directory: x.frag reads outer.glsl, its own local.glsl and ../shared.glsl, y.frag reads other.glsl.
 * @param dir The mod directory to create. */
static void make_mod(const char* dir) {
    static const char k_head[] = "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
                                 "layout(location = 0) out vec4 o;\n";
    char p[1100], src[600];
    mkdir(dir, 0755);
    snprintf(p, sizeof p, "%.900s/shaders", dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%.900s/.build", dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%.900s/.build/shaders", dir); mkdir(p, 0755);
    snprintf(p, sizeof p, "%.900s/shaders/local.glsl", dir);
    put(p, "vec4 local(vec4 c) { return c + 0.25; }\n");
    snprintf(p, sizeof p, "%.900s/shared.glsl", dir);
    put(p, "vec4 shared_(vec4 c) { return c - 0.5; }\n");
    snprintf(p, sizeof p, "%.900s/shaders/x.frag", dir);
    snprintf(src, sizeof src, "%s#include \"outer.glsl\"\n#include \"local.glsl\"\n#include \"../shared.glsl\"\n"
             "void main() { o = shared_(local(outer(vec4(1.0)))); }\n", k_head);
    put(p, src);
    snprintf(p, sizeof p, "%.900s/shaders/y.frag", dir);
    snprintf(src, sizeof src, "%s#include \"other.glsl\"\nvoid main() { o = other(vec4(1.0)); }\n", k_head);
    put(p, src);
}

#define SH_X 1
#define SH_Y 2

/** @brief Boot a mod against an SDK as the engine does: each shader whose stamp is not current compiles and is stamped.
 * @param mod The mod directory.
 * @param sdk The SDK root.
 * @return The SH_* mask of the shaders compiled, -1 when a compile fails. */
static int boot(const char* mod, const char* sdk) {
    static const char* const k_name[2] = { "x", "y" };
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    int compiled = 0;
    for (int i = 0; i < 2 && compiled >= 0; i++) {
        char src[1000], stamp[1000];
        snprintf(src, sizeof src, "%.900s/shaders/%s.frag", mod, k_name[i]);
        snprintf(stamp, sizeof stamp, "%.900s/.build/shaders/shaders_%s.frag.hash", mod, k_name[i]);
        if (openpete_mod_shader_stamp_current(stamp, k_key, sdk, NULL, 0)) continue;
        compiled = compile_stamp(src, sdk, NULL, stamp, k_key, deps) == 0 ? compiled | 1 << i : -1;
    }
    free(deps);
    return compiled;
}

/** @brief Check which shaders a boot compiles.
 * @param mod The mod directory.
 * @param sdk The SDK root.
 * @param want The SH_* mask expected.
 * @param what The check's name. */
static void boot_check(const char* mod, const char* sdk, int want, const char* what) {
    const int got = boot(mod, sdk);
    char msg[300];
    snprintf(msg, sizeof msg, "%s (compiled mask %d, expected %d)", what, got, want);
    check(got == want, msg);
}

/** @brief Copy a directory tree with cp -r.
 * @param from The directory.
 * @param to The copy, not existing yet. */
static void copy_tree(const char* from, const char* to) {
    char cmd[1300];
    snprintf(cmd, sizeof cmd, "cp -r -- '%.600s' '%.600s'", from, to);
    if (system(cmd) != 0) { fprintf(stderr, "failed: %s\n", cmd); exit(1); }
}

/** @brief Rename a path; exits on failure.
 * @param from The path.
 * @param to Its new name. */
static void move(const char* from, const char* to) {
    if (rename(from, to) != 0) { perror(from); exit(1); }
}

static int s_reads;

/** @brief Count one file read and leave it to the file (an openpete_mod_glsl_read_hook_fn).
 * @param path Unused.
 * @param len_out Unused.
 * @return NULL. */
static char* count_read(const char* path, size_t* len_out) {
    (void)path;
    (void)len_out;
    s_reads++;
    return NULL;
}

static const char k_inner_a[] = "vec4 inner(vec4 c) { return c * 0.5; }\n";
static const char k_inner_b[] = "vec4 inner(vec4 c) { return c * 0.25; }\n";

/** @brief The checks of a mod cache across installations: copied, shared, and moved.
 * @param root A fresh temporary directory. */
static void installations(const char* root) {
    char sdk_a[600], sdk_b[600], sdk_c[600], mod[600], mod2[600], mod3[600], p[1100];
    snprintf(sdk_a, sizeof sdk_a, "%.500s/inst-a-sdk", root);
    snprintf(sdk_b, sizeof sdk_b, "%.500s/inst-b-sdk", root);
    snprintf(sdk_c, sizeof sdk_c, "%.500s/inst-c-sdk", root);
    snprintf(mod, sizeof mod, "%.500s/m", root);
    snprintf(mod2, sizeof mod2, "%.500s/m-copied", root);
    snprintf(mod3, sizeof mod3, "%.500s/m-moved", root);
    make_sdk(sdk_a, k_inner_a);
    make_sdk(sdk_b, k_inner_b);
    make_mod(mod);
    boot_check(mod, sdk_a, SH_X | SH_Y, "a cold cache compiles both shaders");
    s_reads = 0;
    openpete_mod_glsl_read_hook_set(count_read);
    boot_check(mod, sdk_a, 0, "a warm cache compiles none");
    openpete_mod_glsl_read_hook_set(NULL);
    /* x: outer, inner, two absent SDK probes, local, shared; y: other. */
    check(s_reads == 2 + 6 + 1, "a warm check opens each stamp and each file it lists once");

    copy_tree(mod, mod2);
    boot_check(mod2, sdk_b, SH_X, "a mod copied beside a differing SDK compiles the shader that reads the header");
    boot_check(mod2, sdk_b, 0, "and none at the next boot");
    snprintf(p, sizeof p, "%.600s/shaders/local.glsl", mod2);
    append(p, "// edited\n");
    boot_check(mod2, sdk_b, SH_X, "an edit to the copied mod's own include compiles its reader");
    snprintf(p, sizeof p, "%.600s/shaders/local.glsl", mod);
    append(p, "// edited\n");
    boot_check(mod2, sdk_b, 0, "an edit in the mod it was copied from compiles nothing");
    boot_check(mod, sdk_a, SH_X, "but does in that mod itself");

    boot_check(mod, sdk_b, SH_X, "a mod shared with a differing SDK compiles the shader that reads the header");
    boot_check(mod, sdk_a, SH_X, "and again under the first SDK");
    make_sdk(sdk_c, k_inner_a);
    boot_check(mod, sdk_c, 0, "an SDK of equal content elsewhere compiles none");

    snprintf(p, sizeof p, "%.600s/shaders/local.glsl", sdk_a);
    put(p, "vec4 local(vec4 c) { return c; }\n");
    boot_check(mod, sdk_c, 0, "a file appearing in another SDK compiles nothing");
    unlink(p);
    snprintf(p, sizeof p, "%.600s/shaders/local.glsl", sdk_c);
    put(p, "vec4 local(vec4 c) { return c; }\n");
    boot_check(mod, sdk_c, SH_X, "a file appearing in the SDK in use compiles its prober");
    unlink(p);
    boot_check(mod, sdk_c, SH_X, "and so does its removal");

    snprintf(p, sizeof p, "%.500s/inst-moved-sdk", root);
    move(sdk_c, p);
    boot_check(mod, p, 0, "an SDK moved with its content compiles none");
    move(p, sdk_c);
    snprintf(p, sizeof p, "%.500s/inst-linked-sdk", root);
    if (symlink(sdk_c, p) != 0) { perror(p); exit(1); }
    boot_check(mod, p, 0, "an SDK reached through a link compiles none");

    move(mod, mod3);
    boot_check(mod3, sdk_c, 0, "a mod moved with its cache compiles none");
    snprintf(p, sizeof p, "%.600s/shared.glsl", mod3);
    append(p, "// edited\n");
    boot_check(mod3, sdk_c, SH_X, "an edit to an include through .. compiles its reader after the move");
    snprintf(p, sizeof p, "%.600s/shaders/other.glsl", sdk_c);
    append(p, "// edited\n");
    boot_check(mod3, sdk_c, SH_Y, "an edit to the other SDK header compiles the other shader alone");
}

/** @brief A stamp in the older form, `deps <n>` over absolute paths that all hold, is rebuilt once, and the new form's second line does not read as the older one.
 * @param root A fresh temporary directory. */
static void old_form(const char* root) {
    char sdk[600], mod[600], other[1000], stamp[1000], text[1400], hex[65];
    snprintf(sdk, sizeof sdk, "%.500s/old-sdk", root);
    snprintf(mod, sizeof mod, "%.500s/old-mod", root);
    make_sdk(sdk, k_inner_a);
    make_mod(mod);
    (void)boot(mod, sdk);
    snprintf(other, sizeof other, "%.600s/shaders/other.glsl", sdk);
    snprintf(stamp, sizeof stamp, "%.600s/.build/shaders/shaders_y.frag.hash", mod);
    check(openpete_mod_shader_file_hex(other, hex) == 0, "the old stamp's file hashes");
    snprintf(text, sizeof text, "%s\ndeps 1\n%s %s\n", k_key, hex, other);
    put(stamp, text);
    boot_check(mod, sdk, SH_Y, "a stamp in the older form compiles its shader");
    boot_check(mod, sdk, 0, "and is current after that");
    char* now = slurp(stamp);
    const char* second = strchr(now, '\n');
    int n;
    check(second && sscanf(second + 1, "deps %d", &n) != 1, "a reader of the older form refuses the new one");
    free(now);
}

/* The paths a stamp walk named, one per line. */
static char s_walk[2000];

/** @brief Append a path to s_walk (a stamp walk callback).
 * @param ud Unused.
 * @param path The path. */
static void walk_add(void* ud, const char* path) {
    (void)ud;
    const size_t n = strlen(s_walk);
    snprintf(s_walk + n, sizeof s_walk - n, "%s\n", path);
}

/** @brief The names a stamp writes and the paths a walk returns, over Windows spellings: an SDK root with a drive letter and backslashes, a directory whose name starts with the root's, a path under neither root.
 * @param root A fresh temporary directory. */
static void names(const char* root) {
    static const char k_sdk[] = "C:\\Games\\New\\sdk";
    static const char k_text[] = "k\nfiles 3\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef <sdk>/shaders/a.glsl\n"
        "- <sdk>/shaders/b.glsl\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef <mod>/shaders/../b.glsl\n";
    static const char k_win_stamp[] = "D:\\mods/m/.build/shaders/x.hash";
    char stamp[700];
    snprintf(stamp, sizeof stamp, "%.600s/names.hash", root);
    openpete_mod_glsl_deps_t* d = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *d);
    d->n = 3;   /* all absent */
    snprintf(d->path[0], sizeof d->path[0], "%s/shaders/a.glsl", k_sdk);
    snprintf(d->path[1], sizeof d->path[1], "%s2/shaders/a.glsl", k_sdk);
    snprintf(d->path[2], sizeof d->path[2], "D:\\lib/b.glsl");
    const uint32_t word = 0;
    check(openpete_mod_shader_cache_store(stamp, "k", k_sdk, d, &word, 1, 0) == 0, "a stamp of three absent paths writes");
    free(d);
    char* t = slurp(stamp);
    check(!strcmp(t, "k\nfiles 3\n- <sdk>/shaders/a.glsl\n- C:\\Games\\New\\sdk2/shaders/a.glsl\n- D:\\lib/b.glsl\n"),
          "only a path under the SDK root is named from it");
    free(t);
    check(openpete_mod_shader_stamp_current(stamp, "k", k_sdk, NULL, 0), "and the stamp is current");
    s_walk[0] = '\0';
    check(openpete_mod_shader_stamp_text_each_read(k_text, k_win_stamp, k_sdk, walk_add, NULL) == 2 &&
          !strcmp(s_walk, "C:\\Games\\New\\sdk/shaders/a.glsl\nD:\\mods/m/shaders/../b.glsl\n"),
          "a walk of the files read puts the current roots in and skips absent paths");
}

/* What the wrapped writer does at the next writes: s_write_fail counts down
 * to the one that fails, 0 fails none. */
static int s_write_fail;
int __real_op_atomic_write_file(const char* path, const void* data, size_t len);
/** @brief Write a file as op_atomic_write_file does, or fail in its place when the count runs out.
 * @param path The file.
 * @param data The content.
 * @param len Its size.
 * @return 0, or -1 for the write that fails. */
int __wrap_op_atomic_write_file(const char* path, const void* data, size_t len) {
    if (s_write_fail && --s_write_fail == 0) return -1;
    return __real_op_atomic_write_file(path, data, len);
}

/* The file the hook edits right after it was read, and what it then holds. */
static char s_race_path[1000];
static const char* s_race_text;

/** @brief Serve one file's bytes and then change the file under the compile that asked (an openpete_mod_glsl_read_hook_fn).
 * @param path The path read.
 * @param len_out Receives the byte count.
 * @return The bytes before the change, or NULL for another path. */
static char* race_read(const char* path, size_t* len_out) {
    if (!s_race_text || strcmp(path, s_race_path) != 0) return NULL;
    const char* const next = s_race_text;
    s_race_text = NULL;   /* once: slurp reads through this hook too */
    char* was = slurp(path);
    put(path, next);
    if (len_out) *len_out = strlen(was);
    return was;
}

/** @brief Load the words a stamp names.
 * @param stamp The stamp.
 * @param sdk The SDK root.
 * @param n Receives the byte count.
 * @return The malloc'd bytes, or NULL when the stamp is not current or names no file. */
static char* cached(const char* stamp, const char* sdk, size_t* n) {
    char path[OPENPETE_MOD_SHADER_CACHE_PATH_MAX];
    *n = 0;
    return openpete_mod_shader_stamp_current(stamp, k_key, sdk, path, sizeof path)
        ? openpete_mod_glsl_read_file(path, n) : NULL;
}

/** @brief Report whether a stamp names the words of a compile of its source as the files stand now.
 * @param src The shader.
 * @param sdk The SDK root.
 * @param stamp The stamp.
 * @return 1 when it is current and its words are those, else 0. */
static int names_own(const char* src, const char* sdk, const char* stamp) {
    size_t got = 0;
    char* const have = cached(stamp, sdk, &got);
    char* const text = slurp(src);
    openpete_mod_glsl_input_t in;
    openpete_mod_glsl_input_init(&in, text, OPENPETE_MOD_GLSL_STAGE_FRAG, NULL, src, sdk);
    uint32_t* now = NULL;
    const size_t n = openpete_mod_glsl_compile(&in, NULL, NULL, &now);
    const int same = have && n && got == n * 4 && memcmp(have, now, got) == 0;
    free(have);
    free(text);
    free(now);
    return same;
}

/** @brief A stamp names its own words after an include was edited and taken back, a write that failed in between, and an edit under a running compile.
 * @param root A fresh temporary directory. */
static void own_words(const char* root) {
    char sdk[600], mod[600], src[1000], stamp[1000], inner[1000], dir[1000];
    snprintf(sdk, sizeof sdk, "%.500s/own-sdk", root);
    snprintf(mod, sizeof mod, "%.500s/own-mod", root);
    make_sdk(sdk, k_inner_a);
    make_mod(mod);
    snprintf(src, sizeof src, "%.600s/shaders/x.frag", mod);
    snprintf(inner, sizeof inner, "%.600s/shaders/inner.glsl", sdk);
    snprintf(dir, sizeof dir, "%.600s/.build/shaders", mod);
    openpete_mod_shader_stamp_path(dir, "shaders_x.frag", k_key, stamp, sizeof stamp);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    check(compile_stamp(src, sdk, NULL, stamp, k_key, deps) == 0 && names_own(src, sdk, stamp), "a stamp names its words");
    size_t n = 0;
    char* const first = cached(stamp, sdk, &n);

    put(inner, k_inner_b);
    s_write_fail = 2;   /* the words land, the stamp does not */
    check(compile_stamp(src, sdk, NULL, stamp, k_key, deps) != 0 && s_write_fail == 0, "a compile ends between its two files");
    size_t none = 0;
    char* const mid = cached(stamp, sdk, &none);
    check(!mid, "the include as edited has no current stamp then");
    free(mid);
    put(inner, k_inner_a);
    size_t m = 0;
    char* const back = cached(stamp, sdk, &m);
    check(back && first && m == n && memcmp(back, first, n) == 0, "the include taken back: the older stamp names the older words");
    free(back);

    put(inner, k_inner_b);
    check(compile_stamp(src, sdk, NULL, stamp, k_key, deps) == 0 && names_own(src, sdk, stamp), "an edited include has words of its own");
    size_t k = 0;
    char* const other = cached(stamp, sdk, &k);
    check(other && first && (k != n || memcmp(other, first, k) != 0), "and they are other words");
    free(other);
    put(inner, k_inner_a);
    check(!names_own(src, sdk, stamp) && compile_stamp(src, sdk, NULL, stamp, k_key, deps) == 0 && names_own(src, sdk, stamp),
          "taken back after that compile, the include compiles again to its own");

    snprintf(s_race_path, sizeof s_race_path, "%s", inner);
    s_race_text = k_inner_b;
    openpete_mod_glsl_read_hook_set(race_read);
    const int raced = compile_stamp(src, sdk, NULL, stamp, k_key, deps);
    openpete_mod_glsl_read_hook_set(NULL);
    size_t r = 0;
    char* const late = cached(stamp, sdk, &r);
    check(raced == 0 && !late, "an include saved while the compile ran leaves no current stamp for the new text");
    free(late);
    put(inner, k_inner_a);
    check(names_own(src, sdk, stamp), "and one that is current for the text glslang was given");
    free(first);
    free(deps);
}

/* The reads of twice.glsl one compile makes. */
static int s_twice;

/** @brief Serve twice.glsl with another text at every read (an openpete_mod_glsl_read_hook_fn).
 * @param path The path read.
 * @param len_out Receives the byte count.
 * @return The bytes, or NULL for another path. */
static char* twice_read(const char* path, size_t* len_out) {
    const size_t n = strlen(path);
    if (n < 10 || strcmp(path + n - 10, "twice.glsl") != 0) return NULL;
    char text[40];
    snprintf(text, sizeof text, "+ %d.0\n", ++s_twice);
    if (len_out) *len_out = strlen(text);
    return strdup(text);
}

/** @brief Count the directory's files of a name's beginning and an ending.
 * @param dir The directory.
 * @param head The beginning.
 * @param tail The ending.
 * @return The count. */
static int files_of(const char* dir, const char* head, const char* tail) {
    DIR* d = opendir(dir);
    int n = 0;
    for (const struct dirent* e; d && (e = readdir(d)) != NULL;) {
        const size_t len = strlen(e->d_name), t = strlen(tail);
        n += strncmp(e->d_name, head, strlen(head)) == 0 && len >= t && strcmp(e->d_name + len - t, tail) == 0;
    }
    if (d) closedir(d);
    return n;
}

/** @brief A compile that read one include with two contents leaves no stamp, and a write deletes what else lies under its own name alone.
 * @param root A fresh temporary directory. */
static void names_and_sweep(const char* root) {
    static const char* const k_other[] = { "a.frag.hash", "a.frag.spv", "a.frag.fedcba9876543210.hash", "a.frag.fedcba9876543210.spv" };
    static const char* const k_kept[] = { "a.frag.log", "a.frag.terrain.0123456789abcdef.spv", "a.frag.terrain.spv",
                                          "aa.frag.0123456789abcdef.spv", "a.frag.0123456789abcdeg.spv" };
    char dir[700], p[1000], stamp[1000], src[1000];
    snprintf(dir, sizeof dir, "%.600s/sweep", root);
    mkdir(dir, 0755);
    for (size_t i = 0; i < 4; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_other[i]); put(p, "x"); }
    for (size_t i = 0; i < 5; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_kept[i]); put(p, "x"); }
    const uint32_t word = 7;
    openpete_mod_shader_stamp_path(dir, "a.frag", k_key, stamp, sizeof stamp);
    check(openpete_mod_shader_cache_store(stamp, k_key, "", NULL, &word, 1, 0) == 0 && files_of(dir, "a.frag.", "") == 4 + 4 + 2,
          "a name that many sources share keeps every file");
    check(openpete_mod_shader_cache_store(stamp, k_key, "", NULL, &word, 1, 1) == 0, "a name of one source writes");
    int left = 0, kept = 0;
    for (size_t i = 0; i < 4; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_other[i]); left += access(p, F_OK) == 0; }
    for (size_t i = 0; i < 5; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_kept[i]); kept += access(p, F_OK) == 0; }
    check(left == 0, "and the older files of the name are gone");
    check(kept == 5, "those of other names are not");
    size_t n = 0;
    char* const own = cached(stamp, "", &n);
    check(own && n == 4 && memcmp(own, &word, 4) == 0, "nor are its own");
    free(own);

    const size_t large = 300000;   /* words, past the size a source may have */
    uint32_t* const big = (uint32_t*)calloc(large, sizeof *big);
    check(big && openpete_mod_shader_cache_store(stamp, k_key, "", NULL, big, large, 1) == 0, "a module of more than a megabyte writes");
    char* const back = cached(stamp, "", &n);
    check(back && n == large * 4, "and reads");
    free(back);
    free(big);

    snprintf(src, sizeof src, "%s/t.frag", dir);
    put(src, "#version 450\n#extension GL_GOOGLE_include_directive : require\nlayout(location = 0) out vec4 o;\n"
             "void main() { o = vec4(0.0\n#include \"twice.glsl\"\n#include \"twice.glsl\"\n); }\n");
    openpete_mod_shader_stamp_path(dir, "t.frag", k_key, stamp, sizeof stamp);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    openpete_mod_glsl_read_hook_set(twice_read);
    const int rc = compile_stamp(src, root, NULL, stamp, k_key, deps);
    openpete_mod_glsl_read_hook_set(NULL);
    check(s_twice == 2 && deps->n > 0 && deps->changed && rc != 0 && access(stamp, F_OK) != 0,
          "an include read with two contents in one compile leaves no stamp");
    free(deps);
}

/** @brief Store one module made from two others under a shared name.
 *
 * @param dir The cache directory.
 * @param key Its build key.
 * @param from The members' stamps.
 * @param word The one word of its module. */
static void put_made(const char* dir, const char* key, const char from[2][1000], uint32_t word) {
    char stamp[1000];
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    for (int i = 0; i < 2; i++) openpete_mod_shader_dep_add(deps, from[i]);
    openpete_mod_shader_stamp_path(dir, "chain-stock", key, stamp, sizeof stamp);
    check(openpete_mod_shader_cache_store(stamp, key, "", deps, &word, 1, 0) == 0, "a combined module writes");
    free(deps);
}

/* The store store_on_read runs in the middle of a sweep. */
static const char* s_meanwhile_dir;
static const char (*s_meanwhile_from)[1000];

/** @brief A read hook that writes one combined module at the first read and then takes itself off. */
static char* store_on_read(const char* path, size_t* len_out) {
    (void)path;
    (void)len_out;
    openpete_mod_glsl_read_hook_set(NULL);
    put_made(s_meanwhile_dir, k_key, s_meanwhile_from, 5);
    return NULL;
}

/** @brief A module whose words the sweep has listed without a stamp, and whose stamp is written before it deletes, keeps both.
 *
 * @param dir The cache directory, without files of combined modules.
 * @param from The members' stamps. */
static void stored_meanwhile(const char* dir, const char from[2][1000]) {
    static const char k_other[] = "3123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char stamp[1000];
    put_made(dir, k_other, from, 6);   /* the stamp whose reading starts the store */
    put_made(dir, k_key, from, 5);
    openpete_mod_shader_stamp_path(dir, "chain-stock", k_key, stamp, sizeof stamp);
    check(remove(stamp) == 0, "words lie without their stamp");
    s_meanwhile_dir = dir;
    s_meanwhile_from = from;
    openpete_mod_glsl_read_hook_set(store_on_read);
    const int gone = openpete_mod_shader_cache_sweep(dir, "chain-", "");
    openpete_mod_glsl_read_hook_set(NULL);
    size_t n = 0;
    char* const w = cached(stamp, "", &n);
    check(gone == 0 && w && n == 4 && *(uint32_t*)w == 5, "a module stored while a sweep runs keeps its words");
    free(w);
    remove(stamp);
    check(openpete_mod_shader_cache_sweep(dir, "chain-", "") == 1, "and words without a stamp go when nothing is stored");
}

/** @brief The files of combined modules go when a member is gone or was compiled anew, and stay otherwise.
 * @param root A fresh temporary directory. */
static void made_from_others(const char* root) {
    static const char* const k_old[] = { "chain-stock.hash", "chain-stock.spv", "chain-portal-0123456789abcdef.hash",
                                         "chain-portal-0123456789abcdef.spv", "chain-stock.fedcba9876543210.spv" };
    static const char* const k_kept[] = { "chain-stock.log", "chain.frag.0123456789abcdef.spv", "b.frag.0123456789abcdef.hash",
                                          "chain-mail.frag.0123456789abcdef.spv", "chain-mail.frag.terrain.0123456789abcdef.hash",
                                          "chain-mail.vert.spv" };
    static const char k_key2[] = "1123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    static const char k_key3[] = "2123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    static const char* const k_dirs[] = { "", "/a", "/a/.build", "/a/.build/shaders", "/b", "/b/.build", "/b/.build/shaders" };
    char dir[700], base[700], p[1000], from[2][1000], stamp[1000];
    snprintf(base, sizeof base, "%.600s/mods", root);
    for (size_t i = 0; i < sizeof k_dirs / sizeof *k_dirs; i++) { snprintf(p, sizeof p, "%s%s", base, k_dirs[i]); mkdir(p, 0755); }
    snprintf(dir, sizeof dir, "%.600s/a/.build/shaders", base);
    snprintf(from[0], sizeof from[0], "%s/a.frag.0123456789abcdef.hash", dir);
    snprintf(from[1], sizeof from[1], "%.600s/a/../b/.build/shaders/b.frag.0123456789abcdef.hash", base);
    put(from[0], "a\n");
    put(from[1], "b\n");
    for (size_t i = 0; i < 5; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_old[i]); put(p, "x"); }
    for (size_t i = 0; i < 6; i++) { snprintf(p, sizeof p, "%s/%s", dir, k_kept[i]); put(p, "x"); }
    put_made(dir, k_key, (const char(*)[1000])from, 1);
    put_made(dir, k_key2, (const char(*)[1000])from, 2);
    check(openpete_mod_shader_cache_sweep(dir, "chain-", "") == 5, "leftovers and the files of earlier versions go");
    check(files_of(dir, "chain-stock.", "") == 5 && files_of(dir, "", "") == 2 + 1 + 4 + 6, "every other file stays, an author's shader named like a combined module too");
    openpete_mod_shader_stamp_path(dir, "chain-stock", k_key, stamp, sizeof stamp);
    size_t n = 0;
    char* w = cached(stamp, "", &n);
    check(w && n == 4 && *(uint32_t*)w == 1, "a combined module whose members stand is found");
    free(w);

    snprintf(p, sizeof p, "%.600s/moved", root);
    check(rename(base, p) == 0, "the mods' directory moves");
    char there[1000];
    snprintf(there, sizeof there, "%.600s/moved/a/.build/shaders", root);
    openpete_mod_shader_stamp_path(there, "chain-stock", k_key, stamp, sizeof stamp);
    w = cached(stamp, "", &n);
    check(w && openpete_mod_shader_cache_sweep(there, "chain-", "") == 0, "and both members are found beside it");
    free(w);
    check(rename(p, base) == 0, "and back");

    put(from[1], "another text\n");
    put_made(dir, k_key3, (const char(*)[1000])from, 3);
    check(openpete_mod_shader_cache_sweep(dir, "chain-", "") == 4 && files_of(dir, "chain-stock.", ".hash") == 1,
          "a member compiled anew takes the modules made from its old text");
    remove(from[1]);
    check(openpete_mod_shader_cache_sweep(dir, "chain-", "") == 2 && files_of(dir, "chain-stock.", ".hash") == 0,
          "a member that is gone takes the rest");
    openpete_mod_shader_stamp_path(dir, "chain-stock", k_key, stamp, sizeof stamp);
    const uint32_t word = 9;
    check(openpete_mod_shader_cache_store(stamp, k_key, "", NULL, &word, 1, 0) == 0 &&
          openpete_mod_shader_cache_sweep(dir, "chain-", "") == 2, "one that records no member goes too");
    put(from[1], "b\n");
    stored_meanwhile(dir, (const char(*)[1000])from);
}

/** @brief The staged SDK's checks: psx_hq_fog.glsl reaches a material shader's terrain profile and keys its stamp.
 * @param root A fresh temporary directory.
 * @param staged The staged SDK root.
 * @param material A material fragment source. */
static void staged_sdk(const char* root, const char* staged, const char* material) {
    if (strlen(root) > 200 || strlen(staged) > 500) { check(0, "paths fit the test's buffers"); return; }
    char sdk[600], from[700], to[700], stamp[700], fog[800];
    snprintf(sdk, sizeof sdk, "%s/realsdk", root);
    mkdir(sdk, 0755);
    snprintf(to, sizeof to, "%s/shaders", sdk);
    mkdir(to, 0755);
    snprintf(from, sizeof from, "%s/shaders", staged);
    copy_dir(from, to);
    snprintf(stamp, sizeof stamp, "%s/material.terrain.hash", root);
    openpete_mod_glsl_deps_t* deps = (openpete_mod_glsl_deps_t*)calloc(1, sizeof *deps);
    check(compile_stamp(material, sdk, OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE, stamp, k_key, deps) == 0,
          "material terrain profile compiles against the staged SDK");
    check(has_dep(deps, "/shaders/psx_hq_fog.glsl", 1), "terrain profile records psx_hq_fog.glsl");
    check(!deps->overflow, "dependency list did not overflow");
    free(deps);
    snprintf(fog, sizeof fog, "%s/psx_hq_fog.glsl", to);
    edit_restore(stamp, k_key, sdk, fog, "the staged psx_hq_fog.glsl");
}

/** @brief Run the synthetic and staged-SDK checks in a temporary directory.
 * @param argc The argument count.
 * @param argv The SDK directory and a material shader.
 * @return 0 when every check passes. */
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <sdk-dir> <material.frag>\n", argv[0]); return 2; }
    char root[] = "/tmp/mod_shader_stamp_test.XXXXXX";
    if (!mkdtemp(root)) { perror("mkdtemp"); return 1; }
    synthetic(root);
    installations(root);
    old_form(root);
    names(root);
    own_words(root);
    names_and_sweep(root);
    made_from_others(root);
    staged_sdk(root, argv[1], argv[2]);
    char cmd[200];
    snprintf(cmd, sizeof cmd, "rm -rf -- '%s'", root);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", root);
    printf("%s\n", s_fail ? "mod_shader_stamp_test: FAIL" : "mod_shader_stamp_test: PASS");
    return s_fail;
}
