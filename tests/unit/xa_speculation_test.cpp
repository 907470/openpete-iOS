/* tests/unit/xa_speculation_test.cpp - a rolled-back speculation leaves the
 * music where it was.
 *
 * The CD input takes back what a discarded speculation read, not what was
 * pushed. A sector pushed after the input ran dry would then play as early as
 * the input had been dry. PsyX_XA.cpp is compiled into this TU against a CD
 * input with the SPU's semantics (a dry input renders silence and takes
 * nothing; a discard puts the read side back unless the input was cleared).
 * The test runs one timeline of VBLANKs with speculations of 2 to 5 VBLANKs
 * and without, over a track whose head first stands still for a seek and whose
 * channel has short gaps; every speculation is discarded, or each third or
 * seventh adopted. It requires that every frame rendered, left and right, is
 * the same, that pushes were taken back both with the input empty at the
 * beginning and with frames waiting in it, that an adopted speculation had
 * pushed into a dry input (engagement), and that without the decoder's half of
 * the bracket the frames differ. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"     // warning-ratchet: PsyCross source compiled in unchanged; its stubs leave parameters unused
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"  // warning-ratchet: PsyCross source compiled in unchanged; ADPCM decode history GCC cannot prove set
#include "../../third_party/PsyCross/src/audio/PsyX_XA.cpp"
#pragma GCC diagnostic pop

#include <stdio.h>
#include <algorithm>
#include <array>
#include <vector>

namespace {

constexpr int kPer      = 294;  ///< output frames per LBA at double speed
constexpr int kVbl      = 735;  ///< output frames per VBLANK
constexpr int kSeek     = 17;   ///< VBLANKs the head stands at the track's start
constexpr int kVbls     = 200;
constexpr int kSectors  = 640;
constexpr int kStride   = 8;    ///< every 8th sector is the track's channel
constexpr int kRun      = 15;   ///< sectors of the channel between two gaps
constexpr int kGap      = 3;    ///< a gap's length in LBA: 1.2 VBLANKs
constexpr int kInput    = 23536; ///< frames the CD input holds
constexpr int kLongest  = 5;    ///< VBLANKs the longest speculation runs ahead

std::vector<uint8_t> s_image;

using Frame = std::array<short, 2>;   ///< left, right

/** @brief The SPU's CD input and its render, as the decoder sees them. */
struct CdInput {
    std::vector<Frame> ring;        ///< every frame pushed since the last clear
    size_t tail = 0, tail_was = 0;  ///< the next frame read, and where it stood when the speculation began
    int clears = 0, clears_was = 0;
    bool speculating = false;
    bool met_dry = false;           ///< a push of this speculation went to a dry input
    std::vector<Frame> ahead;       ///< what the open speculation rendered
    std::vector<Frame> out;         ///< what the committed VBLANKs rendered
} s_in;

int s_taken_empty = 0, s_taken_waiting = 0;   ///< discards that took pushes back, by what the input held at the beginning
int s_adopted_dry = 0;                        ///< adoptions of a speculation that pushed into a dry input

/** @brief Render one VBLANK; a dry input gives silence. */
void render() {
    for (int i = 0; i < kVbl; i++) {
        const Frame v = s_in.tail < s_in.ring.size() ? s_in.ring[s_in.tail++] : Frame{};
        (s_in.speculating ? s_in.ahead : s_in.out).push_back(v);
    }
}

/** @brief The head's position in frames from the track's start at the beginning of VBLANK v. */
long long head_at(int v) { return v <= kSeek ? 0 : (long long)(v - kSeek) * kVbl; }

/** @brief Pump the decoder and render VBLANK v. */
void vblank(int v) {
    PsyX_XA_PumpTo((int)(head_at(v + 1) / kPer), head_at(v), kPer);
    render();
}

/** @brief Run the VBLANKs after v ahead, then discard or adopt them.
 *
 * @param v The VBLANK just committed.
 * @param depth How many to run.
 * @param adopt Whether they become the timeline.
 * @param bracket Whether the decoder is told. */
void speculate(int v, int depth, bool adopt, bool bracket) {
    s_in.speculating = true;
    s_in.met_dry = false;
    s_in.ahead.clear();
    s_in.tail_was = s_in.tail;
    s_in.clears_was = s_in.clears;
    const int waiting = PsyX_SPUAL_CDInputPending();
    const unsigned long long taken = PsyX_XA_SpeculationsTakenBack();
    if (bracket) PsyX_XA_Speculate(1, 0);
    for (int d = 1; d <= depth; d++) vblank(v + d);
    s_in.speculating = false;
    if (adopt) {
        s_in.out.insert(s_in.out.end(), s_in.ahead.begin(), s_in.ahead.end());
        s_adopted_dry += s_in.met_dry;
    } else if (s_in.clears == s_in.clears_was) {
        s_in.tail = s_in.tail_was;
    }
    if (bracket) PsyX_XA_Speculate(0, adopt);
    if (PsyX_XA_SpeculationsTakenBack() != taken) (waiting ? s_taken_waiting : s_taken_empty)++;
}

/** @brief Render the timeline with a speculation of `depth` VBLANKs after each committed one.
 *
 * @param depth 0 for none.
 * @param every Every how many-th speculation is adopted; 0 for none.
 * @param bracket Whether the decoder is told of them.
 * @return What the first kVbls VBLANKs of the timeline rendered. */
std::vector<Frame> timeline(int depth, int every, bool bracket) {
    s_in = CdInput();
    PsyX_XA_Start(0, 1, 0);
    for (int v = 0, n = 1; v < kVbls; v++, n++) {
        vblank(v);
        if (!depth) continue;
        const bool adopt = every && n % every == 0;
        speculate(v, depth, adopt, bracket);
        if (adopt) v += depth;
    }
    PsyX_XA_Stop();
    s_in.out.resize((size_t)kVbls * kVbl);
    return s_in.out;
}

/** @brief Count the frames in which two timelines differ. */
int differing(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    int n = 0;
    for (size_t i = 0; i < a.size(); i++) n += a[i] != b[i];
    return n;
}

/** @brief Build the image: every kStride-th sector stereo XA audio of file 1 channel 0, kGap further on after each kRun of them. */
void build_image() {
    s_image.assign((size_t)kSectors * 2352u, 0u);
    unsigned r = 1;
    for (int k = 0, s = 0; s < kSectors; k++, s = k * kStride + k / kRun * kGap) {
        uint8_t* user = s_image.data() + (size_t)s * 2352u + 16;
        user[0] = 1;        /* file */
        user[2] = 0x64;     /* submode: audio, form 2, real time */
        user[3] = 0x01;     /* coding: stereo, 37.8 kHz, 4-bit */
        for (int g = 0; g < 18; g++)
            for (int i = 0; i < 128; i++) {
                r = r * 1103515245u + 12345u;
                user[8 + g * 128 + i] = i < 16 ? (uint8_t)0x13 : (uint8_t)(r >> 16);   /* filter 1, shift 3 */
            }
    }
    g_imageFile.size = s_image.size();
}

}  // namespace

VFILE g_imageFile = { NULL, NULL, 0, 0 };
extern "C" {
int g_cdSectorSize = 2352;
}

/** @brief Image read: copy the in-image part of the request, zeros past it.
 *
 * @param buf Receives up to es * ec bytes.
 * @param es Element size.
 * @param ec Element count.
 * @param s The image.
 * @return The whole elements read. */
size_t vfread(void* buf, size_t es, size_t ec, VFILE* s) {
    const size_t want = es * ec;
    const size_t n = s->pos >= s->size ? 0 : (want < s->size - s->pos ? want : s->size - s->pos);
    memcpy(buf, s_image.data() + s->pos, n);
    memset((uint8_t*)buf + n, 0, want - n);
    s->pos += n;
    return es ? n / es : 0;
}

/** @brief Image seek; SEEK_SET only, as the decoder uses it.
 *
 * @param s The image.
 * @param off Byte offset.
 * @param origin SEEK_SET.
 * @return 0. */
int vfseek(VFILE* s, int off, int origin) {
    if (origin == SEEK_SET) s->pos = (size_t)off;
    return 0;
}

/** @brief Image position.
 *
 * @param s The image.
 * @return The byte offset. */
int vftell(VFILE* s) { return (int)s->pos; }

/** @brief Whether an image is attached.
 *
 * @return 1. */
int PsyX_IsCDImageInit() { return 1; }

/** @brief Read-source tag stub.
 *
 * @param source Ignored.
 * @return 0. */
extern "C" int PsyX_CDFS_SetReadSource(int source) { (void)source; return 0; }

/** @brief CD input: append frames.
 *
 * @param pcm Interleaved frames.
 * @param frames Frames pushed.
 * @param channels Channels in pcm.
 * @return frames. */
int PsyX_SPUAL_CDInputPush(const short* pcm, int frames, int channels) {
    if (frames > 0 && s_in.speculating && PsyX_SPUAL_CDInputPending() == 0) s_in.met_dry = true;
    for (int i = 0; i < frames; i++) s_in.ring.push_back({ pcm[i * channels], pcm[i * channels + channels - 1] });
    return frames;
}
/** @brief CD input: the frames pushed and not yet read.
 *
 * @return The count. */
int PsyX_SPUAL_CDInputPending(void) { return (int)(s_in.ring.size() - s_in.tail); }
/** @brief CD input: the frames it can still take.
 *
 * @return The count. */
int PsyX_SPUAL_CDInputSpace(void) { return kInput - PsyX_SPUAL_CDInputPending(); }
/** @brief CD input: drop every frame. */
void PsyX_SPUAL_CDInputClear(void) {
    s_in.ring.clear();
    s_in.tail = 0;
    s_in.clears++;
}
/** @brief CD input stub.
 *
 * @param gain Ignored. */
void PsyX_SPUAL_CDInputSetGain(float gain) { (void)gain; }

/** @brief Compare the timeline with speculations to the one without.
 *
 * @return 0 on pass, 1 on failure. */
int main(void) {
    build_image();
    int fail = 0;
    const auto check = [&fail](bool ok, const char* what) {
        if (!ok) { printf("FAIL: %s\n", what); fail = 1; }
    };
    const std::vector<Frame> plain = timeline(0, 0, false);
    check(std::any_of(plain.begin(), plain.end(), [](Frame f) { return f[0] && f[1] && f[0] != f[1]; }), "no stereo sound (VACUOUS)");
    for (int ahead = 2; ahead <= kLongest; ahead++) {
        int empty = 0, waiting = 0, dry = 0;
        for (int every : { 0, 3, 7 }) {
            s_taken_empty = s_taken_waiting = s_adopted_dry = 0;
            const int off = differing(plain, timeline(ahead, every, true));
            empty += s_taken_empty, waiting += s_taken_waiting, dry += s_adopted_dry;
            const int off_bare = differing(plain, timeline(ahead, every, false));
            printf("xa_speculation_test: %d VBLANKs ahead, 1 in %d adopted: %d of %zu frames differ; without the bracket %d\n",
                   ahead, every, off, plain.size(), off_bare);
            check(off == 0, "the music is not the one without speculation");
            check(off_bare > 0, "the music without the bracket does not differ (VACUOUS)");
        }
        printf("xa_speculation_test: %d VBLANKs ahead: pushes taken back %d times from an empty input and %d times behind waiting "
               "frames, %d adoptions with a push into a dry input\n",
               ahead, empty, waiting, dry);
        check(empty > 0 && waiting > 0, "a way of taking a push back was not entered (VACUOUS)");
        check(dry > 0, "no adopted speculation had pushed into a dry input (VACUOUS)");
    }
    printf("verdict: %s\n", fail ? "FAIL" : "PASS");
    return fail;
}
