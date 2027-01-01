/* core/mods/mod_prepare_store.cpp - keys, results and locks of mods' prepare
 * steps. The layout and the rules stand in mod_prepare_store.h. */
#include "mod_prepare_store.h"

#include "../host/remove_tree.h"
#include "../host/sha256.h"
#include "mod_deps.h"
#include "mod_prepare.h"
#include "openpete_atomic_file.h"
#include "openpete_fs_path.h"
#include "openpete_log.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

/* The format of the key and of every text file here. A change of either
 * raises it, which gives every key a new value. */
constexpr int kFormat = 1;
constexpr const char* kRecordHead = "openpete-prepared";
constexpr const char* kFailureHead = "openpete-prepared-failure";
/* The file of a generation whose run has not ended; its content is a remembered failure. */
constexpr const char* kMark = "unfinished";
constexpr const char* kDiscsHead = "openpete-prepared-discs";
/* Keys whose results a clean keeps. */
constexpr size_t kKeysKept = 3;
/* Images the stored hashes cover, the newest ones. */
constexpr size_t kDiscsKept = 32;
constexpr uint64_t kSectorBytes = 2352;
constexpr unsigned kLockPollMs = 50;

/** @brief A mutex held for a scope. */
class Hold {
public:
    /** @brief Lock a mutex. */
    explicit Hold(SDL_Mutex* m) : m_(m) { SDL_LockMutex(m_); }
    /** @brief Unlock it. */
    ~Hold() { SDL_UnlockMutex(m_); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;

private:
    SDL_Mutex* m_;
};

/** @brief Write a reason and return the state it goes with. */
__attribute__((format(printf, 3, 4))) openpete_prep_state_t because(char* why, openpete_prep_state_t state, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, OPENPETE_PREP_WHY_MAX, fmt, ap);
    va_end(ap);
    return state;
}

/** @brief Report whether the caller asked to stop. */
bool stopped(const openpete_prep_ctl_t& ctl) { return ctl.cancelled && ctl.cancelled(ctl.user); }

/** @brief Return the caller's control, or one that watches nothing. */
openpete_prep_ctl_t ctl_of(const openpete_prep_ctl_t* ctl) { return ctl ? *ctl : openpete_prep_ctl_t{}; }

/** @brief Return a digest as 64 hex digits. */
std::string hex_of(const uint8_t digest[32]) {
    char hex[65];
    openpete_sha256_hex(digest, hex);
    return hex;
}

/** @brief Return the hash of a block of memory as 64 hex digits. */
std::string sha_hex(const void* data, size_t size) {
    openpete_sha256_ctx c;
    uint8_t digest[32];
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, data, size);
    openpete_sha256_final(&c, digest);
    return hex_of(digest);
}

/** @brief Report whether a text is a given number of lowercase hex digits. */
bool is_hex(const std::string& s, size_t digits) {
    return s.size() == digits && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

/** @brief Read a decimal number without sign or leading zero.
 * @param s The text.
 * @param out Receives the number.
 * @return Whether the whole text is one below 10^18. */
bool read_number(const std::string& s, uint64_t* out) {
    if (s.empty() || s.size() > 18 || (s[0] == '0' && s.size() > 1)) return false;
    if (s.find_first_not_of("0123456789") != std::string::npos) return false;
    *out = std::strtoull(s.c_str(), nullptr, 10);
    return true;
}

/* ------------------------------------------------------------------ */
/* names                                                               */
/* ------------------------------------------------------------------ */

/** @brief Return a text with its ASCII letters in lower case. */
std::string folded(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

/** @brief Report whether Windows takes a name, with or without an extension, for a device. */
bool is_device(const std::string& name) {
    static const std::set<std::string> k_whole = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    std::string stem = folded(name.substr(0, name.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (k_whole.count(stem)) return true;
    const std::string port = stem.substr(0, 3), rest = stem.size() > 3 ? stem.substr(3) : "";
    if (port != "com" && port != "lpt") return false;
    /* A superscript 1, 2 or 3 names the same port as the digit. */
    return (rest.size() == 1 && rest[0] >= '0' && rest[0] <= '9') || rest == "\xC2\xB9" || rest == "\xC2\xB2" ||
           rest == "\xC2\xB3";
}

/** The UTF-8 sequences that start with a byte from `lead` to `last`: their length, and the range of the second byte. */
struct Utf8Row {
    unsigned char lead, last;
    size_t length;
    unsigned char low, high;
};

/** @brief Report whether a text is well-formed UTF-8: no longer than needed, no surrogate, nothing past U+10FFFF. */
bool is_utf8(const std::string& s) {
    static const Utf8Row k_rows[] = {
        {0x00, 0x7F, 1, 0, 0},       {0xC2, 0xDF, 2, 0x80, 0xBF}, {0xE0, 0xE0, 3, 0xA0, 0xBF},
        {0xE1, 0xEC, 3, 0x80, 0xBF}, {0xED, 0xED, 3, 0x80, 0x9F}, {0xEE, 0xEF, 3, 0x80, 0xBF},
        {0xF0, 0xF0, 4, 0x90, 0xBF}, {0xF1, 0xF3, 4, 0x80, 0xBF}, {0xF4, 0xF4, 4, 0x80, 0x8F},
    };
    const auto within = [&](size_t at, unsigned char low, unsigned char high) {
        return at < s.size() && (unsigned char)s[at] >= low && (unsigned char)s[at] <= high;
    };
    for (size_t i = 0; i < s.size();) {
        const Utf8Row* row = std::find_if(std::begin(k_rows), std::end(k_rows), [&](const Utf8Row& r) { return within(i, r.lead, r.last); });
        if (row == std::end(k_rows)) return false;
        if (row->length > 1 && !within(i + 1, row->low, row->high)) return false;
        for (size_t k = 2; k < row->length; k++)
            if (!within(i + k, 0x80, 0xBF)) return false;
        i += row->length;
    }
    return true;
}

/** @brief Split a path at its slashes; an empty part stays. */
std::vector<std::string> parts_of(const std::string& path) {
    std::vector<std::string> parts;
    size_t at = 0;
    for (size_t slash; (slash = path.find('/', at)) != std::string::npos; at = slash + 1)
        parts.push_back(path.substr(at, slash - at));
    parts.push_back(path.substr(at));
    return parts;
}

/** @brief Report whether every part of a relative path is a valid name.
 * @param path The path.
 * @param banned The characters no name may hold, beside control characters. */
bool path_valid(const std::string& path, const char* banned) {
    if (!is_utf8(path)) return false;
    for (const std::string& name : parts_of(path)) {
        if (name.empty() || name == "." || name == "..") return false;
        if (name.back() == '.' || name.back() == ' ' || is_device(name)) return false;
        for (const char c : name)
            if ((unsigned char)c < 0x20 || c == 0x7F || std::strchr(banned, c)) return false;
    }
    return true;
}

/** @brief Report whether a text is one valid name, for an id that becomes a directory. */
bool name_valid(const char* s) { return s && !std::strchr(s, '/') && openpete_prep_path_ok(s); }

/** @brief Match one name against a pattern part of `*` and `?`, where `?` stands for one character. */
bool name_match(const char* pat, const char* s) {
    const char *star = nullptr, *from = nullptr;
    while (*s) {
        if (*pat == '*') {
            star = ++pat;
            from = s;
        } else if (*pat == '?') {
            pat++;
            do s++;
            while (((unsigned char)*s & 0xC0) == 0x80);
        } else if (*pat == *s) {
            pat++;
            s++;
        } else if (star) {
            pat = star;
            s = ++from;
        } else {
            return false;
        }
    }
    while (*pat == '*') pat++;
    return !*pat;
}

/** @brief Match a path's parts against a pattern's, where `**` stands for any number of them. */
bool parts_match(const std::vector<std::string>& pat, size_t p, const std::vector<std::string>& path, size_t i) {
    if (p == pat.size()) return i == path.size();
    if (pat[p] == "**") {
        for (size_t k = i; k <= path.size(); k++)
            if (parts_match(pat, p + 1, path, k)) return true;
        return false;
    }
    return i < path.size() && name_match(pat[p].c_str(), path[i].c_str()) && parts_match(pat, p + 1, path, i + 1);
}

/** @brief Report whether a path below a mod's folder can be an input, whatever pattern names it.
 *
 * The walk passes over names that do not count and ends at a depth, so the key
 * would not hold such a file. The mod's config.toml is none either: a changed
 * setting is written there only once the files made for it are there, so a key
 * with the file's content would be another one as soon as it is written.
 * @param path The parts of a path, or of a pattern. */
bool can_be_input(const std::vector<std::string>& path) {
    if (path.size() > OPENPETE_MOD_WALK_DEPTH + 1) return false;
    if (path.size() == 1 && SDL_strcasecmp(path[0].c_str(), "config.toml") == 0) return false;
    for (const std::string& name : path)
        if (!openpete_mod_name_counts(name.c_str())) return false;
    return true;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

/** What stands at a path. A link is a link, wherever it leads. */
enum class Kind { None, File, Dir, Link, Unknown };

/** @brief Find what stands at a path, without following a link. */
Kind kind_of(const std::string& path) {
    if (openpete_paths_is_link(path.c_str())) return Kind::Link;
    std::error_code ec;
    const fs::file_status st = fs::status(op_fs_path(path), ec);
    if (st.type() == fs::file_type::not_found) return Kind::None;
    if (st.type() == fs::file_type::regular) return Kind::File;
    return st.type() == fs::file_type::directory ? Kind::Dir : Kind::Unknown;
}

/** A file's size and modification time. */
struct Stamp {
    uint64_t size = 0;
    int64_t mtime = 0;
    bool ok = false;
    /** @brief Report whether two stamps show the same state of a file. */
    bool operator==(const Stamp& o) const { return ok && o.ok && size == o.size && mtime == o.mtime; }
};

/** @brief Read a file's size and modification time. */
Stamp stamp_of(const std::string& path) {
    Stamp s;
    std::error_code size_ec, time_ec;
    const fs::path p = op_fs_path(path);
    s.size = (uint64_t)fs::file_size(p, size_ec);
    s.mtime = (int64_t)fs::last_write_time(p, time_ec).time_since_epoch().count();
    s.ok = !size_ec && !time_ec;
    return s;
}

/** @brief Create a directory below one that exists.
 * @param path The directory.
 * @return Whether a directory, no link, stands there now. */
bool make_dir(const std::string& path) {
    std::error_code ec;
    fs::create_directory(op_fs_path(path), ec);
    return kind_of(path) == Kind::Dir;
}

/** @brief List the names in a directory.
 * @param dir The directory.
 * @param names Receives them.
 * @return Whether the listing is whole. */
bool list_dir(const std::string& dir, std::vector<std::string>& names) {
    std::error_code ec;
    for (fs::directory_iterator it(op_fs_path(dir), ec), end; !ec && it != end; it.increment(ec))
        names.push_back(op_fs_text(it->path().filename()));
    return !ec;
}

/** @brief Hash a file in small reads.
 * @param path The file.
 * @param size The size expected, for the progress.
 * @param ctl How the call is watched.
 * @param sha Receives the hash as hex digits.
 * @param why Receives the reason of an error.
 * @return HIT when hashed, CANCELLED or ERROR. */
openpete_prep_state_t hash_file(const std::string& path, uint64_t size, const openpete_prep_ctl_t& ctl, std::string* sha,
                                char* why) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return because(why, OPENPETE_PREP_ERROR, "cannot open %s", path.c_str());
    std::vector<char> buf(64 * 1024);
    openpete_sha256_ctx c;
    openpete_sha256_init(&c);
    uint64_t done = 0;
    size_t got;
    bool stop = false;
    while (!(stop = stopped(ctl)) && (got = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
        openpete_sha256_update(&c, buf.data(), got);
        done += got;
        if (ctl.progress) ctl.progress(ctl.user, done, size);
    }
    const bool bad = std::ferror(f) != 0;
    std::fclose(f);
    if (stop) return OPENPETE_PREP_CANCELLED;
    if (bad) return because(why, OPENPETE_PREP_ERROR, "cannot read %s", path.c_str());
    uint8_t digest[32];
    openpete_sha256_final(&c, digest);
    *sha = hex_of(digest);
    return OPENPETE_PREP_HIT;
}

/* ------------------------------------------------------------------ */
/* sealed texts                                                        */
/* ------------------------------------------------------------------ */

/** What a text file of the store holds. */
enum class Seal { None, Unreadable, Damaged, Newer, Whole };

/** @brief Write a text file: a head with the format, the body, and the hash of both.
 * @param path The file.
 * @param head The head's word.
 * @param body Whole lines.
 * @return Whether it stands on the device. */
bool sealed_write(const std::string& path, const char* head, const std::string& body) {
    std::string text = std::string(head) + " " + std::to_string(kFormat) + "\n" + body;
    text += "end " + sha_hex(text.data(), text.size()) + "\n";
    return op_atomic_write_file(path.c_str(), text.data(), text.size()) == 0;
}

/** @brief Read a file sealed_write wrote.
 * @param path The file.
 * @param head The head's word.
 * @param body Receives the lines between the head and the hash of a whole file.
 * @return What the file is; a head with a higher format is newer whatever follows it. */
Seal sealed_read(const std::string& path, const char* head, std::vector<std::string>* body) {
    const Kind kind = kind_of(path);
    if (kind == Kind::None) return Seal::None;
    if (kind != Kind::File) return kind == Kind::Unknown ? Seal::Unreadable : Seal::Damaged;
    char* raw = nullptr;
    size_t len = 0;
    const op_file_read_t rc = op_file_read_whole(path.c_str(), &raw, &len);
    if (rc != OP_FILE_READ) return rc == OP_FILE_ABSENT ? Seal::None : Seal::Unreadable;
    const std::string text(raw, len);
    std::free(raw);
    const std::string start = std::string(head) + " ";
    const size_t eol = text.find('\n');
    uint64_t format = 0;
    if (eol == std::string::npos || text.compare(0, start.size(), start) != 0 ||
        !read_number(text.substr(start.size(), eol - start.size()), &format))
        return Seal::Damaged;
    if (format > (uint64_t)kFormat) return Seal::Newer;
    constexpr size_t kTail = 4 + 64 + 1; /* "end <hash>\n" */
    if (format != (uint64_t)kFormat || len < eol + 1 + kTail) return Seal::Damaged;
    const size_t body_end = len - kTail;
    if (text.substr(body_end) != "end " + sha_hex(text.data(), body_end) + "\n") return Seal::Damaged;
    for (size_t at = eol + 1; at < body_end;) {
        const size_t nl = text.find('\n', at);
        body->push_back(text.substr(at, nl - at));
        at = nl + 1;
    }
    return Seal::Whole;
}

/** @brief Take the word before the next space off a line. */
std::string take_word(std::string& line) {
    const size_t space = line.find(' ');
    std::string word = line.substr(0, space);
    line = space == std::string::npos ? "" : line.substr(space + 1);
    return word;
}

/* ------------------------------------------------------------------ */
/* disc hashes                                                         */
/* ------------------------------------------------------------------ */

/** The hash of an image in one state. */
struct DiscHash {
    std::string path;
    Stamp stamp;
    std::string sha;
};

struct Place;

/** A file's hash as it was last read, with the stamp it had before the read. */
struct KnownFile {
    Stamp stamp;
    bool settled = false; /* its time lay clear of the reading's */
    uint8_t sha[32];
};

/** What the module's threads share. */
struct Shared {
    std::vector<DiscHash> discs;                                              /* the images hashed or looked up by this process */
    std::map<std::string, KnownFile> files;                                   /* by path; the hashes this process has read */
    std::map<std::string, Place*> places;                                     /* by directory; a place is never freed, nor its lock */
    std::map<const openpete_prep_job*, std::shared_ptr<openpete_prep_job>> jobs; /* the owners' shares */
};

/* Held for the time of a list access alone, never around a file. */
const op_lock_cap_t s_store_lock = {};
/* Never freed, since a thread may outlive the destructors that run at exit. */
Shared* s_shared OP_GUARDED_BY_CAP(s_store_lock);

/** @brief Return the mutex behind s_store_lock. */
SDL_Mutex* store_mutex() {
    static SDL_Mutex* const mx = SDL_CreateMutex();
    return mx;
}

/** @brief Lock what the threads share, making it at the first call. */
void store_lock() OP_ACQUIRE_CAP(s_store_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_LockMutex(store_mutex());
    if (!s_shared) s_shared = new Shared;
}

/** @brief Unlock it. */
void store_unlock() OP_RELEASE_CAP(s_store_lock) OP_NO_THREAD_SAFETY_ANALYSIS { SDL_UnlockMutex(store_mutex()); }

/** @brief Put a hash into a list in place of an older one for its path. */
void disc_put(std::vector<DiscHash>& list, const DiscHash& h) {
    list.erase(std::remove_if(list.begin(), list.end(), [&](const DiscHash& o) { return o.path == h.path; }), list.end());
    list.push_back(h);
}

/** @brief Find an image's hash for its present state. */
bool disc_get(const std::vector<DiscHash>& list, const std::string& path, const Stamp& stamp, std::string* sha) {
    for (const DiscHash& h : list)
        if (h.path == path && h.stamp == stamp) {
            *sha = h.sha;
            return true;
        }
    return false;
}

/** @brief Read the stored hashes.
 * @param root The store's directory.
 * @param list Receives them.
 * @return What the file is. */
Seal discs_load(const std::string& root, std::vector<DiscHash>& list) {
    std::vector<std::string> lines;
    const Seal seal = sealed_read(root + "/.discs", kDiscsHead, &lines);
    if (seal != Seal::Whole) return seal;
    for (std::string line : lines) {
        DiscHash h;
        h.sha = take_word(line);
        h.stamp.ok = read_number(take_word(line), &h.stamp.size);
        h.stamp.mtime = std::strtoll(take_word(line).c_str(), nullptr, 10);
        h.path = line;
        if (h.stamp.ok && is_hex(h.sha, 64)) list.push_back(h);
    }
    return seal;
}

/** @brief Add a hash to the stored ones.
 *
 * An update that another process or thread overwrites costs one more hash, so
 * no lock is taken. */
void discs_save(const std::string& root, const DiscHash& h) {
    if (h.path.find('\n') != std::string::npos) return;
    std::error_code ec; /* a folder that cannot be made fails the write below */
    fs::create_directory(op_fs_path(root), ec);
    std::vector<DiscHash> list;
    const Seal seal = discs_load(root, list);
    if (seal == Seal::Newer || seal == Seal::Unreadable) return;
    disc_put(list, h);
    if (list.size() > kDiscsKept) list.erase(list.begin(), list.end() - (ptrdiff_t)kDiscsKept);
    std::string body;
    for (const DiscHash& o : list)
        body += o.sha + " " + std::to_string(o.stamp.size) + " " + std::to_string(o.stamp.mtime) + " " + o.path + "\n";
    (void)sealed_write(root + "/.discs", kDiscsHead, body);
}

/** @brief Keep a hash in memory. */
void disc_remember(const DiscHash& h) {
    store_lock();
    disc_put(s_shared->discs, h);
    store_unlock();
}

/** @brief Find an image's hash in memory or in the stored list. */
bool disc_known(const std::string& root, const std::string& path, const Stamp& stamp, std::string* sha) {
    store_lock();
    const bool in_memory = disc_get(s_shared->discs, path, stamp, sha);
    store_unlock();
    if (in_memory) return true;
    std::vector<DiscHash> list;
    if (discs_load(root, list) != Seal::Whole || !disc_get(list, path, stamp, sha)) return false;
    disc_remember({path, stamp, *sha});
    return true;
}

/* Images read, for openpete_prep_disc_hashes. */
std::atomic<int> s_disc_hashes{0};

/** @brief Return the hash of a disc image, reading the image only when no hash for its present state is known.
 * @param root The store's directory.
 * @param image The image.
 * @param ctl How the call is watched.
 * @param sha Receives the hash.
 * @param size Receives the image's size.
 * @param why Receives the reason of an error.
 * @return HIT, UNKNOWN, CANCELLED or ERROR. */
openpete_prep_state_t disc_hash(const std::string& root, const char* image, const openpete_prep_ctl_t& ctl,
                                std::string* sha, uint64_t* size, char* why) {
    char full[OPENPETE_PATH_MAX];
    if (openpete_paths_canonical(image, full, sizeof full) != 0) return because(why, OPENPETE_PREP_ERROR, "the path of a disc image is too long");
    const Stamp before = stamp_of(full);
    if (!before.ok) return because(why, OPENPETE_PREP_ERROR, "cannot read the disc image %s", full);
    *size = before.size;
    if (disc_known(root, full, before, sha)) return OPENPETE_PREP_HIT;
    if (ctl.flags & OPENPETE_PREP_NO_DISC_READ) return OPENPETE_PREP_UNKNOWN;
    s_disc_hashes.fetch_add(1);
    const openpete_prep_state_t state = hash_file(full, before.size, ctl, sha, why);
    if (state != OPENPETE_PREP_HIT) return state;
    if (!(stamp_of(full) == before)) return because(why, OPENPETE_PREP_ERROR, "the disc image %s changed while it was read", full);
    disc_remember({full, before, *sha});
    discs_save(root, {full, before, *sha});
    return OPENPETE_PREP_HIT;
}

}  // namespace

/* ------------------------------------------------------------------ */
/* the key                                                             */
/* ------------------------------------------------------------------ */

struct openpete_prep_key {
    /** A declared file's hash. */
    struct File {
        uint8_t sha[32];
    };
    /** A declared disc; `sha` is empty when the player lacks it. */
    struct Disc {
        std::string sha;
        uint64_t size = 0;
    };
    std::string hex;
    std::vector<std::string> patterns;
    std::map<std::string, File> files;
    std::map<std::string, Disc> discs;
};

namespace {

/** @brief The hash state of a key; each field goes in with its length, so no two lists of fields run together. */
class Fold {
public:
    /** @brief Start with no field. */
    Fold() { openpete_sha256_init(&c_); }
    /** @brief Add a field. */
    void add(const void* data, size_t size) {
        uint8_t len[8];
        for (int i = 0; i < 8; i++) len[i] = (uint8_t)((uint64_t)size >> (8 * i));
        openpete_sha256_update(&c_, len, sizeof len);
        openpete_sha256_update(&c_, data, size);
    }
    /** @brief Add a text. */
    void add(const std::string& s) { add(s.data(), s.size()); }
    /** @brief Return the key. */
    std::string done() {
        uint8_t digest[32];
        openpete_sha256_final(&c_, digest);
        return hex_of(digest);
    }

private:
    openpete_sha256_ctx c_;
};

/** What a walk collects: the files that match one pattern. */
struct Match {
    std::vector<std::string> pattern;
    std::vector<std::string> found;
};

/** @brief Keep a file that matches the pattern (an openpete_mod_walk_fn). */
void match_file(const char* rel, void* user) {
    Match* m = static_cast<Match*>(user);
    const std::vector<std::string> path = parts_of(rel);
    if (can_be_input(path) && parts_match(m->pattern, 0, path, 0)) m->found.push_back(rel);
}

/** @brief List the files a pattern matches.
 * @param mod_dir The mod's directory.
 * @param pattern The pattern. */
std::vector<std::string> files_of(const std::string& mod_dir, const std::string& pattern) {
    Match m;
    m.pattern = parts_of(pattern);
    std::string dir;
    size_t plain = 0;
    while (plain + 1 < m.pattern.size() && m.pattern[plain].find_first_of("*?") == std::string::npos)
        dir += (dir.empty() ? "" : "/") + m.pattern[plain++];
    if (m.pattern.back().find_first_of("*?") == std::string::npos && plain + 1 == m.pattern.size()) {
        std::error_code ec;
        const fs::file_status st = fs::status(op_fs_path(mod_dir + "/" + pattern), ec);
        if (fs::exists(st) && !fs::is_directory(st)) m.found.push_back(pattern);
        return m.found;
    }
    openpete_mod_walk(mod_dir.c_str(), dir.c_str(), match_file, &m);
    return m.found;
}

/** @brief Report whether a file's time lies 2 s or more from now, on either side. */
bool is_settled(const Stamp& s) {
    using Clock = fs::file_time_type::clock;
    const int64_t apart = (int64_t)Clock::now().time_since_epoch().count() - s.mtime;
    return std::abs(apart) >= (int64_t)std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(2)).count();
}

/** @brief Hash a file and remember the hash, or take the remembered one.
 * @param path The file.
 * @param ctl Its flags say whether the file may be read.
 * @param sha Receives the hash.
 * @param why Receives the reason of an error.
 * @param name What an error calls the file.
 * @return HIT, UNKNOWN or ERROR. */
openpete_prep_state_t file_sha(const std::string& path, const openpete_prep_ctl_t& ctl, uint8_t sha[32], char* why,
                               const char* name) {
    KnownFile now;
    now.stamp = stamp_of(path);
    if (ctl.flags & OPENPETE_PREP_NO_FILE_READ) {
        store_lock();
        const auto it = s_shared->files.find(path);
        const bool known = it != s_shared->files.end() && it->second.settled && it->second.stamp == now.stamp;
        if (known) std::memcpy(sha, it->second.sha, sizeof now.sha);
        store_unlock();
        return known ? OPENPETE_PREP_HIT : OPENPETE_PREP_UNKNOWN;
    }
    now.settled = is_settled(now.stamp);
    if (!openpete_mod_file_digest(path.c_str(), sha)) return because(why, OPENPETE_PREP_ERROR, "cannot read %s", name);
    std::memcpy(now.sha, sha, sizeof now.sha);
    store_lock();
    s_shared->files[path] = now;
    store_unlock();
    return OPENPETE_PREP_HIT;
}

/** @brief Add the declared files to a key. */
openpete_prep_state_t key_files(const openpete_prep_inputs_t& in, const openpete_prep_ctl_t& ctl, openpete_prep_key& key,
                                Fold& fold, char* why) {
    for (int i = 0; i < in.file_count; i++) key.patterns.push_back(in.files[i]);
    if (key.patterns.empty()) key.patterns.push_back("src/**");
    for (const std::string& pattern : key.patterns) {
        if (!path_valid(pattern, "\\:\"<>|")) return because(why, OPENPETE_PREP_ERROR, "\"%s\" is not a path inside the mod", pattern.c_str());
        if (!can_be_input(parts_of(pattern)))
            return because(why, OPENPETE_PREP_ERROR, "`files` cannot name \"%s\": " OPENPETE_PREP_NO_INPUT, pattern.c_str());
        const std::vector<std::string> found = files_of(in.mod_dir, pattern);
        if (found.empty()) {
            fold.add("absent");
            fold.add(pattern);
        }
        for (const std::string& rel : found) {
            if (key.files.count(rel)) continue;
            if (stopped(ctl)) return OPENPETE_PREP_CANCELLED;
            openpete_prep_key::File file;
            const openpete_prep_state_t state = file_sha(std::string(in.mod_dir) + "/" + rel, ctl, file.sha, why, rel.c_str());
            if (state != OPENPETE_PREP_HIT) return state;
            key.files[rel] = file;
        }
    }
    for (const auto& [rel, file] : key.files) {
        fold.add("file");
        fold.add(rel);
        fold.add(file.sha, sizeof file.sha);
    }
    if (!in.object) return OPENPETE_PREP_HIT;
    uint8_t digest[32];
    const openpete_prep_state_t state = file_sha(in.object, ctl, digest, why, in.object);
    if (state != OPENPETE_PREP_HIT) return state;
    fold.add("object");
    fold.add(digest, sizeof digest);
    return OPENPETE_PREP_HIT;
}

/** @brief Add the declared discs to a key. */
openpete_prep_state_t key_discs(const openpete_prep_inputs_t& in, const openpete_prep_ctl_t& ctl, openpete_prep_key& key,
                                Fold& fold, char* why) {
    for (int i = 0; i < in.disc_count; i++) {
        const openpete_prep_disc_t& d = in.discs[i];
        openpete_prep_key::Disc disc;
        if (d.image && d.sha256 && is_hex(d.sha256, 64)) {
            const Stamp st = stamp_of(d.image);
            if (!st.ok) return because(why, OPENPETE_PREP_ERROR, "cannot read the disc image %s", d.image);
            disc.sha = d.sha256;
            disc.size = st.size;
        } else if (d.image) {
            const openpete_prep_state_t state = disc_hash(in.root, d.image, ctl, &disc.sha, &disc.size, why);
            if (state != OPENPETE_PREP_HIT) return state;
        }
        key.discs[d.game] = disc;
    }
    for (const auto& [game, disc] : key.discs) {
        fold.add(disc.sha.empty() ? "no disc" : "disc");
        fold.add(game);
        fold.add(disc.sha);
    }
    return OPENPETE_PREP_HIT;
}

/** @brief Compute the key of inputs.
 * @param in The inputs.
 * @param ctl How the call is watched.
 * @param key Receives the key and the hashes behind it.
 * @param why Receives the reason of an error.
 * @return HIT, UNKNOWN, CANCELLED or ERROR. */
openpete_prep_state_t key_make(const openpete_prep_inputs_t& in, const openpete_prep_ctl_t& ctl, openpete_prep_key& key,
                               char* why) {
    if (!name_valid(in.mod_id) || !name_valid(in.game)) return because(why, OPENPETE_PREP_ERROR, "the mod's id is not a file name");
    Fold fold;
    fold.add("openpete prepare key " + std::to_string(kFormat));
    fold.add(in.mod_id);
    fold.add(in.game);
    fold.add(std::to_string(in.version));
    openpete_prep_state_t state = key_files(in, ctl, key, fold, why);
    if (state != OPENPETE_PREP_HIT) return state;
    std::map<std::string, const char*> settings;
    for (int i = 0; i < in.setting_count; i++) settings[in.settings[i].name] = in.settings[i].value;
    for (const auto& [name, value] : settings) {
        fold.add(value ? "setting" : "no setting");
        fold.add(name);
        fold.add(value ? value : "");
    }
    state = key_discs(in, ctl, key, fold, why);
    if (state == OPENPETE_PREP_HIT) key.hex = fold.done();
    return state;
}

/* ------------------------------------------------------------------ */
/* generations                                                         */
/* ------------------------------------------------------------------ */

/** One output as a record lists it. */
struct Output {
    std::string path;
    uint64_t size;
    std::string sha;
};

/** A generation's record. */
struct Record {
    Seal seal = Seal::None;
    std::string key;
    std::vector<Output> outputs;
};

/** A generation's name taken apart. */
struct Gen {
    std::string name;
    std::string key16;
    uint64_t n;
};

/** @brief Take a generation's name apart; false for any other name. */
bool gen_parse(const std::string& name, Gen* gen) {
    if (name.size() < 18 || name[16] != '-' || !is_hex(name.substr(0, 16), 16)) return false;
    gen->name = name;
    gen->key16 = name.substr(0, 16);
    return read_number(name.substr(17), &gen->n);
}

/** @brief Report whether a name is a remembered failure, or a temporary one that a stopped process left. */
bool failure_parse(const std::string& name, std::string* key16) {
    static const std::string k_ext = ".failed", k_tmp = ".failed.tmp-";
    *key16 = name.substr(0, 16);
    if (!is_hex(*key16, 16)) return false;
    return name.substr(16) == k_ext || name.compare(16, k_tmp.size(), k_tmp) == 0;
}

/** @brief Report whether a name is an object copy's directory. */
bool object_parse(const std::string& name) {
    uint64_t n;
    return name.compare(0, 4, "obj-") == 0 && read_number(name.substr(4), &n);
}

/** @brief Read a generation's record.
 *
 * A path in it that could not have been written makes the record damaged, so
 * none leads out of the generation. */
Record record_read(const std::string& gen_dir) {
    Record r;
    std::vector<std::string> lines;
    r.seal = kind_of(gen_dir) == Kind::Dir ? sealed_read(gen_dir + "/record", kRecordHead, &lines) : Seal::Damaged;
    if (r.seal != Seal::Whole) return r;
    for (std::string line : lines) {
        const std::string word = take_word(line);
        if (word == "key") {
            r.key = line;
            continue;
        }
        Output o;
        o.sha = word;
        const bool sized = read_number(take_word(line), &o.size);
        o.path = line;
        if (!sized || !is_hex(o.sha, 64) || !openpete_prep_path_ok(o.path.c_str())) r.seal = Seal::Damaged;
        r.outputs.push_back(o);
    }
    if (!is_hex(r.key, 64)) r.seal = Seal::Damaged;
    return r;
}

/** @brief Report whether every output stands at its size, reached through no link. */
bool outputs_present(const std::string& gen_dir, const Record& r) {
    std::set<std::string> dirs;
    if (kind_of(gen_dir + "/files") != Kind::Dir) return false;
    for (const Output& o : r.outputs) {
        const std::string path = gen_dir + "/files/" + o.path;
        for (size_t slash = o.path.find('/'); slash != std::string::npos; slash = o.path.find('/', slash + 1)) {
            const std::string dir = o.path.substr(0, slash);
            if (dirs.insert(dir).second && kind_of(gen_dir + "/files/" + dir) != Kind::Dir) return false;
        }
        if (kind_of(path) != Kind::File || stamp_of(path).size != o.size) return false;
    }
    return true;
}

/** @brief Hash a result's files against its record.
 * @return HIT when they agree, MISS when one differs or cannot be read, CANCELLED. */
openpete_prep_state_t outputs_verify(const std::string& gen_dir, const Record& r, const openpete_prep_ctl_t& ctl) {
    uint64_t total = 0, before = 0;
    for (const Output& o : r.outputs) total += o.size;
    /** The caller's control with the files before this one counted in. */
    struct Whole {
        const openpete_prep_ctl_t* ctl;
        uint64_t before, total;
    } whole = {&ctl, 0, total};
    openpete_prep_ctl_t inner = {};
    inner.user = &whole;
    inner.cancelled = [](void* user) { return (int)stopped(*static_cast<Whole*>(user)->ctl); };
    inner.progress = [](void* user, uint64_t done, uint64_t) {
        const Whole* w = static_cast<Whole*>(user);
        if (w->ctl->progress) w->ctl->progress(w->ctl->user, w->before + done, w->total);
    };
    for (const Output& o : r.outputs) {
        std::string sha;
        char why[OPENPETE_PREP_WHY_MAX];
        whole.before = before;
        const openpete_prep_state_t state = hash_file(gen_dir + "/files/" + o.path, o.size, inner, &sha, why);
        if (state == OPENPETE_PREP_CANCELLED) return state;
        if (state != OPENPETE_PREP_HIT || sha != o.sha) return OPENPETE_PREP_MISS;
        before += o.size;
    }
    return OPENPETE_PREP_HIT;
}

/* ------------------------------------------------------------------ */
/* a mod's directory                                                   */
/* ------------------------------------------------------------------ */

/** What this process knows of one mod and game's directory. Never freed. */
struct Place {
    std::string dir;
    SDL_Mutex* mx = nullptr;
    /* The rest is guarded by mx. */
    bool cleaned = false;
    bool held = false; /* the shared lock is */
    intptr_t lock = 0;
    int runs = 0;                   /* runs that write here */
    std::set<std::string> verified; /* generations whose files were hashed or written by this process */
    std::set<std::string> damaged;  /* generations whose files differ from the record */
};

/** @brief Return the place of a mod and game, the same one for every call.
 * @return The place, or NULL when an id is no file name. */
Place* place_of(const char* root, const char* mod_id, const char* game) {
    if (!name_valid(mod_id) || !name_valid(game)) return nullptr;
    const std::string dir = std::string(root) + "/" + mod_id + "/" + game;
    store_lock();
    Place*& entry = s_shared->places[dir];
    if (!entry) {
        entry = new Place;
        entry->dir = dir;
        entry->mx = SDL_CreateMutex();
    }
    Place* place = entry;
    store_unlock();
    return place;
}

/** @brief Create a mod and game's directory.
 *
 * The root may be a link the player made; the two directories below it may
 * not, since a clean deletes in them.
 * @return Whether it stands. */
bool place_create(const openpete_prep_inputs_t& in, const Place& place, char* why) {
    const std::string mod = std::string(in.root) + "/" + in.mod_id;
    std::error_code ec;
    fs::create_directory(op_fs_path(in.root), ec);
    if (make_dir(mod) && make_dir(place.dir)) return true;
    const bool link = kind_of(mod) == Kind::Link || kind_of(place.dir) == Kind::Link;
    because(why, OPENPETE_PREP_ERROR, link ? "%s is a link" : "cannot create the folder %s", place.dir.c_str());
    return false;
}

/** @brief Return when a key's result was last used, as a file's modification time. */
int64_t used_at(const std::string& path) {
    const Stamp st = stamp_of(path);
    return st.ok ? st.mtime : INT64_MIN;
}

/** @brief Delete a generation, its record first, so that a deletion cut short leaves no result. */
bool gen_delete(const std::string& gen_dir) {
    if (kind_of(gen_dir) == Kind::Dir) {
        std::error_code ec;
        fs::remove(op_fs_path(gen_dir + "/record"), ec);
        if (ec) return false;
    }
    return op_remove_tree(gen_dir.c_str()) == 0;
}

/** What a clean found in a directory. */
struct Census {
    std::vector<Gen> usable;                /* whole results, one per key: the highest */
    std::vector<std::string> generations;   /* the others, to delete */
    std::map<std::string, int64_t> used_at; /* by key16 */
    std::map<std::string, std::string> failures;
    std::vector<std::string> trash; /* object copies, and what is left of failures */
};

/** @brief Sort a generation into a census.
 *
 * One that is newer or cannot be read now is left out, and so stays.
 * @param dir The mod and game's directory.
 * @param gen The generation.
 * @param c The census. */
void census_gen(const std::string& dir, const Gen& gen, Census& c) {
    const std::string gen_dir = dir + "/" + gen.name;
    const Record r = record_read(gen_dir);
    if (r.seal == Seal::Newer || r.seal == Seal::Unreadable) return;
    if (r.seal != Seal::Whole || r.key.compare(0, 16, gen.key16) != 0 || !outputs_present(gen_dir, r)) {
        c.generations.push_back(gen.name);
        return;
    }
    int64_t& used = c.used_at.emplace(gen.key16, INT64_MIN).first->second;
    used = std::max(used, used_at(gen_dir + "/record"));
    for (Gen& other : c.usable)
        if (other.key16 == gen.key16) {
            c.generations.push_back(other.n < gen.n ? other.name : gen.name);
            if (other.n < gen.n) other = gen;
            return;
        }
    c.usable.push_back(gen);
}

/** @brief Find what a directory holds.
 *
 * Names the store does not make are left out, and so stay. */
Census census_of(const std::string& dir) {
    Census c;
    std::vector<std::string> names, body;
    (void)list_dir(dir, names);
    for (const std::string& name : names) {
        Gen gen;
        std::string key16;
        if (gen_parse(name, &gen)) {
            census_gen(dir, gen, c);
        } else if (failure_parse(name, &key16)) {
            const Seal seal = sealed_read(dir + "/" + name, kFailureHead, &body);
            if (seal == Seal::Newer || seal == Seal::Unreadable) continue;
            if (seal != Seal::Whole || name.find(".tmp-") != std::string::npos) {
                c.trash.push_back(name);
                continue;
            }
            c.failures[key16] = name;
            int64_t& used = c.used_at.emplace(key16, INT64_MIN).first->second;
            used = std::max(used, used_at(dir + "/" + name));
        } else if (object_parse(name)) {
            c.trash.push_back(name);
        }
    }
    return c;
}

/** @brief Remember the run that a generation's mark tells of as a failure of its key.
 *
 * The mark stands while the mod's code runs, and a run that ends takes it
 * away. The caller holds the exclusive lock, so no process that could be in
 * that run is left. */
void mark_take(const std::string& dir, const std::string& name) {
    Gen gen;
    std::error_code ec;
    if (gen_parse(name, &gen))
        fs::rename(op_fs_path(dir + "/" + name + "/" + kMark), op_fs_path(dir + "/" + gen.key16 + ".failed"), ec);
}

/** @brief Delete what no process needs; the caller holds the exclusive lock.
 *
 * Windows deletes no object copy that is loaded, and one stays loaded until
 * its process ends: a copy that stays is no fault, and a later clean takes it.
 * @param dir The mod and game's directory.
 * @param keep The key16 this process needs, kept beside the last ones used; NULL deletes everything. */
void clean(const std::string& dir, const char* keep) {
    Census c = census_of(dir);
    std::vector<std::pair<int64_t, std::string>> keys;
    for (const auto& [key16, used] : c.used_at) keys.push_back({used, key16});
    std::sort(keys.rbegin(), keys.rend());
    std::set<std::string> kept;
    for (size_t i = 0; keep && i < keys.size() && i < kKeysKept; i++) kept.insert(keys[i].second);
    if (keep) kept.insert(keep);
    for (const Gen& gen : c.usable)
        if (!kept.count(gen.key16)) c.generations.push_back(gen.name);
    size_t left = 0, copies = 0;
    for (const std::string& name : c.generations) {
        if (keep) mark_take(dir, name);
        left += gen_delete(dir + "/" + name) ? 0 : 1;
    }
    for (const auto& [key16, name] : c.failures)
        if (!kept.count(key16)) c.trash.push_back(name);
    for (const std::string& name : c.trash)
        if (op_remove_tree((dir + "/" + name).c_str()) != 0) ++(object_parse(name) ? copies : left);
    if (copies) OPL_INFO_F("mods", "%s: %zu copies of the mod's code are loaded and stay until a later start with the mod", dir.c_str(), copies);
    if (left) OPL_WARN_F("mods", "%s: %zu old entries could not be deleted", dir.c_str(), left);
}

/** @brief Make a place ready for use: created, cleaned once, and locked shared until the process ends; the caller holds its mutex.
 * @param place The place.
 * @param in The inputs that name it.
 * @param key16 The key this process needs.
 * @param ctl How the wait for a cleaning process is watched.
 * @param why Receives the reason of an error.
 * @return HIT, CANCELLED or ERROR. */
openpete_prep_state_t place_open(Place& place, const openpete_prep_inputs_t& in, const std::string& key16,
                                 const openpete_prep_ctl_t& ctl, char* why) {
    if (place.held) return OPENPETE_PREP_HIT;
    if (!place_create(in, place, why)) return OPENPETE_PREP_ERROR;
    const std::string path = place.dir + "/.lock";
    intptr_t lock;
    if (!place.cleaned && openpete_paths_lock(path.c_str(), &lock) == 0) {
        clean(place.dir, key16.c_str());
        openpete_paths_unlock(lock);
    }
    place.cleaned = true;
    /* Whoever holds the lock now only cleans, and nothing is selected yet. */
    const int rc = openpete_paths_lock_shared_wait(path.c_str(), &place.lock, -1, kLockPollMs, ctl.cancelled, nullptr, ctl.user);
    if (rc == -1) return OPENPETE_PREP_CANCELLED;
    if (rc < 0) return because(why, OPENPETE_PREP_ERROR, "cannot lock the folder %s", place.dir.c_str());
    place.held = true;
    return OPENPETE_PREP_HIT;
}

/** @brief List a key's generations, the highest number first.
 * @param dir The mod and game's directory.
 * @param key16 The key's first digits.
 * @param gens Receives them.
 * @param why Receives the reason of an error.
 * @return Whether the directory could be read; without that a stored result would look missing at every start. */
bool gens_of(const std::string& dir, const std::string& key16, std::vector<Gen>& gens, char* why) {
    std::vector<std::string> names;
    Gen gen;
    if (!list_dir(dir, names)) {
        because(why, OPENPETE_PREP_ERROR, "cannot list the folder %s", dir.c_str());
        return false;
    }
    for (const std::string& name : names)
        if (gen_parse(name, &gen) && gen.key16 == key16) gens.push_back(gen);
    std::sort(gens.begin(), gens.end(), [](const Gen& a, const Gen& b) { return a.n > b.n; });
    return true;
}

/** @brief Return the file whose date is the last use of what a name of the store stands for, "" when it has none. */
std::string dated_file(const std::string& name) {
    Gen gen;
    std::string key16;
    if (gen_parse(name, &gen)) return name + "/record";
    return failure_parse(name, &key16) ? name : "";
}

/** @brief Date a result or a remembered failure as the one used last.
 *
 * The clock may have been set back since another one was used, so the
 * date is at least two seconds, the coarsest file time, past every other.
 * @param dir The mod and game's directory.
 * @param name The generation, or the failure's file. */
void touch(const std::string& dir, const std::string& name) {
    std::vector<std::string> names;
    int64_t newest = INT64_MIN;
    (void)list_dir(dir, names);
    for (const std::string& other : names)
        if (const std::string file = dated_file(other); other != name && !file.empty())
            newest = std::max(newest, used_at(dir + "/" + file));
    const std::string record = dir + "/" + dated_file(name);
    const fs::file_time_type now = fs::file_time_type::clock::now();
    fs::file_time_type at = now;
    if (newest != INT64_MIN) {
        const fs::file_time_type past = fs::file_time_type(fs::file_time_type::duration(newest)) + std::chrono::seconds(2);
        if (now < past) at = used_at(record) > newest ? fs::file_time_type(fs::file_time_type::duration(used_at(record))) : past;
    }
    std::error_code ec; /* a folder that cannot be written keeps its dates */
    fs::last_write_time(op_fs_path(record), at, ec);
}

/** @brief Test one generation for use; the caller holds the place's mutex.
 * @return HIT, MISS or CANCELLED. */
openpete_prep_state_t gen_test(Place& place, const Gen& gen, const openpete_prep_key& key, bool verify,
                               const openpete_prep_ctl_t& ctl) {
    if (place.damaged.count(gen.name)) return OPENPETE_PREP_MISS;
    const std::string gen_dir = place.dir + "/" + gen.name;
    const Record r = record_read(gen_dir);
    if (r.seal != Seal::Whole || r.key != key.hex || !outputs_present(gen_dir, r)) return OPENPETE_PREP_MISS;
    if (!verify || place.verified.count(gen.name)) return OPENPETE_PREP_HIT;
    const openpete_prep_state_t state = outputs_verify(gen_dir, r, ctl);
    if (state == OPENPETE_PREP_HIT) place.verified.insert(gen.name);
    if (state == OPENPETE_PREP_MISS) {
        place.damaged.insert(gen.name);
        OPL_WARN_F("mods", "%s: a stored file differs from its record - not used", gen_dir.c_str());
    }
    return state;
}

/** @brief Read a remembered failure.
 * @param path The file.
 * @param key The key it must be for.
 * @param engine The engine version it must be from.
 * @param why Receives its text.
 * @return Whether it holds. */
bool failure_read(const std::string& path, const openpete_prep_key& key, const char* engine, char* why) {
    std::vector<std::string> lines;
    if (sealed_read(path, kFailureHead, &lines) != Seal::Whole || lines.size() < 2) return false;
    if (lines[0] != "key " + key.hex || lines[1] != std::string("engine ") + engine) return false;
    std::string text;
    for (size_t i = 2; i < lines.size(); i++) text += (i > 2 ? "\n" : "") + lines[i];
    because(why, OPENPETE_PREP_FAILED, "%s", text.c_str());
    return true;
}

/** @brief Fill an outcome's outputs and digest from a result's record.
 *
 * The record lists them in the order they were written, which a mod's own
 * threads decide, so both are made from the sorted list.
 * @param gen_dir The result's directory.
 * @param out Receives them. */
void list_outputs(const std::string& gen_dir, openpete_prep_found_t* out) {
    std::vector<Output> list = record_read(gen_dir).outputs;
    std::sort(list.begin(), list.end(), [](const Output& a, const Output& b) { return a.path < b.path; });
    Fold fold;
    out->outputs = new char*[list.size() + 1];
    for (const Output& o : list) {
        fold.add(o.path);
        fold.add(std::to_string(o.size));
        fold.add(o.sha);
        char* const name = new char[o.path.size() + 1];
        std::memcpy(name, o.path.c_str(), o.path.size() + 1);
        out->outputs[out->output_count++] = name;
    }
    const std::string hex = fold.done();
    std::memcpy(out->digest, hex.c_str(), sizeof out->digest);
}

/** @brief Find a key's result.
 * @param in The inputs.
 * @param key Their key.
 * @param ctl How the call is watched.
 * @param out Receives `dir` or `why`.
 * @return HIT, MISS, FAILED, CANCELLED or ERROR. */
openpete_prep_state_t select_gen(const openpete_prep_inputs_t& in, const openpete_prep_key& key,
                                 const openpete_prep_ctl_t& ctl, openpete_prep_found_t* out) {
    Place& place = *place_of(in.root, in.mod_id, in.game);
    const std::string key16 = key.hex.substr(0, 16);
    Hold hold(place.mx);
    openpete_prep_state_t state = place_open(place, in, key16, ctl, out->why);
    if (state != OPENPETE_PREP_HIT) return state;
    std::vector<Gen> gens;
    if (!gens_of(place.dir, key16, gens, out->why)) return OPENPETE_PREP_ERROR;
    for (const Gen& gen : gens) {
        state = gen_test(place, gen, key, in.verify != 0, ctl);
        if (state == OPENPETE_PREP_MISS) continue;
        if (state != OPENPETE_PREP_HIT) return state;
        const std::string files = place.dir + "/" + gen.name + "/files";
        if (files.size() >= sizeof out->dir) return because(out->why, OPENPETE_PREP_ERROR, "the path %s is too long", files.c_str());
        touch(place.dir, gen.name);
        list_outputs(place.dir + "/" + gen.name, out);
        std::memcpy(out->dir, files.c_str(), files.size() + 1);
        return state;
    }
    if (!(ctl.flags & OPENPETE_PREP_RETRY) && failure_read(place.dir + "/" + key16 + ".failed", key, in.engine, out->why))
        return OPENPETE_PREP_FAILED;
    return OPENPETE_PREP_MISS;
}

/** @brief Return the text of a remembered failure. */
std::string failure_body(const std::string& key, const char* engine, const char* text) {
    return "key " + key + "\nengine " + engine + "\n" + text + "\n";
}

/** @brief Claim the next free number of a name.
 * @param prefix The path up to the number.
 * @param n The first number to try.
 * @param path Receives the directory made.
 * @return Whether one was made. */
bool claim(const std::string& prefix, uint64_t n, std::string* path) {
    for (int tries = 0; tries < 1000; tries++, n++) {
        *path = prefix + std::to_string(n);
        std::error_code ec;
        if (fs::create_directory(op_fs_path(*path), ec)) return true;
        if (kind_of(*path) == Kind::None) return false;
    }
    return false;
}

}  // namespace

/* ------------------------------------------------------------------ */
/* the interface                                                       */
/* ------------------------------------------------------------------ */

namespace {

/** Inputs together with the texts and arrays they point at. */
struct Snapshot : openpete_prep_inputs {
    std::vector<std::unique_ptr<std::string>> texts;
    std::vector<const char*> file_list;
    std::vector<openpete_prep_setting_t> setting_list;
    std::vector<openpete_prep_disc_t> disc_list;

    /** @brief Copy a text, or NULL. */
    const char* text(const char* s) {
        if (!s) return nullptr;
        texts.push_back(std::make_unique<std::string>(s));
        return texts.back()->c_str();
    }
    /** @brief Copy inputs. */
    explicit Snapshot(const openpete_prep_inputs& in) : openpete_prep_inputs(in) {
        for (const char** s : {&root, &mod_id, &game, &mod_dir, &engine, &object}) *s = text(*s);
        for (int i = 0; i < in.file_count; i++) file_list.push_back(text(in.files[i]));
        for (int i = 0; i < in.setting_count; i++) setting_list.push_back({text(in.settings[i].name), text(in.settings[i].value)});
        for (int i = 0; i < in.disc_count; i++)
            disc_list.push_back({text(in.discs[i].game), text(in.discs[i].image), text(in.discs[i].sha256)});
        files = file_list.data();
        settings = setting_list.data();
        discs = disc_list.data();
    }
};

}  // namespace

openpete_prep_inputs_t* openpete_prep_inputs_copy(const openpete_prep_inputs_t* in) { return new Snapshot(*in); }

void openpete_prep_inputs_free(openpete_prep_inputs_t* in) { delete static_cast<Snapshot*>(in); }

int openpete_prep_disc_hashes(void) { return s_disc_hashes.load(); }

int openpete_prep_path_ok(const char* rel) { return path_valid(rel, "\\:*?\"<>|"); }

const char* openpete_prep_key_hex(const openpete_prep_key_t* key) { return key->hex.c_str(); }

int openpete_prep_key_file(const openpete_prep_key_t* key, const char* rel, uint8_t sha[32]) {
    const auto it = key->files.find(rel);
    if (it != key->files.end()) {
        std::memcpy(sha, it->second.sha, 32);
        return 1;
    }
    const std::vector<std::string> path = parts_of(rel);
    if (!openpete_prep_path_ok(rel)) return -1;
    if (!can_be_input(path)) return -2;
    for (const std::string& pattern : key->patterns)
        if (parts_match(parts_of(pattern), 0, path, 0)) return 0;
    return -1;
}

int openpete_prep_key_disc(const openpete_prep_key_t* key, const char* game, uint32_t* sectors, char sha[65]) {
    const auto it = key->discs.find(game);
    if (it == key->discs.end()) return -1;
    if (it->second.sha.empty()) return 0;
    *sectors = (uint32_t)(it->second.size / kSectorBytes);
    std::memcpy(sha, it->second.sha.c_str(), 65);
    return 1;
}

void openpete_prep_lookup(const openpete_prep_inputs_t* in, const openpete_prep_ctl_t* ctl, openpete_prep_found_t* out) {
    const openpete_prep_ctl_t watch = ctl_of(ctl);
    *out = {};
    auto key = std::make_unique<openpete_prep_key>();
    out->state = key_make(*in, watch, *key, out->why);
    if (out->state != OPENPETE_PREP_HIT) return;
    out->state = watch.flags & OPENPETE_PREP_KEY_ONLY ? OPENPETE_PREP_MISS : select_gen(*in, *key, watch, out);
    out->key = key.release();
}

void openpete_prep_files_stamp(const openpete_prep_inputs_t* in, char out[65]) {
    std::set<std::string> paths;
    for (int i = 0; i < std::max(in->file_count, 1); i++)
        for (const std::string& rel : files_of(in->mod_dir, in->file_count ? in->files[i] : "src/**"))
            paths.insert(std::string(in->mod_dir) + "/" + rel);
    if (in->object) paths.insert(in->object);
    Fold fold;
    for (const std::string& path : paths) {
        const Stamp s = stamp_of(path);
        fold.add(path);
        fold.add(std::to_string(s.size) + " " + std::to_string(s.mtime));
    }
    std::snprintf(out, 65, "%s", fold.done().c_str());
}

void openpete_prep_found_free(openpete_prep_found_t* found) {
    delete found->key;
    found->key = nullptr;
    for (int i = 0; i < found->output_count; i++) delete[] found->outputs[i];
    delete[] found->outputs;
    found->outputs = nullptr;
    found->output_count = 0;
}

/* The job's owner and the lookup thread each hold a share. */
struct openpete_prep_job {
    std::unique_ptr<Snapshot> in;
    unsigned flags = 0;
    std::atomic<int> cancel{0};
    std::atomic<uint64_t> done{0}, total{0};
    openpete_prep_found_t found = {};
    mod_prep_job_t* worker = nullptr;
    /** @brief Free an outcome nobody took. */
    ~openpete_prep_job() { openpete_prep_found_free(&found); }
};

namespace {

/** The lookup thread's share of a job. */
using JobShare = std::shared_ptr<openpete_prep_job>;

/** @brief Run a lookup on the lookup thread (a mod_prep_fn). */
int job_run(void* arg) {
    openpete_prep_job& job = **static_cast<JobShare*>(arg);
    openpete_prep_ctl_t ctl = {};
    ctl.user = &job;
    ctl.flags = job.flags;
    ctl.cancelled = [](void* user) { return static_cast<openpete_prep_job*>(user)->cancel.load(); };
    ctl.progress = [](void* user, uint64_t done, uint64_t total) {
        openpete_prep_job* j = static_cast<openpete_prep_job*>(user);
        j->done.store(done, std::memory_order_relaxed);
        j->total.store(total, std::memory_order_relaxed);
    };
    openpete_prep_lookup(job.in.get(), &ctl, &job.found);
    return 0;
}

/** @brief Give up the lookup thread's share. */
void job_share_free(void* arg) { delete static_cast<JobShare*>(arg); }

}  // namespace

openpete_prep_job_t* openpete_prep_lookup_start(const openpete_prep_inputs_t* in, unsigned flags) {
    JobShare job = std::make_shared<openpete_prep_job>();
    job->in = std::make_unique<Snapshot>(*in);
    job->flags = flags;
    job->worker = mod_prep_submit_to(MOD_PREP_LOOKUPS, in->mod_id, job_run, new JobShare(job), job_share_free);
    if (!job->worker) return nullptr;
    store_lock();
    s_shared->jobs[job.get()] = job;
    store_unlock();
    return job.get();
}

int openpete_prep_lookup_done(const openpete_prep_job_t* job, uint64_t* done, uint64_t* total) {
    if (done) *done = job->done.load(std::memory_order_relaxed);
    if (total) *total = job->total.load(std::memory_order_relaxed);
    return mod_prep_done(job->worker);
}

void openpete_prep_lookup_cancel(openpete_prep_job_t* job) { job->cancel.store(1); }

void openpete_prep_lookup_finish(openpete_prep_job_t* job, openpete_prep_found_t* out) {
    if (out) {
        *out = {};
        out->state = OPENPETE_PREP_CANCELLED;
    }
    if (!job) return;
    openpete_prep_lookup_cancel(job);
    /* A result of -1 is a job that shutdown dropped before it ran. */
    if (out && mod_prep_done(job->worker) && mod_prep_result(job->worker) == 0) {
        *out = job->found;
        job->found = {};
    }
    mod_prep_release(job->worker);
    store_lock();
    const JobShare last = s_shared->jobs[job]; /* so that the job is freed outside the lock */
    s_shared->jobs.erase(job);
    store_unlock();
}

struct openpete_prep_run {
    Place* place;
    std::string gen;
    std::string key;
    std::string dir;
    SDL_Mutex* mx;
    /* Guarded by mx. */
    std::map<std::string, Output> outputs;
    std::string failed; /* the first failure */
};

openpete_prep_run_t* openpete_prep_run_begin(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, char* why) {
    Place* place = place_of(in->root, in->mod_id, in->game);
    const std::string key16 = key->hex.substr(0, 16);
    why[0] = '\0';
    if (!place) return nullptr;
    Hold hold(place->mx);
    if (place_open(*place, *in, key16, openpete_prep_ctl_t{}, why) != OPENPETE_PREP_HIT) return nullptr;
    std::vector<Gen> gens;
    std::string dir;
    if (!gens_of(place->dir, key16, gens, why)) return nullptr;
    if (!claim(place->dir + "/" + key16 + "-", gens.empty() ? 1 : gens[0].n + 1, &dir)) {
        because(why, OPENPETE_PREP_ERROR, "cannot write to the folder %s", place->dir.c_str());
        return nullptr;
    }
    if (!make_dir(dir + "/files") ||
        !sealed_write(dir + "/" + kMark, kFailureHead, failure_body(key->hex, in->engine, OPENPETE_PREP_STOPPED))) {
        because(why, OPENPETE_PREP_ERROR, "cannot write to the folder %s", dir.c_str());
        (void)gen_delete(dir);
        return nullptr;
    }
    place->runs++;
    return new openpete_prep_run{place, dir.substr(place->dir.size() + 1), key->hex, dir, SDL_CreateMutex(), {}, {}};
}

namespace {

/** @brief Find an output whose path clashes with a new one on a system that ignores case.
 * @param outputs The outputs so far.
 * @param rel The new output.
 * @return The other's path, or NULL: the same path is no clash. */
const char* clash(const std::map<std::string, Output>& outputs, const std::string& rel) {
    const std::string name = folded(rel);
    for (const auto& [path, o] : outputs) {
        const std::string other = folded(path);
        if (path == rel) continue;
        if (other == name || other.compare(0, name.size() + 1, name + "/") == 0 || name.compare(0, other.size() + 1, other + "/") == 0)
            return path.c_str();
    }
    return nullptr;
}

/** @brief Write an output's file and the directories above it.
 * @return 0 when the whole file stands on the device, -1 when it could not be written, -2 when its name is taken. */
int output_put(const openpete_prep_run& run, const std::string& rel, const void* data, uint64_t size, char* why) {
    const std::string base = run.dir + "/files/", path = base + rel;
    for (size_t slash = rel.find('/'); slash != std::string::npos; slash = rel.find('/', slash + 1))
        if (!make_dir(base + rel.substr(0, slash))) {
            because(why, OPENPETE_PREP_ERROR, "cannot create the folder of %s (%d characters long in full)", rel.c_str(), (int)path.size());
            return -1;
        }
    /* A file that this run did not write under this spelling is another
     * output, met under a name the system takes for the same. */
    if (!run.outputs.count(rel) && kind_of(path) != Kind::None) {
        because(why, OPENPETE_PREP_ERROR, "the output %s has the name of another one", rel.c_str());
        return -2;
    }
    if (size <= SIZE_MAX && op_atomic_write_file(path.c_str(), data, (size_t)size) == 0) return 0;
    because(why, OPENPETE_PREP_ERROR, "cannot write %s (%d characters long in full); is the disk full?", rel.c_str(), (int)path.size());
    return -1;
}

/** @brief Free a run and count it out of its place; the caller holds the place's mutex. */
void run_free(openpete_prep_run* run) {
    run->place->runs--;
    SDL_DestroyMutex(run->mx);
    delete run;
}

/** @brief Write a run's record; the caller holds the place's mutex.
 * @return Whether the result stands. */
bool record_write(const openpete_prep_run& run) {
    std::string body = "key " + run.key + "\n";
    for (const auto& [path, o] : run.outputs) body += o.sha + " " + std::to_string(o.size) + " " + path + "\n";
    return sealed_write(run.dir + "/record", kRecordHead, body);
}

}  // namespace

int openpete_prep_run_write(openpete_prep_run_t* run, const char* rel, const void* data, uint64_t size, char* why) {
    why[0] = '\0';
    const std::string sha = sha_hex(data, (size_t)size);
    Hold hold(run->mx);
    int rc = -2;
    if (!openpete_prep_path_ok(rel)) {
        because(why, OPENPETE_PREP_ERROR, "\"%s\" is not a path every system can store", rel);
    } else if (const char* other = clash(run->outputs, rel)) {
        because(why, OPENPETE_PREP_ERROR, "the outputs %s and %s cannot both be stored on Windows", rel, other);
    } else {
        rc = output_put(*run, rel, data, size, why);
    }
    if (rc == 0) run->outputs[rel] = {rel, size, sha};
    else if (run->failed.empty()) run->failed = why;
    return rc;
}

void openpete_prep_run_unmark(openpete_prep_run_t* run) { std::remove((run->dir + "/" + kMark).c_str()); }

void openpete_prep_run_drop(openpete_prep_run_t* run) {
    if (!run) return;
    openpete_prep_run_unmark(run);
    Hold hold(run->place->mx);
    (void)gen_delete(run->dir);
    run_free(run);
}

void openpete_prep_run_finish(openpete_prep_run_t* run, const openpete_prep_inputs_t* now, const openpete_prep_ctl_t* ctl,
                              openpete_prep_found_t* out) {
    *out = {};
    openpete_prep_run_unmark(run);
    const std::string files = run->dir + "/files";
    auto key = std::make_unique<openpete_prep_key>();
    if (!run->failed.empty()) out->state = because(out->why, OPENPETE_PREP_ERROR, "%s", run->failed.c_str());
    else if (files.size() >= sizeof out->dir) out->state = because(out->why, OPENPETE_PREP_ERROR, "the path %s is too long", files.c_str());
    else out->state = key_make(*now, ctl_of(ctl), *key, out->why);
    if (out->state == OPENPETE_PREP_HIT && key->hex != run->key) out->state = OPENPETE_PREP_CHANGED;
    if (!key->hex.empty()) out->key = key.release();
    if (out->state != OPENPETE_PREP_HIT) {
        openpete_prep_run_drop(run);
        return;
    }
    Place& place = *run->place;
    Hold hold(place.mx);
    if (record_write(*run)) {
        std::remove((place.dir + "/" + run->key.substr(0, 16) + ".failed").c_str());
        place.verified.insert(run->gen);
        touch(place.dir, run->gen);
        list_outputs(run->dir, out);
        std::memcpy(out->dir, files.c_str(), files.size() + 1);
    } else {
        out->state = because(out->why, OPENPETE_PREP_ERROR, "cannot write %s/record; is the disk full?", run->dir.c_str());
        (void)gen_delete(run->dir);
    }
    run_free(run);
}

int openpete_prep_failure_save(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, const char* text) {
    Place* place = place_of(in->root, in->mod_id, in->game);
    char why[OPENPETE_PREP_WHY_MAX];
    const std::string key16 = key->hex.substr(0, 16);
    if (!place) return -1;
    Hold hold(place->mx);
    if (place_open(*place, *in, key16, openpete_prep_ctl_t{}, why) != OPENPETE_PREP_HIT) return -1;
    if (!sealed_write(place->dir + "/" + key16 + ".failed", kFailureHead, failure_body(key->hex, in->engine, text))) return -1;
    touch(place->dir, key16 + ".failed");
    return 0;
}

void openpete_prep_failure_forget(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key) {
    Place* place = place_of(in->root, in->mod_id, in->game);
    if (!place) return;
    Hold hold(place->mx);
    std::remove((place->dir + "/" + key->hex.substr(0, 16) + ".failed").c_str());
}

int openpete_prep_object_dir(const openpete_prep_inputs_t* in, const openpete_prep_key_t* key, char* dir, char* why) {
    Place* place = place_of(in->root, in->mod_id, in->game);
    std::string path;
    why[0] = '\0';
    if (!place) return -1;
    Hold hold(place->mx);
    if (place_open(*place, *in, key->hex.substr(0, 16), openpete_prep_ctl_t{}, why) != OPENPETE_PREP_HIT) return -1;
    if (!claim(place->dir + "/obj-", 1, &path) || path.size() >= OPENPETE_PATH_MAX) {
        because(why, OPENPETE_PREP_ERROR, "cannot write to the folder %s", place->dir.c_str());
        return -1;
    }
    std::memcpy(dir, path.c_str(), path.size() + 1);
    return 0;
}

int openpete_prep_remove(const char* root, const char* mod_id, const char* game) {
    Place* place = place_of(root, mod_id, game);
    if (!place) return -1;
    Hold hold(place->mx);
    if (place->runs > 0) return 1;
    if (kind_of(std::string(root) + "/" + mod_id) != Kind::Dir || kind_of(place->dir) != Kind::Dir)
        return kind_of(place->dir) == Kind::None ? 0 : -1;
    /* The shared lock of this process would refuse its own exclusive one. */
    if (place->held) openpete_paths_unlock(place->lock);
    place->held = false;
    intptr_t lock;
    const int rc = openpete_paths_lock((place->dir + "/.lock").c_str(), &lock);
    if (rc != 0) return rc == -1 ? 1 : -1;
    clean(place->dir, nullptr);
    std::vector<std::string> names;
    const bool listed = list_dir(place->dir, names);
    openpete_paths_unlock(lock);
    place->verified.clear();
    place->damaged.clear();
    names.erase(std::remove_if(names.begin(), names.end(), [](const std::string& n) { return n == ".lock" || object_parse(n); }), names.end());
    return listed && names.empty() ? 0 : -1;
}

namespace {

/** @brief Add up the sizes of the files below a mod and game's directory; a link counts nothing and is not followed, nor does an object copy. */
uint64_t tree_bytes(const std::string& dir) {
    uint64_t sum = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(op_fs_path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code one;
        if (it.depth() == 0 && object_parse(it->path().filename().string())) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->symlink_status(one).type() != fs::file_type::regular || one) continue;
        const uint64_t size = (uint64_t)it->file_size(one);
        if (!one) sum += size;
    }
    return sum;
}

/** @brief List the directories in a directory, links left out. */
std::vector<std::string> dirs_in(const std::string& dir) {
    std::vector<std::string> names, dirs;
    (void)list_dir(dir, names);
    for (const std::string& name : names)
        if (kind_of(dir + "/" + name) == Kind::Dir) dirs.push_back(name);
    return dirs;
}

}  // namespace

void openpete_prep_sizes(const char* root, openpete_prep_size_fn row, void* user) {
    const std::string base = root;
    for (const std::string& mod : dirs_in(base))
        for (const std::string& game : dirs_in(base + "/" + mod))
            if (const uint64_t bytes = tree_bytes(base + "/" + mod + "/" + game)) row(user, mod.c_str(), game.c_str(), bytes);
}
