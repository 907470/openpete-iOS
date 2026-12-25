#!/usr/bin/env python3
"""Kinds of transparent holes in opaque model faces, and what a filtered cut-out
verdict does to each.

Usage: hole_kinds.py DUMP_DIR GAME [--jobs N] [--steps N]     census dumps (models-*.json, vram-*.bin)
       hole_kinds.py --picture OUT.png DUMP.json:CLASS:FACEBLOCK[:CLUT]...
       hole_kinds.py --selftest

A hole is an 8-connected set of transparent texels among those a model draws with
one page, palette and depth. Each of its texels has a kind, by the width where it
lies: `wide` in a 2x2 block of transparent texels, `dot` the only texel of its
hole, `line` any other. A ring one texel thick with one thick spot is `line` but for
that spot; a triangle can count under several kinds.

Every opaque triangle that draws a transparent texel, and every one whose kept taps
hold one, is sampled 16 times a texel per axis. Coverage is the weight of the solid
taps over that of the kept ones (the bound of scene_bound.py, form box4c). Three
verdicts say where nothing is drawn: `nearest`, the nearest texel is transparent;
`half`, coverage under one half; `area`, coverage under AREA_CUT, the value at which
a lone transparent texel keeps its area of one. A sample belongs to the kind of its
heaviest transparent tap. Per kind: triangles, hole area under each verdict in
texels, and of the pieces the nearest hole has inside its triangle, how many the
verdict leaves empty (`gone`) or splits (`split`). `keeps` is the cut that would keep
the area of that kind over the game. --steps N weighs the taps in whole
steps of 1/N per axis, rounded down, as a shader in integers does (N 256), and spreads the
samples at random inside their cells: on the regular grid every sample is a multiple of
1/32 texel and the rounding could change none. --steps 0 is the float form on those same
samples. Zero holes are refused.
"""
import argparse
import collections
import glob
import hashlib
import json
import math
import multiprocessing
import os
import sys

import numpy as np

try:
    from scipy import ndimage
except ImportError:
    ndimage = None

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scene_bound as sb  # noqa: E402
from texdecode import load_vram, rgb, words  # noqa: E402

KINDS = ("dot", "line", "wide")
STEP = 16


def lone_cut():
    """The coverage under which a lone transparent texel keeps an area of 1: with h
    the hole weight at the border, 4 * (1 - h + h ln h) = 1."""
    lo, hi = 0.01, 0.99
    for _ in range(60):
        h = (lo + hi) / 2
        lo, hi = (h, hi) if 4 * (1 - h + h * math.log(h)) > 1 else (lo, h)
    return 1 - lo


AREA_CUT = lone_cut()
BINS = 200
STEPS = None         # --steps: None the regular grid, else random samples; above 0 the weight steps a texel


def label(mask):
    """8-connected labels of a boolean array, 0 outside, and their count (scipy's where installed)."""
    if ndimage:
        return ndimage.label(mask, np.ones((3, 3)))
    out, n = np.zeros(mask.shape, np.int32), 0
    for y, x in zip(*np.nonzero(mask)):
        if out[y, x]:
            continue
        n += 1
        out[y, x], todo = n, [(y, x)]
        while todo:
            a, b = todo.pop()
            for c in range(max(a - 1, 0), min(a + 2, mask.shape[0])):
                for d in range(max(b - 1, 0), min(b + 2, mask.shape[1])):
                    if mask[c, d] and not out[c, d]:
                        out[c, d] = n
                        todo.append((c, d))
    return out, n


def kinds(texels, vr, mat):
    """{texel: kind} of the transparent ones among a set of texels."""
    if not texels:
        return {}
    t = np.array(sorted(texels))
    m = np.zeros((t[:, 1].max() + 3, t[:, 0].max() + 3), bool)
    hole = words(vr, mat, t[:, 0], t[:, 1]) == 0
    m[t[hole, 1] + 1, t[hole, 0] + 1] = True
    lab, n = label(m)
    out = {}
    block = m[:-1, :-1] & m[1:, :-1] & m[:-1, 1:] & m[1:, 1:]
    fat = np.zeros(m.shape, bool)
    for dy, dx in ((0, 0), (1, 0), (0, 1), (1, 1)):
        fat[dy:m.shape[0] - 1 + dy, dx:m.shape[1] - 1 + dx] |= block
    size = np.bincount(lab.ravel(), minlength=n + 1)
    for y, x in zip(*np.nonzero(m)):
        k = int(lab[y, x])
        out[int(x) - 1, int(y) - 1] = "wide" if fat[y, x] else "dot" if size[k] == 1 else "line"
    return out


def field(U, V, use, kind, vr, mat):
    """Per sample: coverage, whether the nearest texel is a hole, the kind index of
    the heaviest transparent tap (-1 without one)."""
    bx, by = np.floor(U - 0.5).astype(int), np.floor(V - 0.5).astype(int)
    fu, fv = U - 0.5 - bx, V - 0.5 - by
    if STEPS:
        fu, fv = np.floor(fu * STEPS) / STEPS, np.floor(fv * STEPS) / STEPS
    keep = sb.member(use)
    who = [sb.member({t for t, k in kind.items() if k == name}) for name in KINDS]
    tot, solid = np.zeros(U.shape), np.zeros(U.shape)
    best, at = np.zeros(U.shape), np.full(U.shape, -1)
    for ox, oy in ((0, 0), (1, 0), (0, 1), (1, 1)):
        x, y = bx + ox, by + oy
        w = (fu if ox else 1 - fu) * (fv if oy else 1 - fv) * keep(x, y)
        hole = words(vr, mat, x, y) == 0
        tot += w
        solid += w * ~hole
        for i in range(3):
            hit = hole & who[i](x, y) & (w > best)
            best[hit], at[hit] = w[hit], i
    near = words(vr, mat, np.floor(U).astype(int), np.floor(V).astype(int)) == 0
    return np.where(tot > 0, solid / np.maximum(tot, 1e-9), 1.0), near, at


def kept_taps(m, i):
    """The taps form box4c keeps for half i."""
    t = m.halves[i].uv
    X, Y = sb.grid(t)
    k = m.mask(i)
    ok = sb.contributes(t, X, Y) & sb.keep(t, k, X, Y, "drawn") & sb.narrowed("box4c", m, i, k, X, Y)
    return set(zip(X[ok].tolist(), Y[ok].tolist()))


def judge_half(m, i, kind, vr, C):
    """Adds triangle i to the counter C, keyed (kind, figure)."""
    h = m.halves[i]
    use = kept_taps(m, i)
    if not any(t in kind for t in use) or sb.area2(h.uv) == 0:
        return
    us, vs = [p[0] for p in h.uv], [p[1] for p in h.uv]
    U, V = np.meshgrid(np.arange(min(us) * STEP, max(us) * STEP) / STEP + 0.5 / STEP,
                       np.arange(min(vs) * STEP, max(vs) * STEP) / STEP + 0.5 / STEP)
    if STEPS is not None:
        rng = np.random.default_rng(1)
        U, V = U + (rng.random(U.shape) - 0.5) / STEP, V + (rng.random(U.shape) - 0.5) / STEP
    inside = np.ones(U.shape, bool)
    for nx, ny, off in sb.planes(h.uv):
        inside &= nx * U + ny * V > off
    cov, near, at = field(U, V, use, kind, vr, h.mat)
    gone = {"nearest": near & inside, "half": (cov < 0.5) & inside, "area": (cov < AREA_CUT) & inside}
    lab, n = label(gone["nearest"])
    for k, name in enumerate(KINDS):
        mine = at == k
        if not (mine & inside).any():
            continue
        C[name, "tris"] += 1
        C[name, "tris with a nearest hole"] += bool((gone["nearest"] & mine).any())
        for v, g in gone.items():
            C[name, v] += int((g & mine).sum())
        hist = np.bincount(np.minimum((cov[mine & inside] * BINS).astype(int), BINS - 1), minlength=BINS)
        for b in np.nonzero(hist)[0].tolist():
            C[name, "cov", b] += int(hist[b])
    for p in range(1, n + 1):
        piece = lab == p
        name = KINDS[max(int(np.bincount(at[piece] + 1, minlength=4)[1:].argmax()), 0)]
        C[name, "pieces"] += 1
        for v in ("half", "area"):
            parts = label(gone[v] & piece)[1]
            C[name, v + " gone"] += parts == 0
            C[name, v + " split"] += parts > 1


def block_models(b, game):
    """The faceblock as a Model and the indices of its opaque halves."""
    halves, blend = sb.block_halves(b, game)
    return (sb.Model(halves), [i for i, f in enumerate(blend) if not f]) if halves else (None, [])


def judge_level(job):
    """The counters {class: Counter} of some faceblocks of one dump (worker)."""
    global STEPS
    fn, game, todo, STEPS = job
    blocks, vr, R = json.load(open(fn))["blocks"], load_vram(sb.vram_of(fn)), {}
    for n in todo:
        b = blocks[n]
        m, opaque = block_models(b, game)
        if not m:
            continue
        C = R.setdefault("spyro" if game == "spyro-1" and b["cls"] == 0 else b["kind"], collections.Counter())
        by = {mat: kinds(m.material(mat), vr, mat) for mat in {m.halves[i].mat for i in opaque}}
        for i in opaque:
            C["all", "tris"] += 1
            judge_half(m, i, by[m.halves[i].mat], vr, C)
    return R


def best_blocks(d):
    """[(dump file, [block numbers])], each distinct faceblock where most of its art is loaded."""
    best = {}
    for fn in sorted(glob.glob(os.path.join(d, "**", "models-*.json"), recursive=True)):
        if not os.path.exists(sb.vram_of(fn)):
            continue
        vr = load_vram(sb.vram_of(fn))
        for n, b in enumerate(json.load(open(fn))["blocks"]):
            h = hashlib.sha1(json.dumps([f[:23] for f in b["faces"]]).encode()).digest()
            if best.get(h, (0.0,))[0] < 1.0:
                best[h] = max(best.get(h, (-1.0,)), (sb.loaded_share(b, vr), fn, n))
    todo = collections.defaultdict(list)
    for share, fn, n in best.values():
        if share > 0:
            todo[fn].append(n)
    return sorted(todo.items())


def keeps(C, name):
    """The coverage cut that keeps the nearest hole area of a kind."""
    acc = 0
    for b in range(BINS):
        acc += C[name, "cov", b]
        if acc >= C[name, "nearest"]:
            return (b + 1) / BINS
    return 1.0


def report(R, out=print):
    """Prints the table; returns True when some hole was judged."""
    q, any_hole = STEP * STEP, False
    for cls, C in sorted(R.items()):
        out(f"{cls}: opaque triangles {C['all', 'tris']}")
        for name in KINDS:
            a = C[name, "nearest"]
            if not C[name, "tris"]:
                out(f"  {name:4s} none")
                continue
            any_hole = True
            rel = (lambda v: f"{C[name, v] / a:.4f}" if a else "n/a")   # noqa: E731
            n = C[name, "pieces"]
            out(f"  {name:4s} triangles {C[name, 'tris']} (nearest shows the hole on {C[name, 'tris with a nearest hole']}) "
                f"area {a / q:.0f} texels; half {rel('half')} area {rel('area')} of it; pieces {n}: half gone "
                f"{C[name, 'half gone']} split {C[name, 'half split']}, area gone {C[name, 'area gone']} split "
                f"{C[name, 'area split']}; keeps at {keeps(C, name):.3f}")
    if not any_hole:
        out("hole_kinds: REFUSED (no hole)")
    return any_hole


def picture(out, specs, scale=12, span=30):
    """Texture-space crops of models: nearest, filtered colour with the nearest
    verdict, one half, the area cut; holes magenta, undrawn texture dark."""
    from PIL import Image
    rows = []
    for spec in specs:
        fn, cls, fb, *clut = spec.split(":")
        game = next(g for g in ("spyro-1", "spyro-2", "spyro-3") if g in fn)
        vr = load_vram(sb.vram_of(fn))
        b = next(b for b in json.load(open(fn))["blocks"] if b["cls"] == int(cls) and b["fb"] == int(fb, 16))
        m, opaque = block_models(b, game)
        mats = {mat: kinds(m.material(mat), vr, mat) for mat in {m.halves[i].mat for i in opaque}}
        mats = {k: v for k, v in mats.items() if not clut or k[3] == int(clut[0])}
        mat = max(mats, key=lambda k: len(mats[k]) if len(mats[k]) < 400 else 0)
        kind, drawn = mats[mat], m.material(mat)
        hx, hy = np.median([t[0] for t in kind]), np.median([t[1] for t in kind])
        x0, y0 = max(int(hx) - span // 2, 0), max(int(hy) - span // 2, 0)
        U, V = np.meshgrid(x0 + (np.arange(span * scale) + 0.5) / scale, y0 + (np.arange(span * scale) + 0.5) / scale)
        u, v = U.ravel(), V.ravel()
        cov, near, _ = field(u, v, drawn, kind, vr, mat)
        on = sb.member(drawn)(np.floor(u).astype(int), np.floor(v).astype(int))
        flat = rgb(words(vr, mat, np.floor(u).astype(int), np.floor(v).astype(int))).astype(float)
        soft = np.nan_to_num(sb.filtered(u, v, sb.member(drawn), vr, mat, 0)[0])
        row = []
        for col, drop in ((flat, near), (soft, near), (soft, cov < 0.5), (soft, cov < AREA_CUT)):
            c = col.copy()
            c[drop], c[~on] = (255, 0, 255), (30, 30, 30)
            row += [c.reshape(span * scale, span * scale, 3), np.full((span * scale, 6, 3), 255.0)]
        rows += [np.concatenate(row[:-1], 1), np.full((6, len(row[0][0]) * 4 + 18, 3), 255.0)]
        print(f"{spec}: material {mat} holes {collections.Counter(kind.values())} crop from ({x0}, {y0})")
    Image.fromarray(np.concatenate(rows[:-1], 0).astype(np.uint8)).save(out)


def selftest():
    """Planted holes with known areas; returns the failed checks."""
    bad = []

    def run(holes):
        vr = np.zeros((512, 1024), np.uint16)
        vr[300, 0], vr[300, 1] = 0, 0x4210
        vr[0:64, 0:16] = 0x1111
        for x, y in holes:
            vr[y, x >> 2] &= ~(0xF << 4 * (x & 3)) & 0xFFFF
        mat = (0, 0, 4, 300 << 6)
        m = sb.Model([sb.Half(0, h, i, uv, mat) for h, (i, uv) in enumerate(
            (((0, 1, 2), ((8, 8), (40, 8), (8, 40))), ((1, 3, 2), ((40, 8), (40, 40), (8, 40)))))])
        C, k = collections.Counter(), kinds(m.material(mat), vr, mat)
        for i in (0, 1):
            judge_half(m, i, k, vr, C)
        return C

    def check(name, cond):
        print(f"  {'ok  ' if cond else 'FAIL'} {name}")
        if not cond:
            bad.append(name)

    q = STEP * STEP
    C = run([(14, 14)])
    check("a lone texel is a dot, 0.61 of its area at one half, 1 at the area cut",
          C["dot", "nearest"] == q and abs(C["dot", "half"] / q - 0.614) < 0.03 and abs(C["dot", "area"] / q - 1) < 0.05)
    C = run([(x, 14) for x in range(10, 22)])
    check("a straight line keeps its width at one half and widens at the area cut",
          abs(C["line", "half"] / C["line", "nearest"] - 1) < 0.06 and C["line", "area"] > 1.1 * C["line", "nearest"])
    C = run([(10 + i, 10 + i) for i in range(8)])
    check("a diagonal line is a line and loses area at one half", C["line", "nearest"] == 8 * q and C["line", "half"] < 0.95 * C["line", "nearest"])
    C = run([(x, y) for x in range(12, 18) for y in range(12, 18)])
    check("a 6x6 hole is wide and keeps nearly all of its area", C["wide", "nearest"] == 36 * q and 0.95 < C["wide", "half"] / (36 * q) < 1.02)
    ring = [(x, y) for x in range(12, 19) for y in range(12, 19) if x in (12, 18) or y in (12, 18)] + [(13, 13)]
    C = run(ring)
    check("a ring one texel thick with a thick spot is a line but for that spot",
          C["line", "nearest"] == 21 * q and C["wide", "nearest"] == 4 * q)
    global STEPS
    vr = np.zeros((512, 1024), np.uint16)
    vr[0:64, 0:16], vr[300, 1] = 0x1111, 0x4210
    vr[14, 3] = 0x1011   # texel (14, 14) transparent
    got = {}
    for STEPS in (0, 256):
        got[STEPS] = field(np.array([14.998, 15.001]), np.full(2, 14.5), {(x, 14) for x in range(12, 18)},
                           {(14, 14): "dot"}, vr, (0, 0, 4, 300 << 6))[0].tolist()
    check("steps of 1/256 round 0.501 to the tie, which is drawn, and 0.498 to 127/256, which is not",
          np.allclose(got[0], [0.498, 0.501]) and got[256] == [127 / 256, 0.5])
    area = {}
    for STEPS in (0, 256, 4):
        area[STEPS] = run([(14, 14), (20, 11), (12, 24), (27, 13)])["dot", "half"]
    STEPS = None
    check("on random samples coarse steps move the area, so a step that does not has been tested",
          abs(area[4] - area[0]) > 0.05 * area[0] and area[256] != area[4])
    check("solid art is refused", report({"moby": run([])}, lambda *_: None) is False)
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--picture")
    ap.add_argument("--steps", type=int)
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("args", nargs="*")
    a = ap.parse_args()
    if a.selftest:
        bad = selftest()
        print(f"hole_kinds selftest: {'FAIL' if bad else 'PASS'} (area cut {AREA_CUT:.4f})")
        return 1 if bad else 0
    if a.picture:
        picture(a.picture, a.args)
        return 0
    if len(a.args) != 2:
        ap.error("DUMP_DIR GAME, --picture or --selftest")
    R = {}
    with multiprocessing.Pool(a.jobs) as pool:
        for S in pool.imap_unordered(judge_level, [(fn, a.args[1], ns, a.steps) for fn, ns in best_blocks(a.args[0])]):
            for cls, C in S.items():
                R.setdefault(cls, collections.Counter()).update(C)
    print(f"hole_kinds {a.args[1]}: area cut {AREA_CUT:.4f}{'' if a.steps is None else f', random samples, weight steps {a.steps}'}")
    return 0 if report(R) else 1


if __name__ == "__main__":
    sys.exit(main())
