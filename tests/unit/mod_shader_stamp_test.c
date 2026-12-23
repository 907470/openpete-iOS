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
 * Staged SDK (argv[1]) and a shipped material shader (argv[2]): the
 * shader's terrain profile compiled against a copy of the SDK records
 * psx_hq_fog.glsl, and an edit to that copy makes the stamp stale. The
 * prebuilt-module interface hash changes with an edit to every staged
 * `.glsl`, each one in turn.
 *
 * Usage: mod_shader_stamp_test <sdk-dir> <material.frag>
 * Exit 0 when every check passes, 1 otherwise. */

#include "mod_glsl.h"
#include "mod_shader_stamp.h"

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
 * @return 0 when the compile and the stamp write succeed. */
static int compile_stamp(const char* src_path, const char* sdk, const char* preamble, const char* stamp,
                         const char* key, openpete_mod_glsl_deps_t* deps) {
    char* src = slurp(src_path);
    openpete_mod_glsl_include_t inc;
    openpete_mod_glsl_include_init(&inc, src_path, sdk);
    memset(deps, 0, sizeof *deps);
    inc.deps = deps;
    char log[1100];
    snprintf(log, sizeof log, "%s.log", stamp);
    uint32_t* words = NULL;
    const size_t n = openpete_mod_glsl_compile(src, OPENPETE_MOD_GLSL_STAGE_FRAG, &inc, preamble, log, &words);
    free(src);
    free(words);
    if (n == 0) { fprintf(stderr, "compile of %s failed, see %s\n", src_path, log); return -1; }
    return openpete_mod_shader_stamp_write(stamp, key, sdk, deps);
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
    check(!openpete_mod_shader_stamp_current(stamp, key, sdk), msg);
    put(path, orig);
    free(orig);
    snprintf(msg, sizeof msg, "restoring %s makes it current again", what);
    check(openpete_mod_shader_stamp_current(stamp, key, sdk), msg);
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
    check(openpete_mod_shader_stamp_current(stamp, k_key, sdk), "stamp current after the compile");
    check(!openpete_mod_shader_stamp_current(stamp, "ff" "23456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", sdk),
          "another key is not current");
    snprintf(p, sizeof p, "%s/sdk/shaders/inner.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the nested SDK include");
    snprintf(p, sizeof p, "%s/mod/shaders/local.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the mod-local include");
    snprintf(p, sizeof p, "%s/mod/shaders/lib/sub.glsl", root);
    edit_restore(stamp, k_key, sdk, p, "the subdirectory include");
    snprintf(p, sizeof p, "%s/sdk/shaders/local.glsl", root);
    put(p, "vec4 local(vec4 c) { return c; }\n");
    check(!openpete_mod_shader_stamp_current(stamp, k_key, sdk), "an SDK file shadowing a local include makes it stale");
    unlink(p);
    check(openpete_mod_shader_stamp_current(stamp, k_key, sdk), "removing the shadow makes it current again");
    char old[200];
    snprintf(old, sizeof old, "%s\n", k_key);
    put(stamp, old);
    check(!openpete_mod_shader_stamp_current(stamp, k_key, sdk), "a stamp without the files line is not current");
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
        if (openpete_mod_shader_stamp_current(stamp, k_key, sdk)) continue;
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
    check(openpete_mod_shader_stamp_write(stamp, "k", k_sdk, d) == 0, "a stamp of three absent paths writes");
    free(d);
    char* t = slurp(stamp);
    check(!strcmp(t, "k\nfiles 3\n- <sdk>/shaders/a.glsl\n- C:\\Games\\New\\sdk2/shaders/a.glsl\n- D:\\lib/b.glsl\n"),
          "only a path under the SDK root is named from it");
    free(t);
    check(openpete_mod_shader_stamp_current(stamp, "k", k_sdk), "and the stamp is current");
    s_walk[0] = '\0';
    check(openpete_mod_shader_stamp_text_each_read(k_text, k_win_stamp, k_sdk, walk_add, NULL) == 2 &&
          !strcmp(s_walk, "C:\\Games\\New\\sdk/shaders/a.glsl\nD:\\mods/m/shaders/../b.glsl\n"),
          "a walk of the files read puts the current roots in and skips absent paths");
}

/** @brief The staged SDK's checks: psx_hq_fog.glsl reaches a material shader's terrain profile and every staged file keys the interface hash.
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

    char names[128][128];
    const int n = openpete_mod_shader_list_dir_sorted(to, ".glsl", names, 128);
    check(n > 0, "staged SDK lists its shader files");
    int fog_listed = 0;
    for (int i = 0; i < n; i++) {
        char before[65], after[65], again[65], p[900], msg[300];
        snprintf(p, sizeof p, "%s/%.127s", to, names[i]);
        fog_listed |= !strcmp(names[i], "psx_hq_fog.glsl");
        openpete_mod_shader_interface_hash(sdk, 1u, before);
        char* orig = slurp(p);
        append(p, "\n// edited\n");
        openpete_mod_shader_interface_hash(sdk, 1u, after);
        put(p, orig);
        free(orig);
        openpete_mod_shader_interface_hash(sdk, 1u, again);
        snprintf(msg, sizeof msg, "interface hash keys %.127s", names[i]);
        check(strcmp(before, after) != 0 && strcmp(before, again) == 0, msg);
    }
    check(fog_listed, "psx_hq_fog.glsl is among the staged files");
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
    staged_sdk(root, argv[1], argv[2]);
    char cmd[200];
    snprintf(cmd, sizeof cmd, "rm -rf -- '%s'", root);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", root);
    printf("%s\n", s_fail ? "mod_shader_stamp_test: FAIL" : "mod_shader_stamp_test: PASS");
    return s_fail;
}
