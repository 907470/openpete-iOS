#!/usr/bin/env python3
"""walk-filter.py PREFIX --kind full|ab --classes A,B --vbl N [--plant NAME] -
the verdict on one row of tests/harness/check_walk_filter.sh, whose header
states the legs and the criteria.

PREFIX.<leg>-vk.png and PREFIX.<leg>.log are the legs' pictures and logs.
Classes read off the walk leg's last [walk-bound] line at or before the VBL:
cell, blend, lad, ladblend, bank, rim, ring32, ring64, odd; ring is either
ring. Pixels of ring and lad come from the paint leg.

Exit 0 pass (under --plant: the row failed where the plant has to fail it),
1 otherwise.
"""
import argparse
import re
import sys

import numpy as np
from PIL import Image

PAINT_RING, PAINT_LAD = 32, 16     # op_sf_paint's blue bits
MUST_FAIL = {"outer": {"tile"}, "inner": {"tile", "border"}, "noring": {"tile"}}


def picture(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(int)


def apart(a, b):
    return np.abs(a - b).max(2)


def census(path, vbl):
    """The fields of the last [walk-bound] line at or before the VBL, {} without one."""
    out = {}
    for line in open(path, errors="replace"):
        m = re.match(r"\[walk-bound\] frame=(\d+) (.*)", line)
        if m and int(m.group(1)) <= vbl:
            out = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", m.group(2))}
    return out


def retained(path):
    """The most sectors a present drew from the retained mesh."""
    n = [int(v) for v in re.findall(r"\[tgpu-cen f=\d+\] sub=\d+ secs=(\d+)", open(path, errors="replace").read())]
    return max(n, default=0)


def neighbour_mask(img):
    """Pixels of the reads leg whose census word (op_nbr_census_word) names a tap that read a neighbour; the clear colour, which every other pixel shows, is left out."""
    hits = ((img[..., 1] >> 3) & 7) != 0
    form = (img[..., 0] & 3) != 0
    key = (img * (65536, 256, 1)).sum(2)
    values, counts = np.unique(key, return_counts=True)
    return hits & form & (key != values[counts.argmax()])


def painted(img):
    """Fragments the filter drew (red full, green a multiple of 64), and among them those of a ring and on the ladder. Additive layers add 64 each and their class bits, so the bits stand in the sum until it clamps; an averaged layer leaves no multiple of 16."""
    on = (img[..., 0] == 255) & (img[..., 1] % 64 == 0) & (img[..., 2] >= 64)
    told = on & (img[..., 2] < 255) & (img[..., 2] % 16 == 0)
    return on, told & ((img[..., 2] & PAINT_RING) != 0), told & ((img[..., 2] & PAINT_LAD) != 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("prefix")
    ap.add_argument("--kind", choices=("full", "ab"), required=True)
    ap.add_argument("--classes", default="")
    ap.add_argument("--vbl", type=int, required=True)
    ap.add_argument("--plant", choices=sorted(MUST_FAIL))
    a = ap.parse_args()
    row = a.prefix.rsplit("/", 1)[-1]
    walk_leg = "walk" + (f"-{a.plant}" if a.plant else "")
    img = {leg: picture(f"{a.prefix}.{leg}-vk.png") for leg in
           ("near-w", walk_leg, "tile") + (("near-c", "full", "reads", "paint") if a.kind == "full" else ())}
    walk, tile = img[walk_leg], img["tile"]
    failed, vacuous, say = set(), [], []

    d = apart(walk, tile)
    over = int((d > 1).sum())
    say.append(f"walk-tile px={int((d > 0).sum())} over1={over} max={int(d.max())}")
    if over:
        failed.add("tile")
        y, x = np.argwhere(d > 1)[0]
        say.append(f"first=({x},{y}) {tuple(int(v) for v in walk[y, x])} for {tuple(int(v) for v in tile[y, x])}")

    moved = int((apart(walk, img["near-w"]) > 1).sum())
    say.append(f"walk-nearest over1={moved}")
    if not moved:
        vacuous.append("the walk drew nearest")
    n = census(f"{a.prefix}.{walk_leg}.log", a.vbl)
    say.append("faces " + " ".join(f"{k}={v}" for k, v in n.items() if k != "shown"))
    if not n.get("tris"):
        vacuous.append("no walked textured face")
    elif n.get("word", 0) + n.get("odd", 0) != n["tris"]:
        vacuous.append(f"{n['tris'] - n.get('word', 0) - n.get('odd', 0)} walked faces have no bound")
    if retained(f"{a.prefix}.{walk_leg}.log") or not retained(f"{a.prefix}.tile.log"):
        vacuous.append("a leg was drawn by the other feed")
    n["ring"] = n.get("ring32", 0) + n.get("ring64", 0)
    # Under noring no walked face has a ring; that the row fails shows that one was there.
    classes = [c for c in a.classes.split(",") if c and (c, a.plant) != ("ring", "noring")]
    vacuous += [f"no face of class {c}" for c in classes if not n.get(c)]

    if a.kind == "full":
        near, full = img["near-c"], img["full"]
        if not (apart(tile, near) > 1).any():
            vacuous.append("the cache drew nearest")
        say.append(f"nearest walk-cache px={int((apart(img['near-w'], near) > 0).sum())}")
        on, ring, lad = painted(img["paint"])
        mask, off = neighbour_mask(img["reads"]), apart(walk, full)
        stray, blind = (off > 1) & ~mask, apart(tile, full) > 1
        outside = int((stray & ~blind).sum())
        say.append(f"walk-full over1={int((off > 1).sum())} outside={outside} unmarked={int((stray & blind).sum())} reads={int(mask.sum())} "
                   f"painted={int(on.sum())} ring={int(ring.sum())} lad={int(lad.sum())}")
        if outside:
            failed.add("border")
        if not (off > 1).any() or not mask.any():
            vacuous.append("no neighbour was read")
        if mask.sum() > 0.25 * on.sum():
            vacuous.append("the neighbour mask covers over a quarter of the painted terrain")
        vacuous += [f"no pixel of class {c}" for c, m in (("ring", ring), ("lad", lad)) if c in classes and not m.any()]
        w8, t8 = int((off > 8).sum()), int((apart(tile, full) > 8).sum())
        n8 = int((apart(near, full) > 8).sum())
        say.append(f"over8 of the shipped filter: walk={w8} tile={t8} nearest={n8}")
        if w8 > t8 + int((d > 0).sum()):
            failed.add("share")

    if a.plant:
        want = MUST_FAIL[a.plant] if a.kind == "full" else MUST_FAIL[a.plant] - {"border"}
        missed = want - failed
        verdict = "FAIL" if missed or vacuous else "PASS"
        why = [f"the plant passed {c}" for c in sorted(missed)] + vacuous
    else:
        verdict = "FAIL" if failed else "VACUOUS" if vacuous else "PASS"
        why = sorted(failed) + vacuous
    print(f"[walk-filter] row={row}{' plant=' + a.plant if a.plant else ''} verdict={verdict}"
          + (f" ({'; '.join(why)})" if why else ""))
    for s in say:
        print(f"[walk-filter]   {s}")
    sys.exit(verdict != "PASS")


if __name__ == "__main__":
    main()
