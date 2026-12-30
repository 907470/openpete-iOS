/* mod_glsl.h - the mod GLSL front end: the stage a source file names,
 * include resolution against the staged SDK, and one glslang compile of
 * one profile to SPIR-V (vulkan1.0).
 *
 * One struct, openpete_mod_glsl_input_t, holds all that a compile is given.
 * The compile and the build key a compile cache files its result under both
 * take that struct, so nothing reaches glslang that the key leaves out; the
 * files glslang opens itself are recorded as it reads them.
 *
 * mod_shader.c registers and caches mod shaders through it at boot; the
 * mod_shader_compile test compiles every shipped mod shader through it,
 * so the test and compile-on-boot share the compiler settings, the
 * include path and the profile rule. Depends on glslang, SHA-256 and the
 * logger only. */
#ifndef OPENPETE_MOD_GLSL_H
#define OPENPETE_MOD_GLSL_H

#include "openpete_paths.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stage values mirror glslang_stage_t so handles stay meaningful when
 * the engine is built without glslang (OPENPETE_NO_GLSLANG: prebuilt
 * .spv still loads; source compiles refuse). */
#define OPENPETE_MOD_GLSL_STAGE_VERT 0   /* == GLSLANG_STAGE_VERTEX   */
#define OPENPETE_MOD_GLSL_STAGE_FRAG 4   /* == GLSLANG_STAGE_FRAGMENT */

#define OPENPETE_MOD_GLSL_SRC_MAX  (1u << 20)   /* 1 MiB file cap */
#define OPENPETE_MOD_GLSL_SPV_MAX  (1u << 24)   /* and of a module, which passes 1 MiB for a heavy material */
#define OPENPETE_MOD_GLSL_PATH_MAX 512

/* The define that selects the retained-terrain engine half of
 * openpete_psx_material.glsl; injected after #version. */
#define OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE "#define OP_PROFILE_TERRAIN 1\n"
/* The define that selects the portal profile of the walked scene half of
 * openpete_psx_material.glsl (terrain that yields to a portal preview). */
#define OPENPETE_MOD_GLSL_PORTAL_PREAMBLE "#define OP_PROFILE_PORTAL 1\n"
/* The define that selects the actor profile of the walked scene half of
 * openpete_psx_material.glsl (the opaque moby group's tie-pull depth
 * export). */
#define OPENPETE_MOD_GLSL_ACTOR_PREAMBLE "#define OP_PROFILE_ACTOR 1\n"

/* The files one compile's include resolution probed: each path it read,
 * and each SDK path it found absent before falling back to the shader's
 * own directory (a file appearing there would change what the include
 * resolves to). A compile cache keys on these files (mod_shader_stamp.h).
 * Paths are listed once, in first-probe order, each file read with the
 * SHA-256 of the bytes glslang was given. A compile that probes more than
 * OPENPETE_MOD_GLSL_DEPS_MAX distinct paths sets overflow; one that finds a
 * path changed between two probes sets changed, since no one content of
 * that file then stands for the result. */
#define OPENPETE_MOD_GLSL_DEPS_MAX 128
typedef struct {
    char          path[OPENPETE_MOD_GLSL_DEPS_MAX][OPENPETE_MOD_GLSL_PATH_MAX * 2];
    unsigned char present[OPENPETE_MOD_GLSL_DEPS_MAX];     /* 1 read, 0 probed absent */
    uint8_t       digest[OPENPETE_MOD_GLSL_DEPS_MAX][32];  /* of the bytes read       */
    int           n;
    int           overflow;
    int           changed;
    int           no_memory;   /* an allocation failed: a failed compile says nothing about its source */
} openpete_mod_glsl_deps_t;

/* A text an include finds under its name before any directory is looked in. */
typedef struct {
    const char* name;
    const char* text;
} openpete_mod_glsl_text_t;

/* All that one compile or preprocess is given (openpete_mod_glsl_input_init).
 * An include resolves in the named texts first, then in the staged SDK
 * shader dir (<sdk>/shaders), then in the shader's own dir, then in the same
 * dir among the files the mod's prepare step made. The strings and
 * the texts are the caller's and outlive the calls that take the struct.
 *
 * openpete_mod_glsl_key covers the made files' dir, since a replaced set of
 * them stays on disk and would keep a module built from it current, and every
 * other member but the two directories, whose
 * place in the file system decides nothing: which files the includes found
 * there, and with what content, is in the dependency list. A member added
 * here is added there. */
typedef struct {
    const char* src;        /* the NUL-terminated source */
    int         stage;      /* OPENPETE_MOD_GLSL_STAGE_VERT or _FRAG */
    const char* preamble;   /* injected after #version, or NULL */
    const openpete_mod_glsl_text_t* texts;
    int         n_texts;
    char        folder[OPENPETE_MOD_GLSL_PATH_MAX];          /* the shader's dir below its root */
    char        shader_dir[OPENPETE_MOD_GLSL_PATH_MAX];      /* the same dir as a path */
    char        sdk_shader_dir[OPENPETE_MOD_GLSL_PATH_MAX];  /* <sdk>/shaders */
    char        made_shader_dir[OPENPETE_PATH_MAX];          /* the shader's dir among the made files, "" for none */
} openpete_mod_glsl_input_t;

/** @brief Map a shader path's extension to its stage.
 *
 * @param path the shader file path.
 * @return OPENPETE_MOD_GLSL_STAGE_VERT for a `.vert` suffix,
 *         OPENPETE_MOD_GLSL_STAGE_FRAG for `.frag`, -1 otherwise. */
int openpete_mod_glsl_stage_from_path(const char* path);

/** @brief Read a whole file into a NUL-terminated malloc'd buffer.
 *
 * The caller frees the buffer. The hook set by
 * openpete_mod_glsl_read_hook_set answers first; the file is opened only
 * when it returns NULL.
 * @param path the file path.
 * @param len_out receives the byte count read, excluding the NUL; may be
 *        NULL.
 * @return the buffer, or NULL when the file does not open, is larger than
 *         OPENPETE_MOD_GLSL_SRC_MAX (OPENPETE_MOD_GLSL_SPV_MAX for a name
 *         that ends in `.spv`), or the allocation fails. */
char* openpete_mod_glsl_read_file(const char* path, size_t* len_out);

/** @brief Return how many reads of the calling thread found no memory, so that a caller can tell such a one from a file that is not there.
 *
 * @return The count since the thread began. */
unsigned openpete_mod_glsl_reads_starved(void);

/** @brief A source of file contents openpete_mod_glsl_read_file asks before opening the file (openpete_mod_glsl_read_hook_set).
 *
 * @param path The path as the caller passed it.
 * @param len_out Receives the byte count, excluding the NUL; may be NULL.
 * @return A NUL-terminated malloc'd buffer holding the file's bytes, owned
 *         by the caller from here, or NULL to read the file. */
typedef char* (*openpete_mod_glsl_read_hook_fn)(const char* path, size_t* len_out);

/** @brief Set the process-wide source openpete_mod_glsl_read_file asks first, or NULL to read every file.
 *
 * A buffer the hook returns is the read's result; NULL reads the file as
 * without a hook. Any thread.
 * @param fn The hook, or NULL. */
void openpete_mod_glsl_read_hook_set(openpete_mod_glsl_read_hook_fn fn);

/** @brief Give an input the made files of the shader's mod, the last place its includes resolve in.
 *
 * @param in The input, filled.
 * @param made The directory of the made files, or NULL or "" for none.
 * @param path The shader's mod-relative path. */
void openpete_mod_glsl_input_made(openpete_mod_glsl_input_t* in, const char* made, const char* path);

/** @brief Fill the input of one shader's compile, with no preamble, no named texts and no made files.
 *
 * The shader's dir is the path cut at its last '/' (the whole path when it
 * holds none), below the root when there is one; the SDK's is
 * `<sdk_dir>/shaders`. Each truncates at OPENPETE_MOD_GLSL_PATH_MAX.
 * @param in The input to fill.
 * @param src The NUL-terminated source; must outlive the input.
 * @param stage OPENPETE_MOD_GLSL_STAGE_VERT or OPENPETE_MOD_GLSL_STAGE_FRAG.
 * @param root The directory the shader's path is relative to, its mod's, or NULL when the path is whole.
 * @param path The shader's path; the key covers its folder, so that two shaders whose names a cache flattens to one keep apart.
 * @param sdk_dir The staged SDK root. */
void openpete_mod_glsl_input_init(openpete_mod_glsl_input_t* in, const char* src, int stage,
                                  const char* root, const char* path, const char* sdk_dir);

/** @brief Compute the build key of an input: a SHA-256 over all that decides its SPIR-V but the files it includes.
 *
 * Covers glslang by the content of its sources, the options every compile
 * is given, and the input's source, stage,
 * preamble, named texts and folder. Each part is delimited, so that no text
 * moved from one to the next gives the same key.
 * @param in The input.
 * @param hex Receives the 64-character hex digest and a NUL. */
void openpete_mod_glsl_key(const openpete_mod_glsl_input_t* in, char hex[65]);

/** @brief Test whether a shader is a material fragment that also needs the terrain profile.
 *
 * True for a fragment stage whose source contains the text
 * `openpete_psx_material.glsl` anywhere. The engine compiles such a shader
 * a second time under OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE for the retained
 * terrain pipelines.
 * @param src the NUL-terminated shader source.
 * @param stage the shader's stage.
 * @return 1 when the terrain profile applies, 0 otherwise. */
int openpete_mod_glsl_has_terrain_profile(const char* src, int stage);

/** @brief Compile one input to SPIR-V (vulkan1.0, SPIR-V 1.0).
 *
 * Initializes the glslang process on the first call and never finalizes
 * it. Includes resolve as openpete_mod_glsl_input_t states, to a depth of
 * 8. A preprocess, parse or link failure writes the phase and the glslang
 * info logs to log_path; a failure to create the shader or an empty SPIR-V
 * result writes no log. SPIR-V generator messages go to the engine log at
 * info level. Built with OPENPETE_NO_GLSLANG, every call fails and writes a
 * log naming the prebuilt .spv route.
 * @param in The input.
 * @param deps Receives the files the includes probed, or NULL; cleared first.
 * @param log_path The file a failure log is written to, or NULL.
 * @param out_words Receives the malloc'd SPIR-V words on success; untouched
 *        on failure.
 * @return The word count, or 0 on failure. */
size_t openpete_mod_glsl_compile(const openpete_mod_glsl_input_t* in, openpete_mod_glsl_deps_t* deps,
                                 const char* log_path, uint32_t** out_words);

/** @brief Return how many texts glslang was given since the start, to preprocess or to compile; any thread.
 *
 * @return The count; 0 also means that glslang has not built its tables. */
unsigned openpete_mod_glsl_texts(void);

/** @brief Compile a fragment source that includes nothing to SPIR-V with an OpLine per source line, its messages in memory.
 *
 * The compiler settings are those of openpete_mod_glsl_compile.
 * @param src The NUL-terminated source, without `#include`.
 * @param log Receives glslang's messages on failure, cut to @p cap.
 * @param cap The buffer's size.
 * @param out_words Receives the malloc'd SPIR-V words on success; untouched
 *        on failure.
 * @return The word count, or 0 on failure. */
size_t openpete_mod_glsl_compile_text(const char* src, char* log, size_t cap, uint32_t** out_words);

/** @brief Run only the glslang preprocessor over an input, under the same settings and include resolution as openpete_mod_glsl_compile.
 *
 * The result is glslang's preprocessed text: comments removed, macros
 * expanded, includes inlined, `#version`, `#extension`, `#pragma` and
 * `#line` directives kept. A failure writes the phase and the glslang info
 * logs to log_path.
 * @param in The input.
 * @param log_path The file a failure log is written to, or NULL.
 * @param len_out Receives the text length on success; may be NULL.
 * @return The malloc'd NUL-terminated text, or NULL on failure. */
char* openpete_mod_glsl_preprocess(const openpete_mod_glsl_input_t* in, const char* log_path, size_t* len_out);

/** @brief Run glslang's preprocessor over a fragment source that includes nothing, its messages in memory.
 *
 * What stands in the result stands in its line of the source.
 * @param src The NUL-terminated source, without `#include` and `#line`.
 * @param preamble Text ahead of the source that makes no line, such as `#define` lines; or NULL.
 * @param log Receives glslang's messages on failure, cut to @p cap.
 * @param cap The buffer's size.
 * @return The malloc'd NUL-terminated text, or NULL on failure. */
char* openpete_mod_glsl_preprocess_text(const char* src, const char* preamble, char* log, size_t cap);

/** @brief Build glslang's built-in symbol table for the engine's settings by preprocessing an empty `#version 450` fragment shader.
 *
 * glslang builds the table once per process, on the first preprocess or
 * compile under its version, profile and target, holding a process-wide
 * lock that every other thread's first use waits on. Running this on a
 * worker early lets that build overlap other work. Any thread.
 * @return 0, or -1 when the preprocess failed or glslang is not built in. */
int openpete_mod_glsl_prewarm(void);

/* Link trace (OPENPETE_MATERIAL_LINK_TRACE): phases a composition member's
 * decision spends time in, accumulated in ns into the calling thread's
 * record while one is set. Nesting: PRE_INC inside PRE_RUN; PRE_* inside
 * HEADER on a context's first use of a header; HEADER inside TEXT; CACHE
 * holds C_SHA (the module text's cache key), STAMP, C_SPV (the .spv read)
 * and C_TAIL (the Float64 scan of a hit); STAMP holds S_READ (the .hash
 * read), S_DEP (dependency file reads), S_SHA (their hashes) and S_WAIT
 * (waits on another thread's hash of the same dependency). IO_* split
 * every openpete_mod_glsl_read_file call inside CACHE into fopen, the
 * size probe, the buffer malloc, fread and fclose; N_FILES and N_KB count
 * those calls and their bytes (KiB) and are counts, not ns. */
enum {
    MOD_LT_SRC, MOD_LT_PRE_SETUP, MOD_LT_PRE_RUN, MOD_LT_PRE_INC, MOD_LT_PRE_DEL,
    MOD_LT_HEADER, MOD_LT_CHECKS, MOD_LT_TEXT, MOD_LT_CACHE, MOD_LT_STAMP, MOD_LT_POST,
    MOD_LT_LAYOUT, MOD_LT_LOG,
    MOD_LT_C_SHA, MOD_LT_C_SPV, MOD_LT_C_TAIL, MOD_LT_S_READ, MOD_LT_S_DEP, MOD_LT_S_SHA, MOD_LT_S_WAIT,
    MOD_LT_IO_OPEN, MOD_LT_IO_SIZE, MOD_LT_IO_ALLOC, MOD_LT_IO_READ, MOD_LT_IO_CLOSE,
    MOD_LT_N_FILES, MOD_LT_N_KB,  /* counts from here on */
    MOD_LT_N
};
/** @brief Set the calling thread's link-trace record (MOD_LT_N counters) and its ns clock, or NULL to stop tracing.
 *
 * @param rec The record, or NULL.
 * @param clock The ns clock, or NULL. */
void openpete_mod_link_trace_set(unsigned long long* rec, unsigned long long (*clock)(void));
/** @brief Return the calling thread's link-trace record, or NULL.
 *
 * @return The record set by openpete_mod_link_trace_set, NULL when none or no clock. */
unsigned long long* openpete_mod_link_trace_rec(void);
/** @brief Return the link trace's clock in ns.
 *
 * @return The clock's reading, 0 when no clock is set. */
unsigned long long openpete_mod_link_trace_now(void);
/** @brief Set whether the calling thread's file reads feed the IO_* phases (inside CACHE only).
 *
 * @param on Nonzero to record.
 * @return The previous setting. */
int openpete_mod_link_trace_io(int on);
#define MOD_LT_BEGIN(v) const unsigned long long v = openpete_mod_link_trace_rec() ? openpete_mod_link_trace_now() : 0
#define MOD_LT_END(ph, v) do { unsigned long long* r_ = openpete_mod_link_trace_rec(); \
        if (r_) r_[ph] += openpete_mod_link_trace_now() - (v); } while (0)

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_GLSL_H */
