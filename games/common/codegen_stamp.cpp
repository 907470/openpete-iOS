// games/common/codegen_stamp.cpp - the key a first-boot module is stored under
// (codegen_stamp.h).
#include "codegen_stamp.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

/** @brief Fold a string's bytes into an FNV-1a 64 hash.
 *
 * @param s The string.
 * @param h The running hash.
 * @return The hash after the string. */
static uint64_t fnv1a_text(const std::string& s, uint64_t h) {
    for (char c : s) { h ^= (uint8_t)c; h *= 0x100000001b3ull; }
    return h;
}

uint64_t fnv1a_file(const fs::path& p, uint64_t h) {
    std::ifstream f(p, std::ios::binary);
    char buf[65536];
    while (f.read(buf, sizeof buf) || f.gcount() > 0) {
        for (std::streamsize i = 0; i < f.gcount(); i++) {
            h ^= (uint8_t)buf[i];
            h *= 0x100000001b3ull;
        }
        if (!f) break;
    }
    return h;
}

/** @brief Fold every regular file under a directory tree into an FNV-1a 64 hash.
 *
 * Files are visited in sorted relative-path order, never the filesystem's,
 * so the hash depends on the content and not on the directory order; each
 * file's relative path is folded before its bytes, so a rename changes the
 * hash.
 * @param root The tree; iteration stops at the first error.
 * @param h The running hash.
 * @return The hash after the tree. */
static uint64_t fnv1a_tree(const fs::path& root, uint64_t h) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(root, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec)) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const fs::path& f : files) {
        h = fnv1a_file(f, fnv1a_text(f.lexically_relative(root).generic_string(), h));
    }
    return h;
}

std::string hex64(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

std::string codegen_stamp_of(uint64_t recompiler_h, const fs::path& manifest, const fs::path& kit,
                             const std::string& compiler) {
    uint64_t h = fnv1a_tree(manifest, recompiler_h);
    h = fnv1a_tree(kit, h);
    h = fnv1a_text(compiler, h);
    return "fnv1a-" + hex64(h) + "-O2-fno-strict-aliasing";
}
