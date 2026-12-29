#!/usr/bin/env python3
"""runahead_music.py GAME PLAIN LED: compare two mixes of one run (OPENPETE_AUDIO_DUMP: s16 stereo, 44100 a second), without runahead and with it.

The two must be the same sample for sample, but for the places HELD names for
the game. For the reader of a red run the line also counts the gaps, silences
of 5 to 50 ms with sound on both sides, and the tracks that moved: a track
comes in where sound follows a silence of 50 ms or more. Exit 0 when the mixes
have one length and differ in no other frame; 1 when not; 3 when PLAIN cannot
judge (a gap of its own or fewer than three tracks).
runahead_music.py --self-test checks the judge on mixes made here."""
import sys
from pathlib import Path

import numpy as np

RATE = 44100
QUIET = 2        # the largest sample of a silence
SOUND = 100      # the least loudest sample of the sound beside a gap
BESIDE = 882     # frames looked at beside a gap: 20 ms

# Where the mixes may differ, as (first frame, frames): a speculation has left
# gameplay and is adopted, and the start of the next track is held to the next
# committed tick, at most one VBLANK later. The same places at --runahead 1, 2
# and 3.
HELD = {
    "spyro-1": ((4173666, 193), (7849766, 737), (11260497, 737), (14774426, 737)),
    "spyro-2": (),
}


def silences(mix):
    """(first frame, frames) of every silence of a mix."""
    level = np.abs(mix.astype(np.int32)).max(axis=1)
    edges = np.diff(np.concatenate([[0], (level <= QUIET).astype(np.int8), [0]]))
    return level, list(zip(np.flatnonzero(edges == 1).tolist(), np.flatnonzero(edges == -1).tolist()))


def read(mix):
    """The gaps of a mix as (first frame, frames), and the frames at which a track comes in."""
    level, quiet = silences(mix)
    gaps, tracks = [], []
    for a, b in quiet:
        if b == len(level):
            continue
        if b - a >= RATE // 20:
            tracks.append(b)
        elif b - a >= RATE // 200 and a and min(level[max(0, a - BESIDE):a].max(), level[b:b + BESIDE].max()) >= SOUND:
            gaps.append((a, b - a))
    return gaps, tracks


def judge(plain, led, held):
    """(exit code, one line) for the two mixes; `held` are the places in which they may differ."""
    (gaps0, tracks0), (gaps, tracks) = read(plain), read(led)
    n = min(len(plain), len(led))
    differ = np.flatnonzero((plain[:n] != led[:n]).any(axis=1))
    outside = differ[~np.any([(differ >= a) & (differ < a + f) for a, f in held] or [np.zeros(len(differ), bool)], axis=0)]
    line = (f"frames={len(led)}/{len(plain)} differ={len(differ)} outside={len(outside)} gaps={len(gaps)} "
            f"tracks={len(tracks)}/{len(tracks0)} moved={len(set(tracks) - set(tracks0))}")
    if gaps0 or len(tracks0) < 3:
        return 3, line + f" plain_gaps={len(gaps0)} verdict=VACUOUS"
    if len(outside) or len(plain) != len(led):
        at = f" first={outside[0] / RATE:.3f}s last={outside[-1] / RATE:.3f}s" if len(outside) else ""
        return 1, line + at + "".join(f" gap={a / RATE:.3f}s+{f * 1000 / RATE:.1f}ms" for a, f in gaps[:8]) + " verdict=FAIL"
    return 0, line + " verdict=PASS"


def self_test():
    """The judge on mixes made here: each fault a rollback can leave in the music, and the places it may differ in."""
    tone = (np.sin(np.arange(RATE) * 0.05) * 8000 + 9000).astype(np.int16).repeat(2).reshape(-1, 2)
    rest = np.zeros((RATE // 4, 2), np.int16)
    plain = np.concatenate([rest, tone] * 3)

    def cut(a, b, value):
        """The plain mix with frames a to b set to value."""
        mix = plain.copy()
        mix[a:b] = value
        return mix

    shifted = cut(RATE, RATE + 9000, plain[RATE + 30:RATE + 9030])
    dead_side = plain.copy()
    dead_side[RATE:, 1] = 0
    here = ((RATE, 600),)
    cases = (("the same", plain, plain, (), 0), ("a gap", plain, cut(RATE, RATE + 600, 0), (), 1),
             ("a difference in its place", plain, cut(RATE, RATE + 600, 0), here, 0), ("one frame beyond its place", plain, cut(RATE, RATE + 601, 0), here, 1),
             ("a difference elsewhere", plain, cut(3 * RATE, 3 * RATE + 9, 0), here, 1),
             ("an early track", plain, np.concatenate([rest, tone, rest[:-3000], tone, rest, tone, rest[:3000]]), (), 1),
             ("30 frames early inside a track", plain, shifted, (), 1), ("a track that dies", plain, cut(3 * RATE, len(plain), 0), (), 1),
             ("a dead side", plain, dead_side, (), 1), ("a mix that ends early", plain, plain[:-1], (), 1), ("a mix that goes on", plain, np.concatenate([plain, rest]), (), 1),
             ("a gap without runahead", cut(RATE, RATE + 600, 0), plain, (), 3), ("two tracks", plain[:RATE * 5 // 2], plain[:RATE * 5 // 2], (), 3))
    bad = 0
    for name, a, b, held, want in cases:
        got, line = judge(a, b, held)
        bad += got != want
        print(f"{'ok' if got == want else 'WRONG'}: {name}: exit {got}, {line}")
    return 1 if bad else 0


def main():
    """Read the arguments and the mixes."""
    if sys.argv[1:] == ["--self-test"]:
        return self_test()
    if len(sys.argv) != 4 or sys.argv[1] not in HELD:
        print(__doc__, file=sys.stderr)
        return 2
    code, line = judge(*(np.fromfile(p, dtype="<i2").reshape(-1, 2) for p in map(Path, sys.argv[2:])), HELD[sys.argv[1]])
    print(line)
    return code


if __name__ == "__main__":
    sys.exit(main())
