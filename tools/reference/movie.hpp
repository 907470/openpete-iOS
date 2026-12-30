/* tools/reference/movie.hpp - a controller movie played into the reference's port 1, keyed as openpete keys it.
 *
 * A consume-keyed .bk2 holds one row per pad state the game buffers. The
 * game's VSync callback appends one state to a ring at each VBLANK and its
 * consumer drains the ring, so a row's place is the pair (entries of the
 * consumer so far, VBLANKs since the last one). "Input Groups.txt" holds the
 * row count of each entry; "Input Log.txt" the rows. The same movie played by
 * openpete's --bk2 gives the game the same states although the two boot in
 * different times.
 *
 * The game's pad library hands its buffer, at each VBLANK, what the poll of
 * the VBLANK before received, and polls again after it. So a poll is answered
 * with the row of the next VBLANK, whose place depends on whether the consumer
 * runs in between. A pass over the capture counts the VBLANKs of each entry and
 * the next pass answers by those counts; a pass in which no answer turned out
 * to be another row's is the capture.
 *
 * That says nothing of a movie that never reached the game, so such a pass is
 * refused (refusal()): the consumer has to have run, polls to have been
 * answered, each by the pad in analog mode, and no VBLANK to have seen two,
 * of which the game's library would have kept the last alone. */
#ifndef OPENPETE_REFERENCE_MOVIE_HPP
#define OPENPETE_REFERENCE_MOVIE_HPP

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace oracle {

/* What a pad answers a poll with after its id: two button bytes, 0 pressed, then right X, right Y, left X, left Y. */
using PadBytes = std::array<uint8_t, 6>;

/* A consume-keyed movie and the place it has reached. */
class Movie {
public:
    /** @brief Parse a movie's two texts; throws on a layout other than one analog pad's.
     * @param log "Input Log.txt".
     * @param groups "Input Groups.txt". */
    void load(const std::string& log, const std::string& groups) {
        std::istringstream lines(log);
        bool keyed = false;
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("LogKey:", 0) == 0) keyed = line.rfind(kLogKey, 0) == 0 && line.find("P2") == std::string::npos;
            else if (!line.empty() && line[0] == '|') rows_.push_back(decode(line));
        }
        if (!keyed) throw std::runtime_error("the movie is not of one analog pad in port 1");
        std::istringstream counts(groups);
        uint64_t total = 0;
        for (uint32_t n; counts >> n; total += n) {
            first_.push_back(static_cast<uint32_t>(total));
            count_.push_back(n);
        }
        if (!counts.eof() || first_.empty() || total != rows_.size()) throw std::runtime_error("the movie's groups do not count its rows");
        if (rows_.empty()) throw std::runtime_error("the movie holds no row");
    }
    /** @brief Report whether a movie is loaded.
     * @return True when one is. */
    bool on() const { return !rows_.empty(); }
    /** @brief Note the consumer's entry: the next state opens its group. */
    void consumed() { counts_.push_back(0); }
    /** @brief Take the VBLANKs of each entry that an earlier pass counted.
     * @param counts Those of entry 0 first. */
    void expect(std::vector<uint32_t> counts) { expected_ = std::move(counts); }
    /** @brief Return the VBLANKs of each entry so far, for the next pass's expect().
     * @return Those of entry 0 first. */
    const std::vector<uint32_t>& counted() const { return counts_; }
    /** @brief Note a VBLANK: the game takes the last answer as the state of the place now reached. */
    void vblank() {
        counts_.back()++;
        if (!std::exchange(polled_, false)) {
            silent_++;
            return;
        }
        polls_++;
        if (row(place()) != given_) wrong_++;
    }
    /** @brief Note that the game polls the pad; answer() follows at once unless the pad is in digital mode. */
    void asked() { unanswered_ += std::exchange(asked_, true); }
    /** @brief Answer a poll with the state of the next VBLANK.
     * @return The bytes. */
    PadBytes answer() {
        asked_ = false;
        twice_ += polled_;
        Place next = place();
        next.at = counts_.back();
        if (next.group < expected_.size() && next.at >= expected_[next.group]) {
            next.at = 0;
            do next.group++;
            while (next.group < expected_.size() && !expected_[next.group]);
        }
        polled_ = true;
        return given_ = row(next);
    }
    /** @brief Return the state openpete gives the game at the VBLANK last noted.
     *
     * Past its group's count the group's last row holds, and in a group of no
     * rows the row before it. Outside the movie the pad is at rest.
     * @return The bytes. */
    PadBytes state() const { return row(place()); }
    /** @brief Return the answers that were another state's than the game took them for.
     * @return The count; the capture stands when it is 0. */
    uint32_t wrong() const { return wrong_; }
    /** @brief Return the consumer's entries so far.
     * @return The count. */
    uint32_t entries() const { return static_cast<uint32_t>(counts_.size()) - 1; }
    /** @brief Return why a pass without a wrong answer is no capture of the movie all the same.
     * @return The reason, or an empty text. */
    std::string refusal() const {
        if (!entries()) return "the movie's consumer never ran: check --bk2-consume-pc";
        if (unanswered_ || asked_) return std::to_string(unanswered_ + asked_) + " polls were answered by a pad that was not in analog mode";
        if (!polls_) return "the game polled no pad while the movie played";
        if (twice_) return std::to_string(twice_) + " polls were a VBLANK's second, whose first is not checked";
        return {};
    }
    /** @brief Return what the run took of the movie, as `name=value` words.
     * @return The text. */
    std::string summary() const {
        char text[200];
        snprintf(text, sizeof(text), "entries=%u groups=%zu rows=%zu polls=%u silent=%u digital=%u twice=%u wrong=%u", entries(), first_.size(),
                 rows_.size(), polls_, silent_, unanswered_ + asked_, twice_, wrong_);
        return text;
    }

private:
    /* A state's place: the consumer's entries before it, the states since the last one. */
    struct Place {
        uint32_t group, at;
    };

    static constexpr const char* kLogKey =
        "LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|P1 RStick Y|P1 Up|P1 Down|P1 Left|P1 Right|"
        "P1 Select|P1 Start|P1 Square|P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|P1 L3|P1 R3|P1 MODE|";
    static constexpr PadBytes kRest = {0xFF, 0xFF, 0x80, 0x80, 0x80, 0x80};

    /** @brief Return the place of the VBLANK last noted.
     * @return It; the first of the group before any VBLANK. */
    Place place() const { return {entries(), counts_.back() ? counts_.back() - 1 : 0}; }
    /** @brief Return the state at a place.
     * @param p The place.
     * @return Its row's bytes, or the pad at rest outside the movie. */
    PadBytes row(const Place& p) const {
        if (p.group >= first_.size() || (p.group + 1 == first_.size() && p.at >= count_[p.group])) return kRest;
        const uint32_t n = count_[p.group];
        return rows_[n ? first_[p.group] + (p.at < n ? p.at : n - 1) : first_[p.group] - (first_[p.group] > 0)];
    }
    /** @brief Decode one row of the log.
     * @param line `|disc,...|lx, ly, rx, ry,BUTTONS|`, a button's place holding '.' while it is up.
     * @return The pad's bytes. */
    static PadBytes decode(const std::string& line) {
        /* The bit in the pad's 16, low byte first, of each button in the log's order; MODE has none. */
        static constexpr uint8_t bit[16] = {4, 6, 7, 5, 0, 3, 15, 12, 13, 14, 10, 11, 8, 9, 1, 2};
        const size_t start = line.find('|', 1);
        unsigned lx, ly, rx, ry;
        char buttons[18] = {};
        if (start == std::string::npos ||
            sscanf(line.c_str() + start, "|%u,%u,%u,%u,%17[^|]|", &lx, &ly, &rx, &ry, buttons) != 5 || strlen(buttons) != 17 ||
            (lx | ly | rx | ry) > 255)
            throw std::runtime_error("the movie holds a row that cannot be read: " + line);
        if (buttons[16] != '.') throw std::runtime_error("the movie presses the pad's analog button, which the reference does not play");
        uint32_t up = 0xFFFF;
        for (int i = 0; i < 16; i++)
            if (buttons[i] != '.') up &= ~(1u << bit[i]);
        return {static_cast<uint8_t>(up), static_cast<uint8_t>(up >> 8), static_cast<uint8_t>(rx), static_cast<uint8_t>(ry),
                static_cast<uint8_t>(lx), static_cast<uint8_t>(ly)};
    }

    std::vector<PadBytes> rows_;
    std::vector<uint32_t> first_, count_; /* per group: its first row, its row count */
    std::vector<uint32_t> counts_{0};     /* VBLANKs of each entry so far */
    std::vector<uint32_t> expected_;      /* the same from an earlier pass */
    PadBytes              given_ = kRest; /* the last answer */
    uint32_t              polls_ = 0, wrong_ = 0; /* VBLANKs after an answered poll; those whose answer was another's */
    uint32_t              silent_ = 0;            /* VBLANKs after no poll, as while a card holds the port */
    uint32_t              unanswered_ = 0, twice_ = 0;
    bool                  polled_ = false; /* a poll was answered since the last VBLANK */
    bool                  asked_ = false;  /* a poll was asked and not answered yet */
};

} /* namespace oracle */

#endif
