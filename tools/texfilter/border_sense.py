#!/usr/bin/env python3
"""border_sense.py <game> [--data DIR]: the orientation relation of every terrain border the
texel census walks, per tier and border class (results/border_ramp/sense-s<n>.txt).

Input: the census dumps (terrain-*.json, census_sweep.sh) under DIR/<game> (DIR defaults
to $TEXFILTER_OUT/census, see tfpaths.py). Per border: which side of each tile it lies on
(min, max, or diag for a border along no tile axis), whether the two tiles run the same
way along it (par) or opposite (anti), and -len when the two sides span different texel
lengths. Prints the count and share of each (sides, sense) pair per class.
"""
import argparse
import collections
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texel_census as T  # noqa: E402
import terrain_census as tc  # noqa: E402
import tfpaths  # noqa: E402
import borderclass as bc  # noqa: E402
ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
ap.add_argument("game")
ap.add_argument("--data", default=os.path.join(tfpaths.OUT, "census"))
a = ap.parse_args()
game = a.game
levels = tc.load_levels(os.path.join(a.data, game))
if not levels:
    sys.exit(f"border_sense: no level under {a.data}/{game}")
cnt = collections.defaultdict(collections.Counter)
for L in levels:
    for tier, cls, uc, sA, sB in T.level_borders(L, game):
        if sA is None or sB is None:
            cnt[(tier, cls)]["none"] += 1; continue
        pa, pb, same, dlen = bc.side_positions(sA, sB)
        pair = "|".join(sorted([pa, pb]))
        sense = "na" if same is None else ("par" if same else "anti") + ("-len" if dlen else "")
        cnt[(tier, cls)][(pair, sense)] += 1
        cnt[(tier, cls)]["tot"] += 1
for k in sorted(cnt):
    c = cnt[k]; tot = c["tot"]
    print(k[0], k[1], "total", tot)
    for kk, v in sorted((x for x in c.items() if x[0] != "tot"), key=lambda x: -x[1]):
        print(f"    {str(kk):32s} {v:9d} {100.0*v/max(tot,1):6.2f}%")
