// tests/unit/codegen_stamp_test.cpp - which inputs turn a game's codegen
// stamp (games/common/codegen_stamp.cpp), the key its compiled module is
// stored under.
//
// Two games' manifest trees, a shared source kit and a recompiler stand in a
// scratch directory. An input of one game turns that game's stamp alone; the
// kit, the recompiler and the compiler turn both; nothing else turns either.
// One stamp is pinned to a value computed outside the program, since the
// identity of states already written holds stamps of this form.
#include "codegen_stamp.h"

#include <cstdio>
#include <fstream>
#include <random>
#include <string>

namespace fs = std::filesystem;

static int s_fail;
static fs::path s_root;

/// @brief Print a failed check and mark the test failed.
static void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAIL: %s\n", what);
    s_fail = 1;
}

/// @brief Write a file of the scratch install, creating its directory.
static void put(const char* rel, const char* text) {
    fs::create_directories((s_root / rel).parent_path());
    std::ofstream(s_root / rel, std::ios::binary) << text;
}

/// @brief Return a game's stamp in the scratch install under a compiler line.
static std::string stamp(const char* game, const char* cc = "clang version 1.2.3") {
    return codegen_stamp_of(fnv1a_file(s_root / "tools/PSXRecomp"), s_root / "manifest" / game, s_root / "src", cc);
}

/// @brief Run every case; returns 0 when all hold.
int main() {
    s_root = fs::temp_directory_path() / ("codegen-stamp-" + std::to_string((unsigned long long)std::random_device{}()));
    put("tools/PSXRecomp", "translator");
    put("src/overlay_dispatch.c", "int dispatch;\n");
    put("src/psx_runtime_internal.h", "void shared(void);\n");
    put("manifest/one/manifest.toml", "schema = 1\n");
    put("manifest/one/psx_runtime_sites.h", "int site(void);\n");
    put("manifest/one/z/deep.txt", "80010000\n");
    put("manifest/two/manifest.toml", "schema = 1\n");
    const std::string one = stamp("one"), two = stamp("two");
    check(one == "fnv1a-276315d29d8a94cc-O2-fno-strict-aliasing", "the stamp of a known tree");
    check(one != two, "two games have two stamps");

    put("notes.txt", "beside the inputs");
    put("costs/one.tsv", "0.5\n");
    check(stamp("one") == one && stamp("two") == two, "a file outside the inputs turns neither stamp");

    put("manifest/one/psx_runtime_sites.h", "int site(int);\n");
    check(stamp("one") != one, "a declaration only the first game's sites use turns the first game's stamp");
    check(stamp("two") == two, "and not the second's");
    put("manifest/one/psx_runtime_sites.h", "int site(void);\n");
    check(stamp("one") == one, "the same bytes give the same stamp again");

    fs::rename(s_root / "manifest/one/z/deep.txt", s_root / "manifest/one/z/deeper.txt");
    check(stamp("one") != one && stamp("two") == two, "a renamed input turns its game's stamp");
    fs::rename(s_root / "manifest/one/z/deeper.txt", s_root / "manifest/one/z/deep.txt");

    put("src/psx_runtime_internal.h", "void shared(int);\n");
    check(stamp("one") != one && stamp("two") != two, "the shared kit turns both");
    put("src/psx_runtime_internal.h", "void shared(void);\n");
    put("tools/PSXRecomp", "translatos");
    check(stamp("one") != one && stamp("two") != two, "one byte of the recompiler turns both");
    put("tools/PSXRecomp", "translator");
    check(stamp("one", "clang version 1.2.4") != one, "another compiler turns the stamp");
    check(stamp("one") == one && stamp("two") == two, "the restored install has its stamps");

    std::error_code ec;
    fs::remove_all(s_root, ec);
    if (!s_fail) std::printf("codegen_stamp_test: PASS\n");
    return s_fail;
}
