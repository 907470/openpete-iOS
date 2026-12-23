#!/usr/bin/env python3
"""diffcount.py [--suffix vk|base] <dir> <ref> <key>[,<key>...] <tag>...: pixels where each
capture differs from the reference capture of the same key.

Input: <dir>/<tag>-<key>-<suffix>.png (capture.sh and views.sh names; suffix vk, or base
for the Windows 2560x1440 base images). Per key and tag: the differing pixel count and
share, the mean absolute difference, the maximum channel difference and the count above
8 levels. With ref v0 it is the engagement check of filtered captures against nearest.
A tag identical to the reference is flagged IDENTICAL; with --engaged that
makes the exit status 1 (a filtered capture identical to nearest did not engage).
"""
import argparse
import sys

import numpy as np
from PIL import Image


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--suffix", default="vk", choices=["vk", "base"])
    ap.add_argument("--engaged", action="store_true")
    ap.add_argument("dir")
    ap.add_argument("ref")
    ap.add_argument("keys")
    ap.add_argument("tags", nargs="+")
    a = ap.parse_args()
    same = 0
    load = lambda t, k: np.asarray(Image.open(f"{a.dir}/{t}-{k}-{a.suffix}.png").convert("RGB")).astype(int)
    for k in a.keys.split(","):
        r = load(a.ref, k)
        for t in a.tags:
            d = np.abs(load(t, k) - r)
            m = d.max(axis=2)
            ident = not m.any()
            same += ident
            print(f"{k} {t} vs {a.ref}: {int((m > 0).sum())} px ({100.0 * (m > 0).mean():.3f}%) mean|d| {d.mean():.3f}"
                  f" max {int(m.max())} >8: {int((m > 8).sum())}" + ("  IDENTICAL" if ident else ""))
    return 1 if same and a.engaged else 0


if __name__ == "__main__":
    sys.exit(main())
