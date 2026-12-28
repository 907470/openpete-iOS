/* tests/unit/mod_shader_prebuilt_test.c - which prebuilt modules the shader
 * registration takes (core/mods/mod_shader.c).
 *
 * A mod in a scratch directory ships `<path>.spv` without its source, one
 * module of each contract, compiled here against the staged SDK. Each is
 * registered with no sidecar, with one whose last digit is wrong, with the
 * hash of each interface, and with its own hash under each line ending: only
 * its own is taken.
 *
 * Usage: mod_shader_prebuilt_test <sdk-dir>
 * Exit 0 when every check passes. */

#include "mod_glsl.h"
#include "mod_shader_ihash.h"
#include "openpete_mods.h"
#include "openpete_native_render.h"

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
    char src[700], side[80], hash[OPENPETE_MOD_IFACE_N][65];
    openpete_mod_glsl_include_t inc;
    uint32_t *words = NULL;
    snprintf(src, sizeof src, "%s/%s", s_mod_dir, path);
    openpete_mod_glsl_include_init(&inc, src, s_sdk_dir);
    const size_t n = openpete_mod_glsl_compile(k_mod[m].text, OPENPETE_MOD_GLSL_STAGE_FRAG, &inc, NULL, NULL, &words);
    check(n > 0, path, "compiles");
    if (!n) return;
    put(path, ".spv", words, n * sizeof *words);
    free(words);
    for (int i = 0; i < OPENPETE_MOD_IFACE_N; i++)
        if (openpete_mod_shader_interface_hash(s_sdk_dir, i, OPENPETE_MOD_API_VERSION, hash[i]) != 0) exit(1);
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
    char dir[700];
    snprintf(dir, sizeof dir, "%s/.build/shaders", s_mod_dir);
    rmdir(dir);
    snprintf(dir, sizeof dir, "%s/.build", s_mod_dir);
    rmdir(dir);
    rmdir(s_mod_dir);
    printf("mod_shader_prebuilt_test: %s\n", s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
