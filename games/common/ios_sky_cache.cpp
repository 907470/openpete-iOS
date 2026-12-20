// games/common/ios_sky_cache.cpp - see ios_sky_cache.h.
#include "ios_sky_cache.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <sys/stat.h>

#include "game_build.h"
#include "game_host_desc.h"
#include "launcher_assets.h"
#include "features/level_table.h"
#include "launcher_cache.h"
#include "openpete_log.h"
#include "openpete_paths.h"
#include "openpete_psx.h"
#include "openpete_thread_roles.h"
#include "sha256.h"

namespace {

std::mutex        g_mu;
std::thread       g_thread;
std::string       g_game, g_disc;
std::atomic<bool> g_running{false};
std::atomic<int>  g_generation{0};

// Streams the SHA-256 of the disc's resolved .bin (the first one for a multi-file cue), the
// hash the engine's known-disc tables and the desktop library use.
bool hash_bin(const std::string& disc, std::string& hex, std::string& bin_out) {
    char bin[4096], tried[1024];
    if (openpete_psx_resolve_disc_bin(disc.c_str(), bin, sizeof bin, tried, sizeof tried) != 0) return false;
    bin_out = bin;
    FILE* f = fopen(bin, "rb");
    if (!f) return false;
    openpete_sha256_ctx c;
    openpete_sha256_init(&c);
    static unsigned char buf[1 << 20];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) openpete_sha256_update(&c, buf, n);
    fclose(f);
    uint8_t d[32];
    char h[65];
    openpete_sha256_final(&c, d);
    openpete_sha256_hex(d, h);
    hex = h;
    return true;
}

// The hash is remembered beside the cache, keyed by the .bin's path, size and mtime, so a
// launch does not read the whole disc again.
std::string sidecar_path(const std::string& game) {
    char dir[4096];
    if (openpete_paths_game_state_dir("cache", game.c_str(), dir, sizeof dir, 1) != 0) return "";
    return std::string(dir) + "/sky_hash.txt";
}

void work(std::string game, std::string disc) {
    const openpete_game_build_t* b = openpete_game_build_linked(game.c_str());
    if (!b) {
        OPL_WARN_F("launcher", "sky cache: this build does not link %s", game.c_str());
        g_running = false;
        return;
    }
    char binp[4096], tried[256];
    std::string hex, bin, key;
    const std::string side = sidecar_path(game);
    if (openpete_psx_resolve_disc_bin(disc.c_str(), binp, sizeof binp, tried, sizeof tried) == 0) {
        struct stat st;
        if (stat(binp, &st) == 0) {
            char k[4608];
            snprintf(k, sizeof k, "%s|%lld|%lld", binp, (long long)st.st_size, (long long)st.st_mtime);
            key = k;
        }
    }
    if (!key.empty() && !side.empty()) {
        if (FILE* f = fopen(side.c_str(), "r")) {
            char line[4800], h[80] = {0};
            if (fgets(line, sizeof line, f) && fgets(h, sizeof h, f)) {
                std::string a = line, hh = h;
                while (!a.empty() && (a.back() == '\n' || a.back() == '\r')) a.pop_back();
                while (!hh.empty() && (hh.back() == '\n' || hh.back() == '\r')) hh.pop_back();
                if (a == key && hh.size() == 64) hex = hh;
            }
            fclose(f);
        }
    }
    if (hex.empty()) {
        if (!hash_bin(disc, hex, bin)) {
            OPL_WARN_F("launcher", "sky cache: could not hash the disc %s", disc.c_str());
            g_running = false;
            return;
        }
        if (!key.empty() && !side.empty())
            if (FILE* f = fopen(side.c_str(), "w")) { fprintf(f, "%s\n%s\n", key.c_str(), hex.c_str()); fclose(f); }
    }
    // The extraction reads the game's host tables through the build record; install it the way
    // the launcher's own jobs do. The game's boot installs again, after this has been joined.
    openpete_game_build_install(b);
    unsigned prior = 0;
    OP_ROLE_ENTER(ingest, prior);
    int rc;
    OP_TSA_SUPPRESS_BEGIN("the iOS start screen runs the asset job on its own thread, inside ingest")
    rc = launcher_cache_update(b, disc.c_str(), hex.c_str(), "pick");
    OP_TSA_SUPPRESS_END
    op_role_leave(prior);
    OPL_INFO_F("launcher", "sky cache of %s: launcher_cache_update returned %d; domes %s", game.c_str(), rc,
               ios_sky_cache_domes_path(game).c_str());
    g_generation++;
    g_running = false;
}

} // namespace

void ios_sky_cache_start(const std::string& gameId, const std::string& discPath) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_game == gameId && g_disc == discPath) return;   // already run (or running) for this disc
    if (g_thread.joinable()) g_thread.join();
    g_game = gameId;
    g_disc = discPath;
    g_running = true;
    g_thread = std::thread(work, gameId, discPath);
}

void ios_sky_cache_wait() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_thread.joinable()) g_thread.join();
}

std::string ios_sky_cache_domes_path(const std::string& gameId) {
    char dir[4096];
    if (openpete_paths_game_state_dir("cache", gameId.c_str(), dir, sizeof dir, 0) != 0) return "";
    std::string p = std::string(dir) + "/domes.bin";
    struct stat st;
    return stat(p.c_str(), &st) == 0 && st.st_size > 12 ? p : "";
}

int ios_sky_cache_generation() { return g_generation.load(); }

std::string ios_sky_level_display(const std::string& gameId, const std::string& levelId) {
    const openpete_game_build_t* b = openpete_game_build_linked(gameId.c_str());
    const game_assets_desc_t* A = (b && b->runtime && b->runtime->host) ? b->runtime->host->assets : nullptr;
    const game_level_table_t* T = A ? A->levels : nullptr;
    if (T)
        for (size_t i = 0; i < T->count; i++)
            if (T->levels[i].name && levelId == T->levels[i].name)
                return T->levels[i].display && *T->levels[i].display ? T->levels[i].display : levelId;
    return levelId;
}
