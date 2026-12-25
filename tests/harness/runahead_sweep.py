#!/usr/bin/env python3
"""runahead_sweep.py - compare the sub-tick presents of a runahead run with those of the same movie without runahead.

  runahead_sweep.py targets FIRST TICKS     the capture list of a leg: every
                                            second VBL from FIRST
  runahead_sweep.py compare REF LEG DEPTH   the verdict line of one leg

REF and LEG are path prefixes a leg's files share: PREFIX.log, PREFIX.lt (the
loop trace) and PREFIX-<n>-vk.png. Both legs re-extract every tick of the
window at the phases of OPENPETE_INTERMEDIATE_PRE_ALPHA and at
OPENPETE_INTERMEDIATE_ALPHA, print the scene censuses of each, and write the
picture of the last.

A tick the loop trace marks as led is compared with the reference's DEPTH-th
next present, any other with the reference at its own VBL. Where a lead starts,
the shown tick is not the successor of the one shown before it, and the sub-tick
presents blend across more than one tick by design: such a tick is counted
under joins and not compared. Per tick: the
differing pixels of the picture, and per phase the draw categories whose
triangle count or position hash differs (OPENPETE_SCENE_POS_SIG) and the hash
of the discrete fields (OPENPETE_SCENE_SIG, set and cnt).

A tick of the leg whose present has no pair (the speculation before it became
the timeline, so the interpolation restarts) shows the tick's end whatever its
phase. It is compared with the reference's present at alpha 1, which a row
captures by launching with OPENPETE_INTERMEDIATE_ALPHA=1.0; without that
capture it is counted under unpaired and not compared.

The control compares each led tick with the reference at its own VBL, the
picture without the lead. The pictures must differ on some tick, or the
window holds still and the row is VACUOUS.

Exit 0 PASS, 1 FAIL, 3 VACUOUS.
"""
import re
import sys

from PIL import Image, ImageChops

import looptrace

SIG = re.compile(r"\[scene-sig\] f=(\d+) leg=inter alpha=(\S+) .* set=(\w+) cnt=(\w+) ")
POS = re.compile(r"\[scene-pos\] f=(\d+) leg=inter (.*)")
SHOT = re.compile(r"wrote intermediate alpha=(\S+) native -vk on frame (\d+) "
                  r"\(target=(\d+), paired=(\d), bracketed=(\d)")


def diff_pixels(a, b):
    """The pixels two PNG files differ in, every pixel when the sizes do."""
    with Image.open(a) as ia, Image.open(b) as ib:
        x, y = ia.convert("RGB"), ib.convert("RGB")
    if x.size != y.size:
        return x.size[0] * x.size[1]
    d = ImageChops.difference(x, y)
    if d.getbbox() is None:
        return 0
    r, g, b = d.split()
    m = ImageChops.lighter(ImageChops.lighter(r, g), b)
    return x.size[0] * x.size[1] - m.histogram()[0]


class Leg:
    """One run: its captured ticks, its presents and the ticks it led."""

    def __init__(self, prefix):
        self.shot = {}     # VBL -> (png path, bracketed, capture target, alpha)
        self.scene = {}    # (VBL, alpha) -> {category: hash/count, "set": .., "cnt": ..}
        pos = None
        with open(prefix + ".log", errors="replace") as f:
            for line in f:
                m = POS.search(line)
                if m:
                    pos = (int(m[1]), dict(kv.split("=") for kv in m[2].split()))
                    continue
                m = SIG.search(line)
                if m and pos and pos[0] == int(m[1]):
                    self.scene.setdefault((int(m[1]), m[2]),
                                          dict(pos[1], set=m[3], cnt=m[4]))
                    pos = None
                    continue
                m = SHOT.search(line)
                if m:
                    self.shot.setdefault(int(m[2]), (f"{prefix}-{m[3]}-vk.png", m[5] == "1", m[3],
                                                     float(m[1])))
        shown = [r for r in looptrace.read(prefix + ".lt")
                 if r["type"] == "iter" and looptrace.PRESENT[r["present"]].startswith("canon")]
        self.presents = sorted({r["frame"] for r in shown})
        self.led = {r["frame"] for r in shown if looptrace.RA[r["ra"]] == "speculated"}

    def alphas(self, vbl):
        """The phases captured at a VBL."""
        return [a for v, a in self.scene if v == vbl]


def shown_by(ref, leg, depth):
    """Map each present of leg to the reference present it must equal, None where it joins no predecessor."""
    at = {v: i for i, v in enumerate(ref.presents)}
    out, last = {}, None
    for v in leg.presents:
        if v not in at:
            continue
        i = at[v] + (depth if v in leg.led else 0)
        out[v] = ref.presents[i] if i < len(ref.presents) and last in (None, i - 1) else None
        last = i
    return out


def compare(ref, leg, depth):
    """Judge every tick of leg against ref; print the verdict line and the differing ticks."""
    shown = shown_by(ref, leg, depth)
    ticks = led = control = paired = unpaired = 0
    joins = sum(1 for v in leg.shot if v in shown and shown[v] is None)
    bad = []
    for v in sorted(leg.shot):
        w = shown.get(v)
        if w is None or w not in ref.shot:
            continue
        snap = ref.shot[w][1] and not leg.shot[v][1]
        if snap and ref.shot[w][3] != 1.0:
            unpaired += 1
            continue
        ticks += 1
        paired += leg.shot[v][1] and ref.shot[w][1]
        px = diff_pixels(leg.shot[v][0], ref.shot[w][0])
        if v in leg.led:
            led += 1
            control += v in ref.shot and diff_pixels(leg.shot[v][0], ref.shot[v][0]) > 0
        cats = {}
        for a in leg.alphas(v):
            x, y = leg.scene[v, a], ref.scene.get((w, "1.0000" if snap else a), {})
            for k in x:
                if x[k] != y.get(k):
                    cats.setdefault(k, []).append(a)
        if px or cats or (leg.shot[v][1] and not ref.shot[w][1]):
            bad.append((v, w, px, cats))
    verdict = ("VACUOUS" if not led or not control or not paired else "FAIL" if bad else "PASS")
    print(f"ticks={ticks} led={led} joins={joins} unpaired={unpaired} bracketed={paired} control_differs={control} "
          f"diff_ticks={len(bad)} diff_pictures={sum(1 for b in bad if b[2])} "
          f"maxpx={max((b[2] for b in bad), default=0)} verdict={verdict}")
    for v, w, px, cats in bad:
        print(f"    target={leg.shot[v][2]} vbl={v} led={int(v in leg.led)} ref={w} diffpx={px} "
              + " ".join(f"{k}@{','.join(a)}" for k, a in cats.items()))
    return {"PASS": 0, "FAIL": 1, "VACUOUS": 3}[verdict]


def main(a):
    """Dispatch one subcommand."""
    if len(a) == 3 and a[0] == "targets":
        print(",".join(str(int(a[1]) + 2 * k) for k in range(int(a[2]))))
        return 0
    if len(a) == 4 and a[0] == "compare":
        return compare(Leg(a[1]), Leg(a[2]), int(a[3]))
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
