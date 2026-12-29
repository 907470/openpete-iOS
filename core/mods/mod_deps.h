/* core/mods/mod_deps.h - the files a mod's compile reads.
 *
 * The build key of a mod's object covers the SDK, the compile line and every
 * file under src/ by content (openpete_mod_src_hash), whether or not a source
 * is seen to use it. What the sources include from elsewhere (a header beside
 * src/, or one of another mod) is
 * known to the compiler alone, so the loader asks it: before a compile it
 * runs the compile line with OPENPETE_MOD_DEPS_ARGS, which preprocesses
 * every source and prints one make rule for each on stdout. GCC and clang both do;
 * neither can give the list as a by-product of a compile that takes many
 * sources, since each source overwrites the dependency file of the one before.
 *
 * openpete_mod_deps_parse turns the rules into a list, one name per line,
 * which the loader keeps beside the object as `<id>.deps`:
 *
 *   files <n>
 *   <mod>/src/ladder.h
 *
 * `<mod>` stands for the mod's directory, so the list holds after a move; a
 * file outside it keeps the compiler's spelling. The files of the SDK are
 * left out, since the build key hashes the SDK, and so are the sources.
 * A name need not exist: for each SDK header, and for each header the scan did
 * not find, the list names that file in src/ and in the directory of every
 * listed file, where a quoted include would find it first. The build key
 * records whether each name opens.
 *
 * openpete_mod_deps_hash folds the list and the content behind it into a build
 * key. The list is a function of the content it names and of the sources:
 * while no byte of either changes, a new scan would give the same list.
 * Not seen, when it lies outside src/: a header asked for by __has_include
 * alone, one below a header that marks itself `#pragma GCC system_header`, and
 * a file read by `.incbin`.
 * Engine-internal (mod_loader.c). */
#ifndef OPENPETE_MOD_DEPS_H
#define OPENPETE_MOD_DEPS_H

#include "../host/sha256.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The target name the scan's rules carry; tells them from diagnostics in the same output. */
#define OPENPETE_MOD_DEPS_TARGET "op_dep"

/** The arguments of a scan: rules for every file outside the system directories, missing ones included. */
#define OPENPETE_MOD_DEPS_ARGS "-MM", "-MG", "-MT", OPENPETE_MOD_DEPS_TARGET

/** @brief Turn a scan's output into the text of a dependency list.
 *
 * Lines that belong to no rule (the compiler's warnings and errors) are
 * skipped. A name is listed once, with forward slashes.
 * @param text The scan's output, NUL-terminated.
 * @param mod_dir The mod's directory, as the compile line spells it.
 * @param sdk_dir The SDK directory, as the compile line spells it.
 * @param rules Receives the number of rules, one for every source that was scanned.
 * @return The list's text, for the caller to free, or NULL when out of memory. */
char* openpete_mod_deps_parse(const char* text, const char* mod_dir, const char* sdk_dir, int* rules);

/** @brief Fold a dependency list and the files it names into a build key.
 *
 * Each name goes in with whether it opens and, when it does, the digest of
 * its content.
 * @param deps_path The list's file.
 * @param mod_dir The mod's directory, put for `<mod>`.
 * @param hc The key's state; untouched when the return value is negative.
 * @return The number of names, or -1 when the file is missing or is no whole list. */
int openpete_mod_deps_hash(const char* deps_path, const char* mod_dir, openpete_sha256_ctx* hc);

/** @brief Compute the SHA-256 of a file's content.
 * @param path The file.
 * @param digest Receives the digest.
 * @return 1, or 0 when the file does not open or a read fails. */
int openpete_mod_file_digest(const char* path, uint8_t digest[32]);

/** How many directories deep openpete_mod_walk goes below its first, which also ends a link that leads back up. */
#define OPENPETE_MOD_WALK_DEPTH 16

/** @brief Report whether a file's or a directory's name counts as a mod's content.
 *
 * Editors keep swap, lock and backup files beside a file (`.a.c.swp`, `.#a.h`,
 * `a.h~`), which come and go without an edit. A `.c` name always counts, since
 * the loader compiles each one it finds.
 * @param name The name, not empty.
 * @return 1, or 0 for one that starts with a dot or ends in `~`. */
int openpete_mod_name_counts(const char* name);

/** Called by openpete_mod_walk with a file's path relative to the mod's directory. */
typedef void (*openpete_mod_walk_fn)(const char* rel, void* user);

/** @brief Visit every file that counts as a mod's content in a directory and below it, by name order.
 *
 * A name that does not count (openpete_mod_name_counts) is passed over. Links
 * are followed, OPENPETE_MOD_WALK_DEPTH directories deep.
 * @param mod_dir The mod's directory.
 * @param rel The directory, relative to it; "" for the mod's directory.
 * @param visit Called for each file.
 * @param user Passed to @p visit. */
void openpete_mod_walk(const char* mod_dir, const char* rel, openpete_mod_walk_fn visit, void* user);

/** @brief Fold every file under a mod's src/, its path and its content, into a build key.
 *
 * The files are those openpete_mod_walk visits, by name order, so the key
 * does not depend on the directory's.
 * @param mod_dir The mod's directory.
 * @param hc The key's state; unchanged when src/ is absent or empty. */
void openpete_mod_src_hash(const char* mod_dir, openpete_sha256_ctx* hc);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_DEPS_H */
