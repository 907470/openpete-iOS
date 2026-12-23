#!/usr/bin/env python3
"""border_ramp.py <game> <nlev> [--data DIR] [--eq]: texel-space border ramps of the
shared-border rules (both sides of a max-against-min border meet at one shared value), per
tier and border class.

Input: the census dumps of the first <nlev> levels with a VRAM dump (terrain-*.json and
vram-*.bin, census_sweep.sh) under DIR/<game> (DIR defaults to
$TEXFILTER_OUT/census, see tfpaths.py). Walks texel_census.level_borders, keeps each
distinct max-against-min border of two tiles whose six edge texels (A29..A31, B0..B2) are
all opaque, and samples along the border at one point per texel of its longer side.
M = (T31_A + T0_B) / 2 is the shared value of the integer rule. Per class with
1000 or more samples, mean max-channel steps in 8-bit levels:
  default  s30 |T30_A - T0_B|, s31 |T31_A - T0_B|, iM_A |M - T30_A|, iM_B |T1_B - M|,
           iM_max the larger of the two, intA |T30_A - T29_A|, intB |T1_B - T0_B|
           (results/border_ramp/s1.txt, s3.txt)
  --eq     the two rules on an equal two-texel window: hEq_mean and hEq_max (half-integer
           ramp T30_A -> T0_B -> T1_B), iEq_mean and iEq_max (T30_A -> M -> T1_B), hgt the
           share where iM_max exceeds s30, eqgt the share where iEq_max exceeds hEq_max
           (results/border_ramp/s1eq.txt)
"""
import argparse
import collections
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texel_census as T  # noqa: E402
import terrain_census as tc  # noqa: E402
import tfpaths  # noqa: E402


def colours(tile, s, ks, m):
    """Colours and opacity of the tile's texel lines ks (relative to the border edge) at m points along it."""
    mat, (u0, u1, v0, v1), P, Q, R = s
    ax = T.axis_side(s)
    a, pos, c, a0, a1 = ax
    t = (np.arange(m) + 0.5) / m
    al = np.floor(a0 + (a1 - a0) * t).astype(np.int64)
    lo, hi = (v0, v1) if a == "u" else (u0, u1)
    al = np.clip(al, lo, hi - 1)
    lo_p, hi_p = (u0, u1) if a == "u" else (v0, v1)
    out = []
    for k in ks:
        kk = (hi_p + k) if pos == "max" else (lo_p + k)
        if a == "u":
            out.append((tile.C[al - v0, kk - u0], tile.W[al - v0, kk - u0]))
        else:
            out.append((tile.C[kk - v0, al - u0], tile.W[kk - v0, al - u0]))
    return out


def mc(a, b):
    return np.abs(a - b).max(axis=-1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("game")
    ap.add_argument("nlev", type=int)
    ap.add_argument("--data", default=os.path.join(tfpaths.OUT, "census"))
    ap.add_argument("--eq", action="store_true")
    a = ap.parse_args()
    game = a.game
    vram = lambda L: L["_file"].replace("terrain-", "vram-").replace(".json", ".bin")
    levels = [L for L in tc.load_levels(os.path.join(a.data, game)) if os.path.exists(vram(L))][:a.nlev]
    if not levels:
        sys.exit(f"border_ramp: no level with a VRAM dump under {a.data}/{game}")
    acc = collections.defaultdict(lambda: collections.defaultdict(float))
    for L in levels:
        L["_acc_seen"] = {}
        vr = T.load_vram(vram(L))
        cache = {}

        def tiles(s):
            key = (s[0], s[1])
            if key not in cache:
                b = s[1]
                cache[key] = T.Tile(vr, s[0], b[0], b[1], b[2], b[3])
            return cache[key]
        uniq = collections.Counter()
        for tier, cls, uc, sA, sB in T.level_borders(L, game):
            uniq[(tier, cls, sA, sB)] += 1
        for (tier, cls, sA, sB), wt in uniq.items():
            if sA is None or sB is None:
                continue
            xa, xb = T.axis_side(sA), T.axis_side(sB)
            if not xa or not xb:
                continue
            if xb[1] == "max" and xa[1] == "min":
                sA, sB, xa, xb = sB, sA, xb, xa
            if not (xa[1] == "max" and xb[1] == "min"):
                continue
            m = max(abs(sA[3][0] - sA[2][0]), abs(sA[3][1] - sA[2][1]), abs(sB[3][0] - sB[2][0]),
                    abs(sB[3][1] - sB[2][1]))
            if m <= 0:
                continue
            tA, tB = tiles(sA), tiles(sB)
            (A29, w29), (A30, w30), (A31, w31) = colours(tA, sA, (-2, -1, 0), m)
            (B0, b0), (B1, b1), (B2, b2) = colours(tB, sB, (0, 1, 2), m)
            ok = (w29 != 0) & (w30 != 0) & (w31 != 0) & (b0 != 0) & (b1 != 0) & (b2 != 0)
            if not ok.any():
                continue
            M = (A31 + B0) / 2
            iM_max = np.maximum(mc(M, A30), mc(B1, M))
            if a.eq:
                hEq_max = np.maximum(mc(A30, B0), mc(B1, B0))
                r = dict(s30=mc(A30, B0), iM_max=iM_max,
                         hEq_mean=(mc(A30, B0) + mc(B1, B0)) / 2, iEq_mean=(mc(M, A30) + mc(B1, M)) / 2,
                         hEq_max=hEq_max, iEq_max=iM_max,
                         hgt=(iM_max > mc(A30, B0)).astype(float), eqgt=(iM_max > hEq_max).astype(float))
            else:
                r = dict(s30=mc(A30, B0), s31=mc(A31, B0), iM_A=mc(M, A30), iM_B=mc(B1, M),
                         iM_max=iM_max, intA=mc(A30, A29), intB=mc(B1, B0))
            n = int(ok.sum()) * wt
            key = (tier, cls)
            acc[key]["n"] += n
            for k, v in r.items():
                acc[key][k] += float(v[ok].sum()) * wt
    cols = (("s30", "iM_max", "hEq_mean", "iEq_mean", "hEq_max", "iEq_max", "hgt", "eqgt") if a.eq else
            ("s30", "s31", "iM_A", "iM_B", "iM_max", "intA", "intB"))
    rows = 0
    for key in sorted(acc):
        c = acc[key]
        n = c["n"]
        if n < 1000:
            continue
        rows += 1
        print(f"{key[0]:7s} {key[1]:22s} n={int(n):9d} " + " ".join(f"{k}={c[k] / n:5.2f}" for k in cols))
    if not rows:
        sys.exit("border_ramp: zero classes with 1000 samples (not engaged)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
