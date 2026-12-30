/* mod_shader_stamp.h - the files of the mod shader compile cache.
 *
 * A module lies in two files of `<mod>/.build/shaders/`: its stamp,
 * `<name>.<16 digits of the build key>.hash`, and its words,
 * `<name>.<16 digits of the SHA-256 of the stamp's text>.spv`. The build key
 * covers what the compile was given and the stamp's text also what it
 * included, so a name never stands for two contents: a stamp names the words
 * of its own compile or none, whatever a killed process, an edit taken back
 * or another version of the game left beside them.
 *
 * A stamp is current when it names the build key and every file the compile
 * that wrote it probed is unchanged: each file it read still hashes to the
 * recorded SHA-256, and each SDK path it found absent is still absent. The
 * recorded hash is that of the bytes glslang was given. The stamp text is
 *
 *     <key>
 *     files <n>
 *     <sha256 hex> <name>      one per file read
 *     - <name>                 one per path probed absent
 *
 * so an edit to any include, in the SDK or beside the shader, in any
 * directory, invalidates exactly the modules that read it.
 *
 * A name is `<sdk>/...` for a path under the SDK root, `<mod>/...` for one
 * under the mod's directory (the tags are written literally), and the path
 * itself for one under neither. A check puts the current SDK root and the
 * directory the stamp lies in for the tags, so it probes the paths a
 * compile now would probe: a mod directory copied into another
 * installation, or read by two, is checked against the SDK of the one
 * that runs, and an SDK or a mod that moved with its content unchanged
 * keeps its cache. What follows the tag is kept as the compile spelled it,
 * `..` included, since the same text resolves the include after a move.
 *
 * A stamp whose second line is not `files <n>` is never current. The older
 * form, `deps <n>` over absolute paths, names the files of the installation
 * that wrote it; a reader of that form refuses this one the same way.
 *
 * Depends on SHA-256, the atomic writer and dirent only. */
#ifndef OPENPETE_MOD_SHADER_STAMP_H
#define OPENPETE_MOD_SHADER_STAMP_H

#include "mod_glsl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief List the files in a directory whose extension is in a `;`-separated list, sorted by strcmp.
 *
 * The extension is the name from its last `.`; a name with no `.` or of
 * 128 bytes or more is skipped, and the scan stops at `cap` entries. The
 * strcmp order makes a hash over the list independent of readdir order.
 * @param dir Directory to scan; a missing one lists nothing.
 * @param exts Extensions with their dots, such as `.vert;.frag`.
 * @param names Receives the names.
 * @param cap Capacity of @p names.
 * @return The number of names written. */
int openpete_mod_shader_list_dir_sorted(const char* dir, const char* exts, char names[][128], int cap);

/* Room for the path of a cache file. */
#define OPENPETE_MOD_SHADER_CACHE_PATH_MAX (OPENPETE_MOD_GLSL_PATH_MAX * 3)

/** @brief Write the path of the stamp of a build key: `<build_dir>/<name>.<first 16 digits of the key>.hash`.
 *
 * @param build_dir The cache directory, `<mod>/.build/shaders`.
 * @param name The module's name: the shader's flattened path and the profile's suffix.
 * @param key The build key, 64 hex characters.
 * @param out Receives the path.
 * @param cap Capacity of @p out. */
void openpete_mod_shader_stamp_path(const char* build_dir, const char* name, const char* key, char* out, size_t cap);

/** @brief Keep a compile's result: its words, then the stamp that names them.
 *
 * Each file is written atomically. A process that ends in between leaves
 * words no stamp names; an older stamp of the same key goes on naming its
 * own.
 * @param stamp_path The stamp (openpete_mod_shader_stamp_path); the directory above `.build/shaders` is the root of the `<mod>` names.
 * @param key The build key, 64 hex characters.
 * @param sdk_dir The SDK root the compile resolved includes in; empty names no file `<sdk>`.
 * @param deps The probed files (openpete_mod_glsl_compile); NULL for a compile that read none.
 * @param words The SPIR-V.
 * @param n Its word count.
 * @param alone Nonzero when one source at a time has this name: the other files under it are then deleted, those of earlier versions too.
 * @return 0, or -1 when the dependency list overflowed or changed under the compile, or a write failed; no stamp then names these words. */
int openpete_mod_shader_cache_store(const char* stamp_path, const char* key, const char* sdk_dir,
                                    const openpete_mod_glsl_deps_t* deps, const uint32_t* words, size_t n,
                                    int alone);

/** @brief Add a file to the list of those a compile read, by its content now, when the input was made from it and not by an include.
 *
 * A file that does not read adds nothing; a list without room is marked overflowed.
 * @param deps The list a compile filled.
 * @param path The file's path. */
void openpete_mod_shader_dep_add(openpete_mod_glsl_deps_t* deps, const char* path);

/** @brief Delete every cache file of one name, whatever source it is of.
 *
 * @param build_dir The cache directory.
 * @param name The module's name, as openpete_mod_shader_stamp_path takes it. */
void openpete_mod_shader_cache_forget(const char* build_dir, const char* name);

/** @brief Delete the cache files and logs of modules with a texture filter that is no longer there.
 *
 * Their names hold `flt-` and the first 16 digits of the filter's key, at
 * their beginning for a stage of the engine and behind a dot for a material.
 * @param build_dir A mod's cache directory.
 * @param key Returns the key of filter i, or NULL past the last.
 * @param ud Passed to @p key.
 * @param stages Nonzero for the stages of the engine alone.
 * @return The number of files deleted. */
int openpete_mod_shader_cache_sweep_filters(const char* build_dir, const char* (*key)(void* ud, int i), void* ud, int stages);

/** @brief Delete the cache files of a shared name that nothing can ask for any more: each stamp that no longer holds or records no module it was made from, and the words that no stamp left names.
 *
 * A module made from other modules (a combined one) records their stamps
 * (openpete_mod_shader_dep_add), files of a `.build/shaders`; so it goes with
 * a member that is gone or was compiled anew from another text, and stays
 * while the member's mod is only switched off. The files of an author's own
 * shader stay whatever its name begins with. A store that ran meanwhile on
 * another thread keeps every word file: one whose stamp came after the sweep
 * had listed the directory is not told from a leftover. A store of another
 * process is not seen; its words can go, and their next reader compiles again.
 * @param build_dir The cache directory.
 * @param prefix What the names begin with.
 * @param sdk_dir The current SDK root.
 * @return The number of files deleted. */
int openpete_mod_shader_cache_sweep(const char* build_dir, const char* prefix, const char* sdk_dir);

/** @brief Report whether a stamp names a build key and every file it records is unchanged, and where its words lie.
 *
 * @param stamp_path The stamp file.
 * @param key The build key.
 * @param sdk_dir The current SDK root, put for `<sdk>`.
 * @param words Receives the words' path when the stamp is current, or NULL.
 * @param cap Capacity of @p words.
 * @return 1 when current, 0 otherwise (missing, another key, another form, a file changed, went away or appeared). */
int openpete_mod_shader_stamp_current(const char* stamp_path, const char* key, const char* sdk_dir,
                                      char* words, size_t cap);

/** @brief A dependency lookup openpete_mod_shader_stamp_current uses in place of reading the file (openpete_mod_shader_stamp_dep_hook).
 *
 * @param ud The hook's user data.
 * @param path The dependency's path, its root put in.
 * @param hex Receives the content's SHA-256 hex digest when the file reads.
 * @return 1 when the file reads (hex filled), 0 when it does not. */
typedef int (*openpete_mod_shader_dep_fn)(void* ud, const char* path, char hex[65]);

/** @brief Set the calling thread's dependency lookup for stamp checks, or NULL to read each file.
 *
 * Only openpete_mod_shader_stamp_current consults it.
 * @param fn The lookup, or NULL.
 * @param ud Passed to @p fn. */
void openpete_mod_shader_stamp_dep_hook(openpete_mod_shader_dep_fn fn, void* ud);

/** @brief Compute a file's SHA-256 as hex, read through openpete_mod_glsl_read_file.
 *
 * @param path The file.
 * @param hex Receives the digest.
 * @return 0, or -1 when the file does not read. */
int openpete_mod_shader_file_hex(const char* path, char hex[65]);

/** @brief Call a function with the path of every dependency line of a stamp, in file order, without checking any file.
 *
 * @param stamp_path The stamp file.
 * @param sdk_dir The current SDK root, put for `<sdk>`.
 * @param fn Called once per dependency path, its root put in.
 * @param ud Passed to @p fn.
 * @return The number of dependency lines, or -1 when the stamp does not read or has another form. */
int openpete_mod_shader_stamp_each_dep(const char* stamp_path, const char* sdk_dir,
                                       void (*fn)(void* ud, const char* path), void* ud);

/** @brief Call a function with the path of every file a stamp's text says the compile read; paths probed absent are skipped.
 *
 * @param text The stamp's text, NUL-terminated.
 * @param stamp_path The path the text was read from.
 * @param sdk_dir The current SDK root, put for `<sdk>`.
 * @param fn Called once per file read, its root put in.
 * @param ud Passed to @p fn.
 * @return The number of calls, or -1 when the text has another form. */
int openpete_mod_shader_stamp_text_each_read(const char* text, const char* stamp_path, const char* sdk_dir,
                                             void (*fn)(void* ud, const char* path), void* ud);

#ifdef __cplusplus
}
#endif

#endif
