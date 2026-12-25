/* tools/reference/ares/host.cpp - runs ares's PlayStation core headless and records an oracle golden.
 *
 * Built by tools/reference/build.sh against an ares checkout carrying
 * ares.patch, whose hooks (ares::PlayStation::ref*) drive the recorder. No
 * window, no audio, no memory card: BIOS, one disc and a DualShock at rest in
 * port 1. Guest TTY output goes to stdout. */
#include <ares/ares.hpp>
#include <nall/vfs/cdrom.hpp>
#undef register
#include <ps1/ps1.hpp>

#include "../recorder.hpp"

#ifndef ORACLE_REFERENCE_ID
#error "tools/reference/build.sh passes ORACLE_REFERENCE_ID"
#endif

namespace ares::PlayStation {
extern u8    refPCBits[];
extern void (*refPCHook)(u32 pc);
extern void (*refStepHook)(u32 pc);
extern u64   refCycles;
extern void (*refVblankHook)();
extern void (*refGTEHook)(u32 instruction, bool after);
extern void (*refGTEWriteHook)(bool control, u32 reg, u32 data);
extern u32   refStoreWord;
extern void (*refStoreHook)();
extern void (*refDriveCommandHook)(u32 pc, u8 command, const u8* parameters, u32 count);
extern void (*refDriveInterruptHook)(u32 kind, const u8* response, u32 count);
extern void (*refDriveReadHook)(u32 pc, u32 offset, u8 value);
extern void (*refPadHook)(u32 port, u8 command);
auto load(Node::System& node, string name) -> bool;
auto option(string name, string value) -> bool;
}

namespace core = ares::PlayStation;

static oracle::Recorder* s_recorder;

/** @brief Return the CPU's clock: cycles since power-on, those not yet given to the devices included.
 * @return The cycle count. */
static uint64_t now() { return core::refCycles + core::cpu.accruedCycles; }

/** @brief Return the guest registers as the next instruction reads them.
 * @return 32 words. */
static const uint32_t* registers() { return reinterpret_cast<const uint32_t*>(&core::cpu.ipu.r[0]); }

/** @brief Read the GTE's registers as MFC2 and CFC2 return them.
 *
 * LZCR is computed from LZCS: it is that register's leading-bit count.
 * @param view Receives 32 data, then 32 control registers. */
static void gteView(uint32_t* view) {
    for (u32 i = 0; i < 32; i++) {
        view[i] = core::cpu.gte.getDataRegister(i);
        view[32 + i] = core::cpu.gte.getControlRegister(i);
    }
    const uint32_t bits = view[30] >> 31 ? ~view[30] : view[30];
    view[31] = bits ? static_cast<uint32_t>(__builtin_clz(bits)) : 32u;
}

/* The CPU's queued stores, applied to RAM while the recorder reads it and
 * taken back after, so recording does not change the bus timing. */
class QueuedStores {
public:
    /** @brief Apply every queued main-RAM store, oldest first. */
    QueuedStores() {
        auto& queue = core::cpu.writeQueue;
        for (u32 k = 0; k < queue.count; k++) {
            const auto& e = queue.entries[(queue.head + k) & 3];
            if (e.address > 0x7fffff) continue;
            const uint32_t at = e.address & 0x1ffffc;
            uint32_t old;
            memcpy(&old, core::cpu.ram.data + at, 4);
            saved_[count_++] = {at, old};
            apply(e);
        }
    }
    /** @brief Put the words back, newest first. */
    ~QueuedStores() {
        while (count_--) memcpy(core::cpu.ram.data + saved_[count_].at, &saved_[count_].old, 4);
    }
    QueuedStores(const QueuedStores&) = delete;
    QueuedStores& operator=(const QueuedStores&) = delete;

private:
    /** @brief Write one queue entry to RAM: a byte, a halfword, or a word's enabled lanes.
     * @param e The entry. */
    template <typename Entry>
    static void apply(const Entry& e) {
        if (e.size == 1) {
            core::cpu.ram.write<core::Byte>(e.address, e.data);
        } else if (e.size == 2) {
            core::cpu.ram.write<core::Half>(e.address, e.data);
        } else {
            for (u32 b = 0; b < 4; b++)
                if (e.lanes >> b & 1) core::cpu.ram.write<core::Byte>((e.address & ~3u) + b, e.data >> b * 8);
        }
    }
    struct Saved {
        uint32_t at, old;
    };
    Saved saved_[4];
    int   count_ = 0;
};

/** @brief Pass an armed instruction to the recorder.
 * @param pc The instruction's address. */
static void onExec(u32 pc) {
    QueuedStores applied;
    if (s_recorder->entersGame(pc)) {
        uint32_t view[64];
        gteView(view);
        view[31] = 0; /* so the game's first command counts LZCR written, as the port's row does */
        s_recorder->enterGame(view);
    }
    s_recorder->exec({pc, registers(), now(), static_cast<uint32_t>(core::gpu.io.vcounter)});
}

/** @brief Pass a GTE command's registers to the recorder, once they are known on both sides of it.
 * @param instruction The COP2 instruction word.
 * @param after False before the command runs, true after. */
static void onGte(u32 instruction, bool after) {
    static uint32_t before[64];
    uint32_t view[64];
    gteView(after ? view : before);
    if (after) s_recorder->gteCommand(instruction, before, view);
}

/** @brief Set the device hooks the recipe asks for.
 * @param c The recording options. */
static void connectDevices(const oracle::Config& c) {
    if (c.handlerWord) {
        core::refStoreHook = [] { s_recorder->storedWord(); };
        core::refStoreWord = c.handlerWord;
    }
    if (c.padCommands) core::refPadHook = [](u32 port, u8 command) { s_recorder->padCommand(port, command); };
    if (!c.driveEvents) return;
    core::refDriveCommandHook = [](u32 pc, u8 command, const u8* bytes, u32 count) { s_recorder->driveCommand(pc, command, bytes, count); };
    core::refDriveInterruptHook = [](u32 kind, const u8* bytes, u32 count) { s_recorder->driveInterrupt(kind, bytes, count); };
    if (c.driveReadsFrom) core::refDriveReadHook = [](u32 pc, u32 offset, u8 value) { s_recorder->driveRead(pc, offset, value); };
}

/** @brief Set the core's hooks to drive the recorder.
 * @param c The recording options. */
static void connectHooks(const oracle::Config& c) {
    connectDevices(c);
    core::refPCHook = onExec;
    core::refVblankHook = [] { s_recorder->vblank(core::refCycles); };
    core::refGTEHook = onGte;
    core::refGTEWriteHook = [](bool control, u32 reg, u32 data) { s_recorder->gteWrite(reg + (control ? 32 : 0), data); };
    if (!s_recorder->wantsSteps()) return;
    s_recorder->positions.exceptionPc = [] { return static_cast<uint32_t>(core::cpu.scc.epc); };
    s_recorder->positions.exceptionCode = [] { return static_cast<uint32_t>(core::cpu.scc.cause.exceptionCode); };
    s_recorder->positions.vblankPending = [] { return bool(core::interrupt.vblank.stat & core::interrupt.vblank.mask); };
    core::refStepHook = [](u32 pc) { s_recorder->step({pc, registers(), now(), 0}); };
}

/* ares's platform: serves the BIOS and the disc, drains the audio, prints guest TTY. */
struct Host : ares::Platform {
    std::shared_ptr<vfs::directory> system = std::make_shared<vfs::directory>(), game = std::make_shared<vfs::directory>();

    /** @brief Return the files of a node.
     * @param node The system or the disc.
     * @return Its directory. */
    auto pak(ares::Node::Object node) -> std::shared_ptr<vfs::directory> override {
        if (node->name() == "PlayStation") return system;
        if (node->name() == "PlayStation Disc") return game;
        return {};
    }
    /** @brief Print the guest's TTY messages.
     * @param node The tracer.
     * @param message The text. */
    auto log(ares::Node::Debugger::Tracer::Tracer node, string_view message) -> void override {
        if (node->name() == "Message") fwrite(message.data(), 1, message.size(), stdout);
    }
    /** @brief Drop the samples a stream holds.
     * @param stream The stream. */
    auto audio(ares::Node::Audio::Stream stream) -> void override {
        f64 samples[8];
        while (stream->pending()) stream->read(samples);
    }
};

/* The command line: the machine's files and the recorder's options. */
struct Options {
    std::string    bios, disc;
    uint32_t       vblankLimit = 0;
    oracle::Config record;
};

/** @brief Parse a KIND:HEX option value.
 * @param value The text.
 * @return The place, its PC as a RAM offset. */
static oracle::Place place(const std::string& value) {
    const size_t colon = value.find(':');
    if (colon == std::string::npos) throw std::runtime_error("expected KIND:PC, got " + value);
    return {oracle::ramOffset(static_cast<uint32_t>(std::stoul(value.substr(colon + 1), nullptr, 0))), value.substr(0, colon)};
}

/** @brief Parse the command line, whose recording options are a recipe's CAPTURE_ARGS.
 * @param argc Argument count.
 * @param argv Arguments.
 * @return The options. */
static Options parse(int argc, char** argv) {
    Options o;
    oracle::Config& c = o.record;
    const auto pcOption = [&](const std::string& name) -> uint32_t* {
        if (name == "--anchor-pc") return &c.anchor;
        if (name == "--entry-pc") return &c.entry;
        if (name == "--vsync-pc") return &c.vsync;
        if (name == "--cd-read-pc") return &c.cdRead;
        if (name == "--srand-pc") return &c.srand;
        if (name == "--cd-read-cb-slot") return &c.cdReadCallback;
        if (name == "--cdsync-pc") return &c.cdSync;
        if (name == "--spuxfer-pc") return &c.spuTransfer;
        if (name == "--sio0-word") return &c.handlerWord;
        return nullptr;
    };
    const auto textOption = [&](const std::string& name) -> std::string* {
        if (name == "--bios") return &o.bios;
        if (name == "--disc") return &o.disc;
        if (name == "--out") return &c.out;
        if (name == "--regions") return &c.regions;
        if (name == "--library-spans") return &c.librarySpans;
        if (name == "--self-entries") return &c.selfEntries;
        return nullptr;
    };
    bool noCard = false; /* no card is ever in a slot, which a recipe may say */
    const auto flagOption = [&](const std::string& name) -> bool* {
        if (name == "--vblpos") return &c.vblankPositions;
        if (name == "--cd-irq") return &c.driveEvents;
        if (name == "--pad-cmds") return &c.padCommands;
        if (name == "--event-table") return &c.eventTable;
        if (name == "--no-card") return &noCard;
        return nullptr;
    };
    for (int i = 1; i < argc; i++) {
        const std::string name = argv[i];
        if (bool* flag = flagOption(name)) {
            *flag = true;
            continue;
        }
        if (++i == argc) throw std::runtime_error(name + " needs a value");
        const std::string value = argv[i];
        if (uint32_t* pc = pcOption(name)) *pc = oracle::ramOffset(static_cast<uint32_t>(std::stoul(value, nullptr, 0)));
        else if (std::string* text = textOption(name)) *text = value;
        else if (name == "--records") c.records = static_cast<uint32_t>(std::stoul(value));
        else if (name == "--vblank-limit") o.vblankLimit = static_cast<uint32_t>(std::stoul(value));
        else if (name == "--cd-read-pc-min") c.driveReadsFrom = static_cast<uint32_t>(std::stoul(value, nullptr, 0));
        else if (name == "--memory") {
            unsigned low, high;
            if (sscanf(value.c_str(), "%x:%x", &low, &high) != 2) throw std::runtime_error("expected LOW:HIGH, got " + value);
            c.memory.push_back({oracle::ramOffset(low), oracle::ramOffset(high)});
        }
        else if (name == "--vsync-cb-pc") c.vsyncCallbacks.push_back({oracle::ramOffset(static_cast<uint32_t>(std::stoul(value, nullptr, 0))), ""});
        else if (name == "--spuq") c.spuCalls.push_back(place(value));
        else if (name == "--spureg") c.spuRegisters.push_back(place(value));
        else if (name == "--vsync-query-skip") {
            if (sscanf(value.c_str(), "%x:%x", &c.skipLow, &c.skipHigh) != 2) throw std::runtime_error("expected LOW:HIGH, got " + value);
        } else throw std::runtime_error("unknown option " + name);
    }
    if (o.bios.empty() || o.disc.empty() || c.out.empty() || c.regions.empty() || !c.anchor || !c.entry || !c.vsync || !c.cdRead || !c.srand ||
        !c.records)
        throw std::runtime_error("--bios --disc --out --regions --records and the anchor, entry, vsync, cd-read and srand PCs are required");
    if (!o.vblankLimit) o.vblankLimit = 4 * c.records + 4000;
    return o;
}

/** @brief Build the console: an NTSC-U machine with the BIOS shell skipped, the disc in and a DualShock in port 1.
 * @param host The platform.
 * @param o The options.
 * @return The powered console. */
static ares::Node::System powerOn(Host& host, const Options& o) {
    const auto bios = file::read(o.bios.c_str());
    if (bios.size() != 524288) throw std::runtime_error("the BIOS image is not 512 KB: " + o.bios);
    host.system->append("bios.rom", std::span<const u8>{bios.data(), bios.size()});
    const auto disc = vfs::cdrom::open(string{o.disc.c_str()});
    if (!disc) throw std::runtime_error("cannot open the disc " + o.disc);
    host.game->append("cd.rom", disc);
    host.game->setAttribute("title", "disc");
    host.game->setAttribute("region", "NTSC-U");
    host.game->setAttribute("audio", false);
    ares::Node::System root;
    if (!core::load(root, "[Sony] PlayStation (NTSC-U)")) throw std::runtime_error("the core did not load");
    const auto tray = root->find<ares::Node::Port>("PlayStation/Disc Tray");
    const auto pad = root->find<ares::Node::Port>("Controller Port 1");
    const auto fast = root->find<ares::Node::Setting::Boolean>("Fast Boot");
    if (!tray || !pad || !fast) throw std::runtime_error("the core lacks a disc tray, controller port or fast-boot setting");
    tray->allocate();
    tray->connect();
    pad->allocate("DualShock");
    pad->connect();
    fast->setValue(true);
    root->power(false);
    return root;
}

/** @brief Capture one golden.
 * @param argc Argument count.
 * @param argv Arguments (parse()); `--id` alone prints the compiled-in reference id.
 * @return 0 when every record was captured, 1 on an error, 2 when the VBLANK limit came first. */
int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "--id")) {
        puts(ORACLE_REFERENCE_ID);
        return 0;
    }
    static Host host;
    int status = 1;
    try {
        Options o = parse(argc, argv);
        o.record.referenceId = ORACLE_REFERENCE_ID;
        ares::platform = &host;
        const auto root = powerOn(host, o);
        static oracle::Recorder recorder(o.record, core::cpu.ram.data,
                                         [](uint32_t offset) { core::refPCBits[offset >> 5] |= 1 << (offset >> 2 & 7); });
        s_recorder = &recorder;
        connectHooks(o.record);
        uint32_t vblanks = 0;
        for (; vblanks < o.vblankLimit && !recorder.done(); vblanks++) root->run();
        recorder.finish();
        fprintf(stderr, "[reference] records=%u wanted=%u vblanks=%u id=%s\n", recorder.records(), o.record.records, vblanks, ORACLE_REFERENCE_ID);
        status = recorder.done() ? 0 : 2;
    } catch (const std::exception& e) {
        fprintf(stderr, "[reference] %s\n", e.what());
    }
    fflush(stdout);
    _Exit(status); /* the core's threads and nodes are not torn down */
}
