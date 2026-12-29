/* tests/unit/mod_shader_cache_test.c - the compile cache behind the shader
 * registration (core/mods/mod_shader.c).
 *
 * A mod in a scratch directory registers shaders from source against the
 * staged SDK, again and again. A warm registration compiles nothing. An edit
 * to the source, or to a file it includes, compiles once and leaves no file of
 * the text before it. Two shaders whose paths flatten to one name in the cache
 * (`a/b_c.frag` and `a_b/c.frag`), with the same source and an include of
 * their own folder, each get their own module. A material writes one pair of
 * files for each profile.
 *
 * Usage: mod_shader_cache_test <sdk-dir>
 * Exit 0 when every check passes. */

#include "mod_glsl.h"
#include "openpete_mods.h"
#include "openpete_native_render.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mod_loader_stubs.h"

#define HEAD "#version 450\n#extension GL_GOOGLE_include_directive : require\n"
#define POST HEAD "#define OP_POSTFX_STAGE_FRAGMENT 1\n#include \"openpete_shader_api.glsl\"\n"

static int s_failed;

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param what What was checked. */
static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    s_failed += !ok;
}

/** @brief Write a file of the mod; exits when it cannot.
 * @param path Its mod-relative path.
 * @param text The content. */
static void put(const char *path, const char *text)
{
    char full[700];
    snprintf(full, sizeof full, "%s/%s", s_mod_dir, path);
    FILE *f = fopen(full, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) { perror(full); exit(1); }
}

/** @brief Make a directory of the mod.
 * @param path Its mod-relative path. */
static void dir(const char *path)
{
    char full[700];
    snprintf(full, sizeof full, "%s/%s", s_mod_dir, path);
    if (mkdir(full, 0755) != 0) { perror(full); exit(1); }
}

/** @brief Register a shader, keep a copy of its stock module and count the compiles it took.
 * @param path The shader.
 * @param words Receives the malloc'd copy, or NULL when registration refused it.
 * @param n Receives its word count.
 * @return The glslang runs. */
static unsigned registered(const char *path, uint32_t **words, size_t *n)
{
    unsigned before = 0, after = 0;
    int stage = 0;
    *words = NULL;
    *n = 0;
    openpete_mods_shader_compile_counts(&before, NULL);
    const int handle = openpete_mods_shader_register(NULL, path);
    openpete_mods_shader_compile_counts(&after, NULL);
    const uint32_t *const spv = handle >= 0 ? openpete_mods_shader_spv(handle, n, &stage) : NULL;
    if (spv && (*words = malloc(*n * 4)) != NULL) memcpy(*words, spv, *n * 4);
    openpete_mods_shader_remove_owner(k_mod_id);
    return after - before;
}

/** @brief Register a shader and check how many compiles it takes.
 * @param path The shader.
 * @param want The compiles expected.
 * @param what The check's name.
 * @return A hash of its stock module, 0 for none. */
static unsigned long long takes(const char *path, unsigned want, const char *what)
{
    uint32_t *w;
    size_t n;
    const unsigned got = registered(path, &w, &n);
    char msg[200];
    snprintf(msg, sizeof msg, "%s (%u compiles, expected %u)", what, got, want);
    check(w && got == want, msg);
    unsigned long long h = w ? 14695981039346656037ull : 0;
    for (size_t i = 0; w && i < n; i++) h = (h ^ w[i]) * 1099511628211ull;
    free(w);
    return h;
}

/** @brief Count the cache's files of an extension.
 * @param ext The extension with its dot.
 * @param unlink_all Nonzero to delete every file on the way.
 * @return The count. */
static int cache_files(const char *ext, int unlink_all)
{
    char path[1100], full[700];
    snprintf(full, sizeof full, "%s/.build/shaders", s_mod_dir);
    DIR *d = opendir(full);
    int n = 0;
    for (const struct dirent *e; d && (e = readdir(d)) != NULL;) {
        const char *const dot = strrchr(e->d_name, '.');
        n += dot && dot != e->d_name && strcmp(dot, ext) == 0;
        snprintf(path, sizeof path, "%s/%s", full, e->d_name);
        if (unlink_all && e->d_name[0] != '.') unlink(path);
    }
    if (d) closedir(d);
    return n;
}

/** @brief Report whether the cache holds a number of modules: as many stamps as words. */
static int holds(int n)
{
    return cache_files(".hash", 0) == n && cache_files(".spv", 0) == n;
}

/** @brief A post-process pass with an include of its own: cold, warm, its source and its include edited and taken back. */
static void edits(void)
{
    static const char k_one[] = POST "#include \"tint.glsl\"\nvoid main() { op_color = texture(op_prev_pass, op_uv) * TINT; }\n";
    static const char k_two[] = POST "#include \"tint.glsl\"\nvoid main() { op_color = texture(op_prev_pass, op_uv) + TINT; }\n";
    put("s/tint.glsl", "#define TINT 0.5\n");
    put("s/post.frag", k_one);
    const unsigned long long one = takes("s/post.frag", 1, "a cold cache compiles");
    check(takes("s/post.frag", 0, "a warm one does not") == one, "and gives the same module");
    check(holds(1), "one stamp and one module lie there");
    put("s/post.frag", k_two);
    const unsigned long long two = takes("s/post.frag", 1, "an edited source compiles");
    check(two != one && holds(1), "to another module, and the older one is gone");
    put("s/tint.glsl", "#define TINT 0.25\n");
    const unsigned long long quarter = takes("s/post.frag", 1, "an edited include compiles");
    check(quarter != two && holds(1), "to another module, and the older one is gone");
    put("s/tint.glsl", "#define TINT 0.5\n");
    check(takes("s/post.frag", 1, "the include taken back compiles") == two, "to the module it had");
    check(takes("s/post.frag", 0, "and is warm after that") == two, "with the same module");
    cache_files("", 1);
}

/** @brief Two shaders of one flat name and one source, each with an include of its own folder. */
static void one_name(void)
{
    static const char k_text[] = POST "#include \"tint.glsl\"\nvoid main() { op_color = vec4(TINT); }\n";
    put("a/b_c.frag", k_text);
    put("a_b/c.frag", k_text);
    put("a/tint.glsl", "#define TINT 0.125\n");
    put("a_b/tint.glsl", "#define TINT 0.375\n");
    const unsigned long long first = takes("a/b_c.frag", 1, "the first of two shaders with one flat name compiles");
    const unsigned long long second = takes("a_b/c.frag", 1, "the second compiles too");
    check(first && second && first != second, "and has its own folder's include");
    check(takes("a/b_c.frag", 1, "the first, whose files the second replaced, compiles again") == first, "to its own module");
    cache_files("", 1);
}

/** @brief Report whether a registered material's stock, terrain and portal modules are three different ones. */
static int profiles_differ(const char *path)
{
    int stage = 0, differ = 1;
    const int h = openpete_mods_shader_register(NULL, path);
    size_t n[3];
    const uint32_t *const w[3] = { openpete_mods_shader_spv(h, &n[0], &stage), openpete_mods_shader_spv_terrain(h, &n[1]),
                                   openpete_mods_shader_spv_portal(h, &n[2]) };
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++)
            differ &= w[i] && w[j] && (n[i] != n[j] || memcmp(w[i], w[j], n[i] * 4) != 0);
    openpete_mods_shader_remove_owner(k_mod_id);
    return differ;
}

/** @brief A material: one pair of files a profile, and a warm registration that compiles none. */
static void material(void)
{
    put("s/m.frag", HEAD "#include \"openpete_psx_material.glsl\"\nvec4 op_material(vec4 base) { return base.bgra; }\n");
    const unsigned long long m = takes("s/m.frag", 4, "a material compiles its four profiles");
    check(holds(4), "to four stamps and four modules");
    check(profiles_differ("s/m.frag"), "each its own");
    check(takes("s/m.frag", 0, "and none when warm") == m && holds(4), "with the same stock module");
    cache_files("", 1);
}

/** @brief Run every check in a scratch mod directory.
 * @param argc The argument count.
 * @param argv The SDK directory.
 * @return 0 when each passes. */
int main(int argc, char **argv)
{
    static const char *const k_made[] = { "s/tint.glsl", "s/post.frag", "s/m.frag", "a/b_c.frag", "a/tint.glsl",
        "a_b/c.frag", "a_b/tint.glsl", "s", "a", "a_b", ".build/shaders", ".build", "" };
    if (argc != 2) { fprintf(stderr, "usage: %s <sdk-dir>\n", argv[0]); return 2; }
    s_sdk_dir = argv[1];
    snprintf(s_mod_dir, sizeof s_mod_dir, "/tmp/mod_shader_cache.XXXXXX");
    if (!mkdtemp(s_mod_dir)) { perror("mkdtemp"); return 1; }
    dir("s"); dir("a"); dir("a_b");
    openpete_mods_shader_note_sim_thread();
    edits();
    one_name();
    material();
    for (size_t i = 0; i < sizeof k_made / sizeof *k_made; i++) {
        char full[700];
        snprintf(full, sizeof full, "%s/%s", s_mod_dir, k_made[i]);
        if (remove(full) != 0) { perror(full); s_failed++; }
    }
    printf("mod_shader_cache_test: %s\n", s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
