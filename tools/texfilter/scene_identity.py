#!/usr/bin/env python3
"""scene_identity.py DUMP VRAM BEHIND HARD PICTURE --cls CLASS [options] - the
filtered pixels of blended scene faces against a host computation.

Under a texel filter that covers model faces a blended scene face is drawn at
filtered coverage (core/rhi/shaders/terrain_cover.glsl). With one STP class
under the taps its bound keeps and no clamped term it must then leave the
bilinear mean, over those taps, of what a nearest fragment of each leaves: a
transparent texel the picture behind, a solid one its shaded colour blended
with it. This tool computes that mean from the drawn triangles, their
texel-bound words and the texture memory and compares PICTURE with it.

DUMP     tf-<key>.tsv of the present (OPENPETE_TF_DUMP)
VRAM     a texture-memory dump of the level (OPENPETE_TEXCENSUS_DIR vram-*.bin)
BEHIND   the present under OPENPETE_TEXFILTER=3sb, blended faces left out
HARD     the present under 3su, blended faces at nearest coverage
PICTURE  the capture under test: 3s, or a control
CLASS    classes of scene_dump.surface(), a comma list

Where several blended triangles cover a pixel their contributions add: the
blends with a constant source factor (ABR 1 to 3) are sums, whose order does
not matter where all of a pixel's add or all subtract, the sum then being cut
at the end of the range, nor where neither end is reached. A pixel counts when
one to --layers blended textured triangles cover its centre, one of them of
CLASS, an ABR 0 one alone, and HARD shows each of them there: HARD holds the
host's own prediction of that form (within 2 levels), and so do all pixels of
each triangle within --reach where that triangle's part of the prediction is
visible, of which there is at least one. So the screen mapping, the texture
memory, the modulation and the blend are checked on a picture without filtered
coverage before PICTURE is read, and occluded pixels drop out.

Left out, each counted once with its partly covered ones, at the first of:
no bound; a triangle's edge; too many layers; the fog band; the nearest texel
undecided by rounding; both STP classes; a clamped term (a modulated colour
past the range, or a sum of both directions that reaches an end); hidden or
not as predicted.

--control hard|free is for a control picture (3su, 3sf): the host predicts
that form too, and PICTURE has to miss the design's prediction at every pixel
where the two are more than the tolerance and one level of rounding apart.

Exit 0 when no counted pixel is over --tol and at least --min partly covered
ones were compared (--min 0 for a class whose art has no transparent texel), 1
otherwise, 2 when nothing was compared, 3 when a control has no pixel where it
has to miss.
"""
import argparse
import collections
import sys

import numpy as np

import scene_bound
from scene_dump import FLAT_CATEGORIES, bound, cover, image, on_screen, rows, surface
from texdecode import load_vram, words

FORMS = ("design", "hard", "free")
SNAP = 1 / 256        # op_texel's snap, on an axis the triangle's UVs do not move along
WHY = ("no bound", "edge", "layers", "fog band", "undecided", "two classes", "clamped", "hidden")


def kept(w0, w1, kind):
    """A test of texels (x, y) against the bound words: in the rectangle, or drawn or continued by the triangle."""
    b = [w0 >> s & 255 for s in (0, 8, 16, 24)]
    if kind == 2:
        return lambda x, y: (x >= b[0]) & (y >= b[1]) & (x <= b[2]) & (y <= b[3])
    p = ((b[0], b[1]), (b[2], b[3]), (w1 & 255, w1 >> 8 & 255))
    X, Y = np.meshgrid(np.arange(-2, 258), np.arange(-2, 258))
    ok = scene_bound.keep(p, w1 >> 16 & 7, X, Y, "drawn")
    for a, Z in enumerate((X, Y)):
        ok &= (Z >= min(q[a] for q in p)) | bool(w1 >> (25 + 2 * a) & 1)
        ok &= (Z < max(q[a] for q in p)) | bool(w1 >> (26 + 2 * a) & 1)
    ok |= scene_bound.squares_meet(p, X, Y, 0, 1)
    return lambda x, y: ok[np.clip(y, -2, 257) + 2, np.clip(x, -2, 257) + 2]


def memory(vr, mat, x):
    """Texture words at texels x (n, 2), a coordinate past the page reading what lies beside the page in memory, as the stage's fetch does."""
    out = np.zeros(len(x), int)
    for du, dv in {(int(a), int(b)) for a, b in np.unique(x >> 8, axis=0)}:
        k = ((x >> 8) == (du, dv)).all(-1)
        out[k] = words(vr, (mat[0] + du * 16 * mat[2], mat[1] + dv * 256, *mat[2:]), x[k, 0], x[k, 1])
    return out


def colour(w):
    """The colours of texture words, 0 to 1."""
    c = np.stack([w & 31, w >> 5 & 31, w >> 10 & 31], -1).astype(np.int64)
    return (c << 3 | c >> 2) / 255.0


def change(blend, c, stp, behind):
    """What a fragment of colour c adds to the picture behind it."""
    if blend == 1:
        return (c - behind) * np.where(stp, 0.5, 1.0)[..., None]
    return {2: 1.0, 3: -1.0, 4: 0.25}[blend] * c


def shown(X, Y, vis, ok, n):
    """Per pixel of a triangle whether some of its pixels within n are visible and all of those are ok."""
    x0, y0 = X.min() - n, Y.min() - n
    h, w = Y.max() - y0 + n + 2, X.max() - x0 + n + 2
    i, j = Y - y0 + 1, X - x0 + 1
    top, left = np.maximum(i - n - 1, 0), np.maximum(j - n - 1, 0)
    low, right = np.minimum(i + n, h - 1), np.minimum(j + n, w - 1)
    sums = []
    for m in (vis, vis & ~ok):
        c = np.zeros((h, w), np.int64)
        c[i, j] = m
        c = c.cumsum(0).cumsum(1)
        sums.append(c[low, right] - c[top, right] - c[low, left] + c[top, left])
    return (sums[0] > 0) & (sums[1] == 0)


def shade(r, b, near_snap, vr, behind, free):
    """One triangle's change of the picture at its pixels in each form, and its flags; b holds the barycentrics."""
    w0, w1, kind = bound(r)
    rgba = [int(r[f"c{k}"], 16) for k in range(3)]
    z = np.array([float(r[f"z{k}"]) for k in range(3)])
    uvv = np.array([[float(r[f"u{k}"]), float(r[f"v{k}"])] for k in range(3)])
    tint = np.array([[c >> s & 255 for s in (0, 8, 16)] for c in rgba]) / 255.0
    mat = (int(r["tpx"]), int(r["tpy"]), int(r["bpp"]), int(r["cy"]) << 6 | int(r["cx"]) >> 4)
    p = b / z
    p /= p.sum(-1, keepdims=True)
    uv, mod = p @ uvv, (p @ tint) * (255 / 128)
    moves = np.ptp(uvv, 0) > 0
    near = np.floor(uv + near_snap * ~moves).astype(int)
    near_word = words(vr, mat, near[:, 0], near[:, 1])
    t = np.floor(uv - 0.5).astype(int)
    f = uv - 0.5 - t
    n = len(b)
    tests = {"design": kept(w0, w1, kind), "free": lambda x, y: np.ones(x.shape, bool)}
    total = {k: np.zeros((n, 3)) for k in tests}
    weight, solid_weight = {k: np.zeros(n) for k in tests}, {k: np.zeros(n) for k in tests}
    clamped, clear, stp_set = np.zeros(n, bool), np.zeros(n, bool), np.zeros(n, bool)
    for i in range(4):
        x = t + (i & 1, i >> 1)
        g = np.where(i & 1, f[:, 0], 1 - f[:, 0]) * np.where(i >> 1, f[:, 1], 1 - f[:, 1])
        w = memory(vr, mat, x)
        solid, stp, c = w != 0, w >> 15 != 0, colour(w) * mod
        d = np.where(solid[:, None], change(int(r["blend"]), c, stp, behind), 0.0)
        for k, test in tests.items():
            m = test(x[:, 0], x[:, 1]) | (x == near).all(-1)
            total[k] += (g * m)[:, None] * d
            weight[k] += g * m
            solid_weight[k] += g * m * solid
            if k == "design" or free:
                hit = solid & m & (g > 0)
                clamped |= hit & (c > 1).any(-1)
                clear |= hit & ~stp
                stp_set |= hit & stp
    form = {k: total[k] / np.maximum(weight[k], 1e-9)[:, None] for k in tests}
    form["hard"] = np.where((near_word != 0)[:, None], total["design"] / np.maximum(solid_weight["design"], 1e-9)[:, None], 0.0)
    some = solid_weight["design"] > 1e-6
    flags = {"undecided": ((np.abs(uv - np.round(uv)) < 2e-3) & moves).any(-1), "two classes": clear & stp_set, "clamped": clamped,
             "partial": some & (solid_weight["design"] < weight["design"] - 1e-6), "near clear": some & (near_word == 0)}
    return form, flags


def compose(a, vr, behind, hard):
    """Sum the blended triangles of the dump over BEHIND; returns the picture of each form, the counted pixels, the flags, the layers and the counts left out."""
    H, W = behind.shape[:2]
    pick = a.cls.split(",")
    delta = {k: np.zeros((H, W, 3)) for k in FORMS}
    up, down = np.zeros((H, W, 3)), np.zeros((H, W, 3))
    layers, alone = np.zeros((H, W), np.int32), np.zeros((H, W), bool)
    flag = collections.defaultdict(lambda: np.zeros((H, W), bool))
    drawn, blends = [], collections.Counter()
    for r in rows(a.dump):
        if r["blend"] == "0" or r["cat"] in FLAT_CATEGORIES:
            continue
        c = cover(on_screen(r, W, H), W, H)
        if c is None:
            continue
        X, Y, b, inner = c
        at, mine = (Y, X), surface(r) in pick
        layers[at] += 1
        alone[at] |= r["blend"] == "1"
        flag["mine"][at] |= mine
        flag["edge"][at] |= ~inner
        alpha = int(r["c0"], 16) >> 24
        if bound(r)[2] == 0:
            flag["no bound"][at] = True
            continue
        if alpha >> 4 != 15 and alpha & 15:
            flag["fog band"][at] = True
            continue
        free = a.control == "free"
        form, own = shade(r, b, 0.0 if surface(r) == "shadow" else SNAP, vr, behind[at], free)
        ends = [form[k] for k in FORMS if k != "free" or free]
        up[at] += np.maximum(np.max(ends, 0), 0)
        down[at] += np.minimum(np.min(ends, 0), 0)
        for k in FORMS:
            delta[k][at] += form[k]
        for k in ("undecided", "two classes", "clamped"):
            flag[k][at] |= own[k]
        for k in ("partial", "near clear"):
            flag[k][at] |= own[k] & mine
        drawn.append((X, Y, np.abs(form["hard"]).max(-1) * 255 > 3))
        blends[f"ABR {int(r['blend']) - 1}"] += mine
    one_way = ~alone & ((up == 0).all(-1) | (down == 0).all(-1))
    flag["clamped"] |= ~one_way & ((behind + up > 1).any(-1) | (behind + down < 0).any(-1))
    flag["layers"] = (layers > a.layers) | (alone & (layers > 1))
    form = {k: np.clip(behind + delta[k], 0, 1) for k in FORMS}
    ok = np.abs(form["hard"] - hard).max(-1) * 255 <= 2
    bad = np.logical_or.reduce([flag[k] for k in WHY[:-1]])
    flag["hidden"] = ~ok
    for X, Y, vis in drawn:
        flag["hidden"][Y, X] |= ~shown(X, Y, vis & ~bad[Y, X], ok[Y, X], a.reach)
    use, out = flag["mine"].copy(), []
    for k in WHY:
        m = use & flag[k]
        out.append(f"{k} {int(m.sum())} ({int((m & flag['partial']).sum())})")
        use &= ~m
    print(f"{a.cls}: triangles " + ", ".join(f"{n} {k}" for k, n in sorted(blends.items()) if n))
    print(f"  pixels compared {int(use.sum())}, by layers " + " ".join(f"{i}:{int((use & (layers == i)).sum())}" for i in range(1, a.layers + 1)))
    print("  left out (partly covered): " + ", ".join(out))
    return form, use, flag


def main():
    """Compare the picture; return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for x in ("dump", "vram", "behind", "hard", "picture"):
        ap.add_argument(x)
    ap.add_argument("--cls", required=True)
    ap.add_argument("--tol", type=float, default=2.0, help="8-bit levels")
    ap.add_argument("--min", type=int, default=1)
    ap.add_argument("--reach", type=int, default=3)
    ap.add_argument("--layers", type=int, default=3)
    ap.add_argument("--control", choices=("hard", "free"))
    a = ap.parse_args()
    form, use, flag = compose(a, load_vram(a.vram), image(a.behind), image(a.hard))
    if not use.any():
        print("nothing compared")
        return 2
    err = np.abs(form["design"] - image(a.picture)).max(-1) * 255
    for name, m in (("all", use), ("partly covered", use & flag["partial"]), ("nearest texel transparent", use & flag["near clear"])):
        if m.any():
            print(f"  {name}: {int(m.sum())} px, over {a.tol:g}: {int((err[m] > a.tol).sum())}, max {err[m].max():.2f}, mean {err[m].mean():.3f}")
    if a.control:
        must = use & (np.abs(form["design"] - form[a.control]).max(-1) * 255 > a.tol + 1)
        n, k = int(must.sum()), int((err[must] > a.tol).sum())
        print(f"control {a.control}: misses {k} of the {n} pixels where it has to")
        return 3 if not n else int(k != n)
    good = not (err[use] > a.tol).any() and (use & flag["partial"]).sum() >= a.min
    print("verdict", "PASS" if good else "FAIL")
    return int(not good)


if __name__ == "__main__":
    sys.exit(main())
