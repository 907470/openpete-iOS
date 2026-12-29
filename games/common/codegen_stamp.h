// games/common/codegen_stamp.h - the key a first-boot module is stored under.
//
// A module directory is named by a hash of everything that decides the
// module's code, so an update reuses the module of every game whose inputs it
// left alone and compiles the others under a fresh directory. The inputs that
// belong to one game lie in its manifest directory; the source kit, the
// recompiler and the compiler are common to all games.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// The FNV-1a 64 offset basis, the hash of no bytes.
constexpr uint64_t kFnv1aBasis = 0xcbf29ce484222325ull;

/** @brief Fold a file's bytes into an FNV-1a 64 hash.
 *
 * The hash keys the codegen and ROM stamps; the stamp strings name it
 * (`fnv1a-`, `fnv1a:`), so a change of hash changes every stamp.
 * @param p The file; an unreadable file folds no bytes.
 * @param h The running hash.
 * @return The hash after the file's bytes. */
uint64_t fnv1a_file(const std::filesystem::path& p, uint64_t h = kFnv1aBasis);

/** @brief Format a 64-bit value as 16 lowercase hex digits.
 *
 * @param v The value.
 * @return The zero-padded digits. */
std::string hex64(uint64_t v);

/** @brief Return the codegen stamp of one game's module.
 *
 * Folds, in this order, the recompiler, the game's manifest tree, the source
 * kit's tree and the compiler's identity, and names the fixed compile flags.
 * @param recompiler_h fnv1a_file of the recompiler.
 * @param manifest The game's manifest directory.
 * @param kit The source kit's directory.
 * @param compiler The compiler's version line, then its target macros when a target is chosen.
 * @return The stamp. */
std::string codegen_stamp_of(uint64_t recompiler_h, const std::filesystem::path& manifest,
                             const std::filesystem::path& kit, const std::string& compiler);
