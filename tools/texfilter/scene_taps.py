#!/usr/bin/env python3
"""scene_taps.py DUMPDIR... - taps outside the art of the faces a rectangle bounds.

Reads the scene texel dumps (OPENPETE_TF_DUMP, tf-<feed key>.tsv) of the given
directories. For every drawn triangle of a reflection, sprite, flame, tracer or
drop shadow: the texels some coordinate inside it weighs above 0 at
half-integer centres, once those its bound word keeps and once all of them,
which is the control. A kept texel outside the art is foreign.

The art is found without the word: for a sprite, a tracer or a shadow the box
of the triangle's own UVs, corner texels included; for a flame the union of
those boxes over the capture's flame triangles with the same page and CLUT;
for a reflection the map (MAPS).

Per class: captures it was seen in, triangles, kept taps, foreign ones, the
control's foreign ones, texels of the art the bound leaves out (lost; a flame
strand's taps in the next strand), nearest texels outside the art, triangles
without a rectangle. A tool run by hand on dumps, wired to no test: the bound's
gate is tests/harness/check_texel_bound.sh. Exit 0 when every class seen has no foreign tap, a
rectangle on every triangle and a control that shows some; 1 otherwise, also
when nothing was seen.
"""
import collections
import glob
import sys

import numpy as np

import scene_bound
from scene_dump import bound, rows, surface

# The environment maps by page origin: Spyro 1's goes round after 128 columns
# and holds its first 64 again behind them. Spyro 2's and 3's are 128 square.
MAPS = {("768", "0"): (0, 0, 191, 127)}
MAP_DEFAULT = (0, 0, 127, 127)
CLASSES = ("reflection", "particle", "flame", "zap", "tracer ribbon", "tracer mesh", "shadow")
COLUMNS = ("triangles", "taps", "foreign", "control foreign", "lost", "nearest outside", "no word")


def uvs(r):
    """The triangle's three UVs."""
    return tuple((float(r[f"u{k}"]), float(r[f"v{k}"])) for k in range(3))


def box(q):
    """The inclusive texel box of three UVs."""
    us, vs = zip(*q)
    return int(np.floor(min(us))), int(np.floor(min(vs))), int(np.ceil(max(us))), int(np.ceil(max(vs)))


def inside(boxes, X, Y):
    """Which texels lie in one of the boxes."""
    ok = np.zeros(X.shape, bool)
    for u0, v0, u1, v1 in boxes:
        ok |= (X >= u0) & (Y >= v0) & (X <= u1) & (Y <= v1)
    return ok


def count(q, word, art):
    """The columns of one triangle from `taps` to `nearest outside`."""
    X, Y = scene_bound.grid(q)
    use, own, kept = scene_bound.contributes(q, X, Y), inside(art, X, Y), inside((word,), X, Y)
    near = scene_bound.squares_meet(q, X, Y, 0, 1)
    return [int(m.sum()) for m in (use & kept, use & kept & ~own, use & ~own, use & own & ~kept, near & ~own)]


def main(dirs):
    """Judge every dump of the directories; return the exit code."""
    files = [f for d in dirs for f in sorted(glob.glob(d + "/tf-*.tsv"))]
    C, seen, memo = collections.defaultdict(collections.Counter), collections.defaultdict(set), {}
    for f in files:
        drawn = [(surface(r), (r["tpx"], r["tpy"], r["cx"], r["cy"]), r) for r in rows(f)]
        strands = collections.defaultdict(set)
        for cls, mat, r in drawn:
            if cls == "flame":
                strands[mat].add(box(uvs(r)))
        for cls, mat, r in drawn:
            if cls not in CLASSES:
                continue
            seen[cls].add(f)
            C[cls]["triangles"] += 1
            w0, _, kind = bound(r)
            if kind != 2:
                C[cls]["no word"] += 1
                continue
            q, word = uvs(r), tuple(w0 >> s & 255 for s in (0, 8, 16, 24))
            art = (tuple(sorted(strands[mat])) if cls == "flame" else
                   (MAPS.get(mat[:2], MAP_DEFAULT),) if cls == "reflection" else (box(q),))
            if (q, word, art) not in memo:
                memo[q, word, art] = count(q, word, art)
            for name, n in zip(COLUMNS[1:6], memo[q, word, art]):
                C[cls][name] += n
    print(f"{len(files)} captures")
    bad = not C
    for cls in CLASSES:
        c = C.get(cls)
        if c is None:
            print(f"{cls:14s} not seen")
            continue
        fails = c["foreign"] or c["no word"] or not c["control foreign"]
        bad |= bool(fails)
        print(f"{cls:14s} seen in {len(seen[cls]):3d}  " + "  ".join(f"{n} {c[n]}" for n in COLUMNS), "FAIL" if fails else "ok")
    return int(bad)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1:]))
