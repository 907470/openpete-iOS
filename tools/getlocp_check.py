#!/usr/bin/env python3
"""Compare openpete's drive head with the reference's, at the position queries of a recording.

CDIRQ is a golden's .cdirq sidecar (psxtrace-cdirq 2: `C` command records,
`I` interrupt records with the response bytes). A streaming run starts at a
CdlReadS (0x1B) at the last CdlSetloc's LBA and ends at CdlPause, CdlStop or
CdlReadN; every 8-byte response to a CdlGetlocP (0x11) inside it is one answer
of the reference, its absolute position at bytes 5..7 (BCD).

LOG is the log of a replay of that golden under OPENPETE_GETLOCP_AB, which
says at each replayed answer where openpete's own head stood
(getlocp_ab_compare in games/common/psyq/psyq_thunks.cpp). --records is how
many records that replay consumed: it owes every answer recorded before that,
in order, whatever it says itself.

Judged is the rate at which the two run on. Their distance must stay what it is,
each head taken at the VBLANK of its own answer, since the game can ask at
another VBLANK than in the recording. A head that stands at the run's start, or is
still on its way to it from below, has to be one that cannot have left it yet by
that distance. How large the distance
is is not judged: openpete's seek takes another time than
the reference's, and which of the two is nearer to a console is not known
(docs/src/developer/psx-oracle.md, "The drive's seek").

--rate NUM/DEN stretches openpete's way to that many LBA per VBL: the negative
control.

Pass: every owed answer is in LOG, and none is more than --tol LBA off the
middle of its run's distances. Each one is compared; a run in which the two heads
never move together has no distance and fails. Engagement: at least --min-runs
runs; fewer is VACUOUS. Verdict line: [getlocp] runs=N answers=A of=OWED over=O
max_off=D verdict=PASS|FAIL|VACUOUS. Exit 0 PASS, 2 otherwise.
"""
import argparse
import math
import re
import sys
from fractions import Fraction

RATE = Fraction(37609, 15000)
OWN = re.compile(r"\[getlocp-ab\] vbl=(\d+) anchor=(\d+)@(\d+) model=(\d+) ref=(\d+) ")


def bcd(s):
    """Value of a hex-spelled BCD byte."""
    v = int(s, 16)
    return v // 16 * 10 + v % 16


def msf_lba(m, s, f):
    """LBA of a BCD minute, second, sector position (150-sector lead-in)."""
    return (bcd(m) * 60 + bcd(s)) * 75 + bcd(f) - 150


def recorded(path, records):
    """The streaming runs of the .cdirq at PATH before record RECORDS, as (start LBA, [(VBL, the reference's LBA) at each answer])."""
    out, cur, setloc, pend = [], None, None, None
    with open(path, encoding="ascii") as fh:
        for line in fh:
            f = line.split()
            if not f or f[0] not in ("C", "I") or int(f[2]) >= records:
                continue
            if f[0] == "C":
                pend = f[5]
                if pend == "0x02" and int(f[6]) == 3:
                    setloc = msf_lba(f[7], f[8], f[9])
                elif pend == "0x1B":
                    cur = (setloc, [])
                    out.append(cur)
                elif pend in ("0x09", "0x08"):
                    cur = None
            elif pend == "0x11" and f[5] == "8" and cur is not None:
                cur[1].append((int(f[3]), msf_lba(*f[11:14])))
                pend = None
    return out


def replayed(path):
    """The streaming runs of a replay's log, as (start LBA, [(VBL, openpete's LBA, the reference's) at each answer])."""
    out, last = [], None
    with open(path, encoding="utf-8", errors="replace") as fh:
        for m in map(OWN.search, fh):
            if m:
                now, lba, anchor, own, ref = map(int, m.groups())
                if (lba, anchor) != last:
                    last = (lba, anchor)
                    out.append((lba, []))
                out[-1][1].append((now, own, ref))
    return out


def off_the_middle(start, owed, own, stretch):
    """How far each answer is off the middle of the run's distances, those taken where both heads have left START.

    A head short of START is on its way there, as ares answers during a seek, and stands for one that waits at it."""
    owed, own = [(then, max(ref, start)) for then, ref in owed], [(now, max(lba, start), ref) for now, lba, ref in own]
    d = [(lba > start, ref > start, start + (lba - start) * stretch - ref - RATE * (now - then)) for (then, ref), (now, lba, _) in zip(owed, own)]
    both = [x for left, right, x in d if left and right]
    if not both:
        return [math.inf] * len(d)
    middle = (min(both) + max(both)) / 2
    # A head that waits at the start lies ahead of its line, which has not reached the start yet; two that wait have no distance.
    return [x - middle if left and right else min(x - middle, 0) if right else max(x - middle, 0) if left else 0 for left, right, x in d]


def main():
    """Judge one replay; return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("cdirq")
    ap.add_argument("log")
    ap.add_argument("--records", type=int, required=True)
    ap.add_argument("--rate", type=Fraction, default=RATE, metavar="NUM/DEN", help="LBA per VBL, in place of openpete's")
    ap.add_argument("--tol", type=int, default=1)
    ap.add_argument("--min-runs", type=int, default=3)
    ap.add_argument("--tag", default="")
    a = ap.parse_args()
    owed, own = recorded(a.cdirq, a.records), replayed(a.log)
    owed = [r for r in owed if r[1]]
    lost = [i for i, (start, refs) in enumerate(owed)
            if i >= len(own) or own[i][0] != start or [ref for *_, ref in own[i][1][:len(refs)]] != [ref for _, ref in refs]]
    nruns = answers = over = 0
    worst = 0.0
    for i, (start, refs) in enumerate(owed):
        if i in lost:
            print(f"run {i} from LBA {start}: the replay does not hold the {len(refs)} recorded answers")
            continue
        off = off_the_middle(start, refs, own[i][1], a.rate / RATE)
        far = max(map(abs, off))
        nruns, answers, over, worst = nruns + 1, answers + len(off), over + sum(abs(x) > a.tol for x in off), max(worst, float(far))
        print(f"run {i} from LBA {start}: {len(off)} answers, {float(far):.1f} LBA off at most")
    v = "FAIL" if lost or over else "VACUOUS" if nruns < a.min_runs else "PASS"
    print(f"[getlocp] {a.tag + ' ' if a.tag else ''}rate={a.rate} runs={nruns} answers={answers} of={sum(len(refs) for _, refs in owed)} not_replayed={len(lost)} "
          f"over={over} max_off={worst:.1f} tol={a.tol} verdict={v}")
    return 0 if v == "PASS" else 2


if __name__ == "__main__":
    sys.exit(main())
