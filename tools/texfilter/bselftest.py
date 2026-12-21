"""Self-test of the border classifier on synthetic inputs with known truth.

Each case is a small census-format level (records, entries, sectors, faces)
with a synthetic 16-bit VRAM image; the walk, the classifier and the texel
steps run unchanged on it. Expected classes, relations and the texels each
border sample joins are derived by hand in the case table, independently of
the walk's own sampling.
Prints one row per check and exits 1 on any miss.
"""
import collections

import numpy as np

import borderwalk as bw
import borderclass as bc
from bordersteps import border_pairs
from texdecode import VH, VW, Tile


def e8(c5):
    """8-bit expansion of a 5-bit channel."""
    return (c5 << 3) | (c5 >> 2)


def vram_from(fn):
    """A 16-bit VRAM image whose word at (u, v) of page (0, 0) is fn(u, v) -> (r5, g5, b5);
    word 0 is avoided (sentinel)."""
    v, u = np.mgrid[0:VH, 0:VW]
    r, g, b = fn(u, v)
    w = (np.asarray(r) & 31) | ((np.asarray(g) & 31) << 5) | ((np.asarray(b) & 31) << 10)
    w = np.where(w == 0, 1 << 10, w)
    return w.astype(np.uint16)


def entry(k, u0, v0, span=31):
    return dict(k=k, tpx=0, tpy=0, bpp=16, clut=0, u=[u0, u0 + span, u0, u0 + span],
                v=[v0, v0, v0 + span, v0 + span])


def record(n, u0=0, v0=0, span=31, scroll=0, quads=None, cells=None, hires=0):
    ents = [entry("far", u0, v0, span), entry("near", u0, v0, span)]
    for i, (qu, qv) in enumerate(quads or []):
        ents.append(entry(f"q{i}", qu, qv))
    for i, (cu, cv) in enumerate(cells or []):
        ents.append(entry(f"c{i}", cu, cv, 15))
    return dict(n=n, scroll=scroll, acc=0, hires_rec=hires, entries=ents, tris=[])


def quad(tl, tr, bl, br, rec):
    """Face tuple (TL, TR, BR, BL vertex order of the census) given vertex indices."""
    return [tl, tr, br, bl, rec, rec, 0, 0, 0, 0]


def tri(a, b, c, rec, rot):
    return [a, b, c, c, rec, rec, rot, 0, 0, 0]


def level(records, sectors):
    return dict(level=0, sig="selftest", records=records,
                sectors=[dict(i=str(i), v=V, f=F) for i, (V, F) in enumerate(sectors)],
                near_flag_excl=0, near_flag_tier2=0, hq_cells4=1, hq_tri4_sub=0, face_layout=0)


def P(x, y, z=0):
    return [x, y, z]


# Shared geometry: A = x 0..32, B = x 32..64, both y 0..32.
VA = [P(0, 0), P(32, 0), P(0, 32), P(32, 32)]


def two_faces(recA, recB, b_corners, a_first=True):
    """Faces A (identity) and B with corners b_corners (world TL, TR, BL, BR) in one sector."""
    V = VA + b_corners
    fa, fb = quad(0, 1, 2, 3, recA), quad(4, 5, 6, 7, recB)
    return [(V, [fa, fb] if a_first else [fb, fa])]


def tile_content(u, v):
    """Per-tile content: r = column in the tile, g = row, b = tile index * 7."""
    return u % 32, v % 32, (u // 32 * 7 + v // 32 * 3) % 32


def ramp_content(u, v):
    """Content continuous across 32-texel tiles: r = 3u/4, g = 3v/4, b = 1."""
    return (u * 3 // 4) % 32, (v * 3 // 4) % 32, np.ones_like(u)


def ring_content(u, v):
    """A 64-row scroll ring at rows 0..63 with rows 64..95 a periodic copy of rows 0..31."""
    vr = np.where(v < 96, v % 64, v)
    return (u % 32) // 4, (vr + 3 * (u // 32)) % 32, (u // 32) * 9


def colour(fn, u, v):
    r, g, b = fn(np.asarray(u), np.asarray(v))
    w = (np.asarray(r) & 31) | ((np.asarray(g) & 31) << 5) | ((np.asarray(b) & 31) << 10)
    w = np.where(w == 0, 1 << 10, w)
    return np.stack([e8(w & 31), e8((w >> 5) & 31), e8((w >> 10) & 31)], axis=-1).astype(np.float32)


def step(fn, ta, tb):
    """Max-channel step between texel lists ta, tb [(u, v), ...] of content fn."""
    a = colour(fn, [t[0] for t in ta], [t[1] for t in ta])
    b = colour(fn, [t[0] for t in tb], [t[1] for t in tb])
    return np.abs(a - b).max(axis=-1)


def half(fn, ta1, ta2, tb):
    a = (colour(fn, [t[0] for t in ta1], [t[1] for t in ta1]) + colour(fn, [t[0] for t in ta2], [t[1] for t in ta2])) / 2
    b = colour(fn, [t[0] for t in tb], [t[1] for t in tb])
    return np.abs(a - b).max(axis=-1)


J = list(range(31))
CASES = []


def case(name, L, fn, tier="far", affine=False, expect=None, steps=None, xsector=None, design=None):
    CASES.append(dict(name=name, L=L, fn=fn, tier=tier, affine=affine, expect=expect, steps=steps or {}, xsector=xsector,
                      design=design))


# C1 same record, same orientation: A's u-max column 30 meets B's u-min column 0, row j each.
case("same record, translated", level([record(0)], two_faces(0, 0, [P(32, 0), P(64, 0), P(32, 32), P(64, 32)])),
     tile_content, expect={("face", "covered-prototyped", "face-sameRecSameOri", "same-sense"): 1,
                           ("single", "carve-out", "silhouette", "-"): 6},
     steps={"face-sameRecSameOri": dict(s30=step(tile_content, [(30, j) for j in J], [(0, j) for j in J]),
                                        s31=step(tile_content, [(31, j) for j in J], [(0, j) for j in J]),
                                        sh=half(tile_content, [(30, j) for j in J], [(31, j) for j in J], [(0, j) for j in J]))},
     xsector=False)
# C2 B mirrored in u: B's u-max meets A's u-max (texel 30 against texel 30).
case("same record, mirrored", level([record(0)], two_faces(0, 0, [P(64, 0), P(32, 0), P(64, 32), P(32, 32)])),
     tile_content, expect={("face", "covered-design", "face-sameRecOtherOri", "mirrored-maxmax"): 1,
                           ("single", "carve-out", "silhouette", "-"): 6},
     steps={"face-sameRecOtherOri": dict(s30=step(tile_content, [(30, j) for j in J], [(30, j) for j in J]))})
# C3 B rotated a quarter turn: B's v-min row 0 runs against A's column 30 in the opposite
# sense, so sample j joins A (30, j) with B (30 - j, 0).
case("same record, rotated 90", level([record(0)], two_faces(0, 0, [P(32, 32), P(32, 0), P(64, 32), P(64, 0)])),
     tile_content, expect={("face", "covered-design", "face-sameRecOtherOri", "opposite-sense"): 1,
                           ("single", "carve-out", "silhouette", "-"): 6},
     steps={"face-sameRecOtherOri": dict(s30=step(tile_content, [(30, j) for j in J], [(30 - j, 0) for j in J]))})
# C4 two records on VRAM-adjacent tiles (u 0..31 and 32..63, content continuous in VRAM),
# the min-side face listed first so the walk swaps the sides.
case("other record, VRAM-adjacent tile", level([record(0), record(1, u0=32)],
                                               two_faces(0, 1, [P(32, 0), P(64, 0), P(32, 32), P(64, 32)], a_first=False)),
     ramp_content, expect={("face", "covered-design", "face-otherRec", "same-sense"): 1,
                           ("single", "carve-out", "silhouette", "-"): 6},
     steps={"face-otherRec": dict(s30=step(ramp_content, [(30, j) for j in J], [(32, j) for j in J]),
                                  s31=step(ramp_content, [(31, j) for j in J], [(32, j) for j in J]))})
# C5 a scrolled record on one side.
case("scrolled neighbour", level([record(0), record(1, u0=32, scroll=1)],
                                 two_faces(0, 1, [P(32, 0), P(64, 0), P(32, 32), P(64, 32)])),
     tile_content, expect={("face", "open", "scrolled", "same-sense"): 1, ("single", "carve-out", "silhouette", "-"): 6})
# C6 quadrants of a scrolled record in a 64-row ring at rows 0..63, VRAM rows 64..95 a
# periodic copy of rows 0..31 (as the census finds on shipped data): q0, q1 at rows 40..71
# (across the ring end), q2, q3 at rows 8..39. The quadrant borders are open (scrolled);
# their steps are the ring's texels, rows taken mod 64: q0 over q2 joins ring row 70 mod
# 64 = 6 with row 8.
ring_q = [(0, 40), (32, 40), (0, 8), (32, 8)]


def ring_true(u, v):
    return ring_content(u, np.asarray(v) % 64)


case("64-row ring, scrolled quadrants", level([record(0, scroll=1, quads=ring_q)], [(VA, [quad(0, 1, 2, 3, 0)])]),
     ring_content, tier="near2",
     expect={("inside", "open", "scrolled", "same-sense"): 4, ("single", "carve-out", "silhouette", "-"): 8},
     steps={"scrolled": dict(s30=np.concatenate([
         step(ring_true, [(30, 40 + j) for j in J], [(32, 40 + j) for j in J]),
         step(ring_true, [(30, 8 + j) for j in J], [(32, 8 + j) for j in J]),
         step(ring_true, [(j, 70) for j in J], [(j, 8) for j in J]),
         step(ring_true, [(32 + j, 70) for j in J], [(32 + j, 8) for j in J])]))})
# C7 T-junction: A's right edge carries two faces B1 (y 0..16) and B2 (y 16..32).
VT = VA + [P(32, 0), P(64, 0), P(32, 16), P(64, 16), P(32, 32), P(64, 32)]
case("T-junction", level([record(0), record(1, u0=32), record(2, u0=64)],
                         [(VT, [quad(0, 1, 2, 3, 0), quad(4, 5, 6, 7, 1), quad(6, 7, 8, 9, 2)])]),
     tile_content, expect={("single", "carve-out", "tjunction", "-"): 3, ("single", "carve-out", "silhouette", "-"): 7,
                           ("face", "covered-design", "face-otherRec", "same-sense"): 1})
# C7b T-junction whose middle piece shares no end point with the long edge (B2 lies inside
# A's right edge), and a collapsed triangle whose zero-length edge must not make every
# edge through it a T-junction.
VT2 = [P(0, 0), P(32, 0), P(0, 48), P(32, 48), P(32, 0), P(64, 0), P(32, 16), P(64, 16), P(32, 32), P(64, 32),
       P(32, 48), P(64, 48), P(200, 200), P(232, 200)]
case("T-junction, middle piece", level([record(0), record(1, u0=32)],
                                       [(VT2, [quad(0, 1, 2, 3, 0), quad(4, 5, 6, 7, 1), quad(6, 7, 8, 9, 1),
                                               quad(8, 9, 10, 11, 1), tri(12, 13, 13, 0, 0)])]),
     tile_content, expect={("single", "carve-out", "tjunction", "-"): 4, ("single", "carve-out", "silhouette", "-"): 8,
                           ("face", "covered-prototyped", "face-sameRecSameOri", "same-sense"): 2,
                           ("degenerate", "unclassed", "degenerate", "-"): 2})
# C8 a lone face: four silhouette edges.
case("silhouette", level([record(0)], [(VA, [quad(0, 1, 2, 3, 0)])]), tile_content,
     expect={("single", "carve-out", "silhouette", "-"): 4})
# C9 other texel density: B's tile spans 15 texels against A's 31.
case("other texel density", level([record(0), record(1, u0=64, span=15)],
                                  two_faces(0, 1, [P(32, 0), P(64, 0), P(32, 32), P(64, 32)])),
     tile_content, expect={("face", "carve-out", "density", "same-sense"): 1, ("single", "carve-out", "silhouette", "-"): 6})
# C10 one face's four quadrants on VRAM-adjacent tiles: q0 | q1 joins column 30 with
# column 32 of the ramp, q0 over q2 row 30 with row 32.
qs = [(0, 0), (32, 0), (0, 32), (32, 32)]
case("quadrants inside a face", level([record(0, quads=qs)], [(VA, [quad(0, 1, 2, 3, 0)])]), ramp_content,
     tier="near2", expect={("inside", "covered-prototyped", "quadrant", "same-sense"): 4,
                           ("single", "carve-out", "silhouette", "-"): 8},
     steps={"quadrant": dict(s30=np.concatenate([
         step(ramp_content, [(30, j) for j in J], [(32, j) for j in J]),
         step(ramp_content, [(30, 32 + j) for j in J], [(32, 32 + j) for j in J]),
         step(ramp_content, [(j, 30) for j in J], [(j, 32) for j in J]),
         step(ramp_content, [(32 + j, 30) for j in J], [(32 + j, 32) for j in J])]))})
# C11 a high-resolution record's 4x4 cells: 16 cell borders inside a quadrant's cell tile,
# 8 crossing quadrants (open).
cs = [(16 * c, 16 * r) for r in range(4) for c in range(4)]
case("cells of a high-resolution record", level([record(0, quads=qs, cells=cs, hires=1)], [(VA, [quad(0, 1, 2, 3, 0)])]),
     ramp_content, tier="cells",
     expect={("inside", "covered-prototyped", "cell32", "same-sense"): 16,
             ("inside", "open", "cell32-xquad", "same-sense"): 8, ("single", "carve-out", "silhouette", "-"): 16})
# C12 two triangles of different records sharing a hypotenuse: diagonal in UV on both sides.
VD = [P(0, 0), P(32, 0), P(0, 32), P(32, 32)]
case("diagonal hypotenuse", level([record(0), record(1, u0=32)], [(VD, [tri(0, 1, 2, 0, 0), tri(3, 2, 1, 1, 2)])]),
     tile_content, expect={("face", "open", "diagonal", "diagonal"): 1, ("single", "carve-out", "silhouette", "-"): 4})
# C12b the same two triangles in one record: the neighbour across the hypotenuse is the
# complementary triangle of the same entry (same UVs at both end points).
case("complementary triangle", level([record(0)], [(VD, [tri(0, 1, 2, 0, 0), tri(3, 2, 1, 0, 2)])]),
     tile_content, expect={("face", "open", "diagonal", "diagonal"): 1, ("single", "carve-out", "silhouette", "-"): 4})
# C13 C1 with the faces in two sectors.
case("cross-sector", level([record(0)], [(VA, [quad(0, 1, 2, 3, 0)]),
                                         ([P(32, 0), P(64, 0), P(32, 32), P(64, 32)], [quad(0, 1, 2, 3, 0)])]),
     tile_content, expect={("face", "covered-prototyped", "face-sameRecSameOri", "same-sense"): 1,
                           ("single", "carve-out", "silhouette", "-"): 6}, xsector=True)
# C14 three faces on one edge.
VM = VA + [P(32, 0), P(64, 0), P(32, 32), P(64, 32), P(32, 0, 32), P(32, 32, 32)]
case("three faces on an edge", level([record(0)], [(VM, [quad(0, 1, 2, 3, 0), quad(4, 5, 6, 7, 0), quad(1, 8, 3, 9, 0)])]),
     tile_content, expect={("multi", "carve-out", "multi", "-"): 3, ("single", "carve-out", "silhouette", "-"): 9})


DESIGN = {
    "same record, translated": {"C3": 1, "C15": 6},
    "same record, mirrored": {"C4": 1, "C15": 6},
    "same record, rotated 90": {"C4": 1, "C15": 6},
    "other record, VRAM-adjacent tile": {"C5": 1, "C15": 6},
    "scrolled neighbour": {"C7": 1, "C15": 6},
    # the quadrant pairs across the ring end (rows 71 and 8) continue in the ring, not in VRAM: C2
    "64-row ring, scrolled quadrants": {"C1": 2, "C2": 2, "C15": 8},
    "T-junction": {"C13": 3, "C15": 7, "C5": 1},
    "T-junction, middle piece": {"C13": 4, "C15": 8, "C3": 2, "-": 2},
    "silhouette": {"C15": 4},
    "other texel density": {"C10": 1, "C15": 6},
    "quadrants inside a face": {"C1": 4, "C15": 8},
    "cells of a high-resolution record": {"C1": 24, "C15": 16},
    "diagonal hypotenuse": {"C16": 1, "C15": 4},
    "complementary triangle": {"C16c": 1, "C15": 4},
    "cross-sector": {"C3": 1, "C15": 6},
    "three faces on an edge": {"C14": 3, "C15": 9},
}
for c in CASES:
    c["design"] = DESIGN[c["name"]]

# Negative controls: wrong expectations that the checks must reject (a check that cannot
# fail calibrates nothing).
CONTROLS = []


def control(name, base, **override):
    c = dict(next(x for x in CASES if x["name"] == base))
    c.update(name=name, **override)
    CONTROLS.append(c)


control("control: rotated 90 read same-sense", "same record, rotated 90",
        expect={("face", "covered-design", "face-sameRecOtherOri", "same-sense"): 1,
                ("single", "carve-out", "silhouette", "-"): 6})
control("control: rotated 90 joined row-wise", "same record, rotated 90",
        steps={"face-sameRecOtherOri": dict(s30=step(tile_content, [(30, j) for j in J], [(j, 0) for j in J]))})
control("control: ring read without the copy", "64-row ring, scrolled quadrants", fn=tile_content)
control("control: cross-sector expected same sector", "cross-sector", xsector=False)


def run_case(c):
    """(misses, rows) of one case."""
    L, fn = c["L"], c["fn"]
    vr = vram_from(fn)
    lv = bw.Level(L, "selftest")
    scroll = bc.scrolled_records(L)
    got = collections.Counter()
    gotd = collections.Counter()
    steps = collections.defaultdict(lambda: collections.defaultdict(list))
    xs_seen = set()
    for b in bw.walk(lv, c["tier"], c["affine"], single=True):
        cl, why, rel, xs, dc = bc.border_record(lv, b, scroll)
        got[(b.kind, cl, why, rel)] += 1
        gotd[dc] += 1
        if b.kind == "face":
            xs_seen.add(xs)
        if b.sA is not None and b.sB is not None:
            r = border_pairs(lambda s: Tile(vr, s[0], *s[1]), b.sA, b.sB)
            for k in ("s30", "s31", "sh"):
                steps[why][k].append(r[k])
    miss = []
    if dict(got) != c["expect"]:
        miss.append(f"classes {dict(got)} expected {c['expect']}")
    for why, exp in c["steps"].items():
        for k, v in exp.items():
            g = np.concatenate(steps[why][k]) if steps[why][k] else np.zeros(0)
            if g.shape != v.shape or not np.array_equal(np.sort(g), np.sort(v)) or (len(steps[why][k]) == 1 and not np.array_equal(g, v)):
                miss.append(f"{why} {k}: got mean {g.mean() if g.size else float('nan'):.2f} n={g.size}, "
                            f"expected mean {v.mean():.2f} n={v.size}")
    if c.get("design") is not None and dict(gotd) != c["design"]:
        miss.append(f"design classes {dict(gotd)} expected {c['design']}")
    if c["xsector"] is not None and xs_seen != {c["xsector"]}:
        miss.append(f"cross-sector {xs_seen} expected {c['xsector']}")
    return miss, got, {w: {k: float(np.concatenate(v).mean()) for k, v in d.items()} for w, d in steps.items()}


def main():
    bad = 0
    print(f"{'case':34} {'result':6} classes (kind/class/reason/relation: count); mean steps s30/s31/sh")
    for c in CASES:
        miss, got, st = run_case(c)
        bad += bool(miss)
        cls = "; ".join(f"{k[0]}/{k[1]}/{k[2]}/{k[3]}: {v}" for k, v in sorted(got.items()))
        sts = "; ".join(f"{w} {d.get('s30', 0):.1f}/{d.get('s31', 0):.1f}/{d.get('sh', 0):.1f}" for w, d in st.items())
        print(f"{c['name']:34} {'MISS' if miss else 'ok':6} {cls} | {sts}")
        for m in miss:
            print("    " + m)
    for c in CONTROLS:
        miss, got, st = run_case(c)
        bad += not miss
        print(f"{c['name']:34} {'ok' if miss else 'MISS':6} rejected: {'; '.join(miss) if miss else 'nothing'}")
    print("selftest", "FAIL" if bad else "PASS", f"({bad} missed)")
    return 1 if bad else 0
