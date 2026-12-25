#!/usr/bin/env python3
"""Judges the texel bound and edge mask of filtered scene faces against the
model's own face data.

Usage: scene_bound.py dump FILE [--vram BIN] [--rule drawn|edge]
       scene_bound.py models <census dump dir> <game> [--jobs N]
       scene_bound.py --selftest

`dump` reads a scene bound dump: line `sbdump 1 <game> <key> <form>`, M rows
(every half of every face of the drawn models: model, face, half, textured,
three vertex indices, three byte UVs, page, palette, depth) and T rows (every
drawn textured triangle: class, model, face, half, bound kind, edge mask, the
three byte UVs the vertex carries, page, palette, depth, blend, the three UVs
interpolated, pixels or -1, and optionally the four side bits: 1 below
the least U, 2 above the greatest U, 4 below the least V, 8 above the greatest V).
Side bits of a dump are used as they stand by the form --design names (`box4c`, the
engine's; `box4` leaves the corner groups out) and compared with those of the face
data: `side_low` counts bits missing, `side_high` bits set without a continuation
past that side; either fails the form. `models` makes the same input from the faceblocks
of census dumps (models-*.json, words from vram-*.bin), the mask taken from the
face data.

A quad draws as (v0, v1, v2) and (v1, v3, v2). Bit e of a mask is the edge
from corner e to corner (e + 1) % 3. Texel centres lie at half-integer
coordinates: a texel is drawn by a triangle when its open unit square meets the
triangle's interior; it is a contributing tap when some coordinate of the
triangle's interior gives it a weight above 0 and the tap rule keeps it.

True continuation across an edge: another half of the same model with both
vertices, the same UVs at both, the same page, palette and depth, and its third
corner strictly on the other side of the edge in UV space. It is found from the
M rows alone.

Tap rules: `drawn` keeps a tap the triangle draws, or one every edge its centre
lies beyond has its bit set; `edge` drops a tap when its whole square lies
beyond an edge whose bit is clear. Two candidates narrow `drawn`: `box` also asks
that a tap the triangle does not draw lie in the UV box of the triangle and its
true continuations; `nbr` asks that a true continuation draw it. `beside` asks
that the foot of the perpendicular from the tap's centre to each edge the
centre lies beyond fall between the edge's ends, `beside5` between ends moved out
by half a texel, `boxbeside` both `box` and `beside`. `box4` is `box` in four bits:
per side of the triangle's own UV box, whether a true continuation reaches past it;
a tap may lie beyond a side whose bit is set. `split` counts the contributing taps
where its verdict is not that of `box`. `box4c` counts for the side bits the corner
groups too: per corner, matched by vertex index and UV, the triangles a chain of
true continuations reaches over edges that all hold that corner.

Forms judged: `mask` (the given mask under the given rule), `edge` (the same
mask under rule `edge`), `beside`, `beside5`, `box`, `box4`, `boxbeside`, `nbr` (the same mask under
the candidates),
`clear` (every bit 0) and `free` (no bound). With VRAM words and a pixel count in the T rows the table adds the
share of the class's pixels a lost or a foreign tap changes by more than 2 of 255,
each triangle's pixels taken as spread evenly over its UV area. Per class
and form it counts the kept taps the triangle does not draw, by who draws
them: `cont` a true continuation, `fan` a triangle of one of its corner groups, `model` another triangle of the
model with the page, palette and depth, `none` nobody. `lost` counts the
contributing taps of the bins cont and fan that the form leaves out. Both sides
have the UV samples they touch and the largest channel difference. `smooth` counts the
edges with a true continuation whose bit is clear, `wrong` the set bits without
one. The exit code judges the form --design (`box4c`). A class passes with 0 in model, none, smooth and wrong and at least one
continuous edge; a class with no such edge is refused.
"""
import argparse
import collections
import glob
import hashlib
import json
import multiprocessing
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from texdecode import load_vram, rgb, words  # noqa: E402

FORMS = ("mask", "beside", "beside5", "box", "box4", "box4c", "boxbeside", "nbr", "edge", "clear", "free")
BASE = {"box": "drawn", "box4": "drawn", "box4c": "drawn", "nbr": "drawn", "boxbeside": "beside"}   # the tap rule a narrowed form starts from
EDGED = ("moby", "simple", "spyro", "flame", "tracer")   # classes that must hold a continuous edge
EPS = 1e-6
LATTICE = 8          # samples a texel for the colour difference and the UV-area share

Half = collections.namedtuple("Half", "face half idx uv mat")
Tri = collections.namedtuple("Tri", "cls model face half kind mask b mat blend q px sides", defaults=(None,))


def area2(p):
    """Twice the signed area of a UV triangle."""
    return (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])


def planes(p):
    """Inward normals and offsets of the edges of p, or None for zero area."""
    a = area2(p)
    if a == 0:
        return None
    s = 1 if a > 0 else -1
    out = []
    for e in range(3):
        (ax, ay), (bx, by) = p[e], p[(e + 1) % 3]
        nx, ny = -(by - ay) * s, (bx - ax) * s
        out.append((nx, ny, nx * ax + ny * ay))
    return out


def squares_meet(p, X, Y, lo, hi):
    """Which open squares (x + lo, x + hi) x (y + lo, y + hi) meet the interior
    of p (separating axes: the edges, u and v). Zero area: which squares hold a
    point of the segment, half-open at the high side."""
    us, vs = [c[0] for c in p], [c[1] for c in p]
    pl = planes(p)
    if pl is None:
        return squares_meet_line(p, X, Y, lo, hi)
    ok = (X + hi > min(us) + EPS) & (X + lo < max(us) - EPS) & (Y + hi > min(vs) + EPS) & (Y + lo < max(vs) - EPS)
    for nx, ny, off in pl:
        ok &= nx * X + ny * Y + max(nx * lo, nx * hi) + max(ny * lo, ny * hi) > off + EPS
    return ok


def squares_meet_line(p, X, Y, lo, hi):
    """squares_meet of a zero-area triangle, by points along its longest side."""
    a, b = max(((p[i], p[j]) for i, j in ((0, 1), (1, 2), (2, 0))),
               key=lambda s: max(abs(s[0][0] - s[1][0]), abs(s[0][1] - s[1][1])))
    n = int(max(abs(a[0] - b[0]), abs(a[1] - b[1])) * 16) + 1
    ok = np.zeros(X.shape, bool)
    for i in range(n):   # interior points only: the ends of the side are not drawn past
        t = (i + 0.5) / n
        u, v = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
        ok |= (X + lo <= u) & (u < X + hi) & (Y + lo <= v) & (v < Y + hi)
    return ok


def grid(p):
    """The texels around p that any tap can name: arrays X, Y."""
    x0, x1 = int(np.floor(min(c[0] for c in p))) - 1, int(np.ceil(max(c[0] for c in p))) + 1
    y0, y1 = int(np.floor(min(c[1] for c in p))) - 1, int(np.ceil(max(c[1] for c in p))) + 1
    return np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))


def keep(p, mask, X, Y, rule):
    """Which texels the tap rule keeps for bound triangle p (drawn, edge, beside, beside5 or free)."""
    if rule == "free":
        return np.ones(X.shape, bool)
    pl = planes(p)
    drawn = squares_meet(p, X, Y, 0, 1)
    if pl is None:
        return drawn
    ok = np.ones(X.shape, bool)
    for e, (nx, ny, off) in enumerate(pl):
        if mask >> e & 1:
            continue
        at = nx * X + ny * Y - off
        ok &= (at + max(nx, 0) + max(ny, 0) > 0) if rule == "edge" else (at + 0.5 * (nx + ny) >= 0)
    if rule in ("beside", "beside5"):
        ok &= beside(p, X, Y, 0.5 if rule == "beside5" else 0.0)
    return drawn | ok


def beside(p, X, Y, out):
    """Whether the foot of the perpendicular from each texel's centre falls on every
    edge of p the centre lies beyond, its ends moved out by `out` texels."""
    ok = np.ones(X.shape, bool)
    for e, (nx, ny, off) in enumerate(planes(p)):
        (ax, ay), (bx, by) = p[e], p[(e + 1) % 3]
        dx, dy = bx - ax, by - ay
        n2 = dx * dx + dy * dy
        t, m = (X + 0.5 - ax) * dx + (Y + 0.5 - ay) * dy, out * n2 ** 0.5
        ok &= (nx * (X + 0.5) + ny * (Y + 0.5) >= off) | ((t > EPS - m) & (t < n2 + m - EPS))
    return ok


def contributes(q, X, Y):
    """Which texels some interior coordinate of drawn triangle q weighs above 0."""
    return squares_meet(q, X, Y, -0.5, 1.5)


def side(p, e, r):
    """The sign of point r against edge e of p."""
    (ax, ay), (bx, by) = p[e], p[(e + 1) % 3]
    d = (bx - ax) * (r[1] - ay) - (by - ay) * (r[0] - ax)
    return (d > 0) - (d < 0)


def continues(a, e, b, f):
    """Whether half b, by its edge f, truly continues half a across edge e."""
    e1, f1 = (e + 1) % 3, (f + 1) % 3
    if a.mat != b.mat:
        return False
    fwd = a.idx[e] == b.idx[f] and a.idx[e1] == b.idx[f1] and a.uv[e] == b.uv[f] and a.uv[e1] == b.uv[f1]
    rev = a.idx[e] == b.idx[f1] and a.idx[e1] == b.idx[f] and a.uv[e] == b.uv[f1] and a.uv[e1] == b.uv[f]
    return (fwd or rev) and side(a.uv, e, a.uv[(e + 2) % 3]) * side(a.uv, e, b.uv[(f + 2) % 3]) < 0


class Model:
    """The textured halves of one model with their true continuations."""

    def __init__(self, halves):
        self.halves = halves
        self.at = {(h.face, h.half): i for i, h in enumerate(halves)}
        by_edge = collections.defaultdict(list)
        for i, h in enumerate(halves):
            for e in range(3):
                a, b = h.idx[e], h.idx[(e + 1) % 3]
                if a != b:
                    by_edge[min(a, b), max(a, b)].append((i, e))
        self.nbr = [([], [], []) for _ in halves]
        for run in by_edge.values():
            for i, e in run:
                for j, f in run:
                    if i != j and continues(halves[i], e, halves[j], f):
                        self.nbr[i][e].append(j)
        self._drawn, self._mat = {}, {}

    def mask(self, i):
        """The true edge mask of half i."""
        return sum(1 << e for e in range(3) if self.nbr[i][e])

    def drawn(self, i):
        """The texels half i draws, a set of (x, y)."""
        if i not in self._drawn:
            X, Y = grid(self.halves[i].uv)
            ok = squares_meet(self.halves[i].uv, X, Y, 0, 1)
            self._drawn[i] = set(zip(X[ok].tolist(), Y[ok].tolist()))
        return self._drawn[i]

    def material(self, mat):
        """The texels every half with this material draws."""
        if mat not in self._mat:
            self._mat[mat] = set().union(*[self.drawn(i) for i, h in enumerate(self.halves) if h.mat == mat])
        return self._mat[mat]

    def direct(self, i):
        """The texels the true continuations of half i draw."""
        return set().union(*[self.drawn(j) for n in self.nbr[i] for j in n])

    def around(self, i):
        """The halves of the corner groups of half i: for each of its corners (vertex index
        and UV), those a chain of true continuations reaches over edges that all hold it."""
        out = set()
        for c in set(zip(self.halves[i].idx, self.halves[i].uv)):
            seen, todo = {i}, [i]
            while todo:
                h = todo.pop()
                at = list(zip(self.halves[h].idx, self.halves[h].uv))
                for e in range(3):
                    if c in (at[e], at[(e + 1) % 3]):
                        new = set(self.nbr[h][e]) - seen
                        seen |= new
                        todo += new
            out |= seen
        return out - {i}

    def sides(self, i, corners=False):
        """Bits 0 to 3: a true continuation of half i, or with corners a half of one of
        its corner groups, passes its UV box at least U, greatest U, least V, greatest V."""
        own, out = self.halves[i].uv, 0
        past = self.around(i) if corners else {j for n in self.nbr[i] for j in n}
        for a in (0, 1):
            lo, hi = min(q[a] for q in own), max(q[a] for q in own)
            for q in (q for j in past for q in self.halves[j].uv):
                out |= (q[a] < lo) << (2 * a) | (q[a] > hi) << (2 * a + 1)
        return out

    def fan(self, i):
        """The texels the corner groups of half i draw, half i included."""
        return set().union(self.drawn(i), *[self.drawn(j) for j in self.around(i)])


def corner_order(t, h):
    """For each corner of the bound b, the corner of half h with its UV; None when b is not h."""
    if tuple(t.b) == tuple(h.uv):
        return (0, 1, 2)
    for o in ((1, 0, 2), (0, 2, 1), (2, 1, 0), (1, 2, 0), (2, 0, 1)):
        if all(t.b[k] == h.uv[o[k]] for k in range(3)):
            return o
    return None


def true_mask(t, m, i):
    """The mask of half i in the corner order of the drawn row t."""
    o = corner_order(t, m.halves[i])
    if o is None:
        return None
    full = m.mask(i)
    pair = {frozenset((e, (e + 1) % 3)): full >> e & 1 for e in range(3)}
    return sum(pair[frozenset((o[e], o[(e + 1) % 3]))] << e for e in range(3))


def lattice(q):
    """UV samples inside the drawn triangle, LATTICE a texel."""
    s = 1.0 / LATTICE
    us = np.arange(np.floor(min(c[0] for c in q)) + s / 2, max(c[0] for c in q), s)
    vs = np.arange(np.floor(min(c[1] for c in q)) + s / 2, max(c[1] for c in q), s)
    U, V = np.meshgrid(us, vs)
    pl = planes(q)
    ok = np.zeros(U.shape, bool) if pl is None else np.ones(U.shape, bool)
    for nx, ny, off in pl or ():
        ok &= nx * U + ny * V > off
    return U[ok], V[ok]


def filtered(U, V, use, vr, mat, blended):
    """Bilinear colour at samples over the taps use(x, y) keeps; a transparent
    word never counts, on a blended face neither does one whose STP bit is not
    the nearest texel's. Returns colour (nan without a tap) and the weight sum."""
    gu, gv = U - 0.5, V - 0.5
    bx, by = np.floor(gu).astype(int), np.floor(gv).astype(int)
    fu, fv = gu - bx, gv - by
    near = words(vr, mat, np.floor(U).astype(int), np.floor(V).astype(int))
    acc, tot = np.zeros((len(U), 3)), np.zeros(len(U))
    for ox, oy in ((0, 0), (1, 0), (0, 1), (1, 1)):
        x, y = bx + ox, by + oy
        w = (fu if ox else 1 - fu) * (fv if oy else 1 - fv)
        tw = words(vr, mat, x, y)
        w = w * use(x, y) * (tw != 0)
        if blended:
            w = w * ((tw >> 15) == (near >> 15))
        acc += w[:, None] * rgb(tw)
        tot += w
    with np.errstate(invalid="ignore", divide="ignore"):
        return acc / tot[:, None], tot, near != 0


def member(texels):
    """A vectorised test of (x, y) against a set of texels."""
    t = np.array(sorted(x * 4096 + y for x, y in texels), dtype=np.int64)
    return lambda x, y: np.isin(x.astype(np.int64) * 4096 + y, t)


def narrowed(form, m, i, mask, X, Y, sides=None):
    """Which texels the candidate `box`, `box4`, `boxbeside` or `nbr` allows half i across its set edges."""
    if form == "nbr":
        return member(m.drawn(i) | (m.direct(i) if mask else set()))(X, Y)
    if form in ("box4", "box4c"):
        own = m.halves[i].uv
        ends = sides if sides is not None else m.sides(i, form == "box4c") if mask else 0
        lo, hi = [min(q[a] for q in own) for a in (0, 1)], [max(q[a] for q in own) for a in (0, 1)]
        ok = np.ones(X.shape, bool)
        for a, Z in enumerate((X, Y)):
            ok &= (Z >= lo[a]) | bool(ends >> (2 * a) & 1)
            ok &= (Z < hi[a]) | bool(ends >> (2 * a + 1) & 1)
        return ok | member(m.drawn(i))(X, Y)
    c = [q for j in {i} | {j for n in m.nbr[i] for j in n if mask} for q in m.halves[j].uv]
    us, vs = [q[0] for q in c], [q[1] for q in c]
    return (X >= min(us)) & (X < max(us)) & (Y >= min(vs)) & (Y < max(vs)) | member(m.drawn(i))(X, Y)


def judge_tri(t, m, i, rule, mask, C, vr=None, design="box4"):
    """Bins the kept, contributing taps of drawn triangle t that half i does not
    draw into counter C; with VRAM words the affected UV share and the largest
    colour difference of leaving out the taps of bins model and none."""
    X, Y = grid(t.q)
    use = contributes(t.q, X, Y)
    bound = t.b if t.kind == "tri" else m.halves[i].uv
    k = use & (rect_keep(t, X, Y) if t.kind == "rect" and rule != "free" else
               keep(bound, mask, X, Y, "free" if t.kind == "none" else BASE.get(rule, rule)))
    if rule in BASE and t.kind == "tri":
        whole, given = k, t.sides if rule == design else None
        k = whole & narrowed(rule, m, i, mask, X, Y, given)
        if given is not None and rule in ("box4", "box4c"):
            want = m.sides(i, rule == "box4c")
            C["sided"] += 1
            C["side_low"] += bin(want & ~given).count("1")
            C["side_high"] += bin(given & ~want).count("1")
        if rule == "box4":
            C["split"] += int((k != (whole & narrowed("box", m, i, mask, X, Y))).sum())
    kept = set(zip(X[k].tolist(), Y[k].tolist()))
    C["taps"] += len(kept)
    own = m.drawn(i) if t.kind != "rect" else rect_truth(m)
    direct, fan = m.direct(i), m.fan(i)
    left = kept - own
    for name, have in (("cont", direct), ("fan", fan)):
        C[name] += len(left & have)
        left = left - have
    C["model"] += len(left & m.material(m.halves[i].mat))
    C["none"] += len(left - m.material(m.halves[i].mat))
    lost = (set(zip(X[use].tolist(), Y[use].tolist())) & (direct | fan)) - kept if t.kind == "tri" else set()
    C["lost"] += len(lost)
    C["bad_tris"] += bool(left)
    if left and len(left) < 9 and sum(1 for n in C if isinstance(n, tuple)) < 6:
        C[("e.g.", str(t.model), t.face, t.half, tuple(sorted(left)))] += 1
    if vr is not None and rule != "free":
        if left:
            colour_cost(t, kept, kept - left, vr, C, "bad")
        if lost:
            colour_cost(t, kept | lost, kept, vr, C, "lost")


def colour_cost(t, more, less, vr, C, tag):
    """Adds, under `tag`, the UV samples where the taps of `more` missing from
    `less` weigh, and the channel difference between the two filtered colours."""
    U, V = lattice(t.q)
    if not len(U):
        return
    a, ta, solid = filtered(U, V, member(more), vr, t.mat, t.blend)
    b, tb, _ = filtered(U, V, member(less), vr, t.mat, t.blend)
    hit = (ta - tb > EPS) & solid & (tb > 0)
    C[tag + "_samples"] += int(hit.sum())
    if hit.any():
        d = np.abs(a[hit] - b[hit]).max(axis=-1)
        C[tag + "_max_colour"] = max(C[tag + "_max_colour"], float(d.max()))
        C[tag + "_over8"] += int((d > 8).sum())
        C[tag + "_over2"] += int((d > 2).sum())
        C[tag + "_screen"] += max(t.px, 0) * float((d > 2).sum()) / len(U)


def rect_truth(m):
    """The inclusive texel box of every corner of a sprite's halves."""
    us = [c[0] for h in m.halves for c in h.uv]
    vs = [c[1] for h in m.halves for c in h.uv]
    return {(x, y) for x in range(min(us), max(us) + 1) for y in range(min(vs), max(vs) + 1)}


def rect_keep(t, X, Y):
    """Which texels the rectangle bound of row t keeps."""
    return (X >= t.b[0][0]) & (X <= t.b[1][0]) & (Y >= t.b[0][1]) & (Y <= t.b[1][1])


def edge_words(m, i, e, j, rule, vr, C):
    """Along the shared edge e of halves i and j: samples where the taps the two
    sides keep differ, and with VRAM where the filtered colours differ. Samples
    within one texel of an end count apart (`end`). The form --design is measured."""
    h, g = m.halves[i], m.halves[j]
    (ax, ay), (bx, by) = h.uv[e], h.uv[(e + 1) % 3]
    n = max(abs(ax - bx), abs(ay - by)) * 4
    t = (np.arange(n) + 0.5) / n
    U, V = ax + (bx - ax) * t, ay + (by - ay) * t
    X, Y = np.meshgrid(np.arange(min(ax, bx) - 2, max(ax, bx) + 3), np.arange(min(ay, by) - 2, max(ay, by) + 3))
    sets = []
    for k, half in ((i, h), (j, g)):
        ok = keep(half.uv, m.mask(k), X, Y, BASE.get(rule, rule))
        if rule in BASE:
            ok &= narrowed(rule, m, k, m.mask(k), X, Y)
        sets.append(member(set(zip(X[ok].tolist(), Y[ok].tolist()))))
    diff = np.zeros(n, bool)
    gx, gy = np.floor(U - 0.5).astype(int), np.floor(V - 0.5).astype(int)
    fu, fv = U - 0.5 - gx, V - 0.5 - gy
    for ox, oy in ((0, 0), (1, 0), (0, 1), (1, 1)):
        w = (fu if ox else 1 - fu) * (fv if oy else 1 - fv)
        diff |= (w > EPS) & (sets[0](gx + ox, gy + oy) != sets[1](gx + ox, gy + oy))
    if vr is not None and diff.any():
        ca, ta, _ = filtered(U, V, sets[0], vr, h.mat, 0)
        cb, tb, _ = filtered(U, V, sets[1], vr, h.mat, 0)
        d = np.nan_to_num(np.abs(ca - cb).max(axis=-1))
        C["pair_max_colour"] = max(C["pair_max_colour"], float(d.max()))
        diff &= d > 0
    end = np.minimum(t, 1 - t) * (n / 4) < 1
    C["pairs"] += 1
    C["pair_samples"] += n
    C["pair_diff_inner"] += int((diff & ~end).sum())
    C["pair_diff_end"] += int((diff & end).sum())


def judge(models, tris, rule="drawn", vr=None, pairs=True, forms=FORMS, design="box4"):
    """Judges every form: {class: {form: Counter}}. Raises KeyError for a drawn
    row whose model or half no M row describes, ValueError for a bound that is
    not the half's own UVs. A reflection row is left out unless its bound is a
    triangle's: without one it draws at nearest, and a rectangle is the map's,
    which no M row describes (scene_taps.py judges it)."""
    R = collections.defaultdict(lambda: {f: collections.Counter() for f in FORMS})
    for t in tris:
        if t.cls == "reflection" and t.kind != "tri":
            continue
        m = models[t.model]
        i = m.at[t.face, t.half]
        tm = true_mask(t, m, i) if t.kind == "tri" else 0
        if tm is None:
            raise ValueError(f"{t.model} face {t.face}.{t.half}: bound {t.b} is not the face's {m.halves[i].uv}")
        samples = int(abs(area2(t.q)) / 2 * LATTICE ** 2) if vr is not None else 0
        for form in forms:
            C = R[t.cls][form]
            C["tris"] += 1
            C["flat"] += area2(t.b) == 0 and t.kind == "tri"
            C["samples"] += samples
            C["px"] += max(t.px, 0)
            given = 0 if form == "clear" or t.kind != "tri" else t.mask
            if t.kind == "tri":
                C["cont_edges"] += bin(tm).count("1")
                C["smooth"] += bin(tm & ~given).count("1") if form != "free" else 0
                C["wrong"] += bin(given & ~tm).count("1") if form != "free" else 0
            judge_tri(t, m, i, rule if form in ("mask", "clear") else form, given, C, vr, design)
        if pairs and t.kind == "tri":
            for e in range(3):
                for j in m.nbr[i][e]:
                    if i < j:
                        edge_words(m, i, e, j, design, vr, R[t.cls][design])
    return R


def verdict(cls, C):
    """The verdict words of one class under one form."""
    why = [k for k in ("model", "none", "smooth", "wrong", "side_low", "side_high") if C[k]]
    if not C["tris"] or not C["taps"]:
        return "REFUSED (nothing drawn)"
    if cls in EDGED and not C["cont_edges"]:
        return "REFUSED (no continuous edge)"
    return "FAIL " + ",".join(why) if why else "PASS"


def report(R, out=print, design="box4"):
    """Prints the table; returns True when every class passes under the form
    `design` and each control form fails where it can."""
    good = bool(R)
    if not R:
        out("scene_bound: REFUSED (no drawn textured triangle)")
    for cls in sorted(R):
        for form in (f for f in FORMS if R[cls][f]["tris"]):
            C = R[cls][form]
            v = verdict(cls, C)
            out(f"{cls:10s} {form:7s} {v:28s} tris {C['tris']} flat {C['flat']} taps {C['taps']} cont {C['cont']} "
                f"fan {C['fan']} model {C['model']} none {C['none']} bad_tris {C['bad_tris']} | cont_edges "
                f"{C['cont_edges']} smooth {C['smooth']} wrong {C['wrong']} | samples {C['samples']} foreign: "
                + ("not sampled" if form == "free" else
                   f"samples {C['bad_samples']} over8 {C['bad_over8']} max {C['bad_max_colour']:.1f}") + f" | lost {C['lost']}: samples "
                f"{C['lost_samples']} over8 {C['lost_over8']} max {C['lost_max_colour']:.1f}")
            if form in BASE or v == "PASS":
                for e in [n for n in C if isinstance(n, tuple)][:6]:
                    out(f"             left: model {e[1]} face {e[2]}.{e[3]} texels {list(e[4])}")
        if R[cls]["box4"]["tris"] and R[cls]["mask"]["tris"]:
            out(f"{cls:10s} box4 against box: {R[cls]['box4']['split']} of {R[cls]['mask']['taps']} taps differ; "
                + (f"side bits given on {R[cls][design]['sided']} triangles, judged as {design}: missing "
                   f"{R[cls][design]['side_low']}, too many {R[cls][design]['side_high']}"
                   if R[cls][design]["sided"] else "side bits derived, none given"))
        P = R[cls][design]
        if P["px"] and P["samples"]:
            out(f"{cls:10s} {design} on screen: {P['px']} pixels; a lost tap moves the colour by more than 2 of 255 on "
                f"{P['lost_screen']:.1f} ({100 * P['lost_screen'] / P['px']:.4f}%), a foreign one on "
                f"{P['bad_screen']:.1f} ({100 * P['bad_screen'] / P['px']:.4f}%)")
        if P["pairs"]:
            out(f"{cls:10s} {design} pairs {P['pairs']} edge samples {P['pair_samples']} differing inner {P['pair_diff_inner']} "
                f"end {P['pair_diff_end']} max_colour {P['pair_max_colour']:.1f}")
        good &= verdict(cls, P) == "PASS"
        if not (R[cls]["clear"]["tris"] and R[cls]["free"]["tris"]):
            out(f"{cls:10s} REFUSED: the control forms were not run")
            good = False
        elif cls in EDGED:
            dead = [f for f, k in (("clear", "smooth"), ("free", "none")) if not R[cls][f][k] and R[cls][f]["cont_edges"]]
            if dead:
                out(f"{cls:10s} REFUSED: control {','.join(dead)} found nothing")
                good = False
    return good


def read_dump(path):
    """The models and drawn rows of a scene bound dump."""
    halves, tris, ok = collections.defaultdict(list), [], False
    mats = lambda s: tuple(int(x) for x in s)   # noqa: E731
    for ln, line in enumerate(open(path), 1):
        f = line.rstrip("\n").split("\t")
        if ln == 1:
            ok = f[:2] == ["sbdump", "1"]
            if not ok:
                raise ValueError(f"{path}: not a version 1 scene bound dump")
        elif f[0] == "M" and len(f) == 19:
            if f[4] == "1":
                n = mats(f[5:19])
                halves[f[1]].append(Half(int(f[2]), int(f[3]), n[:3], tuple(zip(n[3:9:2], n[4:9:2])), mat_of(n[9:14])))
        elif f[0] == "T" and len(f) in (26, 27):
            b, q = mats(f[7:13]), [float(x) for x in f[19:25]]
            tris.append(Tri(f[1], f[2], int(f[3]), int(f[4]), f[5], int(f[6]), tuple(zip(b[::2], b[1::2])),
                            mat_of(mats(f[13:18])), int(f[18]), tuple(zip(q[::2], q[1::2])), int(f[25]), int(f[26]) if len(f) == 27 else None))
        elif line.strip():
            raise ValueError(f"{path}:{ln}: {f[0]} row of {len(f)} fields")
    return {k: Model(v) for k, v in halves.items()}, tris


def mat_of(n):
    """(page x, page y, depth, CLUT word) of (tpx, tpy, clx, cly, bpp)."""
    return n[0], n[1], n[4], (n[2] >> 4) | (n[3] << 6)


def block_halves(b, game):
    """The textured halves of a census faceblock, and the blend flag of each."""
    from model_census import clean_block, on_vram, topo
    out, blend = [], []
    for fi, f in enumerate(b["faces"] if clean_block(b, game) else ()):
        if not on_vram(f):
            continue
        mat = mat_of((f[6], f[7], f[8], f[9], f[10]))
        uv = list(zip(f[11:15], f[15:19]))
        for h, c in enumerate(((0, 1, 2), (1, 3, 2)) if topo(f, game) else ((0, 1, 2),)):
            out.append(Half(fi, h, tuple(f[k] for k in c), tuple(uv[k] for k in c), mat))
            blend.append(f[19])
    return out, blend


def judge_level(job):
    """Judges the distinct faceblocks of one models dump (worker)."""
    fn, game, todo, forms, design = job
    j = json.load(open(fn))
    vr = load_vram(vram_of(fn))
    R = {}
    for n in todo:
        b = j["blocks"][n]
        halves, blend = block_halves(b, game)
        if not halves:
            continue
        m = Model(halves)
        cls = "spyro" if game == "spyro-1" and b["cls"] == 0 else b["kind"]
        name = f"{cls} class {b['cls']} {b['tier']} block {b['fb']:#x} in {os.path.basename(fn)[7:-5]}"
        tris = [Tri(cls, name, h.face, h.half, "tri", m.mask(i), h.uv, h.mat, blend[i], h.uv, -1)
                for i, h in enumerate(halves)]
        merge(R, judge({name: m}, tris, vr=vr, forms=forms, design=design))
    return R


def merge(R, S):
    """Adds the judgement S into R."""
    for cls, forms in S.items():
        for form, C in forms.items():
            D = R.setdefault(cls, {f: collections.Counter() for f in FORMS})[form]
            for k, v in C.items():
                D[k] = max(D[k], v) if isinstance(k, str) and k.endswith("max_colour") else D[k] + v


def vram_of(fn):
    """The VRAM dump beside a models dump."""
    return os.path.join(os.path.dirname(fn), os.path.basename(fn).replace("models-", "vram-").replace(".json", ".bin"))


def loaded_share(b, vr):
    """The share of a faceblock's textured corners whose word is not 0."""
    f = [f for f in b["faces"] if f[5]]
    if not f:
        return 0.0
    return float(np.mean([(words(vr, mat_of((g[6], g[7], g[8], g[9], g[10])), g[11:15], g[15:19]) != 0).mean() for g in f]))


def run_models(d, game, jobs, forms=FORMS, design="box4"):
    """Judges the design's own mask over every distinct faceblock of a census, each
    at the dump whose VRAM holds the most of its art (a block is also listed
    in scenes that have not loaded its page)."""
    best = {}
    for fn in sorted(glob.glob(os.path.join(d, "**", "models-*.json"), recursive=True)):
        if not os.path.exists(vram_of(fn)):
            continue
        vr = load_vram(vram_of(fn))
        for n, b in enumerate(json.load(open(fn))["blocks"]):
            h = hashlib.sha1(json.dumps(b["faces"]).encode()).digest()
            if best.get(h, (0.0,))[0] < 1.0:
                best[h] = max(best.get(h, (-1.0,)), (loaded_share(b, vr), fn, n))
    todo = collections.defaultdict(list)
    for _, fn, n in best.values():
        todo[fn].append(n)
    seen, work = best, [(fn, game, ns, forms, design) for fn, ns in sorted(todo.items())]
    dark = sum(1 for share, _, _ in best.values() if share == 0.0)
    print(f"scene_bound: {game} blocks without art in any dump, untextured ones included: {dark}")
    R = {}
    with multiprocessing.Pool(jobs) as pool:
        for S in pool.imap_unordered(judge_level, work):
            merge(R, S)
    print(f"scene_bound: {game} faceblocks {len(seen)} from {len(work)} dumps")
    return R


# ---- synthetic models -----------------------------------------------------

MAT = (0, 0, 4, 0)


def synth(faces, masks=None, cls="moby", kind="tri"):
    """A model from [(vertex indices, UVs)] and drawn rows with its true mask, or
    with the masks given."""
    hs = [Half(i, 0, tuple(ix), tuple(uv), MAT) for i, (ix, uv) in enumerate(faces)]
    m = Model(hs)
    return {"a": m}, [Tri(cls, "a", i, 0, kind, m.mask(i) if masks is None else masks[i], h.uv, MAT, 0, h.uv, -1)
                      for i, h in enumerate(hs)]


def selftest():
    """Synthetic models with a known verdict; returns the failed checks."""
    bad = []

    def check(name, cond):
        print(f"  {'ok  ' if cond else 'FAIL'} {name}")
        if not cond:
            bad.append(name)

    def run(case, form="mask", **kw):
        C = judge(*case, **kw)
        cls = next(iter(C))
        return C[cls][form], verdict(cls, C[cls][form])

    square = [((0, 1, 2), ((8, 8), (24, 8), (8, 24))), ((1, 3, 2), ((24, 8), (24, 24), (8, 24)))]
    C, v = run(synth(square), "nbr")
    check("a quad's diagonal is continuous and passes", v == "PASS" and C["cont_edges"] == 2 and C["cont"] > 0)
    C, v = run(synth(square))
    check("rule drawn keeps the undrawn texel past each end of the diagonal", C["none"] > 0 and C["smooth"] == 0)
    C, v = run(synth(square), "clear")
    check("every bit clear fails smoothness alone", C["smooth"] == 2 and C["model"] + C["none"] + C["cont"] == 0)
    C, v = run(synth(square), "free")
    check("no bound counts taps nobody draws", C["none"] > 0 and v.startswith("FAIL"))
    C, v = run(synth(square), "beside")
    check("rule beside drops the texels past the ends of the diagonal and loses none", v == "PASS" and C["lost"] == 0)
    C, v = run(synth(square), "clear")
    check("every bit clear loses the taps across the diagonal", C["lost"] > 0)
    fan = [((0, 1, 2), ((16, 16), (32, 16), (16, 32))), ((0, 2, 3), ((16, 16), (16, 32), (0, 16))),
           ((0, 3, 4), ((16, 16), (0, 16), (16, 0))), ((0, 4, 1), ((16, 16), (16, 0), (32, 16)))]
    C, v = run(synth(fan), "nbr")
    check("rule nbr loses the taps of a neighbour's neighbour at a shared vertex", C["lost"] > 0 and C["none"] == 0)
    same = [judge(*synth(c, cls="sprite"), pairs=False)["sprite"]["box4"]["split"] for c in (square, fan)]
    check("the four side bits give the union box's verdict", same == [0, 0])
    real = Model.sides
    Model.sides = lambda self, i, corners=False: real(self, i, corners) ^ 1
    broken = judge(*synth(square), pairs=False)["moby"]["box4"]["split"]
    Model.sides = real
    ring = [((0, 1, 2), ((16, 16), (32, 16), (30, 30))), ((0, 2, 3), ((16, 16), (30, 30), (16, 32))),
            ((0, 3, 4), ((16, 16), (16, 32), (2, 30)))]
    m = synth(ring)[0]["a"]
    check("a triangle of a corner group sets a side bit of box4c alone", (m.sides(0), m.sides(0, True)) == (8, 9))
    cut = synth(ring[:1] + [((0, 2, 3), ((17, 16), (30, 30), (16, 32)))] + ring[2:])[0]["a"]
    check("a corner group ends at an edge that does not continue", cut.around(0) == set())
    away = synth([ring[0], ((1, 5, 2), ((32, 16), (40, 20), (30, 30))), ((5, 6, 2), ((40, 20), (40, 40), (30, 30))),
                  ((5, 0, 6), ((40, 20), (90, 20), (40, 40)))])[0]["a"]
    check("a triangle with the corner's index reached by another way is left out", away.around(0) == {1, 2})
    check("a wrong side bit is seen as a different verdict", broken > 0)
    ms, ts = synth([square[0], ((1, 3, 2), ((24, 8), (30, 30), (8, 24)))])
    check("a continuation past the box sets the bits of its sides", [ms["a"].sides(i) for i in (0, 1)] == [10, 0])
    right = [t._replace(sides=ms["a"].sides(i)) for i, t in enumerate(ts)]
    want = judge(ms, right, pairs=False)["moby"]["box4"]
    check("given side bits that are right are accepted", want["sided"] == 2 and not want["side_low"] + want["side_high"])
    for name, key, bits in (("a missing", "side_low", 0), ("an extra", "side_high", 15)):
        C, v = run((ms, [right[0]._replace(sides=bits), right[1]]), "box4")
        check(f"{name} side bit in a dump is found and fails", C[key] > 0 and key in v)
    C, v = run(synth(square), "boxbeside")
    check("box and beside together pass a quad", v == "PASS" and C["lost"] == 0)
    thin = [((0, 1, 2), ((33, 14), (28, 31), (35, 14))), ((0, 1, 3), ((33, 14), (28, 31), (22, 14)))]
    C, v = run(synth(thin), "beside")
    check("rule beside keeps an undrawn texel at a sharp shared corner", C["none"] > 0)
    mirror = [((0, 1, 2), ((8, 8), (24, 8), (8, 24))), ((1, 3, 2), ((24, 8), (8, 8), (8, 24)))]
    ms, ts = synth(mirror)
    check("a mirrored pair is refused as continuous", ms["a"].mask(0) == 0 and run((ms, ts))[1].startswith("REFUSED"))
    C, v = run(synth(mirror, [2, 4], "sprite"))
    check("a set bit on a mirrored pair is found", C["wrong"] == 2)
    C, v = run(synth(square, [2, 0]))
    check("one clear bit is found", C["smooth"] == 1 and v.startswith("FAIL"))
    C, v = run(synth(square, [3, 4]))
    check("a bit set on an open edge lets a foreign tap in", C["wrong"] == 1 and C["none"] > 0)
    split = [square[0], ((1, 3, 2), ((25, 8), (25, 24), (9, 24)))]
    check("other UVs at the shared vertices: no continuous edge, refused", run(synth(split))[1].startswith("REFUSED"))
    other = [square[0], ((1, 4, 5), ((24, 8), (40, 8), (24, 24)))]
    C, v = run(synth(square + [((9, 10, 11), ((8, 0), (24, 0), (24, 8)))], [3, 4, 0]))
    check("a foreign tap of another triangle of the material is binned as model", C["model"] > 0)
    check("one shared vertex is no continuation", synth(other)[0]["a"].mask(0) == 0)
    sliver = [((0, 1, 2), ((0, 0), (40, 13), (40, 16))), ((1, 3, 2), ((40, 13), (56, 16), (40, 16)))]
    C, v = run(synth(sliver), "edge")
    D, w = run(synth(sliver))
    check("rule edge keeps an undrawn texel at a sharp corner, rule drawn does not",
          C["none"] > 0 and D["none"] < C["none"])
    sm, st = synth([((0, 1, 2), ((4, 4), (31, 4), (4, 31))), ((1, 3, 2), ((31, 4), (31, 31), (4, 31)))], [0, 0], "sprite")
    box = ((4, 4), (31, 31), (0, 0))
    C, v = run((sm, [t._replace(kind="rect", b=box) for t in st]))
    check("a sprite inside its rectangle passes without an edge", v == "PASS")
    C, v = run((sm, [t._replace(kind="rect", b=((3, 4), (31, 31), (0, 0))) for t in st]))
    check("a sprite rectangle one texel wide of its art fails", C["none"] > 0 and v.startswith("FAIL"))
    ms, ts = synth(square)
    o = ts[0]
    turned = o._replace(b=(o.b[1], o.b[0], o.b[2]), q=(o.q[1], o.q[0], o.q[2]), mask=4)
    C, v = run((ms, [turned, ts[1]]), "nbr")
    check("a row with swapped corners is matched by its UVs", v == "PASS")
    cut = o._replace(q=((8.0, 8.0), (12.5, 8.0), (8.0, 12.5)))
    C, v = run((ms, [cut, ts[1]]), "nbr")
    check("a part cut at the near plane keeps the face's bound", v == "PASS")
    for what, t in (("bound of other UVs", o._replace(b=((9, 8), (24, 8), (8, 24)))), ("face without an M row", o._replace(face=9))):
        try:
            judge(ms, [t])
            check(f"{what} is refused", False)
        except (KeyError, ValueError):
            check(f"{what} is refused", True)
    line = [((0, 1, 2), ((8, 8), (24, 8), (16, 8)))]
    C, v = run(synth(line, cls="sprite"))
    check("a zero-area face keeps the texels of its line", C["none"] == 0 and C["flat"] == 1 and C["taps"] > 0)
    import tempfile
    row = "\t".join(map(str, ("T", "moby", "a", 0, 0, "tri", 2, 8, 8, 24, 8, 8, 24, 0, 0, 0, 0, 4, 0, 8, 8, 24, 8, 8, 24, -1)))
    got = []
    for extra in ("", "\t10", "\t10\t1"):
        with tempfile.NamedTemporaryFile("w", suffix=".tsv") as f:
            f.write("sbdump\t1\tspyro-1\t1\tmask\n" + row + extra + "\n")
            f.flush()
            try:
                got.append(read_dump(f.name)[1][0].sides)
            except ValueError:
                got.append("refused")
    vr = np.zeros((512, 1024), np.uint16)
    vr[0:64, 0:16] = 0x1111
    vr[0:9, 0:16] = 0x2222       # rows 0 to 8 another colour than the rest
    vr[300, 1], vr[300, 2] = 0x7FFF, 0x0421
    mat = (0, 0, 4, 300 << 6)
    ms, ts = synth(square)
    ms = {"a": Model([h._replace(mat=mat) for h in ms["a"].halves])}
    lit = [t._replace(mat=mat, px=100) for t in ts]
    C = judge(ms, lit, vr=vr, pairs=False)["moby"]
    check("the screen share is above 0 where lost taps change the colour, and at most every pixel",
          0 < C["clear"]["lost_screen"] <= C["clear"]["px"] == 200 and C["nbr"]["lost_screen"] == 0)
    check("a T row of 26 or 27 fields is read, one of 28 refused", got == [None, 10, "refused"])
    far = ts[0]._replace(cls="reflection", face=9, kind="none")
    check("a reflection row without a bound is left out", "reflection" not in judge(ms, [far] + ts, pairs=False))
    check("a reflection row bound by its map is left out", "reflection" not in judge(ms, [far._replace(kind="rect")] + ts, pairs=False))
    try:
        judge(ms, [far._replace(kind="tri")])
        check("a reflection row with a bound and no M row is refused", False)
    except KeyError:
        check("a reflection row with a bound and no M row is refused", True)
    check("nothing drawn is refused", report({}, lambda *_: None) is False)
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("cmd", nargs="?", choices=("dump", "models"))
    ap.add_argument("path", nargs="?")
    ap.add_argument("game", nargs="?")
    ap.add_argument("--vram")
    ap.add_argument("--rule", choices=("drawn", "edge"), default="drawn")
    ap.add_argument("--design", choices=FORMS, default="box4c", help="the form the exit code judges")
    ap.add_argument("--only", choices=FORMS, help="models: judge this form alone, without the controls; never passes")
    ap.add_argument("--jobs", type=int, default=3)
    a = ap.parse_args()
    if a.selftest:
        bad = selftest()
        print(f"scene_bound selftest: {'FAIL' if bad else 'PASS'}")
        return 1 if bad else 0
    if not a.cmd or not a.path or (a.cmd == "models" and not a.game):
        ap.error("dump FILE, models DIR GAME or --selftest")
    if a.cmd == "models":
        return 0 if report(run_models(a.path, a.game, a.jobs, (a.only,) if a.only else FORMS, a.only or a.design), design=a.only or a.design) else 1
    try:
        R = judge(*read_dump(a.path), rule=a.rule, design=a.design, vr=load_vram(a.vram) if a.vram else None)
    except (KeyError, ValueError) as e:
        print(f"scene_bound: REFUSED ({type(e).__name__}: {e})")
        return 1
    return 0 if report(R, design=a.design) else 1


if __name__ == "__main__":
    sys.exit(main())
