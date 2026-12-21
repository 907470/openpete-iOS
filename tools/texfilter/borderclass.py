#!/usr/bin/env python3
"""borderclass.py: the terrain border classifier (one entry point).

  borderclass.py --selftest
      synthetic faces with known neighbours, texels and steps; exits 1 on a miss.
  borderclass.py level <census dir of one game> <out dir> [--levels a,b,...]
      every border of every level dump: class, attributes, texel steps (nearest
      and the 3i / 4ib art-bound filters) and the slope on each side.
  borderclass.py edges <census dir of one game>
      edge census of every level dump: edges by faces held, cross-sector, collapsed,
      T-junction and silhouette edges; record ids the faces name.

Classes (how a shared border value between neighbouring tiles applies to the border):
  covered-prototyped  the neighbour is in the face's own record: a quadrant or
                      cell border inside one cell tile of a face (quadrant, cell32,
                      cellQ), or a face border of one record in one orientation
                      (sameRecSameOri)
  covered-design      a face border of one record in another orientation
                      (sameRecOtherOri) or of two records (otherRec)
  open                a border whose shared-value rule is not fixed: a split-triangle or
                      cell border between tiles (tri2-sub-xtile, tri4-sub-xtile,
                      cell32-xquad, cellQ-xquad), a border along no tile axis
                      (diagonal), a scrolled side
  carve-out           the face keeps a first-version rule on the edge: silhouette
                      (an edge of one face), T-junction (an edge collinear with and
                      overlapping another from a shared vertex), multi (three or more
                      faces), other texel density (the two sides span different texel
                      lengths along the border), LOD boundary (the sides drawn at
                      different tiers) and pack neighbour, which no census input
                      carries; level mode sets neither
Precedence: carve-out, then unclassed (a side with no UVs at the tier), then
open, then covered. Attributes: the relation of the two sides (same-sense,
opposite-sense, mirrored-maxmax, mirrored-minmin, mid-same, mid-opposite,
diagonal), cross-sector, and whether the max side's tile axis is flagged by the
texel-31 outlier test (line 31 against line 30 above four times the tile's median
step floored at one 5-bit level, 8 levels).

Level mode counts borders weighted by level geometry over every tier a face can
draw at, not by visibility. Outputs are removed before a run and asserted
after; a run that classes zero borders exits 1.
"""
import argparse
import collections
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import borderwalk as bw  # noqa: E402
from bordersteps import border_pairs  # noqa: E402
from texdecode import Tile, load_vram, maxch  # noqa: E402

CLASSES = ("covered-prototyped", "covered-design", "open", "carve-out", "unclassed")
INSIDE_PROTO = {"quadrant", "cell32", "cellQ"}
INSIDE_OPEN = {"cell32-xquad", "cellQ-xquad", "tri2-sub-xtile", "tri4-sub-xtile"}
T31_RATIO, T31_FLOOR = 4.0, 8.0
STEP_FLOOR = 8.0          # one 5-bit level: steps below it are quantisation, not content
TIER_RUNS = (("far", "far", False), ("nearLQ", "nearLQ", False), ("near2", "near2", False),
             ("cells", "cells", False), ("cellsA", "cells", True))


# ---------------------------------------------------------------- rules
def along(s):
    """Texel length of a side's segment along the border."""
    P, Q = s[2], s[3]
    return max(abs(Q[0] - P[0]), abs(Q[1] - P[1]))


def side_positions(sA, sB):
    """(position of A, position of B, same sense or None, texel lengths differ): positions
    max, min, mid or diag; the sense compares the two sides' texel axes along the border
    (None when a side is diagonal)."""
    xa, xb = bw.axis_side(sA), bw.axis_side(sB)
    pa = xa[1] if xa else "diag"
    pb = xb[1] if xb else "diag"
    same = ((xa[4] > xa[3]) == (xb[4] > xb[3])) if (xa and xb) else None
    return pa, pb, same, along(sA) != along(sB)


def relation(sA, sB):
    """Orientation relation of two sides sharing a segment (P, Q in one world order)."""
    pa, pb, same, _ = side_positions(sA, sB)
    if same is None:
        return "diagonal"
    if "mid" in (pa, pb):
        return "mid-same" if same else "mid-opposite"
    if pa == pb:
        return "mirrored-" + pa + pa
    return "same-sense" if same else "opposite-sense"


def decide(kind, cls, rel, density=False, scrolled=False, tj=False, lod=False, pack=False, missing=None):
    """(class, reason) of one border from its kind (face, inside, single, multi), census
    class, relation, and flags; missing names why a side has no texels (unclassed)."""
    if kind == "degenerate":
        return "unclassed", "degenerate"
    if kind == "single":
        return "carve-out", "tjunction" if tj else "silhouette"
    if kind == "multi":
        return "carve-out", "multi"
    if tj:
        return "carve-out", "tjunction"
    if lod:
        return "carve-out", "lod"
    if pack:
        return "carve-out", "pack"
    if missing:
        return "unclassed", missing
    if kind == "inside" and cls.endswith("-sametile"):
        return "unclassed", "same-tile"
    if density:
        return "carve-out", "density"
    if kind == "inside" and cls in INSIDE_OPEN:
        return "open", cls
    if rel == "diagonal":
        return "open", "diagonal"
    if scrolled:
        return "open", "scrolled"
    if kind == "inside" and cls in INSIDE_PROTO:
        return "covered-prototyped", cls
    if kind == "face" and cls == "sameRecSameOri":
        return "covered-prototyped", "face-" + cls
    if kind == "face":
        return "covered-design", "face-" + cls
    return "unclassed", "kind-" + str(kind)


def classify(kind, cls, sA, sB, scrolled=False, tj=False, lod=False, pack=False):
    """(class, reason) of one walked border from its sides (decide's rules)."""
    if sA is None or sB is None:
        return decide(kind, cls, None, tj=tj, lod=lod, pack=pack,
                      missing=None if kind in ("single", "multi", "degenerate") else "no-uv")
    if along(sA) == 0 and along(sB) == 0:
        return "unclassed", "degenerate"
    return decide(kind, cls, relation(sA, sB), density=along(sA) != along(sB), scrolled=scrolled, tj=tj,
                  lod=lod, pack=pack)


def t31_flag(tile, axis):
    """Whether the tile's line 31 on axis ('u' column, 'v' row) fails the outlier test."""
    C = tile.C
    l31, l30 = (C[:, -1], C[:, -2]) if axis == "u" else (C[-1, :], C[-2, :])
    return float(maxch(l31, l30).mean()) > T31_RATIO * max(tile.med, T31_FLOOR)


def scrolled_records(L):
    """Record indices whose texture scrolls."""
    return {R["n"] for R in L["records"] if R["scroll"]}


def design_class(kind, cls, uc, rel, density=False, scroll_state="none", tj=False, lod=False, pack=False):
    """Finer border class C1..C17 by what the neighbour is: C1 sub-tile border inside a face,
    VRAM-continuous; C2 other sub-tile border inside a face; C3 same tile continued (face
    border, same record and orientation); C4 same record, other orientation; C5 other record,
    same page and CLUT; C6 other page, CLUT or depth; C7 two scroll states; C8 one scrolled
    record on both sides; C9 LOD forms differ at one density; C10 other texel density;
    C13 T-junction; C14 three or more faces; C15 no neighbour; C16 hypotenuse (C16c when the
    neighbour is the complementary triangle of the same entry); C17 pack neighbour. C11
    and C12 (LP and borrowed faces) are not in the census dumps."""
    if kind == "degenerate":
        return "-"
    if kind == "single":
        return "C13" if tj else "C15"
    if kind == "multi":
        return "C14"
    if tj:
        return "C13"
    if pack:
        return "C17"
    if lod:
        return "C10" if density else "C9"
    if rel == "diagonal":
        same = kind == "face" and str(cls).startswith("sameRec")
        return "C16c" if (same and uc == "continuous") else "C16"
    if scroll_state == "differ":
        return "C7"
    if density:
        return "C10"
    if kind == "inside":
        return "C1" if uc in ("adjacent1", "continuous") else "C2"
    if cls == "sameRecSameOri":
        return "C8" if scroll_state == "same" else "C3"
    if cls == "sameRecOtherOri":
        return "C4"
    return "C6" if uc == "matdiff" else "C5"


def border_record(lv, b, scroll):
    """(class, reason, relation, cross-sector, design class) of a walked border; scroll is
    the set of scrolled record indices."""
    ra = bw.rec_index(lv.L, b.fa)
    rb = bw.rec_index(lv.L, b.fb) if b.fb is not None else None
    sa, sb = ra in scroll, (rb in scroll) if b.fb is not None else False
    if b.kind == "inside":
        state = "same" if sa else "none"
    else:
        state = "none" if not (sa or sb) else ("same" if (sa and sb and ra == rb) else "differ")
    cl, why = classify(b.kind, b.cls, b.sA, b.sB, scrolled=sa or sb, tj=b.tj)
    two = b.sA is not None and b.sB is not None
    rel = relation(b.sA, b.sB) if two else "-"
    dc = "-" if cl == "unclassed" else design_class(b.kind, b.cls, b.uc, rel if two else None, density=two and along(b.sA) != along(b.sB),
                      scroll_state=state, tj=b.tj)
    return cl, why, rel, b.fb is not None and b.fb.sec != b.fa.sec, dc


# ---------------------------------------------------------------- level mode
class Stats:
    """Per key: segment count, cross-sector count, flagged-axis count, and histograms of
    s30, sh, s31 and the larger side slope (half 8-bit levels)."""
    NB = 512

    def __init__(self):
        self.n = collections.Counter()
        self.h = collections.defaultdict(lambda: np.zeros(self.NB, np.int64))

    def add_hist(self, key, name, vals, wt):
        b = np.clip(np.rint(np.asarray(vals, np.float64) * 2).astype(np.int64), 0, self.NB - 1).ravel()
        self.h[(key, name)] += np.bincount(b, minlength=self.NB) * wt

    def summary(self, key, name):
        h = self.h.get((key, name))
        if h is None or h.sum() == 0:
            return None
        n = int(h.sum())
        x = np.arange(self.NB) / 2.0
        c = np.cumsum(h)
        return dict(n=n, mean=float((h * x).sum() / n), med=float(x[np.searchsorted(c, (n + 1) / 2.0)]),
                    p90=float(x[np.searchsorted(c, 0.9 * n)]))

    def merge(self, o):
        self.n.update(o.n)
        for k, v in o.h.items():
            self.h[k] += v


def level_census(L, game, vr):
    """Classify and measure every border of one level dump; returns (Stats, engagement)."""
    lv = bw.Level(L, game)
    st = Stats()
    eng = collections.Counter(faces=len(lv.F), edges=len(lv.emap), tj_edges=len(lv.tj))
    tiles = {}

    def tile(s):
        k = (s[0], s[1])
        t = tiles.get(k)
        if t is None:
            b = s[1]
            t = tiles[k] = Tile(vr, s[0], b[0], b[1], b[2], b[3])
        return t
    scroll = scrolled_records(L)
    for tname, tier, affine in TIER_RUNS:
        uniq = collections.Counter()
        for b in bw.walk(lv, tier, affine, single=True):
            eng["segments"] += 1
            cl, why, rel, xs, dc = border_record(lv, b, scroll)
            uniq[(tname, cl, why, rel, b.kind, dc, xs, b.sA, b.sB)] += 1
        for (tname, cl, why, rel, kind, dc, xs, sA, sB), wt in uniq.items():
            key = (tname, cl, why, rel, kind, dc)
            st.n[key + ("segments",)] += wt
            st.n[key + ("xsector",)] += wt * int(xs)
            eng["classed" if cl != "unclassed" else "unclassed:" + why] += wt
            if sA is None or sB is None:
                continue
            r = border_pairs(tile, sA, sB)
            if r is None:
                eng["no-steps"] += wt
                continue
            ok = ~r["transp"]
            if not ok.any():
                eng["sentinel-only"] += wt
                continue
            st.n[key + ("measured",)] += wt
            sMax = sB if r["swap"] else sA
            xa = bw.axis_side(sMax)
            if xa is not None and xa[1] == "max" and t31_flag(tile(sMax), xa[0]):
                st.n[key + ("t31flag",)] += wt
            slope = np.maximum(r["slopeA"], r["slopeB"])[ok]
            s30 = r["s30"][ok]
            for name, vals in (("s30", s30), ("sh", r["sh"][ok]), ("s31", r["s31"][ok]), ("slope", slope)):
                st.add_hist(key, name, vals, wt)
            st.n[key + ("pairs",)] += int(ok.sum()) * wt
            st.n[key + ("pairs_above_floor",)] += int((s30 > STEP_FLOOR).sum()) * wt
            st.n[key + ("pairs_step_gt_2slope",)] += int((s30 > 2 * np.maximum(slope, STEP_FLOOR)).sum()) * wt
            st.n[key + ("pairs_agree",)] += int((s30 <= slope).sum()) * wt
            if rel == "diagonal":
                st.n[key + ("hyp_texels",)] += along(sA) * wt
    return st, eng


def run_level(a):
    """level mode: every level dump of one game, one at a time."""
    os.makedirs(a.out, exist_ok=True)
    outs = [os.path.join(a.out, f) for f in ("borderclass-level.txt", "borderclass-level.json")]
    for p in outs:
        if os.path.exists(p):
            os.remove(p)
    game = os.path.basename(os.path.normpath(a.census))
    st, eng, nlev = Stats(), collections.Counter(), 0
    only = set(a.levels.split(",")) if a.levels else None
    seen = {}
    for lvl_dir in sorted(os.listdir(a.census)):
        if only and lvl_dir not in only:
            continue
        d = os.path.join(a.census, lvl_dir)
        if not os.path.isdir(d):
            continue
        for L in bw.load_levels(d, seen):
            vf = L["_file"].replace("terrain-", "vram-").replace(".json", ".bin")
            if not os.path.exists(vf):
                eng["levels_without_vram"] += 1
                continue
            s, e = level_census(L, game, load_vram(vf))
            st.merge(s)
            eng.update(e)
            nlev += 1
            print(f"{lvl_dir} {L['level']}-{L['sig']}: faces {e['faces']} segments {e['segments']} "
                  f"classed {e['classed']}", file=sys.stderr)
    eng["levels"] = nlev
    lines = format_level(game, st, eng)
    with open(outs[0], "w") as f:
        f.write("\n".join(lines) + "\n")
    keys = sorted({k[:6] for k in st.n})
    with open(outs[1], "w") as f:
        json.dump(dict(game=game, engagement=dict(eng),
                       rows=[dict(tier=k[0], cls=k[1], reason=k[2], rel=k[3], kind=k[4], design=k[5],
                                  **{c: st.n.get(k + (c,), 0) for c in ("segments", "xsector", "measured", "t31flag", "pairs",
                                                                        "pairs_above_floor", "pairs_step_gt_2slope", "pairs_agree",
                                                                        "hyp_texels")},
                                  **{nm: st.summary(k, nm) for nm in ("s30", "sh", "s31", "slope")}) for k in keys]),
                  f, indent=1)
    for p in outs:
        assert os.path.exists(p), p
    print("\n".join(lines))
    if eng["classed"] == 0:
        print("borderclass: REFUSED (zero classed borders)")
        return 1
    return 0


def edge_census(L, game):
    """Edge and identity counts of one level dump: faces, quads, textured faces, edges by
    the number of faces holding them, cross-sector shared edges, zero-length and
    self-shared (collapsed) edges, T-junction edges (all, and among one-face edges),
    silhouette edges (one face, not T-junction, nonzero length); records, distinct record
    indices the faces name, the largest, and records past 7 bits."""
    lv = bw.Level(L, game)
    c = collections.Counter(faces=len(lv.F), quads=sum(f.quad for f in lv.F),
                            textured=sum(f.tex != -1 for f in lv.F), edges=len(lv.emap), tj=len(lv.tj))
    for k, lst in lv.emap.items():
        zero = k[0] == k[1]
        selfs = len(lst) == 2 and lst[0][0] == lst[1][0]
        if zero or selfs:
            c["degenerate"] += 1
            continue
        if len(lst) == 2:
            c["shared2"] += 1
            c["xsec"] += lv.F[lst[0][0]].sec != lv.F[lst[1][0]].sec
        elif len(lst) == 1:
            c["single"] += 1
            c["single_tj" if k in lv.tj else "silhouette"] += 1
        else:
            c["multi"] += 1
    ids = {bw.rec_index(L, f) for f in lv.F if f.tex != -1}
    c["records"] = len(L["records"])
    c["face_record_ids"] = len(ids)
    c["max_record_id"] = max(ids) if ids else -1
    c["raw_tex_ge128"] = sum(1 for f in lv.F if f.tex != -1 and (f.tex & 0xFF) >= 128)
    return c


def run_edges(a):
    """edges mode: edge census of every level dump of one game (deduplicated by content)."""
    game = os.path.basename(os.path.normpath(a.census))
    tot, per, seen = collections.Counter(), [], {}
    for lvl_dir in sorted(os.listdir(a.census)):
        d = os.path.join(a.census, lvl_dir)
        if not os.path.isdir(d):
            continue
        for L in bw.load_levels(d, seen):
            c = edge_census(L, game)
            per.append((lvl_dir, L["level"], c))
            for k, v in c.items():
                if k not in ("records", "face_record_ids", "max_record_id"):
                    tot[k] += v
    if not per or tot["edges"] == 0:
        print("borderclass edges: REFUSED (zero levels or edges)")
        return 1
    e = tot["edges"]
    big = max(per, key=lambda r: r[2]["faces"])
    print(f"{game} loads {len(per)} faces {tot['faces']} textured {tot['textured']} quads {100.0 * tot['quads'] / tot['faces']:.1f}% "
          f"edges {e}: shared2 {tot['shared2']} single {tot['single']} multi {tot['multi']} ({100.0 * tot['multi'] / e:.2f}%) "
          f"degenerate {tot['degenerate']}; cross-sector {tot['xsec']} ({100.0 * tot['xsec'] / max(tot['shared2'], 1):.1f}% of shared2); "
          f"T-junction edges {tot['tj']} ({100.0 * tot['tj'] / e:.2f}% of edges), of single edges {tot['single_tj']} "
          f"({100.0 * tot['single_tj'] / max(tot['single'], 1):.1f}%); silhouette {tot['silhouette']} ({100.0 * tot['silhouette'] / e:.2f}%)")
    print(f"  records per load max {max(r[2]['records'] for r in per)}, distinct face record ids max "
          f"{max(r[2]['face_record_ids'] for r in per)}, largest id {max(r[2]['max_record_id'] for r in per)}, "
          f"faces with a tex byte >= 128 {tot['raw_tex_ge128']}; largest load {big[0]} level {big[1]}: faces {big[2]['faces']}, "
          f"records {big[2]['records']}, face record ids {big[2]['face_record_ids']}")
    return 0


def format_level(game, st, eng):
    """Text tables of level mode: per tier, class and reason; then the relation split."""
    def f(s):
        return "     -" if s is None else f"{s['mean']:6.2f}"
    unc = {k: v for k, v in eng.items() if k.startswith("unclassed:")}
    lines = [f"game {game} levels {eng['levels']} faces {eng['faces']} edges {eng['edges']} "
             f"tjunction-edges {eng['tj_edges']} segments {eng['segments']} classed {eng['classed']} "
             f"unclassed {sum(unc.values())} {unc} measured-without-steps {eng['no-steps']} sentinel-only {eng['sentinel-only']}",
             "segments deduplicated by content within a level, weighted by count; steps: mean 8-bit max-channel "
             "levels over sentinel-free texel pairs; s30 nearest, sh 3i, s31 4ib; slope = larger side slope; "
             ">floor = pairs with s30 > 8; >2slope = pairs with s30 > 2*max(slope, 8); t31 = segments whose max side's "
             "tile axis fails the texel-31 test",
             f"{'tier':6} {'class':19} {'reason':22} {'segments':>9} {'xsect':>7} {'t31':>6} {'pairs':>9} "
             f"{'s30':>6} {'sh':>6} {'s31':>6} {'slope':>6} {'>floor':>6} {'>2slope':>7}"]
    tiers = [t[0] for t in TIER_RUNS]
    keys3 = sorted({k[:3] for k in st.n}, key=lambda k: (tiers.index(k[0]), CLASSES.index(k[1]), k[2]))
    for k3 in keys3:
        sub = sorted({k[:6] for k in st.n if k[:3] == k3})
        n = collections.Counter()
        s = Stats()
        for k5 in sub:
            for c in ("segments", "xsector", "t31flag", "pairs", "pairs_above_floor", "pairs_step_gt_2slope"):
                n[c] += st.n.get(k5 + (c,), 0)
            for nm in ("s30", "sh", "s31", "slope"):
                if (k5, nm) in st.h:
                    s.h[(k3, nm)] += st.h[(k5, nm)]
        p = max(n["pairs"], 1)
        lines.append(f"{k3[0]:6} {k3[1]:19} {k3[2]:22} {n['segments']:9d} {n['xsector']:7d} {n['t31flag']:6d} "
                     f"{n['pairs']:9d} {f(s.summary(k3, 's30'))} {f(s.summary(k3, 'sh'))} {f(s.summary(k3, 's31'))} "
                     f"{f(s.summary(k3, 'slope'))} {100.0 * n['pairs_above_floor'] / p:5.1f}% "
                     f"{100.0 * n['pairs_step_gt_2slope'] / p:6.1f}%")
    lines.append("")
    lines.append("design classes per tier: segments, share of the tier's segments, cross-sector, texel pairs, "
                 "mean s30, agree = pairs with s30 <= the larger side slope, hypotenuse texels (diagonal borders)")
    order = ["C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10", "C13", "C14", "C15", "C16", "C16c", "C17"]
    for tname in tiers:
        dn = collections.defaultdict(collections.Counter)
        dh = collections.defaultdict(lambda: np.zeros(Stats.NB, np.int64))
        for k, v in st.n.items():
            if k[0] == tname and k[1] != "unclassed":
                dn[k[5]][k[6]] += v
        for (k, nm), h in st.h.items():
            if k[0] == tname and nm == "s30" and k[1] != "unclassed":
                dh[k[5]] += h
        tot = sum(c["segments"] for c in dn.values())
        for dc in sorted(dn, key=lambda d: order.index(d) if d in order else 99):
            c = dn[dc]
            h = dh.get(dc)
            mean = float((h * np.arange(Stats.NB) / 2.0).sum() / h.sum()) if h is not None and h.sum() else float("nan")
            lines.append(f"  {tname:6} {dc:5} {c['segments']:9d} {100.0 * c['segments'] / max(tot, 1):5.1f}% "
                         f"xsect {c['xsector']:7d} pairs {c['pairs']:9d} s30 {mean:6.2f} "
                         f"agree {100.0 * c['pairs_agree'] / max(c['pairs'], 1):5.1f}% hyp-texels {c['hyp_texels']}")
    lines.append("")
    lines.append("relation shares of two-sided borders per tier and kind (segments):")
    for tname in tiers:
        for kind in ("face", "inside"):
            rc = collections.Counter()
            for k, v in st.n.items():
                if k[0] == tname and k[4] == kind and k[6] == "segments" and k[3] != "-":
                    rc[k[3]] += v
            tot = sum(rc.values())
            if tot:
                lines.append(f"  {tname:6} {kind:6} {tot:9d}  " + "  ".join(f"{r} {100.0 * c / tot:.1f}%" for r, c in rc.most_common()))
    return lines


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv and argv[0] == "--selftest":
        argv = ["selftest"] + argv[1:]
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sp = ap.add_subparsers(dest="cmd", required=True)
    sp.add_parser("selftest")
    p = sp.add_parser("level")
    p.add_argument("census")
    p.add_argument("out")
    p.add_argument("--levels")
    p = sp.add_parser("edges")
    p.add_argument("census")
    a = ap.parse_args(argv)
    if a.cmd == "selftest":
        import bselftest
        return bselftest.main()
    if a.cmd == "level":
        return run_level(a)
    return run_edges(a)


if __name__ == "__main__":
    sys.exit(main())
