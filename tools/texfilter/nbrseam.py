#!/usr/bin/env python3
"""nbrseam.py - border steps at on-screen terrain borders by class, and the
neighbour engagement census, from an OPENPETE_TERRAIN_TEXCENSUS=5 capture.

The census capture (ID) writes per pixel a 24-bit word (terrain_shade.glsl
op_nbr_census_word): form (bits 0-1: 0 no VRAM fetch, 1 no neighbour form,
2 an HQ quadrant the neighbour table names, 3 a quadrant the table refused),
HQ record (2-8; on a flat face: side bits 2-5, a face slot 8),
quadrant (9-10), neighbour taps (11-13: 1 a sibling whose art continues in
VRAM, 2 one whose art does not, 4 across a face edge), a scrolled tile (14),
sibling continuity (15 horizontal, 16 vertical), face corner fold (17-23).

A border pair is two screen-adjacent pixels whose words differ in record,
quadrant or fold. Classes:
  C1      one face (same fold), same record, horizontally or vertically
          adjacent quadrants whose art continues in VRAM
  C2      the same with art that does not continue
  corner  one face, diagonal quadrants
  facesr  two faces (fold differs), both HQ quadrants of one record
  faceot  two faces, any other pair of VRAM-fetched pixels
  facerd  two faces, both sides' taps read across a face edge (census bit 4)
The last exists only in a census of an arm that resolves those borders, and
takes its pairs out of the classes above.
Interior pairs (same word bits 0-10 and fold) are the control.

Step at a pair (i, i+1) of colour image F, as seam.py: d = |F[i+1]-F[i]|,
excess = max(0, d - max(|F[i]-F[i-1]|, |F[i+2]-F[i+1]|) - T0), max over
RGB, T0 = 6. A pair counts only where pixels i-1, i and i+1, i+2 share
their side's identity, and where the nearest image N is magnified (seam.py
gate: at least EQ_MIN of the 9 neighbour pairs around i equal within
EQ_TOL), so the step is a texel border and not a pixel-rate texel change.

  nbrseam.py score ID F N [--json OUT]   per class: pairs, mean excess,
                                          share with excess > 0, energy
                                          (sum excess / 255 per 1000 pairs)
  nbrseam.py census ID [--n N] [--expect-engaged]
      form counts; pixels whose taps read neighbour data by class; with
      --n, background pixels (unbackground) are counted apart; exit 1
      under --expect-engaged when no pixel read neighbour data

The score command drops the background first (unbackground against N).
  nbrseam.py selftest
"""
import argparse
import json
import sys

import numpy as np
from PIL import Image
from scipy.ndimage import uniform_filter

T0, EQ_TOL, EQ_MIN = 6.0, 2.0, 0.66
CLASSES = ("C1", "C2", "corner", "facesr", "faceot", "facerd", "interior")


def load_rgb(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)


def load_word(p):
    a = np.asarray(Image.open(p).convert("RGB"), dtype=np.uint32)
    return a[:, :, 0] | (a[:, :, 1] << 8) | (a[:, :, 2] << 16)


def fields(W):
    return {"form": W & 3, "rec": (W >> 2) & 127, "sub": (W >> 9) & 3, "eng": (W >> 11) & 7,
            "scr": (W >> 14) & 1, "cls": (W >> 15) & 3, "hash": (W >> 17) & 127}


def ident(W):
    """Identity of a pixel: form, record, quadrant and fold (eng and cls dropped)."""
    return (W & 0x7FF) | (((W >> 17) & 127) << 11)


def classify_pairs(W):
    """Class index per horizontal pair (H x W-1); -1 no class. Classes as CLASSES."""
    a, b = W[:, :-1], W[:, 1:]
    fa, fb = fields(a), fields(b)
    out = np.full(a.shape, -1, np.int8)
    vram = (fa["form"] > 0) & (fb["form"] > 0)
    same = ident(a) == ident(b)
    out[vram & same] = 6
    q = (fa["form"] == 2) & (fb["form"] == 2)
    oneface = q & (fa["hash"] == fb["hash"]) & (fa["rec"] == fb["rec"]) & (fa["sub"] != fb["sub"])
    x = fa["sub"] ^ fb["sub"]
    bit = np.where(x == 1, fa["cls"] & 1, (fa["cls"] >> 1) & 1)
    out[oneface & (x != 3) & (bit == 1)] = 0
    out[oneface & (x != 3) & (bit == 0)] = 1
    out[oneface & (x == 3)] = 2
    twoface = vram & (fa["hash"] != fb["hash"])
    out[twoface & q & (fa["rec"] == fb["rec"])] = 3
    out[twoface & ~(q & (fa["rec"] == fb["rec"]))] = 4
    rd = twoface & ((fa["eng"] & 4) != 0) & ((fb["eng"] & 4) != 0)
    out[rd] = 5
    return out


def axis_excess(F, N, Wid):
    """Excess and keep masks of horizontal pairs (H x W-1)."""
    d = np.abs(F[:, 1:] - F[:, :-1]).max(axis=2)
    nb = np.zeros_like(d)
    nb[:, 1:-1] = np.maximum(d[:, :-2], d[:, 2:])
    nb[:, 0] = d[:, 1]
    nb[:, -1] = d[:, -2]
    e = np.maximum(0.0, d - nb - T0)
    eq = (np.abs(N[:, 1:] - N[:, :-1]).max(axis=2) <= EQ_TOL).astype(np.float32)
    gate = uniform_filter(eq, size=(1, 9), mode="nearest") >= EQ_MIN
    I = ident(Wid)
    sides = np.zeros(d.shape, bool)
    # pixel i-1 matches i, and i+2 matches i+1
    sides[:, 1:-1] = (I[:, :-3] == I[:, 1:-2]) & (I[:, 3:] == I[:, 2:-1])
    return e, gate & sides


def unbackground(Wid, N):
    """Wid with the background set to word 0: pixels whose census colour equals
    the nearest capture's colour exactly (the clear colour both captures
    share; a terrain pixel whose word equals its own nearest colour is
    dropped with it)."""
    rgb = np.stack([Wid & 255, (Wid >> 8) & 255, (Wid >> 16) & 255], axis=2).astype(np.float32)
    bg = np.abs(rgb - N).max(axis=2) == 0
    return np.where(bg, np.uint32(0), Wid), int(bg.sum())


def score(Wid, F, N):
    res = {c: {"pairs": 0, "sum": 0.0, "hit": 0} for c in CLASSES}
    for Wa, Fa, Na in ((Wid, F, N), (Wid.T, F.transpose(1, 0, 2), N.transpose(1, 0, 2))):
        cls = classify_pairs(Wa)
        e, keep = axis_excess(Fa, Na, Wa)
        for k, c in enumerate(CLASSES):
            m = keep & (cls == k)
            res[c]["pairs"] += int(m.sum())
            res[c]["sum"] += float(e[m].sum())
            res[c]["hit"] += int((m & (e > 0)).sum())
    for c in CLASSES:
        r = res[c]
        n = max(r["pairs"], 1)
        r["mean"] = r["sum"] / n
        r["share"] = r["hit"] / n
        r["energy"] = 1000.0 * r["sum"] / 255.0 / n
    return res


def census(Wid):
    f = fields(Wid)
    out = {"pixels": int(Wid.size)}
    for k, name in enumerate(("nofetch", "noform", "quad", "refused")):
        out[name] = int((f["form"] == k).sum())
    eng = f["eng"]
    out["read_C1"] = int(((eng & 1) != 0).sum())
    out["read_C2"] = int(((eng & 2) != 0).sum())
    out["read_face"] = int(((eng & 4) != 0).sum())
    out["read_any"] = int((eng != 0).sum())
    scr = f["scr"] != 0
    out["scrolled"] = int(scr.sum())
    out["scrolled_quad"] = int((scr & (f["form"] == 2)).sum())
    out["scrolled_refused"] = int((scr & (f["form"] == 3)).sum())
    out["scrolled_read"] = int((scr & (eng != 0)).sum())
    return out


def fmt_score(res):
    lines = ["class      pairs   mean_excess  share>0   energy"]
    for c in CLASSES:
        r = res[c]
        lines.append("%-8s %8d %12.3f %8.4f %9.3f" % (c, r["pairs"], r["mean"], r["share"], r["energy"]))
    return "\n".join(lines)


# ---------------------------------------------------------------- selftest
def word(form, rec, sub, eng=0, cls=0, h=0, scr=0):
    return form | (rec << 2) | (sub << 9) | (eng << 11) | (scr << 14) | (cls << 15) | (h << 17)


def to_png_arrays(W):
    return np.stack([W & 255, (W >> 8) & 255, (W >> 16) & 255], axis=2).astype(np.uint8)


def selftest():
    ok = True

    def check(name, got, want, tol=1e-6):
        nonlocal ok
        good = abs(got - want) <= tol
        ok &= good
        print("%-52s got %10.4f want %10.4f %s" % (name, got, want, "ok" if good else "MISS"))

    H, Wd = 40, 64
    # word round trip through the RGB packing
    w = np.array([[word(2, 93, 3, 5, 2, 101)]], np.uint32)
    rgb = to_png_arrays(w).astype(np.uint32)
    back = rgb[:, :, 0] | (rgb[:, :, 1] << 8) | (rgb[:, :, 2] << 16)
    f = fields(back)
    check("word round trip rec", float(f["rec"][0, 0]), 93)
    check("word round trip hash", float(f["hash"][0, 0]), 101)
    check("word round trip cls", float(f["cls"][0, 0]), 2)
    # two quadrants side by side, border at column 32, C1 (cls bit 0)
    Wid = np.zeros((H, Wd), np.uint32)
    Wid[:, :32] = word(2, 5, 0, 1, 1, 9)
    Wid[:, 32:] = word(2, 5, 1, 1, 1, 9)
    x = np.arange(Wd, dtype=np.float32)
    N = np.repeat(np.repeat((np.floor(x / 4) * 3)[None, :, None], H, 0), 3, 2)   # 4 px per texel
    ramp = x * 0.75
    for J, want in ((30.0, 30.0 - T0), (0.0, 0.0), (5.0, 0.0)):
        F = ramp + np.where(x >= 32, J, 0.0)
        F = np.repeat(np.repeat(F[None, :, None], H, 0), 3, 2).astype(np.float32)
        r = score(Wid, F, N)
        check("C1 border jump %g mean excess" % J, r["C1"]["mean"], want, 1e-3)
        check("C1 border jump %g pairs" % J, float(r["C1"]["pairs"]), float(H))
        check("C2 pairs with C1 border", float(r["C2"]["pairs"]), 0)
    # the same border with cls 0 is C2; a fold change makes it a face border
    Wid2 = Wid.copy()
    Wid2[:, :32] = word(2, 5, 0, 0, 0, 9)
    Wid2[:, 32:] = word(2, 5, 1, 0, 0, 9)
    F = np.repeat(np.repeat((ramp + np.where(x >= 32, 30.0, 0.0))[None, :, None], H, 0), 3, 2).astype(np.float32)
    check("C2 class", float(score(Wid2, F, N)["C2"]["pairs"]), float(H))
    Wid3 = Wid.copy()
    Wid3[:, 32:] = word(2, 5, 1, 0, 1, 10)
    check("face same record class", float(score(Wid3, F, N)["facesr"]["pairs"]), float(H))
    Wid4 = Wid.copy()
    Wid4[:, 32:] = word(2, 6, 1, 0, 1, 10)
    check("face other record class", float(score(Wid4, F, N)["faceot"]["pairs"]), float(H))
    Wid5 = Wid4.copy()
    Wid5[:, :32] = word(2, 6, 0, 4, 1, 9)
    Wid5[:, 32:] = word(2, 6, 1, 4, 1, 10)
    check("face read class", float(score(Wid5, F, N)["facerd"]["pairs"]), float(H))
    Wid6 = Wid5.copy()
    Wid6[:, 32:] = word(1, 2, 0, 4, 0, 10)
    check("flat face read class", float(score(Wid6, F, N)["facerd"]["pairs"]), float(H))
    # vertical border between sub 0 and sub 2, cls bit 1 -> C1; transposed images
    WidV = np.zeros((Wd, H), np.uint32)
    WidV[:32, :] = word(2, 7, 0, 0, 2, 3)
    WidV[32:, :] = word(2, 7, 2, 0, 2, 3)
    FV = F.transpose(1, 0, 2).copy()
    NV = N.transpose(1, 0, 2).copy()
    rv = score(WidV, FV, NV)
    check("vertical C1 pairs", float(rv["C1"]["pairs"]), float(H))
    check("vertical C1 mean excess", rv["C1"]["mean"], 30.0 - T0, 1e-3)
    # unmagnified nearest (1 px per texel): gate drops every pair
    N1 = np.repeat(np.repeat((x * 3)[None, :, None], H, 0), 3, 2).astype(np.float32)
    check("gate drops unmagnified", float(score(Wid, F, N1)["C1"]["pairs"]), 0)
    # census tallies
    c = census(Wid)
    check("census read_C1", float(c["read_C1"]), float(H * Wd))
    Nb = to_png_arrays(Wid).astype(np.float32)
    Nb[:, :10] = 0.0
    Wb, nbg = unbackground(Wid, Nb)
    check("unbackground count", float(nbg), float(H * (Wd - 10)))
    check("unbackground zeroes", float((Wb == 0).sum()), float(H * (Wd - 10)))
    check("census quad", float(c["quad"]), float(H * Wd))
    Ws = Wid.copy()
    Ws[:, :8] = word(2, 5, 0, 1, 1, 9, 1)
    check("census scrolled", float(census(Ws)["scrolled_read"]), float(H * 8))
    print("selftest", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("score")
    s.add_argument("id"); s.add_argument("f"); s.add_argument("n"); s.add_argument("--json")
    c = sub.add_parser("census")
    c.add_argument("id"); c.add_argument("--n"); c.add_argument("--expect-engaged", action="store_true")
    sub.add_parser("selftest")
    a = ap.parse_args(argv)
    if a.cmd == "selftest":
        return selftest()
    if a.cmd == "census":
        W = load_word(a.id)
        nbg = 0
        if a.n:
            W, nbg = unbackground(W, load_rgb(a.n))
        out = census(W)
        out["background"] = nbg
        print(json.dumps(out))
        if a.expect_engaged and out["read_any"] == 0:
            print("nbrseam: VACUOUS: no pixel read neighbour data", file=sys.stderr)
            return 1
        return 0
    Wid = load_word(a.id)
    F, N = load_rgb(a.f), load_rgb(a.n)
    if Wid.shape != F.shape[:2] or F.shape != N.shape:
        print("nbrseam: image sizes differ", file=sys.stderr)
        return 2
    Wid, nbg = unbackground(Wid, N)
    res = score(Wid, F, N)
    print("background pixels %d" % nbg)
    print(fmt_score(res))
    if a.json:
        with open(a.json, "w") as fh:
            json.dump(res, fh)
    if sum(res[k]["pairs"] for k in ("C1", "C2")) == 0:
        print("nbrseam: VACUOUS: no in-face border pair", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
