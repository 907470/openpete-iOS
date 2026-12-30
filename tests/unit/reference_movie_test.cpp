/* tests/unit/reference_movie_test.cpp - the reference recorder and openpete place a movie's rows alike.
 *
 * tools/reference/movie.hpp plays a consume-keyed .bk2 into the reference
 * emulator, core/record/bk2_movie.c into openpete. Both walk every group of
 * the movies named on the command line, some VBLANKs past each group's rows
 * and past the last group, and must answer each poll with the same buttons
 * and sticks. Texts the recorder must refuse follow. */
#include "bk2_movie.h"
#include "miniz.h"

#include "../../tools/reference/movie.hpp"

#include <cstdio>
#include <string>

static int s_failed;

/** @brief Count a failed expectation and print it.
 * @param ok The expectation.
 * @param what Its text. */
static void expect(bool ok, const std::string& what) {
    if (ok) return;
    s_failed++;
    fprintf(stderr, "FAIL %s\n", what.c_str());
}

/** @brief Return one text of a .bk2.
 * @param path The movie.
 * @param name The entry.
 * @return Its bytes; empty when it cannot be read. */
static std::string entry(const char* path, const char* name) {
    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_file(&zip, path, 0)) return {};
    size_t size = 0;
    void*  data = mz_zip_reader_extract_file_to_heap(&zip, name, &size, 0);
    std::string text(static_cast<const char*>(data), data ? size : 0);
    mz_free(data);
    mz_zip_reader_end(&zip);
    return text;
}

/** @brief Return the bytes a pad answers with for a row of openpete's reader, at rest outside the movie.
 * @param m The movie.
 * @param row The row, as bk2_movie_group_row gives it.
 * @return Buttons, right stick, left stick. */
static oracle::PadBytes padBytes(const bk2_movie_t& m, int row) {
    if (row < 0 || row >= m.frame_count) return {0xFF, 0xFF, 0x80, 0x80, 0x80, 0x80};
    const bk2_frame_t& f = m.frames[row];
    return {static_cast<uint8_t>(f.buttons), static_cast<uint8_t>(f.buttons >> 8), f.axes[2], f.axes[3], f.axes[0], f.axes[1]};
}

/** @brief Compare the two readers over one movie.
 * @param path The .bk2.
 * @return The answers compared. */
static unsigned compare(const char* path) {
    bk2_movie_t m = {};
    if (bk2_movie_load(path, &m) || m.row_key != BK2_ROW_KEY_CONSUME) {
        expect(false, std::string(path) + " is no consume-keyed movie");
        return 0;
    }
    oracle::Movie movie;
    movie.load(entry(path, "Input Log.txt"), entry(path, "Input Groups.txt"));
    unsigned compared = 0;
    for (int g = 0; g < m.group_count + 2; g++) {
        const unsigned rows = g < m.group_count ? static_cast<unsigned>(m.group_rows[g]) : 0;
        for (unsigned j = 0; j < rows + 3; j++, compared++) {
            movie.vblank();
            if (movie.state() == padBytes(m, bk2_movie_group_row(&m, g, j))) continue;
            expect(false, std::string(path) + ": group " + std::to_string(g) + " poll " + std::to_string(j));
            g = m.group_count + 2;
            break;
        }
        movie.consumed();
    }
    bk2_movie_free(&m);
    return compared;
}

/** @brief Play a movie as the reference does, a poll in each VBLANK, the consumer after a number of them that varies.
 * @param movie The movie.
 * @param shift What the pattern of VBLANKs per entry starts with. */
static void play(oracle::Movie& movie, unsigned shift) {
    static const unsigned vblanks[] = {2, 2, 3, 0, 2, 1, 7};
    for (unsigned g = 0; g < 400; g++) {
        for (unsigned j = 0; j < vblanks[(g + shift) % 7]; j++) {
            movie.vblank();
            movie.asked();
            movie.answer();
        }
        movie.consumed();
    }
}

/** @brief Check that a pass in which the movie did not reach the game is refused though no answer was wrong, and one in which it did is not.
 * @param log A movie's input log.
 * @param groups Its groups. */
static void unplayed(const std::string& log, const std::string& groups) {
    /* What happens at each of a hundred VBLANKs: c the consumer, a a poll asked, A its answer. */
    static const struct {
        const char *what, *steps, *refusal;
    } passes[] = {
        {"a movie played once a VBLANK", "caA", ""},
        {"a consumer that never runs", "aA", "never ran"},
        {"a game that polls no pad", "c", "polled no pad"},
        {"a pad in digital mode", "ca", "not in analog mode"},
        {"two polls a VBLANK", "caAaA", "second"},
    };
    for (const auto& pass : passes) {
        oracle::Movie movie;
        movie.load(log, groups);
        movie.expect(std::vector<uint32_t>(200, 1)); /* one VBLANK an entry, so that every answer is right */
        for (int i = 0; i < 100; i++) {
            for (const char* step = pass.steps; *step; step++) *step == 'c' ? movie.consumed() : *step == 'a' ? movie.asked() : (void)movie.answer();
            movie.vblank();
        }
        const std::string why = movie.refusal();
        expect(*pass.refusal ? why.find(pass.refusal) != std::string::npos : why.empty(), std::string(pass.what) + ": '" + why + "'");
    }
}

/** @brief Check that a pass with the counts of the one before answers every poll right, and that wrong answers are counted.
 * @param log A movie's input log.
 * @param groups Its groups. */
static void passes(const std::string& log, const std::string& groups) {
    oracle::Movie first, second, other;
    for (oracle::Movie* m : {&first, &second, &other}) m->load(log, groups);
    play(first, 0);
    expect(first.wrong() > 0, "a pass without counts answers some polls wrong");
    second.expect(first.counted());
    play(second, 0);
    expect(second.wrong() == 0 && second.counted() == first.counted(), "a pass with the right counts answers every poll right");
    other.expect(first.counted());
    play(other, 1);
    expect(other.wrong() > 0, "a pass whose counts changed does not stand");
}

/// @brief The log key of a movie of one analog pad, with its section's head.
static const char* const kHead = "[Input]\nLogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|P1 RStick Y|P1 Up|P1 Down|P1 Left|P1 Right|"
                                 "P1 Select|P1 Start|P1 Square|P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|P1 L3|P1 R3|P1 MODE|\n";

/** @brief Check the bytes of a movie whose four axes all differ and whose last row is not at rest.
 *
 * A group that is not the last holds its last row; past the last one's rows the pad is at rest. */
static void by_hand() {
    oracle::Movie movie;
    movie.load(std::string(kHead) + "|    1,...|1,2,3,4,.................|\n|    1,...|5,6,7,8,.................|\n", "1\n1\n");
    const oracle::PadBytes first = {0xFF, 0xFF, 3, 4, 1, 2}, last = {0xFF, 0xFF, 7, 8, 5, 6}, rest = {0xFF, 0xFF, 0x80, 0x80, 0x80, 0x80};
    movie.vblank();
    expect(movie.state() == first, "the axes of a row are right X, right Y, left X, left Y");
    movie.vblank();
    expect(movie.state() == first, "a group holds its last row until the next one");
    movie.consumed();
    movie.vblank();
    expect(movie.state() == last, "the last group's row");
    movie.vblank();
    expect(movie.state() == rest, "the pad is at rest past the movie's end");
}

/** @brief Return a movie of one analog pad whose every row holds another stick position.
 * @param rows The rows, two a group.
 * @param groups Receives the groups.
 * @return The input log. */
static std::string moving(unsigned rows, std::string& groups) {
    std::string log = kHead;
    for (unsigned i = 0; i < rows; i++) log += "|    1,...|" + std::to_string(i % 251) + "," + std::to_string(i / 251) + ",128,128,.................|\n";
    for (unsigned i = 0; i < rows / 2; i++) groups += "2\n";
    return log;
}

/** @brief Report whether the recorder refuses a movie's texts.
 * @param log The input log.
 * @param groups The groups.
 * @return True when load() throws. */
static bool refuses(const std::string& log, const std::string& groups) {
    try {
        oracle::Movie().load(log, groups);
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

/** @brief Compare the readers over the named movies, then check the refusals on the first one's texts.
 * @param argc Argument count.
 * @param argv The movies.
 * @return 0 when everything held. */
static int run(int argc, char** argv) {
    unsigned compared = 0;
    for (int i = 1; i < argc; i++) compared += compare(argv[i]);
    const std::string log = entry(argv[1], "Input Log.txt"), groups = entry(argv[1], "Input Groups.txt");
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string text = log;
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    expect(!refuses(log, groups), "the movie itself is taken");
    expect(refuses(log, groups + "1\n"), "a group too many");
    expect(refuses(log, groups + "x\n"), "a group that is no number");
    expect(refuses(log, ""), "no groups");
    expect(refuses(log.substr(0, log.find("\n|") + 1), "0\n"), "no rows");
    expect(refuses(with("P1 L3|P1 R3", "P1 R3|P1 L3"), groups), "buttons in another order");
    expect(refuses(with("P1 MODE|", "P1 MODE|#P2 Up|"), groups), "a second pad");
    expect(refuses(with(".|\n", "M|\n"), groups), "the analog button pressed");
    expect(refuses(with(".|\n", "|\n"), groups), "a button column missing");
    expect(refuses(with("  128,", "  256,"), groups), "a stick outside a byte");
    std::string pairs;
    const std::string sticks = moving(1200, pairs);
    passes(sticks, pairs);
    unplayed(sticks, pairs);
    by_hand();
    printf("[reference-movie] movies=%d answers=%u failed=%d\n", argc - 1, compared, s_failed);
    return s_failed || !compared;
}

/** @brief Run the checks over the movies named on the command line.
 * @param argc Argument count.
 * @param argv The movies.
 * @return 0 when everything held, 1 when something did not or a movie cannot be read, 64 without a movie. */
int main(int argc, char** argv) {
    if (argc < 2) return 64;
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        printf("[reference-movie] %s\n", error.what());
        return 1;
    }
}
