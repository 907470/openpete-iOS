/* mod_prepare_store_test - the store of mods' prepare results
 * (core/mods/mod_prepare_store.h): keys, disc hashes, selection, cleaning,
 * remembered failures, the lookup thread, and several processes at once.
 *
 * Usage: mod_prepare_store_test <scratch dir> [keep]
 *        mod_prepare_store_test <scratch dir> do <step>...
 * The first form makes a new directory in the scratch directory, runs every
 * check there and deletes it, unless `keep` is given. The second is a child process
 * of the first: it runs its steps in order and prints a line for each. The
 * linker wraps the C library's file calls, so that a child can end, or a call
 * can fail, at any one of them. Exit 0 when every check passes, 1 otherwise. */

#include "../host/remove_tree.h"
#include "../host/sha256.h"
#include "mod_prepare.h"
#include "mod_prepare_store.h"
#include "openpete_fs_path.h"
#include "openpete_paths.h"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define popen _popen
#define pclose _pclose
#else
#include <csignal>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

/* ---- a file call that ends the process or fails ---- */

enum class Fault { None, Die, Half, Fail };
static std::string s_first_removed; /* the first path remove() was given since this was emptied */
static Fault s_fault;
static int s_fault_at, s_calls;

/** @brief End this process at once, as a kill does. */
[[noreturn]] static void die_now() {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 9);
    for (;;) {}
#else
    _exit(9);
#endif
}

/** @brief Count a file call; end the process there when asked to.
 * @return Whether the call must fail. */
static bool fault_here() {
    if (s_fault == Fault::None || ++s_calls != s_fault_at) return false;
    if (s_fault == Fault::Die) die_now();
    errno = ENOSPC;
    return true;
}

extern "C" {
FILE* __real_fopen(const char* path, const char* mode);
size_t __real_fwrite(const void* p, size_t size, size_t n, FILE* f);
int __real_fflush(FILE* f);
int __real_fclose(FILE* f);
int __real_remove(const char* path);
/** @brief fopen with the fault. */
FILE* __wrap_fopen(const char* path, const char* mode) { return fault_here() ? nullptr : __real_fopen(path, mode); }
/** @brief fwrite with the fault, which writes half; Half then ends the process. */
size_t __wrap_fwrite(const void* p, size_t size, size_t n, FILE* f) {
    if (!fault_here()) return __real_fwrite(p, size, n, f);
    const size_t half = __real_fwrite(p, size, n / 2, f);
    if (s_fault == Fault::Half) {
        __real_fflush(f);
        die_now();
    }
    return half;
}
/** @brief fflush with the fault. */
int __wrap_fflush(FILE* f) { return fault_here() ? EOF : __real_fflush(f); }
/** @brief fclose with the fault, which closes the file all the same. */
int __wrap_fclose(FILE* f) {
    const bool bad = fault_here();
    const int rc = __real_fclose(f);
    return bad ? EOF : rc;
}
/** @brief remove with the fault. */
int __wrap_remove(const char* path) {
    if (s_first_removed.empty()) s_first_removed = path;
    return fault_here() ? -1 : __real_remove(path);
}
#ifdef _WIN32
int __real__commit(int fd);
/** @brief _commit with the fault. */
int __wrap__commit(int fd) { return fault_here() ? -1 : __real__commit(fd); }
#else
int __real_fsync(int fd);
int __real_rename(const char* from, const char* to);
int __real_mkdir(const char* path, mode_t mode);
/** @brief fsync with the fault. */
int __wrap_fsync(int fd) { return fault_here() ? -1 : __real_fsync(fd); }
/** @brief rename with the fault. */
int __wrap_rename(const char* from, const char* to) { return fault_here() ? -1 : __real_rename(from, to); }
/** @brief mkdir with the fault; the C++ library is linked statically, so its calls come here too. */
int __wrap_mkdir(const char* path, mode_t mode) { return fault_here() ? -1 : __real_mkdir(path, mode); }
#endif
}

/* ---- helpers ---- */

static int s_failed, s_passed;
static std::string s_dir;  /* this run's directory, ASCII */
static std::string s_root; /* the store, outside ASCII and with a space */

/** @brief Count a check and print a failed one. */
static void check(bool ok, const std::string& what) {
    ok ? s_passed++ : s_failed++;
    if (!ok) std::printf("FAIL: %s\n", what.c_str());
    std::fflush(stdout);
}

/** @brief Write a file, making its directories. */
static void put(const std::string& path, const std::string& text) {
    fs::create_directories(op_fs_path(path).parent_path());
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f || std::fwrite(text.data(), 1, text.size(), f) != text.size() || std::fclose(f) != 0) {
        std::printf("FAIL: cannot write %s\n", path.c_str());
        std::exit(1);
    }
}

/** @brief Read a file; "?" when there is none. */
static std::string get(const std::string& path) {
    std::string text;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "?";
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    return text;
}

/** @brief Report whether something stands at a path. */
static bool there(const std::string& path) { return fs::exists(fs::symlink_status(op_fs_path(path))); }

/** @brief List a directory's names. */
static std::set<std::string> names(const std::string& dir) {
    std::set<std::string> all;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(op_fs_path(dir), ec)) all.insert(op_fs_text(e.path().filename()));
    return all;
}

/** @brief Seal a text as the store does, under any format. */
static std::string sealed(const std::string& head, const std::string& body) {
    std::string text = head + "\n" + body;
    openpete_sha256_ctx c;
    uint8_t digest[32];
    char hex[65];
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, text.data(), text.size());
    openpete_sha256_final(&c, digest);
    openpete_sha256_hex(digest, hex);
    return text + "end " + hex + "\n";
}

/** @brief Make a link to a directory: a symbolic link, or on Windows a junction, which needs no right.
 * @param target The directory.
 * @param at The link. */
static void link_dir(std::string target, std::string at) {
#ifdef _WIN32
    for (std::string* s : {&target, &at})
        for (char& c : *s)
            if (c == '/') c = '\\';
    const std::string cmd = "mklink /J \"" + at + "\" \"" + target + "\" >nul 2>nul";
    (void)std::system(cmd.c_str());
#else
    std::error_code ec;
    fs::create_directory_symlink(target, at, ec);
#endif
    check(openpete_paths_is_link(at.c_str()) == 1, "the test makes a link");
}

/** Inputs that own what they point at. */
struct In {
    openpete_prep_inputs_t c = {};
    std::string mod, dir, object, engine = "1.0";
    std::vector<const char*> files;
    std::vector<openpete_prep_setting_t> settings;
    std::vector<openpete_prep_disc_t> discs;

    /** @brief Inputs of a mod whose folder is <run>/mods/src-mod. */
    explicit In(const std::string& id, long long version = 1) : mod(id), dir(s_dir + "/mods/src-mod") { c.version = version; }
    /** @brief Return the inputs as the store takes them. */
    const openpete_prep_inputs_t* get() {
        c.root = s_root.c_str();
        c.mod_id = mod.c_str();
        c.game = "spyro-1";
        c.mod_dir = dir.c_str();
        c.engine = engine.c_str();
        c.object = object.empty() ? nullptr : object.c_str();
        c.files = files.data();
        c.file_count = (int)files.size();
        c.settings = settings.data();
        c.setting_count = (int)settings.size();
        c.discs = discs.data();
        c.disc_count = (int)discs.size();
        return &c;
    }
    /** @brief Return the directory of the mod and game. */
    std::string place() const { return s_root + "/" + mod + "/spyro-1"; }
};

/** An outcome that frees its key. */
struct Found : openpete_prep_found_t {
    Found() : openpete_prep_found_t{} {}
    ~Found() { openpete_prep_found_free(this); }
    Found(const Found&) = delete;
    Found& operator=(const Found&) = delete;
    /** @brief Return the generation's name. */
    std::string gen() const { return op_fs_text(op_fs_path(dir).parent_path().filename()); }
};

/** @brief Look inputs up. */
static openpete_prep_state_t look(In& in, Found& out, unsigned flags = 0) {
    openpete_prep_ctl_t ctl = {};
    ctl.flags = flags;
    openpete_prep_found_free(&out);
    openpete_prep_lookup(in.get(), &ctl, &out);
    return out.state;
}

/** @brief Return the key of inputs, "" when they have none. */
static std::string key_of(In& in) {
    Found f;
    look(in, f);
    return f.key ? openpete_prep_key_hex(f.key) : "";
}

static const char* const kNames[] = {"assets/sfx/own/1.wav", "b.bin", "\xE6\x97\xA5\xE6\x9C\xAC/\xC3\xA9.txt"};

/** @brief Return the content of an output; one is larger than any buffer on the way. */
static std::string content(int i, long long version) {
    return std::string(i == 1 ? 200000 : 40, (char)('a' + i)) + std::to_string(version);
}

/** @brief Write the test's outputs into a run.
 * @return 0, or -1 when one failed. */
static int fill(openpete_prep_run_t* run, long long version) {
    char why[OPENPETE_PREP_WHY_MAX];
    int rc = 0;
    for (int i = 0; i < 3; i++) {
        const std::string text = content(i, version);
        rc |= openpete_prep_run_write(run, kNames[i], text.data(), text.size(), why);
    }
    return rc;
}

/** @brief Run a prepare step for a looked-up key.
 * @param in The inputs.
 * @param found Holds the key; receives the outcome. */
static openpete_prep_state_t make(In& in, Found& found) {
    char why[OPENPETE_PREP_WHY_MAX];
    openpete_prep_run_t* run = openpete_prep_run_begin(in.get(), found.key, why);
    openpete_prep_found_free(&found);
    if (!run) return found.state = OPENPETE_PREP_ERROR;
    (void)fill(run, in.c.version);
    openpete_prep_run_finish(run, in.get(), nullptr, &found);
    return found.state;
}

/** @brief A lookup that may read no file: from memory while size and time stand and the time is old enough, else unknown. */
static void check_known_files() {
    In in("known");
    in.dir = s_dir + "/mods/known";
    const std::string src = in.dir + "/src/main.c";
    const unsigned flags = OPENPETE_PREP_NO_FILE_READ | OPENPETE_PREP_KEY_ONLY;
    const auto age = [&](int s) {
        fs::last_write_time(op_fs_path(src), fs::file_time_type::clock::now() - std::chrono::seconds(s));
    };
    Found f;
    put(src, "1");
    age(60);
    check(look(in, f, flags) == OPENPETE_PREP_UNKNOWN, "a file nobody read is unknown");
    const std::string key = key_of(in);
    check(look(in, f, flags) == OPENPETE_PREP_MISS && f.key && key == openpete_prep_key_hex(f.key), "a file read before is known");
    age(30);
    check(look(in, f, flags) == OPENPETE_PREP_UNKNOWN, "another time makes it unknown");
    put(src, "2");
    (void)key_of(in);
    check(look(in, f, flags) == OPENPETE_PREP_UNKNOWN, "a file written just before it was read stays unknown");
    age(-3600);
    check(key_of(in) != key && look(in, f, flags) == OPENPETE_PREP_MISS, "a time in the future is settled");
    char a[65], b[65];
    openpete_prep_files_stamp(in.get(), a);
    openpete_prep_files_stamp(in.get(), b);
    check(!std::strcmp(a, b), "the stamp of untouched files stands");
    put(in.dir + "/src/more.c", "1");
    openpete_prep_files_stamp(in.get(), b);
    check(std::strcmp(a, b) != 0, "a new file changes it");
}

/** @brief Report whether a hit holds exactly the test's outputs. */
static bool whole(const Found& f, long long version) {
    for (int i = 0; i < 3; i++)
        if (get(std::string(f.dir) + "/" + kNames[i]) != content(i, version)) return false;
    return true;
}

/* ---- child processes ---- */

/** @brief Split a step at its colons. */
static std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> w(1);
    for (const char c : s) c == ':' ? w.push_back("") : w.back().push_back(c);
    return w;
}

/** @brief Wait until a file of the run's directory exists, for at most 60 s. */
static bool await(const std::string& name) {
    for (int i = 0; i < 6000; i++) {
        if (there(s_dir + "/" + name)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

/** What a child's step works on: the inputs and the outcome are the step's own, the rest lasts. */
struct Child {
    openpete_prep_run_t* run = nullptr; /* begun and not ended */
    std::string mod;                    /* its mod */
    long long version = 1;              /* and version */
    In* in = nullptr;
    Found* found = nullptr;
};

/** A step: takes the child and the step's words, and gives the number of its line. */
using Step = int (*)(Child& c, const std::vector<std::string>& w);

/** @brief look:MOD:VERSION - look up; 99 for a hit that is not whole. */
static int step_look(Child& c, const std::vector<std::string>&) {
    const int rc = look(*c.in, *c.found);
    return rc == OPENPETE_PREP_HIT && !whole(*c.found, c.in->c.version) ? 99 : rc;
}

/** @brief verify:MOD:VERSION - look up with the files hashed. */
static int step_verify(Child& c, const std::vector<std::string>& w) {
    c.in->c.verify = 1;
    return step_look(c, w);
}

/** @brief make:MOD:VERSION - look up, and run on a miss. */
static int step_make(Child& c, const std::vector<std::string>&) {
    const int rc = look(*c.in, *c.found);
    return rc == OPENPETE_PREP_MISS ? make(*c.in, *c.found) : rc;
}

/** @brief begin:MOD:VERSION - look up and claim a run's directory. */
static int step_begin(Child& c, const std::vector<std::string>&) {
    char why[OPENPETE_PREP_WHY_MAX];
    const int rc = look(*c.in, *c.found);
    c.run = openpete_prep_run_begin(c.in->get(), c.found->key, why);
    c.mod = c.in->mod;
    c.version = c.in->c.version;
    return rc;
}

/** @brief end - write the begun run's outputs and finish it. */
static int step_end(Child& c, const std::vector<std::string>&) {
    In now(c.mod, c.version);
    (void)fill(c.run, c.version);
    openpete_prep_run_finish(c.run, now.get(), nullptr, c.found);
    return c.found->state;
}

/** @brief refuse:MOD:VERSION - store a failure. */
static int step_refuse(Child& c, const std::vector<std::string>&) {
    look(*c.in, *c.found);
    return openpete_prep_failure_save(c.in->get(), c.found->key, "no such model");
}

/** @brief object:MOD:VERSION - claim a directory for an object copy. */
static int step_object(Child& c, const std::vector<std::string>&) {
    char dir[OPENPETE_PATH_MAX], why[OPENPETE_PREP_WHY_MAX];
    look(*c.in, *c.found);
    return openpete_prep_object_dir(c.in->get(), c.found->key, dir, why);
}

/** @brief remove:MOD - the delete control; 50 for its -1. */
static int step_remove(Child&, const std::vector<std::string>& w) {
    const int rc = openpete_prep_remove(s_root.c_str(), w[1].c_str(), "spyro-1");
    return rc < 0 ? 50 : rc;
}

/** @brief disc:FILE - look up a mod that reads a disc; 1 when the image was read. */
static int step_disc(Child& c, const std::vector<std::string>& w) {
    const std::string image = s_dir + "/" + w[1];
    int reads = 0;
    c.in->mod = "disc-mod";
    c.in->discs = {{"spyro-1", image.c_str(), nullptr}};
    openpete_prep_ctl_t ctl = {};
    ctl.user = &reads;
    ctl.progress = [](void* u, uint64_t, uint64_t) { *static_cast<int*>(u) = 1; };
    openpete_prep_lookup(c.in->get(), &ctl, c.found);
    return reads;
}

/** @brief arm:MODE:N - end the process, or fail, at the Nth file call from here. */
static int step_arm(Child&, const std::vector<std::string>& w) {
    static const std::map<std::string, Fault> k_modes = {{"die", Fault::Die}, {"half", Fault::Half}, {"fail", Fault::Fail}};
    s_fault = k_modes.at(w[1]);
    s_fault_at = std::atoi(w[2].c_str());
    s_calls = 0;
    return 0;
}

/** @brief disarm - end that; 1 when there were fewer calls than N. */
static int step_disarm(Child&, const std::vector<std::string>&) {
    s_fault = Fault::None;
    return s_calls < s_fault_at;
}

/** @brief ready - give the process id. */
static int step_ready(Child&, const std::vector<std::string>&) { return (int)openpete_process_id(); }

/** @brief wait:FILE - wait for a file of the run's directory. */
static int step_wait(Child&, const std::vector<std::string>& w) { return !await(w[1]); }

/** @brief Run a child's steps, a line for each: the step, its number and the generation it found. */
static int child(int n, char** steps) {
    static const std::map<std::string, Step> k_steps = {
        {"look", step_look},     {"verify", step_verify}, {"make", step_make},     {"begin", step_begin}, {"end", step_end},
        {"refuse", step_refuse}, {"object", step_object}, {"remove", step_remove}, {"disc", step_disc},   {"arm", step_arm},
        {"disarm", step_disarm}, {"ready", step_ready},   {"wait", step_wait},
    };
    Child c;
    for (int i = 0; i < n; i++) {
        std::vector<std::string> w = words(steps[i]);
        w.resize(3);
        In in(w[1], w[2].empty() ? 1 : std::atoll(w[2].c_str()));
        Found f;
        c.in = &in;
        c.found = &f;
        const int rc = k_steps.at(w[0])(c, w);
        if (s_fault != Fault::None) continue; /* a line is a file call too */
        std::printf("%s %d %s\n", w[0].c_str(), rc, f.dir[0] ? f.gen().c_str() : "-");
        std::fflush(stdout);
    }
    return 0;
}

/** A child process of this test. */
class Proc {
public:
    /** @brief Start a child on its steps. */
    explicit Proc(const std::string& steps) {
        char exe[OPENPETE_PATH_MAX];
        if (openpete_exe_path(exe, sizeof exe) != 0) std::exit(1);
        const std::string cmd = std::string(exe) + " " + s_dir + " do " + steps;
        pipe_ = popen(cmd.c_str(), "r");
    }
    ~Proc() { finish(); }
    Proc(const Proc&) = delete;
    Proc& operator=(const Proc&) = delete;
    /** @brief Read the next step's line: its number, with its generation in `gen`. -1 at the end. */
    int next() {
        char line[512], word[64], name[256];
        int rc = -1;
        while (pipe_ && std::fgets(line, sizeof line, pipe_))
            if (std::sscanf(line, "%63s %d %255s", word, &rc, name) == 3) {
                gen = name;
                return rc;
            }
        return -1;
    }
    /** @brief Wait for the child's end.
     * @return Its last step's number. */
    int finish() {
        int last = -1;
        for (int rc; pipe_ && (rc = next()) != -1;) last = rc;
        if (pipe_) pclose(pipe_);
        pipe_ = nullptr;
        return last;
    }
    std::string gen;

private:
    FILE* pipe_;
};

/** @brief End a process as the system would. */
static void kill_process(int pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, (DWORD)pid);
    TerminateProcess(h, 9);
    WaitForSingleObject(h, 10000);
    CloseHandle(h);
#else
    kill(pid, SIGKILL);
#endif
}

/** @brief The lanes' threads ask for the crash handler's stack, which this test does without. */
extern "C" void openpete_crash_thread_attach(void) {}

/* ---- checks ---- */

/** @brief Paths and patterns. */
static void check_paths() {
    const char* good[] = {"a", "a/b.c", ".hidden", "com10", "console", "a b/c", "\xC3\xA9", "a..b"};
    const char* bad[] = {"", "/a", "a/", "a//b", ".", "..", "a/../b", "a\\b", "c:x", "a*", "a?", "a\nb", "a.", "a ", "a./b",
                         "NUL", "nul.txt", "x/Com1.wav", "lpt9", "COM\xC2\xB9", "CONIN$", "aux .txt", "\xFF", "\xC0\xAF", "\xED\xA0\x80"};
    for (const char* p : good) check(openpete_prep_path_ok(p) == 1, std::string("a valid path: ") + p);
    for (const char* p : bad) check(openpete_prep_path_ok(p) == 0, std::string("a refused path: ") + p);
}

/** @brief What the key covers, and what it does not. */
static void check_key() {
    In in("key-mod");
    const std::string dir = in.dir, base = key_of(in);
    check(base.size() == 64 && key_of(in) == base, "a key is stable");
    in.c.version = 2;
    check(key_of(in) != base, "the version is in the key");
    in.c.version = 1;
    put(dir + "/src/inc/new.h", "1");
    const std::string with = key_of(in);
    check(with != base, "a header below src/ is in the default key");
    put(dir + "/src/.new.h.swp", "1");
    put(dir + "/data/x.txt", "1");
    check(key_of(in) == with, "an editor's file and a file outside src/ are not");
    in.object = dir + "/data/x.txt";
    check(key_of(in) != with, "an object that src/ did not make is in the key");
    in.object.clear();
    in.files = {"src/prepare/**", "data/*.wav", "opt/player.wav"};
    const std::string narrow = key_of(in);
    put(dir + "/src/main.c", "2");
    check(key_of(in) == narrow, "a file no pattern matches is not in the key");
    put(dir + "/data/a.wav", "1");
    const std::string wav = key_of(in);
    check(wav != narrow, "a pattern that starts to match changes the key");
    put(dir + "/opt/player.wav", "1");
    check(key_of(in) != wav, "a listed file that appears changes the key");
    Found f;
    uint8_t sha[32];
    look(in, f);
    check(openpete_prep_key_file(f.key, "data/a.wav", sha) == 1, "a covered file has a hash");
    check(openpete_prep_key_file(f.key, "data/none.wav", sha) == 0, "a declared absent file");
    check(openpete_prep_key_file(f.key, "src/prepare/x/y.h", sha) == 0, "** matches below its directory");
    check(openpete_prep_key_file(f.key, "data/x/a.wav", sha) == -1, "* stays within a name");
    check(openpete_prep_key_file(f.key, "src/main.c", sha) == -1, "an undeclared file");
    check(openpete_prep_key_file(f.key, "src/prepare/../main.c", sha) == -1, "a path that climbs out is undeclared");
    put(dir + "/data/.table.wav", "1");
    put(dir + "/data/b.wav~", "1");
    put(dir + "/data/.hidden/a.wav", "1");
    in.files = {"data/**"};
    Found g;
    look(in, g);
    check(openpete_prep_key_file(g.key, "data/a.wav", sha) == 1, "** covers a plain name");
    for (const char* rel : {"data/.table.wav", "data/b.wav~", "data/.hidden/a.wav", "data/.none", "a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q/r"})
        check(openpete_prep_key_file(g.key, rel, sha) == -2, std::string("no pattern covers ") + rel);
    put(dir + "/data/.own.c", "1");
    look(in, g);
    check(openpete_prep_key_file(g.key, "data/.own.c", sha) == 1, "a .c file counts whatever its name starts with");
    in.files = {"**"};
    put(dir + "/data/config.toml", "a = 1\n");
    const std::string unset = key_of(in);
    put(dir + "/config.toml", "a = 1\n");
    check(key_of(in) == unset, "a setting written to config.toml leaves the key of its files as it is");
    look(in, g);
    check(openpete_prep_key_file(g.key, "config.toml", sha) == -2, "no pattern covers config.toml");
    check(openpete_prep_key_file(g.key, "data/config.toml", sha) == 1, "one below a folder is a file as any other");
    for (const char* pattern : {"data/.table.wav", "data/*~", ".build/**", "config.toml"}) {
        in.files = {pattern};
        check(look(in, g) == OPENPETE_PREP_ERROR && std::strstr(g.why, "never an input"), std::string("a pattern that spells one is an error: ") + pattern);
    }
    in.files = {"../other/x"};
    check(look(in, f) == OPENPETE_PREP_ERROR && f.why[0], "a pattern that climbs out is an error");
    in.files.clear();
    const std::string plain = key_of(in);
    in.settings = {{"style", nullptr}};
    const std::string absent = key_of(in);
    in.settings = {{"style", ""}};
    const std::string empty = key_of(in);
    in.settings = {{"sty", "le"}};
    check(std::set<std::string>{plain, absent, empty, key_of(in)}.size() == 4, "an absent, an empty and another setting differ");
}

/** @brief Disc hashes: when an image is read, and what is remembered. */
static void check_discs() {
    const std::string image = s_dir + "/disc.bin", old = s_root + "/.discs";
    put(image, std::string(2352 * 3, 'x'));
    In in("disc-mod");
    in.discs = {{"spyro-1", image.c_str(), nullptr}, {"spyro-3", nullptr, nullptr}};
    Found f;
    check(look(in, f, OPENPETE_PREP_NO_DISC_READ) == OPENPETE_PREP_UNKNOWN, "an unknown image is not read when that is ruled out");
    check(look(in, f) == OPENPETE_PREP_MISS, "an image is hashed");
    uint32_t sectors = 0;
    char sha[65] = "";
    check(openpete_prep_key_disc(f.key, "spyro-1", &sectors, sha) == 1 && sectors == 3 && std::strlen(sha) == 64, "a disc's size and hash");
    check(openpete_prep_key_disc(f.key, "spyro-3", &sectors, sha) == 0, "an absent disc");
    check(openpete_prep_key_disc(f.key, "spyro-2", &sectors, sha) == -1, "an undeclared disc");
    const std::string one = openpete_prep_key_hex(f.key);
    check(look(in, f, OPENPETE_PREP_NO_DISC_READ) == OPENPETE_PREP_MISS, "a hashed image is known in memory");
    in.discs[0].sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    check(look(in, f, OPENPETE_PREP_NO_DISC_READ) == OPENPETE_PREP_MISS && one != openpete_prep_key_hex(f.key), "the library's hash is taken");
    check(Proc("disc:disc.bin").finish() == 0, "another process finds the stored hash");
    const fs::file_time_type was = fs::last_write_time(op_fs_path(image));
    fs::last_write_time(op_fs_path(image), was - std::chrono::hours(5));
    check(Proc("disc:disc.bin").finish() == 1, "an older modification time has the image hashed again");
    put(old, get(old).substr(0, 60));
    check(Proc("disc:disc.bin").finish() == 1, "a cut list of hashes is not used");
    check(Proc("disc:disc.bin").finish() == 0, "and is replaced");
    const std::string newer = sealed("openpete-prepared-discs 2", "x\n");
    put(old, newer);
    check(Proc("disc:disc.bin").finish() == 1 && get(old) == newer, "a newer version's list is neither used nor replaced");
    in.discs = {{"spyro-1", "/no/such/image.bin", nullptr}};
    check(look(in, f) == OPENPETE_PREP_ERROR && f.why[0], "an image that cannot be read is an error");
}

/** @brief A run, its result, and what makes a result unusable. */
static void check_results() {
    In in("res-mod");
    Found f, g;
    char why[OPENPETE_PREP_WHY_MAX];
    check(look(in, f) == OPENPETE_PREP_MISS && make(in, f) == OPENPETE_PREP_HIT && whole(f, 1), "a run gives a result");
    const std::string first = f.gen(), place = in.place();
    check(look(in, g) == OPENPETE_PREP_HIT && g.gen() == first && !std::strcmp(f.dir, g.dir), "and a lookup finds it");
    check(make(in, g) == OPENPETE_PREP_HIT && g.gen() != first && look(in, f) == OPENPETE_PREP_HIT && f.gen() == g.gen(), "the second run for a key wins");
    fs::remove(op_fs_path(std::string(f.dir) + "/b.bin"));
    check(look(in, f) == OPENPETE_PREP_HIT && f.gen() == first, "a result with a file missing is not one, and an older one serves");
    put(std::string(f.dir) + "/b.bin", "short");
    check(look(in, f) == OPENPETE_PREP_MISS, "a file of another size");
    make(in, f);
    std::string text = content(1, 1);
    text[70000] = '!';
    put(std::string(f.dir) + "/b.bin", text);
    check(look(in, g) == OPENPETE_PREP_HIT, "a changed byte is not seen without verify");
    check(Proc("verify:res-mod:1").finish() == OPENPETE_PREP_MISS, "and is with it");
    Found h;
    look(in, h);
    make(in, h);
    const std::string record = place + "/" + h.gen() + "/record", good = get(record);
    put(record, good.substr(0, good.size() / 2));
    check(look(in, f) == OPENPETE_PREP_HIT && f.gen() != h.gen(), "a cut record");
    std::string bad = good.substr(0, good.rfind("end "));
    bad = bad.substr(bad.find('\n') + 1);
    put(record, sealed("openpete-prepared 1", bad + std::string(64, 'a') + " 1 ../../../secret\n"));
    put(s_root + "/res-mod/secret", "x");
    check(look(in, f) == OPENPETE_PREP_HIT && f.gen() != h.gen(), "a record that names a file outside its result");
    put(record, sealed("openpete-prepared 2", bad));
    check(look(in, f) == OPENPETE_PREP_HIT && f.gen() != h.gen(), "a record from a newer version");
    put(record, good);
    check(look(in, f) == OPENPETE_PREP_HIT && f.gen() == h.gen(), "the same record, whole");

    look(in, f);
    openpete_prep_run_t* run = openpete_prep_run_begin(in.get(), f.key, why);
    const std::set<std::string> with = names(place);
    fill(run, 1);
    put(in.dir + "/src/main.c", "changed during the run");
    openpete_prep_run_finish(run, in.get(), nullptr, &g);
    check(g.state == OPENPETE_PREP_CHANGED && names(place).size() == with.size() - 1, "inputs that change during a run leave no result");

    look(in, f);
    run = openpete_prep_run_begin(in.get(), f.key, why);
    check(openpete_prep_remove(s_root.c_str(), "res-mod", "spyro-1") == 1, "nothing is deleted under a run");
    check(!openpete_prep_run_write(run, "Sfx/a.wav", "1", 1, why) && !openpete_prep_run_write(run, "Sfx/a.wav", "22", 2, why), "an output written twice");
    check(!openpete_prep_run_write(run, "none", nullptr, 0, why), "an empty output");
    openpete_prep_run_finish(run, in.get(), nullptr, &g);
    check(g.state == OPENPETE_PREP_HIT && get(std::string(g.dir) + "/Sfx/a.wav") == "22", "the second write stands");
    for (const char* rel : {"../x", "sfx/A.wav", "Sfx/a.wav/b", "sfx"}) {
        openpete_prep_found_free(&g);
        run = openpete_prep_run_begin(in.get(), f.key, why);
        openpete_prep_run_write(run, "Sfx/a.wav", "1", 1, why);
        check(openpete_prep_run_write(run, rel, "1", 1, why) == -2 && why[0], std::string("a refused output: ") + rel);
        openpete_prep_run_finish(run, in.get(), nullptr, &g);
        check(g.state == OPENPETE_PREP_ERROR, "a run with a refused output fails");
    }
    check(openpete_prep_remove(s_root.c_str(), "res-mod", "spyro-1") == 0, "the delete control");
    check(names(place) == std::set<std::string>{".lock"} && look(in, f) == OPENPETE_PREP_MISS, "leaves nothing");
    check(make(in, f) == OPENPETE_PREP_HIT, "and the next run works");
}

/** @brief Run a prepare step that writes two files.
 * @param in The inputs.
 * @param out Receives the outcome.
 * @param turned Write the second one first.
 * @param text The second one's content. */
static void make_two(In& in, Found& out, bool turned, const std::string& text) {
    char why[OPENPETE_PREP_WHY_MAX];
    look(in, out);
    openpete_prep_run_t* run = openpete_prep_run_begin(in.get(), out.key, why);
    openpete_prep_found_free(&out);
    if (!run) return;
    for (int i = 0; i < 2; i++) {
        if ((i == 1) != turned) openpete_prep_run_write(run, "b/2", text.data(), text.size(), why);
        else openpete_prep_run_write(run, "a/1", "one", 3, why);
    }
    openpete_prep_run_finish(run, in.get(), nullptr, &out);
}

/** @brief The digest stands on the files alone, and the outputs are listed. */
static void check_digest() {
    In in("digest-mod"), other("digest-mod", 2);
    Found f, g, h;
    make_two(in, f, false, "two");
    const std::string want = f.digest;
    check(f.state == OPENPETE_PREP_HIT && want.size() == 64 && f.output_count == 2 && std::string(f.outputs[0]) == "a/1" &&
          std::string(f.outputs[1]) == "b/2", "a result has a digest and lists its outputs in order");
    check(look(in, g) == OPENPETE_PREP_HIT && want == g.digest && g.output_count == 2, "a lookup gives the same");
    make_two(other, g, true, "two");
    check(key_of(in) != key_of(other) && want == g.digest, "the same files of other inputs, written in another order");
    make_two(other, h, false, "twO");
    check(h.digest[0] && want != h.digest, "one changed byte");
    make_two(other, h, false, "two!");
    check(h.digest[0] && want != h.digest, "a longer file");
    In none("digest-none");
    check(look(none, h) == OPENPETE_PREP_MISS && !h.digest[0] && h.output_count == 0, "no result has none");
}

/** @brief Remembered failures. */
static void check_failures() {
    In in("bad-mod");
    Found f, g;
    look(in, f);
    check(openpete_prep_failure_save(in.get(), f.key, "this disc\nhas no model") == 0, "a failure is stored");
    check(look(in, g) == OPENPETE_PREP_FAILED && !std::strcmp(g.why, "this disc\nhas no model"), "and remembered with its text");
    check(look(in, g, OPENPETE_PREP_RETRY) == OPENPETE_PREP_MISS, "a retry passes over it");
    in.engine = "1.1";
    check(look(in, g) == OPENPETE_PREP_MISS, "another engine version forgets it");
    in.engine = "1.0";
    in.c.version = 2;
    check(look(in, g) == OPENPETE_PREP_MISS, "it holds for its key alone");
    in.c.version = 1;
    look(in, g, OPENPETE_PREP_RETRY);
    check(make(in, g) == OPENPETE_PREP_HIT && !there(in.place() + "/" + std::string(openpete_prep_key_hex(g.key)).substr(0, 16) + ".failed"), "a result deletes it");
    openpete_prep_failure_save(in.get(), g.key, "x");
    check(look(in, f) == OPENPETE_PREP_HIT, "a result outranks it");
}

/** @brief The lookup thread. */
static void check_thread() {
    const std::string image = s_dir + "/big.bin";
    put(image, std::string(8u << 20, 'y'));
    In in("job-mod");
    Found f;
    look(in, f);
    make(in, f);
    openpete_prep_job_t* job;
    {
        In gone("job-mod");
        job = openpete_prep_lookup_start(gone.get(), 0);
    }
    while (!openpete_prep_lookup_done(job, nullptr, nullptr)) std::this_thread::yield();
    Found g;
    openpete_prep_lookup_finish(job, &g);
    check(g.state == OPENPETE_PREP_HIT && !std::strcmp(f.dir, g.dir), "a lookup on the thread outlives its inputs");
    in.discs = {{"spyro-1", image.c_str(), nullptr}};
    job = openpete_prep_lookup_start(in.get(), 0);
    openpete_prep_job_t* second = openpete_prep_lookup_start(in.get(), 0);
    openpete_prep_lookup_cancel(second);
    uint64_t done = 0, total = 0;
    while (!openpete_prep_lookup_done(job, &done, &total)) std::this_thread::yield();
    (void)openpete_prep_lookup_done(job, &done, &total);
    check(done == (8u << 20) && total == done, "it reports how far it is");
    while (!openpete_prep_lookup_done(second, nullptr, nullptr)) std::this_thread::yield();
    openpete_prep_found_free(&g);
    openpete_prep_lookup_finish(second, &g);
    check(g.state == OPENPETE_PREP_CANCELLED, "a cancelled lookup ends as cancelled");
    openpete_prep_lookup_finish(job, nullptr);
    job = openpete_prep_lookup_start(in.get(), 0);
    mod_prep_shutdown();
    openpete_prep_found_free(&g);
    openpete_prep_lookup_finish(job, &g);
    check(g.state == OPENPETE_PREP_MISS || g.state == OPENPETE_PREP_CANCELLED, "a shutdown ends every lookup");
}

/** @brief What a process deletes at its first use of a directory, and what it leaves. This process never opens it. */
static void check_clean() {
    const std::string place = In("new-mod").place(), b16(16, 'b'), outside = s_dir + "/outside";
    std::map<int, std::string> gen;
    Proc p("make:new-mod:1 make:new-mod:2 make:new-mod:3 make:new-mod:4 make:new-mod:5 object:new-mod:5 refuse:new-mod:6");
    for (int v = 1; v <= 5; v++) {
        p.next();
        gen[v] = p.gen;
    }
    p.finish();
    put(outside + "/keep.txt", "keep");
    put(place + "/readme.txt", "the player's");
    put(place + "/" + std::string(16, 'a') + "-1/record", sealed("openpete-prepared 2", "x\n"));
    put(place + "/" + b16 + "-1/files/part", "no record");
    put(place + "/" + std::string(16, 'c') + ".failed.tmp-1-1", "half");
    link_dir(outside, place + "/" + std::string(16, 'd') + "-1");
    link_dir(outside, place + "/" + b16 + "-1/files/link");
    /* The key of version 1 is the oldest and the one needed; 6 has a failure alone. */
    check(Proc("look:new-mod:1").finish() == OPENPETE_PREP_HIT, "the needed key is kept, however old");
    const std::set<std::string> left = names(place);
    check(left.count(gen[1]) && !left.count(gen[2]) && !left.count(gen[3]) && left.count(gen[4]) && left.count(gen[5]), "with the three used last");
    check(!left.count("obj-1") && !left.count(b16 + "-1") && !left.count(std::string(16, 'c') + ".failed.tmp-1-1"), "leftovers are deleted");
    check(!left.count(std::string(16, 'd') + "-1") && get(outside + "/keep.txt") == "keep", "a link goes, what it leads to stays");
    check(left.count("readme.txt") && left.count(std::string(16, 'a') + "-1"), "other files and a newer version's result stay");
    /* A lookup under a clock that was set back: the results of 4 and 5 are dated a day ahead. */
    const fs::file_time_type ahead = fs::file_time_type::clock::now() + std::chrono::hours(24);
    for (int v : {4, 5}) fs::last_write_time(op_fs_path(place + "/" + gen[v] + "/record"), ahead + std::chrono::hours(v));
    Proc("look:new-mod:1 make:new-mod:7 make:new-mod:8").finish();
    Proc("look:new-mod:8").finish();
    const std::set<std::string> after = names(place);
    check(after.count(gen[1]) && !after.count(gen[4]) && !after.count(gen[5]), "the last used stay under a clock that was set back");
    fs::create_directories(op_fs_path(outside + "/spyro-1/" + b16 + "-1"));
    link_dir(outside, s_root + "/link-mod");
    check(Proc("look:link-mod:1").finish() == OPENPETE_PREP_ERROR && there(outside + "/spyro-1/" + b16 + "-1"), "a mod's folder that is a link is not used");
    check(Proc("remove:link-mod").finish() == 50 && there(outside + "/spyro-1/" + b16 + "-1"), "nor deleted in");
}

/** @brief Several processes on one directory. */
static void check_processes() {
    const std::string place = In("two-mod").place();
    Proc a("look:two-mod:1 ready wait:go-1 make:two-mod:1"), b("look:two-mod:1 ready wait:go-1 make:two-mod:1");
    check(a.next() == OPENPETE_PREP_MISS && b.next() == OPENPETE_PREP_MISS && a.next() > 0 && b.next() > 0, "two processes start cold");
    put(s_dir + "/go-1", "");
    a.next();
    b.next();
    check(a.next() == OPENPETE_PREP_HIT && b.next() == OPENPETE_PREP_HIT, "and both end with a result");
    a.finish();
    b.finish();

    Proc writer("begin:two-mod:2 ready wait:go-2 end");
    writer.next();
    const int writer_pid = writer.next();
    check(writer_pid > 0 && Proc("look:two-mod:1").finish() == OPENPETE_PREP_HIT, "a third process looks while one writes");
    put(s_dir + "/go-2", "");
    writer.next();
    check(writer.next() == OPENPETE_PREP_HIT, "and does not delete what is being written");
    writer.finish();

    const std::string part = place + "/" + std::string(16, 'b') + "-1";
    Proc holder("look:two-mod:1 ready wait:never");
    check(holder.next() == OPENPETE_PREP_HIT, "a process holds a result");
    const std::string held = holder.gen;
    const int pid = holder.next();
    put(part + "/files/x", "x");
    Proc("make:two-mod:3 make:two-mod:4 make:two-mod:5").finish();
    check(Proc("look:two-mod:5").finish() == OPENPETE_PREP_HIT && there(place + "/" + held) && there(part), "nobody cleans while it lives");
    check(Proc("remove:two-mod").finish() == 1 && there(place + "/" + held), "the delete control says in use");
    kill_process(pid);
    holder.finish();
    check(Proc("look:two-mod:5").finish() == OPENPETE_PREP_HIT && !there(part), "a killed process holds nothing");
    check(Proc("remove:two-mod").finish() == 0 && names(place) == std::set<std::string>{".lock"}, "and the delete control works");

    intptr_t lock;
    In in("wait-mod");
    fs::create_directories(op_fs_path(in.place()));
    check(openpete_paths_lock((in.place() + "/.lock").c_str(), &lock) == 0, "a process that cleans");
    openpete_prep_ctl_t ctl = {};
    int polls = 0;
    ctl.user = &polls;
    ctl.cancelled = [](void* u) { return (int)(++*static_cast<int*>(u) > 6); };
    Found f;
    openpete_prep_lookup(in.get(), &ctl, &f);
    check(f.state == OPENPETE_PREP_CANCELLED && polls == 7, "a lookup waits for it and can be cancelled");
    Proc waiting("ready look:wait-mod:1 ready");
    waiting.next();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    put(in.place() + "/" + std::string(16, 'b') + "-1/files/x", "x");
    openpete_paths_unlock(lock);
    check(waiting.next() == OPENPETE_PREP_MISS, "and goes on once it is done");
    waiting.finish();
}

/** @brief A process that ends inside a run, and what the next one makes of the mark it left. */
static void check_unfinished() {
    In in("end-mod");
    const std::string mark = "/unfinished";
    Proc writer("begin:end-mod:1 ready wait:never");
    writer.next();
    const std::string gen = writer.gen == "-" ? std::string() : writer.gen;
    const int pid = writer.next();
    std::string part;
    for (const std::string& name : names(in.place()))
        if (name.size() > 17 && name[16] == '-') part = name;
    check(there(in.place() + "/" + part + mark), "a run is marked while it goes on");
    check(Proc("look:end-mod:1").finish() == OPENPETE_PREP_MISS && there(in.place() + "/" + part + mark), "a run whose process lives is no failure");
    kill_process(pid);
    writer.finish();
    Found f, g;
    check(look(in, f) == OPENPETE_PREP_FAILED && !std::strcmp(f.why, OPENPETE_PREP_STOPPED), "one whose process has ended is a remembered failure");
    check(!there(in.place() + "/" + part), "and its files are gone");
    in.c.version = 2;
    check(look(in, g) == OPENPETE_PREP_MISS, "other inputs are tried");
    in.c.version = 1;
    openpete_prep_failure_forget(in.get(), f.key);
    check(look(in, g) == OPENPETE_PREP_MISS, "a forgotten failure is tried again");
    check(make(in, g) == OPENPETE_PREP_HIT && !there(std::string(g.dir) + "/.." + mark), "a run that ended has no mark");

    char why[OPENPETE_PREP_WHY_MAX];
    in.c.version = 3;
    look(in, g);
    openpete_prep_run_t* run = openpete_prep_run_begin(in.get(), g.key, why);
    openpete_prep_run_unmark(run);
    check(names(in.place()).size() > 2 && !there(std::string(g.dir) + mark), "an abandoned run has none either");
    openpete_prep_run_drop(run);

    /* The process can end while a run is cleaned up or checked, which is no crash of the mod. */
    Found h;
    run = openpete_prep_run_begin(in.get(), g.key, why);
    std::string at;
    for (const std::string& name : names(in.place()))
        if (there(in.place() + "/" + name + mark)) at = in.place() + "/" + name;
    for (int i = 0; i < 20; i++) put(at + "/other-" + std::to_string(i), "x");
    s_first_removed.clear();
    openpete_prep_run_drop(run);
    check(!at.empty() && s_first_removed == at + mark && !there(at), "a dropped run loses its mark before its files");
    struct Watch { std::string mark; int asked, marked; } watch = {at + mark, 0, 0};
    openpete_prep_ctl_t ctl = {};
    ctl.user = &watch;
    ctl.cancelled = [](void* u) {
        Watch* const w = static_cast<Watch*>(u);
        w->asked++;
        w->marked += there(w->mark);
        return 0;
    };
    run = openpete_prep_run_begin(in.get(), g.key, why);
    check(there(watch.mark), "the next run has the same place");
    (void)fill(run, 3);
    openpete_prep_run_finish(run, in.get(), &ctl, &h);
    check(h.state == OPENPETE_PREP_HIT && watch.asked > 0 && watch.marked == 0, "a run has no mark while its inputs are read again");

    in.c.version = 4;
    look(in, g);
    run = openpete_prep_run_begin(in.get(), g.key, why);
    check(openpete_prep_run_write(run, "Tex/a.png", "x", 1, why) == 0 && openpete_prep_run_write(run, "tex/a.png", "x", 1, why) == -2,
          "a name that differs in case alone is told from a failed write");
    openpete_prep_run_drop(run);
}

/** @brief End, or fail, a writing process at every file call of a run, and look at what the next one finds. */
static void check_every_step(const char* mode) {
    int hits = 0, misses = 0, bad = 0, n = 1;
    for (; n < 400; n++) {
        const std::string mod = std::string(mode) + "-" + std::to_string(n);
        const int done = Proc("arm:" + std::string(mode) + ":" + std::to_string(n) + " make:" + mod + ":1 disarm").finish();
        const int found = Proc("verify:" + mod + ":1").finish();
        const std::string place = In(mod).place();
        size_t gens = 0;
        for (const std::string& name : names(place)) gens += name.size() > 17 && name[16] == '-';
        if (found == OPENPETE_PREP_HIT && gens == 1) hits++;
        else if ((found == OPENPETE_PREP_MISS || (found == OPENPETE_PREP_FAILED && std::string(mode) != "fail")) && gens == 0) misses++;
        else bad++;
        if (done == 1) break; /* fewer calls than n: the run was whole */
    }
    check(bad == 0, std::string(mode) + ": the next process finds a whole result or none");
    check(misses >= 10 && hits >= 1 && n < 400, std::string(mode) + ": the steps were reached");
    std::printf("%s: %d file calls, %d runs left nothing, %d a whole result\n", mode, n - 1, misses, hits);
}

/** @brief Folders that cannot be written, and long paths. */
static void check_folders() {
    const std::string keep = s_root;
    In in("full-mod");
    Found f, g;
    look(in, g);
    s_root = s_dir + "/a-file";
    put(s_root, "not a folder");
    check(look(in, f) == OPENPETE_PREP_ERROR && f.why[0], "a store that is no folder is an error");
    char why[OPENPETE_PREP_WHY_MAX];
    check(!openpete_prep_run_begin(in.get(), g.key, why) && why[0], "and takes no run");
#ifndef _WIN32
    s_root = s_dir + "/read-only";
    In sealed_in("ro-mod");
    look(sealed_in, f);
    make(sealed_in, f);
    for (const auto& e : fs::recursive_directory_iterator(op_fs_path(s_root)))
        fs::permissions(e.path(), e.is_directory() ? fs::perms(0555) : fs::perms(0444));
    fs::permissions(op_fs_path(s_root), fs::perms(0555));
    if (getuid() != 0) {
        check(look(sealed_in, f) == OPENPETE_PREP_HIT, "a stored result of a folder that cannot be written serves");
        openpete_prep_run_t* run = openpete_prep_run_begin(sealed_in.get(), f.key, why);
        check(!run && why[0], "which takes no run");
        In fresh("other-mod");
        check(look(fresh, g) == OPENPETE_PREP_ERROR && g.why[0], "nor another mod");
    }
    for (const auto& e : fs::recursive_directory_iterator(op_fs_path(s_root), fs::directory_options::skip_permission_denied))
        if (e.is_directory()) fs::permissions(e.path(), fs::perms(0755));
    fs::permissions(op_fs_path(s_root), fs::perms(0755));
#endif
    s_root = keep;
    /* About 300 characters: Windows takes it only where long paths are enabled. */
    std::string rel;
    for (int i = 0; i < 10; i++) rel += std::string(24, (char)('a' + i)) + "/";
    look(in, f);
    openpete_prep_run_t* run = openpete_prep_run_begin(in.get(), f.key, why);
    const int rc = openpete_prep_run_write(run, (rel + "end").c_str(), "1", 1, why);
    openpete_prep_run_finish(run, in.get(), nullptr, &g);
    std::printf("a path of %zu characters: %s\n", in.place().size() + 27 + rel.size() + 3, rc == 0 ? "stored" : why);
    check(rc == 0 ? g.state == OPENPETE_PREP_HIT && get(std::string(g.dir) + "/" + rel + "end") == "1" : g.state == OPENPETE_PREP_ERROR && why[0],
          "a long path is stored or refused with a reason");
#ifndef _WIN32
    check(rc == 0, "and stored here");
#endif
    check(openpete_prep_remove(s_root.c_str(), "full-mod", "spyro-1") == 0, "and deleted");
}

/** @brief The sizes add up by mod and game, and count neither links nor what holds nothing. */
static void check_sizes() {
    using Sizes = std::map<std::string, uint64_t>;
    const std::string root = s_dir + "/sizes";
    const auto count = [](const std::string& dir) {
        Sizes got;
        openpete_prep_sizes(dir.c_str(), [](void* user, const char* mod, const char* game, uint64_t bytes) {
            (*static_cast<Sizes*>(user))[std::string(mod) + "/" + game] += bytes;
        }, &got);
        return got;
    };
    check(count(root).empty(), "a store that is not there holds nothing");
    put(root + "/a-mod/spyro-1/one/deep/er.bin", std::string(1000, 'x'));
    put(root + "/a-mod/spyro-1/two/b.bin", std::string(24, 'x'));
    put(root + "/a-mod/spyro-2/one/c.bin", std::string(7, 'x'));
    put(root + "/b-mod/spyro-1/.lock", "");
    put(root + "/stray.bin", std::string(50, 'x'));
    const Sizes want = {{"a-mod/spyro-1", 1024}, {"a-mod/spyro-2", 7}};
    check(count(root) == want, "sizes by mod and game");
#ifndef _WIN32
    std::error_code ec;
    fs::create_directory_symlink(op_fs_path(root + "/a-mod/spyro-1"), op_fs_path(root + "/a-mod/spyro-2/link"), ec);
    fs::create_directory_symlink(op_fs_path(root + "/a-mod"), op_fs_path(root + "/c-mod"), ec);
    fs::create_symlink(op_fs_path(root + "/a-mod/spyro-1/two/b.bin"), op_fs_path(root + "/a-mod/spyro-2/one/link.bin"), ec);
    check(!ec && count(root) == want, "a link adds nothing");
#endif
}

/** @brief A copy of a mod's object that cannot be deleted, as one that is loaded on Windows, is no result that stays: Delete succeeds, the sizes leave it out, and a later clean takes it. */
static void check_loaded_copy() {
    const std::string place = s_root + "/held-mod/spyro-1", copy = place + "/obj-1";
    const auto remove = [] { return openpete_prep_remove(s_root.c_str(), "held-mod", "spyro-1"); };
    put(place + "/.lock", "");
    put(place + "/" + std::string(16, 'a') + "-1/files/a.bin", "1");
    put(copy + "/held-mod.so", "code");
#ifdef _WIN32
    const HANDLE h = CreateFileW(op_fs_path(copy + "/held-mod.so").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool held = h != INVALID_HANDLE_VALUE;
#else
    fs::permissions(op_fs_path(copy), fs::perms(0555));
    const bool held = getuid() != 0;
#endif
    check(remove() == 0, "Delete beside a loaded copy of the mod's object");
    if (held) check(names(place) == std::set<std::string>{".lock", "obj-1"}, "leaves the copy alone");
    uint64_t sum = 0;
    openpete_prep_sizes(s_root.c_str(), [](void* user, const char* mod, const char*, uint64_t bytes) {
        if (!std::strcmp(mod, "held-mod")) *static_cast<uint64_t*>(user) += bytes;
    }, &sum);
    check(sum == 0, "whose size is not shown");
#ifdef _WIN32
    CloseHandle(h);
#else
    if (held) fs::permissions(op_fs_path(copy), fs::perms(0755));
#endif
    check(remove() == 0 && names(place) == std::set<std::string>{".lock"}, "and a later clean takes it");
}

/** @brief Run the checks, or a child's steps. */
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    s_dir = op_fs_text(fs::absolute(op_fs_path(argv[1])));
    const bool is_child = argc > 2 && !std::strcmp(argv[2], "do");
    if (!is_child) s_dir += "/run-" + std::to_string(openpete_process_id()) + "-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count() % 1000000007);
    s_root = s_dir + "/Pr\xC3\xA9par\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC";
    if (is_child) return child(argc - 3, argv + 3);
    put(s_dir + "/mods/src-mod/src/main.c", "1");
    put(s_dir + "/mods/src-mod/src/prepare/gen.c", "1");
    check_paths();
    check_key();
    check_known_files();
    check_discs();
    check_results();
    check_digest();
    check_failures();
    check_clean();
    check_sizes();
    check_loaded_copy();
    check_processes();
    check_unfinished();
    check_every_step("die");
    check_every_step("half");
    check_every_step("fail");
    check_folders();
    check_thread();
    if (argc < 3) check(op_remove_tree(s_dir.c_str()) == 0, "the scratch directory goes");
    std::printf("%d passed, %d failed%s%s\n", s_passed, s_failed, argc < 3 ? "" : ", kept in ", argc < 3 ? "" : s_dir.c_str());
    return s_failed ? 1 : 0;
}
