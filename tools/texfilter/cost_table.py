#!/usr/bin/env python3
"""cost_table.py [--res DIR] [--modes POSE...] [--split MS]: the cost table from
cost.sh's legs: GPU time per present per pose and arm.

Input: DIR/<pose>-a<arm>-r<rep>.perf.txt (tools/bugreport.py perf output, its line
"gpu (N frames): frame p50 X") and DIR/<pose>-a<arm>-r<rep>.oppl (the pace log), DIR
defaulting to $TEXFILTER_BENCH (tfpaths.py). Prime legs (-prime) are not read.

Arms are the ones the legs carry (tag <pose>-a<arm>-r<rep>), nearest (0) first; a run
without arm 0 is refused. Table: per pose, the median over repetitions of each leg's GPU
frame p50 for the nearest arm (a0), and each other arm's difference from it; beside it the spread of the
repetitions per arm and the mean GPU time per present over every leg of the arm (from the pace
logs). A pose with fewer than three repetitions of an arm is refused (exit 1).

--modes: for each named pose, per leg the two states of GPU time per present split at --split ms
(default 1.2, the Sunrise Spring gap): mean and share of each, the switch rate between
consecutive presents, the run lengths, and the per-leg quantiles; then per arm the mean
high-state share. A pose whose time alternates between two values is compared per state,
not by median.
"""
import argparse
import collections
import glob
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tfpaths  # noqa: E402

sys.path.insert(0, os.path.join(tfpaths.REPO, "tools"))
import bugreport as br  # noqa: E402

POSES = [("skelos", "Skelos Badlands (Spyro 2)"), ("ctls1", "Stone Hill top-down (Spyro 1)"),
         ("bmfog", "Beast Makers fog (Spyro 1)"), ("mbvista", "Misty Bog vista (Spyro 1)"),
         ("ctls3", "Sunrise Spring top-down (Spyro 3)"), ("dm2", "Dino Mines area 2 (Spyro 3)")]
LEG = re.compile(r"^(?P<pose>[a-z0-9]+)-a(?P<arm>[a-z0-9]+)-r(?P<rep>\d+)$")


def legs(res):
    """{(pose, arm): {rep: path stem}} over the scored legs in res."""
    out = collections.defaultdict(dict)
    for f in glob.glob(os.path.join(res, "*.perf.txt")):
        m = LEG.match(os.path.basename(f)[:-len(".perf.txt")])
        if m:
            out[(m["pose"], m["arm"])][int(m["rep"])] = f[:-len(".perf.txt")]
    return out


def p50(stem):
    m = re.search(r"gpu \(\d+ frames\): frame p50 ([0-9.]+)", open(stem + ".perf.txt").read())
    if not m:
        sys.exit(f"cost_table: no gpu line in {stem}.perf.txt")
    return float(m.group(1))


def gpu_frames(stem):
    """The leg's PACE_GPU_FRAME records (GPU time per present) as dicts (bugreport.gpu_decode)."""
    _, recs = br.pace_records(open(stem + ".oppl", "rb").read())
    return [br.gpu_decode(r) for r in recs if r[0] == br.PACE_GPU_FRAME]


def arms_of(L):
    """The arms the legs carry, nearest ("0") first, the rest sorted."""
    arms = sorted({arm for _, arm in L})
    if "0" not in arms:
        sys.exit("cost_table: no nearest arm (a0) legs")
    return ["0"] + [a for a in arms if a != "0"]


def table(L):
    arms = arms_of(L)
    names = ",".join(f"a{a}" for a in arms)
    print("pose\tnearest_ms\t" + "".join(f"arm{a}_delta\t" for a in arms[1:])
          + f"rep_spread_ms({names})\tmean_ms({names})")
    for pose, label in POSES:
        med, spread, mean = {}, [], []
        for arm in arms:
            reps = L.get((pose, arm), {})
            if len(reps) < 3:
                sys.exit(f"cost_table: {pose} arm {arm} has {len(reps)} repetitions")
            v = sorted(p50(s) for s in reps.values())
            med[arm] = float(np.median(v))
            spread.append(v[-1] - v[0])
            mean.append(float(np.mean([x["frame_ms"] for s in reps.values() for x in gpu_frames(s)])))
        print(f"{label}\t{med['0']:.3f}\t" + "".join(f"{med[a] - med['0']:+.3f}\t" for a in arms[1:])
              + ",".join(f"{x:.3f}" for x in spread) + "\t" + ",".join(f"{x:.3f}" for x in mean))


def modes(L, poses, split):
    arms = arms_of(L)
    for pose in poses:
        share = collections.defaultdict(list)
        for arm in arms:
            for rep, stem in sorted(L.get((pose, arm), {}).items()):
                fr = np.array([x["frame_ms"] for x in gpu_frames(stem)])
                hi = fr > split
                sw = (hi[1:] != hi[:-1]).mean()
                runs = np.diff(np.flatnonzero(np.diff(np.r_[-1, hi.astype(int), -1]) != 0))
                q = np.percentile(fr, [10, 25, 50, 75, 90, 99])
                share[arm].append(hi.mean())
                lo_m = fr[~hi].mean() if (~hi).any() else float("nan")
                hi_m = fr[hi].mean() if hi.any() else float("nan")
                print(f"{pose}-a{arm}-r{rep}  n {len(fr)}  mean {fr.mean():.3f}  low {lo_m:.3f} ({100 * (~hi).mean():.1f}%)"
                      f"  high {hi_m:.3f} ({100 * hi.mean():.1f}%)  switch/present {sw:.3f}"
                      f"  run p50/p90/max {np.median(runs):.0f}/{np.percentile(runs, 90):.0f}/{runs.max()}"
                      f"  q10/25/50/75/90/99 " + " ".join(f"{v:.3f}" for v in q))
        print(f"{pose}: high-state share by arm " + ", ".join(
            f"a{arm} {100 * np.mean(share[arm]):.1f}%" for arm in arms if share[arm]))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--res", default=tfpaths.BENCH)
    ap.add_argument("--modes", nargs="*")
    ap.add_argument("--split", type=float, default=1.2)
    a = ap.parse_args()
    L = legs(a.res)
    if not L:
        sys.exit(f"cost_table: no legs under {a.res}")
    if a.modes:
        modes(L, a.modes, a.split)
    else:
        table(L)
    return 0


if __name__ == "__main__":
    sys.exit(main())
