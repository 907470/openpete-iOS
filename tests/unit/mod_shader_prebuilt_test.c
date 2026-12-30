/* tests/unit/mod_shader_prebuilt_test.c - which prebuilt modules the shader
 * registration takes (core/mods/mod_shader.c).
 *
 * A mod in a scratch directory ships `<path>.spv` without its source, one
 * module of each contract, compiled here against the staged SDK. Each is
 * registered with no sidecar, with one whose last digit is wrong, with the
 * hash of each interface, and with its own hash under each line ending: only
 * its own is taken. Then a shader with a source is registered: glslang
 * reads its include under a crash breadcrumb naming the mod and the file.
 *
 * Usage: mod_shader_prebuilt_test <sdk-dir>
 * Exit 0 when every check passes. */

#define _GNU_SOURCE 1   /* nftw */

#include "mod_glsl.h"
#include "mod_shader_ihash.h"
#include "openpete_mods.h"
#include "openpete_native_render.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mod_loader_stubs.h"

#define HEAD "#version 450\n#extension GL_GOOGLE_include_directive : require\n"

static const struct {
    int iface;
    const char *path, *text;
} k_mod[] = {
    { OPENPETE_MOD_IFACE_POSTFX, "post.frag",
      HEAD "#define OP_POSTFX_STAGE_FRAGMENT 1\n#include \"openpete_shader_api.glsl\"\n"
           "void main() { op_color = texture(op_prev_pass, op_uv); }\n" },
    { OPENPETE_MOD_IFACE_MATERIAL, "material.frag",
      HEAD "#include \"openpete_psx_material.glsl\"\nvec4 op_material(vec4 base) { return base; }\n" },
    { OPENPETE_MOD_IFACE_DECAL, "decal.frag",
      HEAD "#include \"openpete_psx_decal.glsl\"\nvec4 op_material(vec4 base) { return base; }\n" },
};

static int s_failed;

/** @brief Print a check's verdict and count a failure.
 * @param ok The check passed.
 * @param path The module.
 * @param what What was checked. */
static void check(int ok, const char *path, const char *what)
{
    printf("%s: %s: %s\n", ok ? "PASS" : "FAIL", path, what);
    s_failed += !ok;
}

/** @brief Write a file of the mod; exits when it cannot.
 * @param path Its mod-relative path.
 * @param suffix Appended to the path.
 * @param data The content.
 * @param n Its size. */
static void put(const char *path, const char *suffix, const void *data, size_t n)
{
    char full[700];
    snprintf(full, sizeof full, "%s/%s%s", s_mod_dir, path, suffix);
    FILE *f = fopen(full, "wb");
    if (!f || fwrite(data, 1, n, f) != n || fclose(f) != 0) { perror(full); exit(1); }
}

/** @brief Remove a file of the mod.
 * @param path Its mod-relative path.
 * @param suffix Appended to the path. */
static void drop(const char *path, const char *suffix)
{
    char full[700];
    snprintf(full, sizeof full, "%s/%s%s", s_mod_dir, path, suffix);
    remove(full);
}

/** @brief Register a module with a sidecar and report whether it is taken.
 * @param path The shader's path, whose source is missing.
 * @param sidecar The sidecar's text, or NULL for none.
 * @return 1 when registration returned a handle, else 0. */
static int taken(const char *path, const char *sidecar)
{
    if (sidecar) put(path, ".spv.ihash", sidecar, strlen(sidecar));
    const int handle = openpete_mods_shader_register(NULL, path);
    drop(path, ".spv.ihash");
    openpete_mods_shader_remove_owner(k_mod_id);
    return handle >= 0;
}

/** @brief Check one module under every sidecar.
 * @param m Row of k_mod. */
static void check_module(int m)
{
    const char *const path = k_mod[m].path;
    char side[80], hash[OPENPETE_MOD_IFACE_N][65];
    openpete_mod_glsl_input_t in;
    uint32_t *words = NULL;
    openpete_mod_glsl_input_init(&in, k_mod[m].text, OPENPETE_MOD_GLSL_STAGE_FRAG, s_mod_dir, path, s_sdk_dir);
    const size_t n = openpete_mod_glsl_compile(&in, NULL, NULL, &words);
    check(n > 0, path, "compiles");
    if (!n) return;
    put(path, ".spv", words, n * sizeof *words);
    free(words);
    for (int i = 0; i < OPENPETE_MOD_IFACE_N; i++)
        if (openpete_mod_shader_interface_hash(s_sdk_dir, i, hash[i]) != 0) exit(1);
    check(!taken(path, NULL), path, "refused without a sidecar");
    check(!taken(path, ""), path, "refused with an empty sidecar");
    for (int i = 0; i < OPENPETE_MOD_IFACE_N; i++)
        check(taken(path, hash[i]) == (i == k_mod[m].iface), path,
              i == k_mod[m].iface ? "taken with its interface's hash" : "refused with another interface's hash");
    snprintf(side, sizeof side, "%s", hash[k_mod[m].iface]);
    side[63] = side[63] == '0' ? '1' : '0';
    check(!taken(path, side), path, "refused with a hash wrong in its last digit");
    snprintf(side, sizeof side, "%s\n", hash[k_mod[m].iface]);
    check(taken(path, side), path, "taken with a line ending behind the hash");
    snprintf(side, sizeof side, "%s\r\n", hash[k_mod[m].iface]);
    check(taken(path, side), path, "taken with a Windows line ending behind it");
    drop(path, ".spv");
    check(!taken(path, hash[k_mod[m].iface]), path, "refused without the module");
}

/** @brief Check that a module in the mod's folder is taken before a source that its prepare step made, one that does not compile. */
static void check_made(void)
{
    const char *const path = k_mod[1].path;
    char made[600], hash[65], full[700];
    openpete_mod_glsl_input_t in;
    uint32_t *words = NULL;
    snprintf(made, sizeof made, "%s/made", s_mod_dir);
    snprintf(full, sizeof full, "made/%s", path);
    if (mkdir(made, 0755) != 0) { perror(made); exit(1); }
    put(full, "", "broken", 6);
    openpete_mod_glsl_input_init(&in, k_mod[1].text, OPENPETE_MOD_GLSL_STAGE_FRAG, s_mod_dir, path, s_sdk_dir);
    const size_t n = openpete_mod_glsl_compile(&in, NULL, NULL, &words);
    if (openpete_mod_shader_interface_hash(s_sdk_dir, k_mod[1].iface, hash) != 0) exit(1);
    put(path, ".spv", words, n * sizeof *words);
    free(words);
    s_made_dir = made;
    check(taken(path, hash), path, "the folder's module is taken before a made source");
    drop(path, ".spv");
    check(!taken(path, hash), path, "without it the made source is, and does not compile");
    s_made_dir = NULL;
}

/* The reads of the material include under a breadcrumb, and those whose
 * breadcrumb names the mod and the shader. The build key reads the include
 * too, outside glslang and with no breadcrumb. */
static int s_includes, s_named;

/** @brief Read hook: judge the breadcrumb at an include's read and leave the read to the file.
 * @param path The file asked for.
 * @param len_out Unused.
 * @return NULL. */
static char *look_at_crumb(const char *path, size_t *len_out)
{
    (void)len_out;
    if (!strstr(path, "openpete_psx_material.glsl") || !t_crumb_text[0]) return NULL;
    s_includes++;
    s_named += strstr(t_crumb_text, "mod shader stress: source.frag") != NULL;
    return NULL;
}

/** @brief Check that a compile from source runs under a breadcrumb with the mod's id and the shader's path, and leaves none. */
static void check_crumb(void)
{
    const char *const path = "source.frag";
    put(path, "", k_mod[1].text, strlen(k_mod[1].text));
    openpete_mod_glsl_read_hook_set(look_at_crumb);
    const int handle = openpete_mods_shader_register(NULL, path);
    openpete_mod_glsl_read_hook_set(NULL);
    check(handle >= 0, path, "registers from its source");
    check(s_includes > 0 && s_named == s_includes, path, "glslang's include reads run under a breadcrumb naming mod and file");
    check(!t_crumb_text[0], path, "no breadcrumb is left after the compile");
    openpete_mods_shader_remove_owner(k_mod_id);
    drop(path, "");
}

/** @brief nftw callback: remove one entry of the scratch mod directory.
 * @param path The entry.
 * @param st Unused.
 * @param type Unused.
 * @param at Unused.
 * @return 0. */
static int drop_entry(const char *path, const struct stat *st, int type, struct FTW *at)
{
    (void)st; (void)type; (void)at;
    remove(path);
    return 0;
}

/** @brief Run every module in a scratch mod directory.
 * @param argc The argument count.
 * @param argv The SDK directory.
 * @return 0 when every check passes. */
int main(int argc, char **argv)
{
    if (argc != 2) { fprintf(stderr, "usage: %s <sdk-dir>\n", argv[0]); return 2; }
    s_sdk_dir = argv[1];
    snprintf(s_mod_dir, sizeof s_mod_dir, "/tmp/mod_shader_prebuilt.XXXXXX");
    if (!mkdtemp(s_mod_dir)) { perror("mkdtemp"); return 1; }
    for (int m = 0; m < (int)(sizeof k_mod / sizeof *k_mod); m++) check_module(m);
    check_made();
    check_crumb();
    nftw(s_mod_dir, drop_entry, 8, FTW_DEPTH | FTW_PHYS);
    printf("mod_shader_prebuilt_test: %s\n", s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
