/* tools/reference/recorder.hpp - writes an oracle golden from an emulator's hooks.
 *
 * A golden is `<out>` (a PSXTRACE file: one hash per gameplay region at every
 * hit of the anchor PC) and the sidecars beside it that hold the reference's
 * schedule: `.vsync`, `.loads`, `.srand`, `.gte`, `.spuq`, `.spureg`,
 * `.vblpos`, `.cdsync`, `.spuxfer`, `.cdirq`, `.padcmd`, `.sio0`, `.evcb` and `.mem`.
 * docs/src/developer/psx-oracle.md describes each format;
 * core/diag/psxtrace_schedule.c, psxtrace_events.c and psxtrace_memory.c there,
 * and core/psx/cdrom_mmio.c read them.
 *
 * Nothing here names an emulator. A host calls exec() before the instruction
 * at every armed PC, step() before every instruction when wantsSteps(),
 * vblank() when VBLANK is raised, gteWrite()/gteCommand() around COP2 work,
 * and drive(), padCommand() and stored() at the devices' events. The guest state a host passes must be what the instruction sees:
 * stores that precede it applied to RAM, loads that precede it in the
 * registers. Ticks are CPU cycles since power-on. */
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace oracle {

constexpr uint64_t kFnvBasis = 0xCBF29CE484222325ull;
constexpr uint64_t kFnvPrime = 0x100000001B3ull;
constexpr uint32_t kRamSize  = 0x200000u;
constexpr uint32_t kRamMask  = kRamSize - 1u;
constexpr uint32_t kKseg0    = 0x80000000u;

/* An instruction address, the event kind the recipe gives it and the rows it produced. */
struct Place {
    uint32_t    pc;
    std::string kind;
    uint32_t    rows = 0;
};

/* A piece of main RAM, its ends word-aligned RAM offsets, the upper one not in it. */
struct Span {
    uint32_t low, high;
};

/* What to record: the recipe's capture options. PCs are main-RAM offsets. */
struct Config {
    std::string        out, regions, referenceId, librarySpans, selfEntries;
    uint32_t           anchor = 0, entry = 0, records = 0;
    uint32_t           vsync = 0, cdRead = 0, srand = 0, skipLow = 0, skipHigh = 0;
    uint32_t           cdReadCallback = 0, cdSync = 0; /* the slot of CdRead's callback; CdSync. 0: not recorded */
    uint32_t           spuTransfer = 0;                /* SpuIsTransferCompleted. 0: not recorded */
    uint32_t           handlerWord = 0;                /* the word the kernel's pad and card handler stores each VBLANK it runs */
    uint32_t           driveReadsFrom = 0;             /* the lowest PC (KSEG0) whose drive register reads are written */
    bool               driveEvents = false, padCommands = false;
    bool               eventTable = false; /* the kernel's event table at the game's first instruction */
    bool               cardCommands = false;                     /* every sector a memory card is asked for */
    uint32_t           cardActive = 0;                           /* the byte the kernel sets while a card transfer runs */
    uint32_t           watchWord = 0;                            /* a word whose every store is written */
    std::vector<Place> counterReads;                             /* the loads of root counter 2 whose value is written */
    std::string        dumpFile;                                 /* guest RAM as dumpRecord hashes it; empty: not written, and no part of a golden */
    uint32_t           dumpRecord = 0;
    std::vector<Place> spuCalls, spuRegisters;
    std::vector<Place> vsyncCallbacks; /* the functions that register a VSync callback */
    std::vector<Span>  memory; /* the pieces of RAM one hash per record covers */
    bool               vblankPositions = false;
};

/* The guest at one instruction. */
struct Guest {
    uint32_t        pc;
    const uint32_t* r;
    uint64_t        tick;
    uint32_t        line;
};

/** @brief Return the main-RAM offset of a KUSEG or KSEG0 address.
 * @param address The address.
 * @return Its offset, below 2 MB. */
inline uint32_t ramOffset(uint32_t address) { return address & kRamMask; }

/** @brief Return the address a load or store instruction names.
 * @param instruction The instruction word.
 * @param r The guest registers.
 * @return Base register plus signed offset. */
inline uint32_t memoryAddress(uint32_t instruction, const uint32_t* r) {
    return r[instruction >> 21 & 31] + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(instruction)));
}

/** @brief Report whether an address lies in main RAM through KUSEG or KSEG0 (or its KSEG1 mirror).
 * @param address The address.
 * @return True below 8 MB of the physical map. */
inline bool isMainRam(uint32_t address) { return (address & 0x1F800000u) == 0; }

/* An output file that fails loudly: a golden missing a row is worse than none. */
class Output {
public:
    /** @brief Create the file at a path, replacing one already there.
     * @param path The path. */
    void open(const std::string& path) {
        file_ = fopen(path.c_str(), "wb");
        if (!file_) throw std::runtime_error("cannot create " + path);
    }
    /** @brief Report whether the file is open.
     * @return True between open() and close(). */
    bool on() const { return file_ != nullptr; }
    /** @brief Write printf-formatted text.
     * @param format The format, followed by its arguments. */
    template <typename... Args>
    void print(const char* format, Args... args) { check(fprintf(file_, format, args...) >= 0); }
    /** @brief Write one value's bytes (the host is little-endian, as the format is).
     * @param value The value. */
    template <typename T>
    void put(T value) { bytes(&value, sizeof(value)); }
    /** @brief Write a run of bytes.
     * @param data The bytes.
     * @param size Their count. */
    void bytes(const void* data, size_t size) { check(fwrite(data, 1, size, file_) == size); }
    /** @brief Return the write position.
     * @return The offset from the file's start. */
    long tell() const { return ftell(file_); }
    /** @brief Move the write position.
     * @param offset The offset from the file's start. */
    void seek(long offset) { check(fseek(file_, offset, SEEK_SET) == 0); }
    /** @brief Flush and close the file, if open. */
    void close() {
        if (!file_) return;
        FILE* f = std::exchange(file_, nullptr);
        check(fclose(f) == 0);
    }

private:
    /** @brief Stop the capture on a failed write.
     * @param ok Whether the write succeeded. */
    static void check(bool ok) {
        if (!ok) throw std::runtime_error("write failed");
    }
    FILE* file_ = nullptr;
};

/* One hashed region, as tools/gen_state_regions.py --out-flat prints it. */
struct Region {
    std::string          kind, name;
    uint32_t             start = 0, length = 0, aux = 0, elementSize = 0;
    bool                 maskPerElement = false;
    std::vector<uint8_t> mask; /* 1 per byte left out of the hash; empty when none */
};

/* The gameplay regions of one game and their hashes over guest RAM. */
class Regions {
public:
    /** @brief Read the flat region table.
     * @param path The table's path. */
    void load(const std::string& path) {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) throw std::runtime_error("cannot read " + path);
        std::string text;
        for (int c; (c = fgetc(f)) != EOF;) text += static_cast<char>(c);
        fclose(f);
        for (unsigned char c : text) tableHash_ = (tableHash_ ^ c) * kFnvPrime;
        for (size_t at = 0; at < text.size();) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            addLine(text.substr(at, end - at));
            at = end + 1;
        }
        if (list_.empty()) throw std::runtime_error("no regions in " + path);
    }
    /** @brief Return the regions in table order.
     * @return The list. */
    const std::vector<Region>& list() const { return list_; }
    /** @brief Return the hash of the table's text, which the golden's header carries.
     * @return The FNV-1a hash. */
    uint64_t tableHash() const { return tableHash_; }

    /** @brief Hash every region and the run of all of them.
     * @param ram Guest RAM, 2 MB.
     * @param hashes Receives one hash per region.
     * @return The hash over all regions' bytes in order. */
    uint64_t hash(const uint8_t* ram, std::vector<uint64_t>& hashes) const {
        uint64_t total = kFnvBasis;
        hashes.clear();
        for (const Region& region : list_) {
            uint32_t offset = 0;
            const uint32_t length = extent(ram, region, offset);
            uint64_t h = kFnvBasis;
            for (uint32_t i = 0; i < length; i++) {
                if (masked(region, i)) continue;
                h = (h ^ ram[offset + i]) * kFnvPrime;
                total = (total ^ ram[offset + i]) * kFnvPrime;
            }
            hashes.push_back(length ? h : 0u);
        }
        return total;
    }

private:
    /** @brief Add the region a table line describes; other lines are skipped.
     * @param line The line. */
    void addLine(const std::string& line) {
        Region region;
        char kind[48], name[80];
        std::vector<char> mask(line.size() + 1);
        int perElement = 0;
        if (sscanf(line.c_str(), "%47s %x %x %x %x %d %s %79s", kind, &region.start, &region.length, &region.aux,
                   &region.elementSize, &perElement, mask.data(), name) != 8)
            return;
        region.kind = kind;
        region.name = name;
        region.maskPerElement = perElement != 0;
        if (mask[0] != '-') {
            region.mask.resize(0x10000);
            for (char* p = strtok(mask.data(), ","); p; p = strtok(nullptr, ","))
                region.mask[strtoul(p, nullptr, 16) & 0xFFFFu] = 1;
        }
        list_.push_back(region);
    }
    /** @brief Report whether a region's byte is left out of its hash.
     * @param region The region.
     * @param index The byte's index in it.
     * @return True for a masked byte. */
    static bool masked(const Region& region, uint32_t index) {
        if (region.mask.empty()) return false;
        const uint32_t i = region.maskPerElement && region.elementSize ? index % region.elementSize : index;
        return i < region.mask.size() && region.mask[i];
    }
    /** @brief Read a little-endian word of guest RAM.
     * @param ram Guest RAM.
     * @param address The word's address.
     * @return The word. */
    static uint32_t word(const uint8_t* ram, uint32_t address) {
        uint32_t v;
        memcpy(&v, ram + ramOffset(address), 4);
        return v;
    }
    /** @brief Resolve a region to the bytes it covers now: a pointer region follows its pointer and its live length.
     * @param ram Guest RAM.
     * @param region The region.
     * @param offset Receives the first byte's RAM offset.
     * @return The byte count; 0 for a null pointer or an empty array. */
    static uint32_t extent(const uint8_t* ram, const Region& region, uint32_t& offset) {
        offset = ramOffset(region.start);
        uint32_t length = region.length;
        if (region.kind != "DIRECT") {
            const uint32_t base = word(ram, region.start);
            if (!base) return 0;
            offset = ramOffset(base);
            length = std::min(length, liveLength(ram, region, base, offset));
        }
        return std::min(length, kRamSize - offset);
    }
    /** @brief Return the live byte count of a pointer region's array.
     * @param ram Guest RAM.
     * @param region The region.
     * @param base The array's address.
     * @param offset Its RAM offset.
     * @return The live length, or the region's capacity for a plain pointer. */
    static uint32_t liveLength(const uint8_t* ram, const Region& region, uint32_t base, uint32_t offset) {
        if (region.kind == "INDIRECT_ARRAY_END_PTR") {
            const uint32_t end = word(ram, region.aux);
            return end >= base ? end - base : 0;
        }
        if (!region.elementSize) return region.length;
        if (region.kind == "INDIRECT_ARRAY_COUNT") {
            const uint64_t live = static_cast<uint64_t>(word(ram, region.aux)) * region.elementSize;
            return static_cast<uint32_t>(std::min<uint64_t>(live, region.length));
        }
        if (region.kind == "INDIRECT_ARRAY_SENTINEL") return sentinelLength(ram, region, offset);
        return region.length;
    }
    /** @brief Return the bytes of an array before the element whose tag byte holds the end value.
     * @param ram Guest RAM.
     * @param region The region; aux holds the tag's offset and, above it, the end value.
     * @param offset The array's RAM offset.
     * @return The length in bytes. */
    static uint32_t sentinelLength(const uint8_t* ram, const Region& region, uint32_t offset) {
        const uint32_t size = region.elementSize, tag = region.aux & 0xFFu;
        const uint8_t end = static_cast<uint8_t>(region.aux >> 8);
        uint32_t n = 0;
        if (tag >= size) return region.length;
        while ((n + 1) * size <= region.length && offset + n * size + tag < kRamSize && ram[offset + n * size + tag] != end)
            n++;
        return n * size;
    }

    std::vector<Region> list_;
    uint64_t            tableHash_ = kFnvBasis;
};

/* The `.gte` row: a hash of every GTE command's registers in one record.
 *
 * A register enters the hash only once the game has written it, since what
 * the BIOS leaves behind is not the game's. */
class GteRow {
public:
    /** @brief Create the sidecar.
     * @param path The golden's path.
     * @param id The reference id. */
    void open(const std::string& path, const std::string& id) {
        file_.open(path + ".gte");
        file_.print("# psxtrace-gte 1 fold=fnv1a64-u32 view=read build=%s\n# rec ops hash written residue vbl\n", id.c_str());
    }
    /** @brief Take the registers the BIOS left as the baseline: none counts as written.
     * @param view The 32 data and 32 control registers. */
    void rebase(const uint32_t* view) {
        memcpy(last_, view, sizeof(last_));
        written_ = pending_ = 0;
        commands_ = 0;
        hash_ = kFnvBasis;
    }
    /** @brief Note a COP2 register write.
     *
     * Nonzero data marks the register written from the next command on, the
     * first point at which the register view can show it.
     * @param index 0-31 for a data register, 32-63 for a control register.
     * @param value The value written. */
    void write(uint32_t index, uint32_t value) {
        if (value) pending_ |= 1ull << index;
    }
    /** @brief Fold one GTE command into the open row.
     * @param instruction The COP2 instruction word.
     * @param before The registers before it.
     * @param after The registers after it.
     * @param counting False before the first record, when only the written set moves. */
    void command(uint32_t instruction, const uint32_t* before, const uint32_t* after, bool counting) {
        written_ |= std::exchange(pending_, 0);
        for (int i = 0; i < 64; i++)
            if (before[i] != last_[i] || after[i] != before[i]) written_ |= 1ull << i;
        memcpy(last_, after, sizeof(last_));
        if (!counting) return;
        fold(0x4A000000u | (instruction & 0x1FFFFFFu));
        for (int i = 0; i < 64; i++) fold(written_ >> i & 1 ? after[i] : 0u);
        commands_++;
    }
    /** @brief Close the row of the record that ends at this anchor and start the next.
     * @param records Records written before this anchor.
     * @param vbl The VBLANK count. */
    void anchor(uint32_t records, uint32_t vbl) {
        if (records) {
            file_.print("%u %u %016llx %016llx 0 %u\n", records - 1, commands_, static_cast<unsigned long long>(hash_),
                        static_cast<unsigned long long>(written_), vbl);
            total_ += commands_;
        }
        hash_ = kFnvBasis;
        commands_ = 0;
    }
    /** @brief Return the commands folded into closed rows.
     * @return The count. */
    uint64_t total() const { return total_; }
    /** @brief Write the trailer and close the file.
     * @param records Records in the golden. */
    void finish(uint32_t records) {
        file_.print("# rows=%u ops=%llu records=%u\n", records ? records - 1 : 0, static_cast<unsigned long long>(total_), records);
        file_.close();
    }

private:
    /** @brief Fold one word into the open hash.
     * @param word The word. */
    void fold(uint32_t word) { hash_ = (hash_ ^ word) * kFnvPrime; }

    Output   file_;
    uint32_t last_[64] = {};
    uint64_t written_ = 0, pending_ = 0, hash_ = kFnvBasis, total_ = 0;
    uint32_t commands_ = 0;
};

/* The `.vblpos` rows: where in the game's own code each VBLANK interrupt that
 * lands outside a waited VSync takes effect.
 *
 * A host without a cycle clock delivers the interrupt at the row's place: the
 * k-th entry of the first game function called after the handler returns, or,
 * when the game first reads a word its VSync callback stored, at that load. */
class VblankPositions {
public:
    /* What only the host can answer, asked when an exception is taken or returns. */
    std::function<uint32_t()> exceptionPc, exceptionCode;
    std::function<bool()>     vblankPending;

    /** @brief Create the sidecar and read the two address lists that bound the game's code.
     * @param config The capture's options: the library spans and self-entry lists of tools/psxtrace_selfentry.py. */
    void open(const Config& config) {
        game_.assign(kWords, 1);
        std::fill_n(game_.begin(), 0x10000 / 4, 0);
        selfEntry_.assign(kWords, 0);
        mark_.assign(kWords, 0);
        entries_.resize(kWords);
        loads_.resize(kWords);
        stores_.resize(kWords);
        uint32_t spans = 0, selves = 0;
        eachLine(config.librarySpans, [&](const char* line) {
            unsigned low, high;
            if (sscanf(line, "%x %x", &low, &high) != 2) return;
            for (uint32_t p = ramOffset(low); p < ramOffset(high); p += 4) game_[p / 4] = 0;
            spans++;
        });
        eachLine(config.selfEntries, [&](const char* line) {
            unsigned entry;
            if (sscanf(line, "%*s %x", &entry) != 1) return;
            selfEntry_[ramOffset(entry) / 4] = 1;
            selves++;
        });
        if (!spans || !selves) throw std::runtime_error("empty library-span or self-entry list");
        file_.open(config.out + ".vblpos");
        file_.print("psxtrace-vblpos 3 build=%s library_spans=%u self_entry=%u\n"
                    "# idx rec vbl via epc entry insns t t_rec k tick rt rk t_tick access\n",
                    config.referenceId.c_str(), spans, selves);
    }
    /** @brief Report whether positions are being recorded.
     * @return True between open() and finish(). */
    bool on() const { return file_.on(); }
    /** @brief Return the VBLANK interrupts seen since the first record.
     * @return The count. */
    uint32_t interrupts() const { return taken_; }
    /** @brief Note that VBLANK was raised: inside a handler it may be served before that handler returns. */
    void raised() { raisedInside_ = raisedInside_ || inException_; }

    /** @brief Follow one instruction about to execute.
     * @param guest The guest at it.
     * @param ram Guest RAM.
     * @param records Records written so far.
     * @param vbl The VBLANK count.
     * @param waiting Whether a waited VSync call is pending. */
    void step(const Guest& guest, const uint8_t* ram, uint32_t records, uint32_t vbl, bool waiting) {
        if (guest.pc & 0x1FE00000u) {
            if (!inException_) afterGame_ = false;
            return;
        }
        const uint32_t at = ramOffset(guest.pc) / 4;
        uint32_t instruction;
        memcpy(&instruction, ram + at * 4, 4);
        if (at * 4 == kExceptionVector && !inException_) enterException(guest.tick, records, vbl, waiting);
        noteStore(instruction, guest.r, game_[at], records);
        if (inException_) {
            if (instruction == kRfe) leaveException(records, vbl, waiting);
            return;
        }
        if (game_[at]) {
            if (afterGame_) bump(entries_[at], records);
            else touch(entries_[at], records);
        }
        noteCallTarget(at, records, guest.tick);
        if (game_[at]) noteLoad(instruction, guest.r, records);
        noteCall(instruction, at);
        afterGame_ = game_[at];
    }
    /** @brief Write the rows no game function followed, then the trailer.
     * @param records Records in the golden. */
    void finish(uint32_t records) {
        const uint32_t unresolved = static_cast<uint32_t>(open_.size());
        for (const Row& row : open_) write(row, "- - -", false, "-");
        open_.clear();
        file_.print("# rows=%u resolved=%u unresolved=%u vbl_irqs=%u nested=%u in_wait=%u self_entry_skipped=%u records=%u read_resolved=%u store_resolved=%u\n",
                    rows_, rows_ - unresolved, unresolved, taken_, nested_, inWait_, selfSkipped_, records, readResolved_, storeResolved_);
        file_.close();
    }

private:
    static constexpr uint32_t kWords = kRamSize / 4, kExceptionVector = 0x80, kRfe = 0x42000010;

    /* Hits of one address within one record. */
    struct Count {
        uint32_t record = 0, n = 0;
    };
    /* A VBLANK interrupt whose place in the game's code is not known yet. */
    struct Row {
        uint32_t record, vbl, exceptionPc, exception;
        bool     nested;
        uint64_t tick;
        /* The first access of the game to a word this interrupt's handler stored. */
        uint32_t wordAt = 0, wordCount = 0, wordRecord = 0;
        bool     stored = false; /* the access is a store */
    };

    /** @brief Call a function with each line of a text file.
     * @param path The file.
     * @param use The function. */
    static void eachLine(const std::string& path, const std::function<void(const char*)>& use) {
        FILE* f = fopen(path.c_str(), "r");
        if (!f) throw std::runtime_error("cannot read " + path);
        char line[256];
        while (fgets(line, sizeof(line), f)) use(line);
        fclose(f);
    }
    /** @brief Start a count over when the record has changed.
     * @param count The count.
     * @param record The current record. */
    static void touch(Count& count, uint32_t record) {
        if (count.record != record) count = {record, 0};
    }
    /** @brief Count one more hit in the current record.
     * @param count The count.
     * @param record The current record. */
    static void bump(Count& count, uint32_t record) {
        touch(count, record);
        count.n++;
    }
    /** @brief Follow the CPU into an exception, opening a row when it is VBLANK's.
     * @param tick The clock at the dispatch.
     * @param records Records written so far.
     * @param vbl The VBLANK count.
     * @param waiting Whether a waited VSync call is pending. */
    void enterException(uint64_t tick, uint32_t records, uint32_t vbl, bool waiting) {
        inException_ = true;
        raisedInside_ = false;
        exception_++;
        epc_ = exceptionPc();
        exceptionTick_ = tick;
        if (exceptionCode() == 0 && vblankPending()) take(false, records, vbl, waiting);
    }
    /** @brief Follow the CPU out of an exception, opening a row for a VBLANK it served on the way.
     * @param records Records written so far.
     * @param vbl The VBLANK count.
     * @param waiting Whether a waited VSync call is pending. */
    void leaveException(uint32_t records, uint32_t vbl, bool waiting) {
        if (raisedInside_ && !vblankPending()) take(true, records, vbl, waiting);
        inException_ = false;
    }
    /** @brief Count a VBLANK interrupt and open its row, unless a waited VSync accounts for it.
     * @param nested Whether another interrupt's handler served it.
     * @param records Records written so far; nothing counts before the first.
     * @param vbl The VBLANK count.
     * @param waiting Whether a waited VSync call is pending. */
    void take(bool nested, uint32_t records, uint32_t vbl, bool waiting) {
        if (!records) return;
        taken_++;
        if (waiting) {
            inWait_++;
            return;
        }
        nested_ += nested;
        opened_.push_back(exception_);
        open_.push_back({records, vbl, epc_, exception_, nested, exceptionTick_});
    }
    /** @brief Remember which words game code stored inside an exception; any other store clears the mark.
     *
     * A store of the game's outside one is counted, and given to the open
     * rows whose interrupt stored the word before it.
     * @param instruction The instruction word.
     * @param r The guest registers.
     * @param game Whether it is game code.
     * @param records Records written so far. */
    void noteStore(uint32_t instruction, const uint32_t* r, bool game, uint32_t records) {
        const uint32_t op = instruction >> 26;
        if (!((op >= 0x28 && op <= 0x2E) || op == 0x3A)) return;
        const uint32_t address = memoryAddress(instruction, r);
        if (!isMainRam(address)) return;
        const uint32_t at = ramOffset(address) / 4;
        if (!inException_ && game) {
            bump(stores_[at], records);
            nameWord(at, stores_[at].n, records, true);
        }
        mark_[at] = inException_ && game ? exception_ : 0;
    }
    /** @brief Close the open rows when this instruction is the first game function called since they opened.
     * @param at The instruction's word index.
     * @param records Records written so far.
     * @param tick The clock at the instruction. */
    void noteCallTarget(uint32_t at, uint32_t records, uint64_t tick) {
        if (!callDelay_ || --callDelay_ || open_.empty() || !game_[at] || !game_[callSite_]) return;
        if (selfEntry_[at]) {
            selfSkipped_++;
            return;
        }
        char target[48];
        snprintf(target, sizeof(target), "0x%08X %u %u", kKseg0 | at * 4, records, entries_[at].n);
        const std::string entered = std::to_string(tick);
        for (const Row& row : open_) write(row, target, row.wordAt && row.wordRecord == records, entered.c_str());
        open_.clear();
        opened_.clear();
    }
    /** @brief Count a load, and give it to the open rows whose interrupt stored the word.
     * @param instruction The instruction word.
     * @param r The guest registers.
     * @param records Records written so far. */
    void noteLoad(uint32_t instruction, const uint32_t* r, uint32_t records) {
        const uint32_t op = instruction >> 26;
        if (!((op >= 0x20 && op <= 0x26) || op == 0x32)) return;
        const uint32_t address = memoryAddress(instruction, r);
        if (!isMainRam(address)) return;
        const uint32_t at = ramOffset(address) / 4;
        bump(loads_[at], records);
        nameWord(at, loads_[at].n, records, false);
    }
    /** @brief Give an access to a word to the open rows whose interrupt stored it and that name none yet in this record.
     * @param at The word's index.
     * @param count The access's number among the record's of its kind.
     * @param records Records written so far.
     * @param stored Whether it is a store. */
    void nameWord(uint32_t at, uint32_t count, uint32_t records, bool stored) {
        if (!mark_[at] || std::find(opened_.begin(), opened_.end(), mark_[at]) == opened_.end()) return;
        for (Row& row : open_) {
            if (mark_[at] < row.exception || (row.wordAt && row.wordRecord == records)) continue;
            row.wordAt = kKseg0 | at * 4;
            row.wordCount = count;
            row.wordRecord = records;
            row.stored = stored;
        }
    }
    /** @brief Note a call: its target executes after the delay slot.
     * @param instruction The instruction word.
     * @param at Its word index. */
    void noteCall(uint32_t instruction, uint32_t at) {
        const bool jal = instruction >> 26 == 3, jalr = instruction >> 26 == 0 && (instruction & 63) == 9;
        if (!jal && !jalr) return;
        callDelay_ = 2;
        callSite_ = at;
    }
    /** @brief Write one row. The entry and instruction-count columns are not computed.
     * @param row The row.
     * @param target Its call target, record and ordinal, as text.
     * @param byWord Whether the row also names an access to a word.
     * @param entered The clock at the target's entry, as text. */
    void write(const Row& row, const char* target, bool byWord, const char* entered) {
        char word[32] = "- -";
        if (byWord) {
            snprintf(word, sizeof(word), "0x%08X %u", row.wordAt, row.wordCount);
            (row.stored ? storeResolved_ : readResolved_)++;
        }
        file_.print("%u %u %u %s 0x%08X - 0 %s %llu %s %s %s\n", rows_++, row.record, row.vbl, row.nested ? "nested" : "irq", row.exceptionPc,
                    target, static_cast<unsigned long long>(row.tick), word, entered, !byWord ? "-" : row.stored ? "store" : "load");
    }

    Output                file_;
    std::vector<uint8_t>  game_, selfEntry_;
    std::vector<uint32_t> mark_;   /* per word: the exception whose game code stored it last, or 0 */
    std::vector<Count>    entries_, loads_, stores_;
    std::vector<Row>      open_;
    std::vector<uint32_t> opened_; /* the exceptions the open rows came from */
    uint32_t              exception_ = 0, epc_ = 0, callDelay_ = 0, callSite_ = 0;
    uint64_t              exceptionTick_ = 0;
    bool                  inException_ = false, raisedInside_ = false, afterGame_ = false;
    uint32_t              rows_ = 0, taken_ = 0, nested_ = 0, inWait_ = 0, selfSkipped_ = 0, readResolved_ = 0, storeResolved_ = 0;
};

/* The calls of one library function a game polls, as a sidecar of rows
 * `idx rec vbl mode ret n ra tick`: a run of calls that return on one VBLANK
 * with one first argument, answer and caller is a row, its tick the first
 * call's entry. */
class Polls {
public:
    /** @brief Create the sidecar and record calls from here on.
     * @param out The golden's path.
     * @param kind The sidecar's suffix, which its first line and the function's column there name too.
     * @param id The reference id.
     * @param pc The function's first instruction, a RAM offset. */
    void open(const std::string& out, const char* kind, const char* id, uint32_t pc) {
        pc_ = pc;
        file_.open(out + "." + kind);
        file_.print("psxtrace-%s 1 build=%s %s_pc=0x%08X\n# idx rec vbl mode ret n ra tick\n", kind, id, kind, kKseg0 | pc);
    }
    /** @brief Return the calls that returned so far.
     * @return The count. */
    uint32_t calls() const { return calls_; }
    /** @brief Note the call entered at this instruction, if one is.
     * @param pc The instruction's RAM offset.
     * @param record The records written so far.
     * @param guest The guest at it.
     * @return True when the caller must arm the call's return address. */
    bool begin(uint32_t pc, uint32_t record, const Guest& guest) {
        if (!file_.on() || pc != pc_) return false;
        open_.push_back({record, guest.r[4], guest.r[31], guest.r[29], guest.tick});
        return true;
    }
    /** @brief Add the call returning at this instruction, if one is, to the open run, or start another.
     * @param pc The instruction's RAM offset.
     * @param vbl The VBLANK count.
     * @param guest The guest at it. */
    void end(uint32_t pc, uint32_t vbl, const Guest& guest) {
        for (size_t i = open_.size(); i--;) {
            const Call c = open_[i];
            if (ramOffset(c.ra) != pc || c.sp != guest.r[29]) continue;
            open_.erase(open_.begin() + static_cast<std::ptrdiff_t>(i));
            if (run_.n && run_.record == c.record && run_.vbl == vbl && run_.mode == c.mode && run_.answer == guest.r[2] && run_.ra == c.ra) {
                run_.n++;
            } else {
                flush();
                run_ = {calls_, c.record, vbl, c.mode, guest.r[2], c.ra, 1, c.tick};
            }
            calls_++;
            return;
        }
    }
    /** @brief Write the open run and the trailer, when the calls are recorded.
     * @param records The records written. */
    void finish(uint32_t records) {
        if (!file_.on()) return;
        flush();
        file_.print("# calls=%u records=%u\n", calls_, records);
    }
    /** @brief Close the sidecar. */
    void close() { file_.close(); }

private:
    struct Call {
        uint32_t record, mode, ra, sp;
        uint64_t tick;
    };
    struct Run {
        uint32_t first, record, vbl, mode, answer, ra, n;
        uint64_t tick;
    };
    /** @brief Write the open run, if any. */
    void flush() {
        const Run p = std::exchange(run_, {});
        if (!p.n) return;
        file_.print("%u %u %u %d %d %u 0x%08X %llu\n", p.first, p.record, p.vbl, static_cast<int32_t>(p.mode), static_cast<int32_t>(p.answer), p.n,
                    p.ra, static_cast<unsigned long long>(p.tick));
    }

    Output            file_;
    uint32_t          pc_ = 0, calls_ = 0;
    std::vector<Call> open_;
    Run               run_ = {};
};

/* A CPU store landing in main RAM. */
struct Store {
    uint32_t address, data, size; /* size 1, 2 or 4 bytes */
    uint32_t lanes;               /* of a word: the bytes written */

    /** @brief Report whether the store writes a byte, and the value it gets.
     * @param at The byte's RAM offset.
     * @param value Receives the value.
     * @return True when it does. */
    bool byte(uint32_t at, uint32_t& value) const {
        const uint32_t lane = size == 4 ? at & 3 : at - address;
        if (size == 4 ? (at ^ address) > 3 || !(lanes >> lane & 1) : at < address || lane >= size) return false;
        value = data >> lane * 8 & 0xFF;
        return true;
    }
};

/* `.card`: each transfer of the kernel's card driver, by the stores to three of its variables.
 *
 * A transfer starts when its active byte becomes nonzero. Every byte the
 * SIO0 interrupt then serves stores the driver's state counter, or, while a
 * sector's data moves, the count of the exception handler's fast path: these
 * are the steps, and their ticks from the start are the row. */
class CardTransfers {
public:
    static constexpr uint32_t kState = 0x7514, kFast = 0x72F0;

    /** @brief Create the sidecar.
     * @param out The golden's path.
     * @param id The reference id.
     * @param active The active byte's RAM offset. */
    void open(const std::string& out, const char* id, uint32_t active) {
        active_ = active;
        file_.open(out + ".card");
        file_.print("psxtrace-card 2 build=%s active=0x%08X counter=0x%08X ft=0x%08X\n# idx rec vbl off n step...\n", id, kKseg0 | active,
                    kKseg0 | kState, kKseg0 | kFast);
    }
    /** @brief Report whether transfers are recorded.
     * @return True after open(). */
    bool on() const { return file_.on(); }
    /** @brief Return the transfers started so far.
     * @return The count. */
    uint32_t starts() const { return rows_ + running_; }
    /** @brief Follow a store to one of the three words.
     * @param store The store.
     * @param tick The clock at it.
     * @param record The open record.
     * @param vbl The VBLANK count.
     * @param vblankTick The clock at the last VBLANK. */
    void stored(const Store& store, uint64_t tick, uint32_t record, uint32_t vbl, uint64_t vblankTick) {
        uint32_t value;
        if (store.byte(active_, value)) {
            flush();
            if (value) {
                running_ = true;
                record_ = record;
                vbl_ = vbl;
                offset_ = tick - vblankTick;
                start_ = tick;
            }
        } else if (running_ && (store.address >> 2 == kState >> 2 || store.address >> 2 == kFast >> 2)) {
            steps_.push_back(static_cast<uint32_t>(tick - start_));
        }
    }
    /** @brief Write the transfer still running and the trailer, and close the file.
     * @param records The capture's record count. */
    void finish(uint32_t records) {
        if (!on()) return;
        flush();
        file_.print("# starts=%u records=%u\n", rows_, records);
        file_.close();
    }

private:
    /** @brief Write the row of the running transfer, if any. */
    void flush() {
        if (!running_) return;
        file_.print("%u %u %u %llu %zu", rows_++, record_, vbl_, static_cast<unsigned long long>(offset_), steps_.size());
        for (uint32_t s : steps_) file_.print(" %u", s);
        file_.bytes("\n", 1);
        steps_.clear();
        running_ = false;
    }

    Output                file_;
    std::vector<uint32_t> steps_;
    uint64_t              start_ = 0, offset_ = 0;
    uint32_t              active_ = 0, rows_ = 0, record_ = 0, vbl_ = 0;
    bool                  running_ = false;
};

/* A voice that sounds, as the sound chip holds it. */
struct Voice {
    uint32_t index, start, current; /* start address and the address of the block being played, in bytes */
    uint32_t counter;               /* the position in that block, 4096 a sample */
};

/* The golden and every sidecar of one capture. */
class Recorder {
public:
    VblankPositions positions;
    /* The voices that sound now, and the address the next transfer to sound memory goes to; set by the host for --spuq spuwrite. */
    std::function<std::vector<Voice>()> voices;
    std::function<uint32_t()>           transferAddress;

    /** @brief Create the output files and arm the PCs the recipe names.
     * @param config The capture's options.
     * @param ram Guest RAM, 2 MB, valid for the recorder's life.
     * @param arm Called with the RAM offset of each instruction exec() must be called before; also during the run. */
    Recorder(const Config& config, const uint8_t* ram, std::function<void(uint32_t)> arm) : c_(config), ram_(ram), arm_(std::move(arm)) {
        if (c_.referenceId.size() != 40) throw std::runtime_error("the reference id is not 40 hex digits");
        checkKinds("--spuq", c_.spuCalls, {"setkey", "keystatus", "allkeys", "voiceattr", "spuwrite"});
        checkKinds("--spureg", c_.spuRegisters, {"kon", "pitch", "envx"});
        regions_.load(c_.regions);
        openTrace();
        openSidecars();
        for (uint32_t pc : {c_.entry, c_.anchor, c_.vsync, c_.cdRead, c_.srand + 4}) arm_(pc);
        if (c_.cdSync) arm_(c_.cdSync);
        if (c_.spuTransfer) arm_(c_.spuTransfer);
        for (const Place& p : c_.vsyncCallbacks) arm_(p.pc);
        for (const Place& p : c_.spuCalls) arm_(p.pc);
        for (const Place& p : c_.spuRegisters) arm_(p.pc);
        for (const Place& p : c_.counterReads) arm_(p.pc);
    }
    /** @brief Return the RAM words whose stores must reach stored().
     * @return Their RAM offsets. */
    std::vector<uint32_t> watchedWords() const {
        std::vector<uint32_t> words;
        for (uint32_t at : {c_.handlerWord, c_.watchWord, c_.cardActive})
            if (at) words.push_back(at & ~3u);
        if (c_.cardActive) words.insert(words.end(), {CardTransfers::kState, CardTransfers::kFast});
        return words;
    }
    /** @brief Report whether the capture holds every record asked for.
     * @return True when the host can stop. */
    bool done() const { return done_; }
    /** @brief Return the records written so far.
     * @return The count. */
    uint32_t records() const { return records_; }
    /** @brief Report whether the host must call step() before every instruction.
     * @return True when VBLANK positions are recorded. */
    bool wantsSteps() const { return positions.on(); }

    /** @brief Note VBLANK being raised.
     * @param tick The clock at it. */
    void vblank(uint64_t tick) {
        positions.raised();
        vbl_++;
        vblankTick_ = tick;
    }
    /** @brief Report whether a PC is the game's first instruction, reached before the first record.
     * @param pc The PC.
     * @return True when the host must pass the GTE registers to enterGame(). */
    bool entersGame(uint32_t pc) const { return ramOffset(pc) == c_.entry && !records_; }
    /** @brief Start watching the game: what the BIOS did before is not recorded.
     * @param gteView The 32 data and 32 control registers of the GTE. */
    void enterGame(const uint32_t* gteView) {
        if (c_.eventTable && !inGame_) writeEventTable();
        inGame_ = true;
        gte_.rebase(gteView);
    }
    /** @brief Note a COP2 register write (GteRow::write).
     * @param index The register, control registers from 32.
     * @param value The value. */
    void gteWrite(uint32_t index, uint32_t value) { gte_.write(index, value); }
    /** @brief Note a GTE command (GteRow::command).
     * @param instruction The COP2 instruction word.
     * @param before The registers before it.
     * @param after The registers after it. */
    void gteCommand(uint32_t instruction, const uint32_t* before, const uint32_t* after) {
        if (!done_) gte_.command(instruction, before, after, records_ > 0);
    }
    /** @brief Note a command the drive's register took, with the parameters waiting for it.
     * @param pc The storing instruction's address.
     * @param command The command byte.
     * @param parameters Its parameters.
     * @param count Their count. */
    void driveCommand(uint32_t pc, uint32_t command, const uint8_t* parameters, uint32_t count) {
        if (!drive_.on() || done_) return;
        drive_.print("C %u %u %u 0x%08X 0x%02X %u", driveCommands_++, records_, vbl_, pc, command, count);
        driveBytes(parameters, count);
    }
    /** @brief Note the drive raising an interrupt, with its response.
     * @param kind 1 data ready, 2 complete, 3 acknowledge, 4 end, 5 error.
     * @param response The response bytes.
     * @param count Their count. */
    void driveInterrupt(uint32_t kind, const uint8_t* response, uint32_t count) {
        if (!drive_.on() || done_) return;
        drive_.print("I %u %u %u %u %u", driveInterrupts_++, records_, vbl_, kind, count);
        driveBytes(response, count);
    }
    /** @brief Note a read of a drive register by code at or above the recipe's lowest PC; the BIOS ROM's are left out.
     * @param pc The loading instruction's address.
     * @param offset The register, 0-3.
     * @param value The byte read. */
    void driveRead(uint32_t pc, uint32_t offset, uint32_t value) {
        if (!drive_.on() || done_ || !c_.driveReadsFrom || pc < c_.driveReadsFrom || pc >= 0xBF000000u) return;
        drive_.print("R %u %u %u 0x%08X %u 0x%02X\n", driveReads_++, records_, vbl_, pc, offset, value);
    }
    /** @brief Note a command byte a pad accepted.
     * @param port 0 or 1.
     * @param command The byte after the pad's address. */
    void padCommand(uint32_t port, uint32_t command) {
        if (pads_.on() && !done_) pads_.print("%u %u %u %u 0x%02X\n", padCommands_++, records_, vbl_, port, command);
    }
    /** @brief Note a sector a memory card was asked for.
     * @param port The slot, 0 or 1.
     * @param command 'R' or 'W'.
     * @param sector The sector number sent.
     * @param tick The clock. */
    void cardCommand(uint32_t port, uint32_t command, uint32_t sector, uint64_t tick) {
        if (!cards_.on() || done_) return;
        cards_.print("C %u %u %u %X %u %u %llu\n", cardCommands_++, records_, port, command, sector, vbl_, static_cast<unsigned long long>(tick));
    }
    /** @brief Note a store to one of watchedWords().
     * @param store The store.
     * @param pc The storing instruction's address.
     * @param tick The clock. */
    void stored(const Store& store, uint32_t pc, uint64_t tick) {
        if (done_) return;
        const uint32_t at = store.address & ~3u;
        if (c_.handlerWord && at == c_.handlerWord) handlerRan();
        if (watch_.on() && at == c_.watchWord)
            watch_.print("%u %u %u 0x%08X 0x%08X 0x%08X %llu\n", watched_++, records_, vbl_, pc, kKseg0 | store.address, store.data,
                         static_cast<unsigned long long>(tick));
        if (transfers_.on()) transfers_.stored(store, tick, records_, vbl_, vblankTick_);
    }
    /** @brief Note the kernel's pad and card handler having run on this VBLANK: it flips a word of its own.
     *
     * VBLANKs that follow each other without a gap share one row. */
    void handlerRan() {
        if (!handler_.on() || done_ || (handled_.n && vbl_ < handled_.vbl + handled_.n)) return;
        handledCount_++;
        if (handled_.n && vbl_ == handled_.vbl + handled_.n) {
            handled_.n++;
            return;
        }
        flushHandled();
        handled_ = {records_, vbl_, 1};
    }
    /** @brief Follow one instruction for the VBLANK positions; call after exec() for the same instruction.
     * @param guest The guest at it. */
    void step(const Guest& guest) {
        if (!done_) positions.step(guest, ram_, records_, vbl_, waiting());
    }
    /** @brief Handle an armed instruction about to execute.
     * @param guest The guest at it. */
    void exec(const Guest& guest) {
        if (done_) return;
        const uint32_t pc = ramOffset(guest.pc);
        endVsync(pc, guest);
        cdSync_.end(pc, vbl_, guest);
        spuTransfer_.end(pc, vbl_, guest);
        endRead(pc, guest);
        vsyncCallback(pc, guest);
        spuEvent(pc, guest);
        counterRead(pc, guest);
        if (pc == c_.vsync) beginVsync(guest);
        else if (pc == c_.cdRead) beginRead(guest);
        else if (cdSync_.begin(pc, records_, guest) || spuTransfer_.begin(pc, records_, guest)) arm_(ramOffset(guest.r[31]));
        else if (pc == c_.srand + 4 && inGame_) srand_.print("%u %u %u 0x%08X\n", seeds_++, records_, vbl_, guest.r[4]);
        else if (pc == c_.anchor && inGame_) record(guest);
    }
    /** @brief Write the trailers and the record count, and close every file.
     *
     * Throws when something the recipe armed recorded nothing, or a register
     * access was not to the register its kind names: a PC of the recipe is
     * wrong then, and the golden would lack that part of the schedule. */
    void finish() {
        if (positions.on()) positions.finish(records_);
        flushQueries();
        vsync_.print("# calls=%u records=%u pending=%zu dropped=0 query_skipped=%u\n", vsyncCalls_, records_, waits_.size(), skipped_);
        writeLoads();
        srand_.print("# calls=%u records=%u\n", seeds_, records_);
        gte_.finish(records_);
        if (spuCalls_.on()) spuCalls_.print("# rows=%u voiceattr_skipped=%u records=%u\n", spuCallCount_, spuCallSkipped_, records_);
        if (spuRegisters_.on()) spuRegisters_.print("# rows=%u records=%u\n", spuRegisterCount_, records_);
        finishDevices();
        trace_.seek(countAt_);
        trace_.put(records_);
        for (Output* f : {&trace_, &vsync_, &loadsFile_, &srand_, &spuCalls_, &spuRegisters_, &drive_, &pads_, &handler_, &memory_, &cards_, &watch_, &counter_}) f->close();
        cdSync_.close();
        spuTransfer_.close();
        checkRecorded();
    }

private:
    /* A VSync call not yet returned. */
    struct Wait {
        uint32_t record, mode, vbl, ra, sp;
        uint64_t tick;
    };
    /* A run of VSync(-1) calls with one answer: one `.vsync` row. */
    struct Queries {
        uint32_t first, record, vbl, answer, ra, n;
        uint64_t entered, returned;
    };
    /* A CdRead call and, once its callback ran, where that was. */
    struct Load {
        uint32_t record, vbl, line, sectors, destination, mode;
        uint64_t tick;
        bool     done = false;
        uint32_t doneRecord = 0, doneVbl = 0, doneLine = 0, result = 0;
        uint64_t doneTick = 0;
    };
    /* VBLANKs without a gap on which the kernel's handler ran: one `.sio0` row. */
    struct Handled {
        uint32_t record, vbl, n;
    };

    /** @brief Refuse a kind the recorder does not know.
     * @param option The option that armed the places.
     * @param places The places.
     * @param known The kinds the option takes. */
    static void checkKinds(const std::string& option, const std::vector<Place>& places, std::initializer_list<const char*> known) {
        for (const Place& p : places)
            if (std::find(known.begin(), known.end(), p.kind) == known.end()) throw std::runtime_error(option + ": unknown kind " + p.kind);
    }
    /** @brief Refuse a capture in which an armed event never happened, or a register access was to another register. */
    void checkRecorded() const {
        const auto need = [](bool seen, const std::string& what) {
            if (!seen) throw std::runtime_error("the capture recorded no " + what + ": check the recipe's PCs");
        };
        const auto needPlaces = [&](const std::string& option, const std::vector<Place>& places) {
            char pc[16];
            for (const Place& p : places) {
                snprintf(pc, sizeof(pc), "0x%08X", kKseg0 | p.pc);
                need(p.rows > 0, option + " " + p.kind + ":" + pc + " row");
            }
        };
        need(vsyncCalls_ > 0, "VSync call");
        need(!loads_.empty(), "CdRead call");
        need(seeds_ > 0, "srand call");
        need(gte_.total() > 0, "GTE command");
        need(!c_.vblankPositions || positions.interrupts() > 0, "VBLANK interrupt");
        need(!c_.cdReadCallback || std::any_of(loads_.begin(), loads_.end(), [](const Load& l) { return l.done; }), "end of a CdRead");
        need(!c_.cdSync || cdSync_.calls() > 0, "CdSync call");
        need(!c_.spuTransfer || spuTransfer_.calls() > 0, "SpuIsTransferCompleted call");
        need(!c_.eventTable || eventWords_ > 0, "word of the kernel's event table");
        need(!c_.driveEvents || (driveCommands_ > 0 && driveInterrupts_ > 0), "command or interrupt of the drive");
        need(!c_.driveReadsFrom || driveReads_ > 0, "drive register read");
        need(!c_.padCommands || padCommands_ > 0, "pad command");
        need(!c_.handlerWord || handledCount_ > 0, "store to the handler's word");
        need(!c_.cardActive || transfers_.starts() > 0, "transfer of the card driver");
        need(!c_.cardCommands || cardCommands_ > 0, "command of a memory card");
        need(!c_.watchWord || watched_ > 0, "store to the watched word");
        need(c_.counterReads.empty() || counterReads_ > 0, "read of root counter 2");
        need(c_.vsyncCallbacks.empty() || std::any_of(c_.vsyncCallbacks.begin(), c_.vsyncCallbacks.end(), [](const Place& p) { return p.rows > 0; }),
             "registration of a VSync callback");
        needPlaces("--spuq", c_.spuCalls);
        needPlaces("--spureg", c_.spuRegisters);
        if (!wrongAccess_.empty()) throw std::runtime_error(wrongAccess_);
    }
    /** @brief Report whether an address is a register of the kind that names the access.
     * @param kind kon, pitch or envx.
     * @param address The effective address.
     * @return True for a key-on half, a voice's sample rate or a voice's envelope level. */
    static bool isRegisterOf(const std::string& kind, uint32_t address) {
        const uint32_t at = (address & 0x1FFFFFFFu) - 0x1F801C00u;
        if (kind == "kon") return at == 0x188u || at == 0x18Au;
        return at < 24u * 16u && at % 16u == (kind == "pitch" ? 4u : 12u);
    }
    /** @brief Write the trace header, its record count left 0 until finish(). */
    void openTrace() {
        trace_.open(c_.out);
        uint32_t names = 0;
        for (const Region& r : regions_.list()) names += 1 + static_cast<uint32_t>(r.name.size());
        trace_.bytes("PSXTRACE", 8);
        trace_.put<uint32_t>(2);
        countAt_ = trace_.tell();
        trace_.put<uint32_t>(0);
        trace_.put<uint32_t>(kRamSize);
        trace_.put<uint32_t>(0x3C); /* table hash, reference id, VBLANK stamp, anchor tick */
        trace_.put(static_cast<uint32_t>(regions_.list().size()));
        trace_.put(names);
        trace_.put<uint32_t>(0);
        for (const Region& r : regions_.list()) {
            trace_.put(static_cast<uint8_t>(r.name.size()));
            trace_.bytes(r.name.data(), r.name.size());
        }
        trace_.put(regions_.tableHash());
        trace_.put<uint8_t>(40);
        trace_.bytes(c_.referenceId.data(), 40);
    }
    /** @brief Create the sidecars and write their headers. */
    void openSidecars() {
        const char* id = c_.referenceId.c_str();
        vsync_.open(c_.out + ".vsync");
        vsync_.print("psxtrace-vsync 3 build=%s vsync_pc=0x%08X query_skip=0x%08X:0x%08X\n"
                     "# idx rec mode entry_vbl ret_vbl entry_tick ret_tick v0 n ra\n",
                     id, kKseg0 | c_.vsync, c_.skipLow, c_.skipHigh);
        loadsFile_.open(c_.out + ".loads");
        loadsFile_.print("psxtrace-loads 1 build=%s cd_read_pc=0x%08X cd_read_cb_slot=0x%08X\n"
                         "# idx issue_rec issue_vbl issue_tick issue_line sectors dst mode done_rec done_vbl done_tick done_line intr\n",
                         id, kKseg0 | c_.cdRead, c_.cdReadCallback ? kKseg0 | c_.cdReadCallback : 0u);
        srand_.open(c_.out + ".srand");
        srand_.print("psxtrace-srand 1 build=%s srand_pc=0x%08X\n# idx rec vbl seed\n", id, kKseg0 | c_.srand);
        gte_.open(c_.out, c_.referenceId);
        if (!c_.spuCalls.empty()) {
            spuCalls_.open(c_.out + ".spuq");
            spuCalls_.print("psxtrace-spuq 1 build=%s\n# idx rec vbl kind pc ra tick args\n", id);
        }
        if (!c_.spuRegisters.empty()) {
            spuRegisters_.open(c_.out + ".spureg");
            spuRegisters_.print("psxtrace-spureg 1 build=%s\n# idx rec vbl spuq kind pc addr value tick\n", id);
        }
        if (c_.cdSync) cdSync_.open(c_.out, "cdsync", id, c_.cdSync);
        if (c_.spuTransfer) spuTransfer_.open(c_.out, "spuxfer", id, c_.spuTransfer);
        if (c_.driveEvents) {
            drive_.open(c_.out + ".cdirq");
            drive_.print("psxtrace-cdirq 2 build=%s read_pc_min=0x%08X\n"
                         "# C idx rec vbl pc cmd nparams params... | I idx rec vbl int nresp response... | R idx rec vbl pc offset value\n",
                         id, c_.driveReadsFrom);
        }
        if (c_.padCommands) {
            pads_.open(c_.out + ".padcmd");
            pads_.print("psxtrace-padcmd 1 build=%s\n# idx rec vbl port cmd\n", id);
        }
        if (c_.handlerWord) {
            handler_.open(c_.out + ".sio0");
            handler_.print("psxtrace-sio0 1 build=%s addr=0x%08X\n# idx rec vbl n\n", id, kKseg0 | c_.handlerWord);
        }
        openCardFiles(id);
        if (!c_.memory.empty()) openMemory();
        if (c_.vblankPositions) positions.open(c_);
    }
    /** @brief Create the sidecars of the memory card, the watched word and the counter reads.
     * @param id The reference id. */
    void openCardFiles(const char* id) {
        if (c_.cardActive) transfers_.open(c_.out, id, c_.cardActive);
        if (c_.cardCommands) {
            cards_.open(c_.out + ".cardwin");
            cards_.print("psxtrace-cardwin 1 build=%s\n# C idx rec port cmd sector vbl tick; cmd 52 read, 57 write\n", id);
        }
        if (c_.watchWord) {
            watch_.open(c_.out + ".watch");
            watch_.print("psxtrace-watch 1 build=%s addr=0x%08X\n# idx rec vbl pc addr value tick\n", id, kKseg0 | c_.watchWord);
        }
        if (!c_.counterReads.empty()) {
            counter_.open(c_.out + ".rcnt2");
            counter_.print("psxtrace-rcnt2 1 build=%s pcs=%zu\n# idx rec vbl pc value\n", id, c_.counterReads.size());
        }
    }
    /** @brief Write the value a listed load of root counter 2 returned.
     *
     * The load's register holds it two instructions on, after the load's
     * delay slot; what a load is and where it goes is read from the code.
     * @param pc The instruction's RAM offset.
     * @param guest The guest at it. */
    void counterRead(uint32_t pc, const Guest& guest) {
        if (counterLoad_ && pc == counterLoad_ + 8 && guest.r[29] == counterStack_) {
            counter_.print("%u %u %u 0x%08X 0x%04X\n", counterReads_++, counterRecord_, counterVbl_, kKseg0 | counterLoad_,
                           guest.r[word(counterLoad_) >> 16 & 31] & 0xFFFFu);
            counterLoad_ = 0;
        }
        for (Place& p : c_.counterReads) {
            if (p.pc != pc) continue;
            if (memoryAddress(word(pc), guest.r) != 0x1F801120u) throw std::runtime_error("--rcnt2-pc: the instruction does not load root counter 2");
            p.rows++;
            counterLoad_ = pc;
            counterStack_ = guest.r[29];
            counterRecord_ = records_;
            counterVbl_ = vbl_;
            arm_(pc + 8);
        }
    }
    /** @brief Read a word of guest RAM.
     * @param address Its address.
     * @return The word. */
    uint32_t word(uint32_t address) const {
        uint32_t v;
        memcpy(&v, ram_ + ramOffset(address), 4);
        return v;
    }
    /** @brief Report whether a VSync call that waits is pending.
     * @return True between such a call's entry and its return. */
    bool waiting() const {
        return std::any_of(waits_.begin(), waits_.end(), [](const Wait& w) { return static_cast<int32_t>(w.mode) >= 0; });
    }
    /** @brief Write one record at the anchor: its stamps and every region's hash.
     * @param guest The guest at the anchor. */
    void record(const Guest& guest) {
        const uint64_t total = regions_.hash(ram_, hashes_);
        trace_.bytes("FRMR", 4);
        trace_.put(records_);
        trace_.put(static_cast<uint32_t>(guest.tick - vblankTick_));
        trace_.put(vbl_);
        trace_.put(guest.pc);
        trace_.put(total);
        for (uint64_t h : hashes_) trace_.put(h);
        if (memory_.on()) memory_.print("%u %u %016llx\n", records_, records_, static_cast<unsigned long long>(memoryHash()));
        gte_.anchor(records_, vbl_);
        if (!c_.dumpFile.empty() && records_ == c_.dumpRecord) {
            Output file;
            file.open(c_.dumpFile);
            file.bytes(ram_, kRamSize);
            file.close();
        }
        done_ = ++records_ >= c_.records;
    }
    /** @brief Hash the recipe's pieces of RAM, in its order, as one run of words.
     * @return The FNV-1a hash over 32-bit words. */
    uint64_t memoryHash() const {
        uint64_t h = kFnvBasis;
        for (const Span& s : c_.memory)
            for (uint32_t at = s.low; at < s.high; at += 4) h = (h ^ word(at)) * kFnvPrime;
        return h;
    }
    /** @brief Create `.mem`, whose header names the pieces, or refuse one that is empty, unaligned or outside RAM. */
    void openMemory() {
        memory_.open(c_.out + ".mem");
        memory_.print("psxtrace-mem 1 build=%s fold=fnv1a64-u32", c_.referenceId.c_str());
        for (const Span& s : c_.memory) {
            if (s.low >= s.high || s.high > kRamSize || (s.low | s.high) % 4) throw std::runtime_error("--memory: not a piece of RAM");
            memory_.print(" 0x%08X:0x%08X", kKseg0 | s.low, kKseg0 | s.high);
        }
        memory_.print("%s", "\n# idx rec hash\n");
    }
    /** @brief Note a VSync call and arm its return address.
     * @param guest The guest at the function's first instruction. */
    void beginVsync(const Guest& guest) {
        waits_.push_back({records_, guest.r[4], vbl_, guest.r[31], guest.r[29], guest.tick});
        arm_(ramOffset(guest.r[31]));
    }
    /** @brief Write the row of the VSync call returning at this instruction, if one is.
     * @param pc The instruction's RAM offset.
     * @param guest The guest at it. */
    void endVsync(uint32_t pc, const Guest& guest) {
        for (size_t i = waits_.size(); i--;) {
            const Wait w = waits_[i];
            if (ramOffset(w.ra) != pc || w.sp != guest.r[29]) continue;
            waits_.erase(waits_.begin() + static_cast<std::ptrdiff_t>(i));
            if (static_cast<int32_t>(w.mode) < 0) {
                query(w, guest);
                return;
            }
            flushQueries();
            vsync_.print("%u %u %d %u %u %llu %llu %u 1 0x%08X\n", vsyncCalls_++, w.record, static_cast<int32_t>(w.mode), w.vbl, vbl_,
                         static_cast<unsigned long long>(w.tick), static_cast<unsigned long long>(guest.tick), guest.r[2], w.ra);
            return;
        }
    }
    /** @brief Write a `.vsync` row of mode -2 for a VSync callback being registered at this instruction, if one is.
     * @param pc The instruction's RAM offset.
     * @param guest The guest at the function's first instruction. */
    void vsyncCallback(uint32_t pc, const Guest& guest) {
        for (Place& p : c_.vsyncCallbacks) {
            if (p.pc != pc) continue;
            flushQueries();
            p.rows++;
            vsync_.print("%u %u -2 %u %u %llu %llu %u 1 0x%08X\n", vsyncCalls_++, records_, vbl_, vbl_, static_cast<unsigned long long>(guest.tick),
                         static_cast<unsigned long long>(guest.tick), guest.r[2], guest.r[31]);
        }
    }
    /** @brief Add a returned VSync(-1) to the open run, or start another when its answer or caller differs.
     *
     * Calls from the library's own span are counted and not written.
     * @param w The call.
     * @param guest The guest at its return. */
    void query(const Wait& w, const Guest& guest) {
        if (w.ra >= c_.skipLow && w.ra < c_.skipHigh) {
            skipped_++;
            return;
        }
        if (queries_.n && queries_.record == w.record && queries_.vbl == vbl_ && queries_.answer == guest.r[2] && queries_.ra == w.ra) {
            queries_.n++;
        } else {
            flushQueries();
            queries_ = {vsyncCalls_, w.record, vbl_, guest.r[2], w.ra, 1, w.tick, guest.tick};
        }
        vsyncCalls_++;
    }
    /** @brief Write the open run of VSync(-1) calls, if any. */
    void flushQueries() {
        const Queries q = std::exchange(queries_, {});
        if (!q.n) return;
        vsync_.print("%u %u -1 %u %u %llu %llu %u %u 0x%08X\n", q.first, q.record, q.vbl, q.vbl, static_cast<unsigned long long>(q.entered),
                     static_cast<unsigned long long>(q.returned), q.answer, q.n, q.ra);
    }
    /** @brief Write the open run of VBLANKs the kernel's handler ran on, if any. */
    void flushHandled() {
        const Handled h = std::exchange(handled_, {});
        if (h.n) handler_.print("%u %u %u %u\n", handledRows_++, h.record, h.vbl, h.n);
    }
    /** @brief Write `.evcb`: every word of the kernel's event table, whose place and size its table of tables holds. */
    void writeEventTable() {
        const uint32_t table = word(0x120), words = word(0x124) / 4;
        Output file;
        file.open(c_.out + ".evcb");
        file.print("psxtrace-evcb 1 build=%s table=0x%08X bytes=%u\n# idx rec addr value\n", c_.referenceId.c_str(), table, words * 4);
        for (uint32_t i = 0; i < words; i++) file.print("%u 0 0x%08X 0x%08X\n", i, table + i * 4, word(table + i * 4));
        file.print("# words=%u\n", words);
        file.close();
        eventWords_ = words;
    }
    /** @brief End a drive row with its bytes.
     * @param bytes The bytes.
     * @param count Their count. */
    void driveBytes(const uint8_t* bytes, uint32_t count) {
        for (uint32_t i = 0; i < count; i++) drive_.print(" %02X", bytes[i]);
        drive_.bytes("\n", 1);
    }
    /** @brief Write the trailers of the device sidecars. */
    void finishDevices() {
        cdSync_.finish(records_);
        spuTransfer_.finish(records_);
        transfers_.finish(records_);
        if (cards_.on()) cards_.print("# commands=%u records=%u\n", cardCommands_, records_);
        if (watch_.on()) watch_.print("# writes=%u records=%u\n", watched_, records_);
        if (counter_.on()) counter_.print("# reads=%u records=%u\n", counterReads_, records_);
        if (drive_.on())
            drive_.print("# commands=%u interrupts=%u reads=%u records=%u\n", driveCommands_, driveInterrupts_, driveReads_, records_);
        if (pads_.on()) pads_.print("# commands=%u records=%u\n", padCommands_, records_);
        if (memory_.on()) memory_.print("# rows=%u records=%u\n", records_, records_);
        if (handler_.on()) {
            flushHandled();
            handler_.print("# served=%u records=%u\n", handledCount_, records_);
        }
    }
    /** @brief Note a CdRead call and arm the callback registered for its end, which the game may have changed since the last one.
     * @param guest The guest at the function's first instruction. */
    void beginRead(const Guest& guest) {
        loads_.push_back({records_, vbl_, guest.line, guest.r[4], guest.r[5], guest.r[6], guest.tick});
        if (!c_.cdReadCallback) return;
        const uint32_t handler = word(c_.cdReadCallback);
        readHandler_ = handler ? ramOffset(handler) : 0;
        if (readHandler_) arm_(readHandler_);
    }
    /** @brief Close the last read still open when its callback is entered.
     * @param pc The instruction's RAM offset.
     * @param guest The guest at it; a0 holds the interrupt that ended the read. */
    void endRead(uint32_t pc, const Guest& guest) {
        if (!readHandler_ || pc != readHandler_) return;
        const auto open = std::find_if(loads_.rbegin(), loads_.rend(), [](const Load& l) { return !l.done; });
        if (open == loads_.rend()) {
            strayCallbacks_++;
            return;
        }
        open->done = true;
        open->doneRecord = records_;
        open->doneVbl = vbl_;
        open->doneLine = guest.line;
        open->doneTick = guest.tick;
        open->result = guest.r[4];
    }
    /** @brief Write the sound events the recipe places at this instruction.
     * @param pc The instruction's RAM offset.
     * @param guest The guest at it. */
    void spuEvent(uint32_t pc, const Guest& guest) {
        for (Place& p : c_.spuCalls)
            if (p.pc == pc) spuCall(p, guest);
        for (Place& p : c_.spuRegisters)
            if (p.pc == pc) spuRegister(p, guest);
    }
    /** @brief Write one libspu call that reads or moves envelope state.
     *
     * An SpuSetVoiceAttr whose mask names no pitch or envelope field is
     * counted and not written.
     * @param place The call's kind.
     * @param guest The guest at the function's first instruction. */
    void spuCall(Place& place, const Guest& guest) {
        const uint32_t* r = guest.r;
        char args[48];
        if (place.kind == "voiceattr") {
            const uint32_t mask = word(r[4] + 4);
            if (!(mask & 0x6FF70u)) {
                spuCallSkipped_++;
                return;
            }
            snprintf(args, sizeof(args), "0x%06X 0x%08X", word(r[4]), mask);
        } else if (place.kind == "setkey") {
            snprintf(args, sizeof(args), "%u 0x%06X", r[4], r[5]);
        } else if (place.kind == "spuwrite") {
            snprintf(args, sizeof(args), "0x%08X %u 0x%05X", r[4], r[5], transferAddress());
        } else {
            snprintf(args, sizeof(args), place.kind == "allkeys" ? "0x%08X" : "0x%06X", r[4]);
        }
        place.rows++;
        spuCalls_.print("%u %u %u %s 0x%08X 0x%08X %llu %s", spuCallCount_++, records_, vbl_, place.kind.c_str(), kKseg0 | place.pc, r[31],
                        static_cast<unsigned long long>(guest.tick), args);
        if (place.kind == "spuwrite")
            for (const Voice& v : voices()) spuCalls_.print(" %u:0x%05X:0x%05X:%u", v.index, v.start, v.current, v.counter);
        spuCalls_.bytes("\n", 1);
    }
    /** @brief Write one SPU register access inside the last libspu call, with the halfword a store writes.
     * @param place The access's kind.
     * @param guest The guest at the load or store. */
    void spuRegister(Place& place, const Guest& guest) {
        const uint32_t instruction = word(place.pc);
        const uint32_t address = memoryAddress(instruction, guest.r);
        char value[8] = "-";
        if (instruction >> 29 == 5) snprintf(value, sizeof(value), "0x%04X", guest.r[instruction >> 16 & 31] & 0xFFFFu);
        place.rows++;
        if (wrongAccess_.empty() && !isRegisterOf(place.kind, address)) {
            char text[80];
            snprintf(text, sizeof(text), "the --spureg instruction at 0x%08X accessed 0x%08X", kKseg0 | place.pc, address);
            wrongAccess_ = std::string(text) + ", which is no " + place.kind + " register";
        }
        spuRegisters_.print("%u %u %u %d %s 0x%08X 0x%08X %s %llu\n", spuRegisterCount_++, records_, vbl_, static_cast<int>(spuCallCount_) - 1,
                            place.kind.c_str(), kKseg0 | place.pc, address, value,
                            static_cast<unsigned long long>(guest.tick));
    }
    /** @brief Write the CdRead rows. A read whose end was not seen was given up for the next one, or is pending at the capture's end. */
    void writeLoads() {
        for (size_t i = 0; i < loads_.size(); i++) {
            const Load& l = loads_[i];
            loadsFile_.print("%zu %u %u %llu %u %u 0x%08X 0x%X ", i, l.record, l.vbl, static_cast<unsigned long long>(l.tick), l.line, l.sectors,
                             l.destination, l.mode);
            if (l.done)
                loadsFile_.print("%u %u %llu %u %u\n", l.doneRecord, l.doneVbl, static_cast<unsigned long long>(l.doneTick), l.doneLine, l.result);
            else
                loadsFile_.print("- - - - %s\n", i + 1 < loads_.size() ? "reissued" : "pending");
        }
        loadsFile_.print("# reads issued=%zu done=%zu stray_callbacks=%u records=%u\n", loads_.size(),
                         static_cast<size_t>(std::count_if(loads_.begin(), loads_.end(), [](const Load& l) { return l.done; })), strayCallbacks_,
                         records_);
    }

    Config                        c_;
    const uint8_t*                ram_;
    std::function<void(uint32_t)> arm_;
    Regions                       regions_;
    GteRow                        gte_;
    Output                        trace_, vsync_, loadsFile_, srand_, spuCalls_, spuRegisters_, drive_, pads_, handler_, memory_, cards_, watch_, counter_;
    CardTransfers                 transfers_;
    std::vector<uint64_t>         hashes_;
    std::vector<Wait>             waits_; /* VSync calls not yet returned */
    std::vector<Load>             loads_;
    Queries                       queries_ = {};
    Polls                         cdSync_, spuTransfer_;
    Handled                       handled_ = {};
    std::string                   wrongAccess_; /* the first --spureg access to another register, as a message */
    long                          countAt_ = 0;
    uint64_t                      vblankTick_ = 0;
    uint32_t                      records_ = 0, vbl_ = 0, vsyncCalls_ = 0, skipped_ = 0, seeds_ = 0;
    uint32_t                      spuCallCount_ = 0, spuCallSkipped_ = 0, spuRegisterCount_ = 0;
    uint32_t                      readHandler_ = 0, strayCallbacks_ = 0, handledCount_ = 0, handledRows_ = 0;
    uint32_t                      driveCommands_ = 0, driveInterrupts_ = 0, driveReads_ = 0, padCommands_ = 0, eventWords_ = 0;
    uint32_t                      cardCommands_ = 0, watched_ = 0, counterReads_ = 0;
    uint32_t                      counterLoad_ = 0, counterStack_ = 0, counterRecord_ = 0, counterVbl_ = 0; /* the load whose value is awaited */
    bool                          inGame_ = false, done_ = false;
};

} /* namespace oracle */
