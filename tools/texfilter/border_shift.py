#!/usr/bin/env python3
"""border_shift.py <game> <nlev> [--data DIR]: numeric check that the integer shared-border
rule (the shared position shows the min-edge face's texel min) is the half-integer rule
shifted half a texel, on far-tier face borders of the census, split by tangential sense
(results/border_ramp/shift-s1.txt).

Input: the census dumps of the first <nlev> levels with a VRAM dump (terrain-*.json,
vram-*.bin, census_sweep.sh) under DIR/<game> (DIR defaults to $TEXFILTER_OUT/census,
see tfpaths.py). Per far-tier max-against-min border of two opaque 32-texel tiles: the
integer ramp's picture I(x, y) against the half-integer ramp's H(x + 0.5, y + 0.5) on the
three knot columns, at 105 points along the border's interior. Prints per class and
sense the border count, the share where the two are identical, and the mean and maximum
max-channel difference.
"""
import argparse
import collections
import os
import sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texel_census as T  # noqa: E402
import terrain_census as tc  # noqa: E402
import tfpaths  # noqa: E402
ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
ap.add_argument("game")
ap.add_argument("nlev", type=int)
ap.add_argument("--data", default=os.path.join(tfpaths.OUT, "census"))
a = ap.parse_args()
game, nlev = a.game, a.nlev
d = os.path.join(a.data, game)
levels = [L for L in tc.load_levels(d) if os.path.exists(L["_file"].replace("terrain-", "vram-").replace(".json", ".bin"))][:nlev]
if not levels:
    sys.exit(f"border_shift: no level with a VRAM dump under {d}")

def frame(tile, s):
    """Return G[p, w, 3]: p = texel index from the border edge inward counted in the tile's own
    perpendicular index order (p_idx = own texel coordinate - lo), w = own tangential texel coord - lo,
    plus pos and the tangential sense (+1: own tangential coord increases from P to Q)."""
    mat, (u0, u1, v0, v1), P, Q, R = s
    a, pos, c, a0, a1 = T.axis_side(s)
    C = tile.C  # [v - v0, u - u0]
    G = C.transpose(1, 0, 2) if a == "u" else C   # G[perp, tang]
    Wd = tile.W.T if a == "u" else tile.W
    return G, Wd, pos, (1 if a1 > a0 else -1), min(a0, a1), max(a0, a1), ((v0, v1) if a == "u" else (u0, u1))

def lerp_line(vals, knots_y, y):
    # vals at knot positions knots_y (ascending), linear interpolation at y
    out = np.empty((len(y), 3), np.float64)
    for ch in range(3):
        out[:, ch] = np.interp(y, knots_y, vals[:, ch])
    return out

acc = collections.defaultdict(lambda: collections.defaultdict(float))
for L in levels:
    vr = T.load_vram(L["_file"].replace("terrain-", "vram-").replace(".json", ".bin"))
    cache = {}
    def tiles(s):
        key = (s[0], s[1])
        if key not in cache:
            b = s[1]; cache[key] = T.Tile(vr, s[0], b[0], b[1], b[2], b[3])
        return cache[key]
    uniq = collections.Counter()
    for tier, cls, uc, sA, sB in T.level_borders(L, game):
        if tier != "far" or sA is None or sB is None: continue
        uniq[(cls, sA, sB)] += 1
    for (cls, sA, sB), wt in uniq.items():
        xa, xb = T.axis_side(sA), T.axis_side(sB)
        if not xa or not xb: continue
        if xb[1] == "max" and xa[1] == "min": sA, sB, xa, xb = sB, sA, xb, xa
        if not (xa[1] == "max" and xb[1] == "min"): continue
        GA, WA, _, sa, alo, ahi, (tlo, thi) = frame(tiles(sA), sA)
        GB, WB, _, sb, blo, bhi, (tlob, thib) = frame(tiles(sB), sB)
        if (ahi - alo) != 31 or (bhi - blo) != 31: continue
        if (WA == 0).any() or (WB == 0).any(): continue
        # World: border at x = 31. A: x = u_perp (0..31), B: x = 31 + p. Tangential world y in [0, 31].
        # A tangential texel index at world y: wa = y if sa > 0 else 31 - y; same for B with sb.
        # Orient so A's tangential index increases with y.
        if sa < 0:
            sa, sb = -sa, -sb
        par = sb > 0
        # Nearest picture cells N[i][j], i = floor(x), j = floor(y), j in 0..30
        j = np.arange(31)
        def A_col(i):   # A's texel column i, as function of own tangential index 0..31
            return GA[i, :, :]
        def B_col(p):
            return GB[p, :, :]
        # half-integer rule (registered): knots at y = j + 0.5 with nearest-drawn texels
        yk_h = j + 0.5
        A30_h = A_col(30)[j]                              # A draws tangential texel j at y in [j, j+1)
        B0_h = B_col(0)[j] if par else B_col(0)[30 - j]   # B draws floor(31 - y) = 30 - j when anti-parallel
        B1_h = B_col(1)[j] if par else B_col(1)[30 - j]
        # integer rule: knots at integer y = 0..31; A pure texel k at y = k; B pure texel k at y = k (par) or 31 - k (anti)
        yk_i = np.arange(32)
        A30_i = A_col(30)[yk_i]
        B0_i = B_col(0)[yk_i] if par else B_col(0)[31 - yk_i]
        B1_i = B_col(1)[yk_i] if par else B_col(1)[31 - yk_i]
        # Sample y in the interior so tangential neighbours (other borders) play no part.
        ys = np.linspace(2.0, 28.0, 105)
        # Compare picture columns at the three knot columns of the ramp: integer x = 30, 31, 32 against
        # half-integer x = 30.5, 31.5, 32.5, with the tangential shift of A's frame (-0.5 in y): I(x, y) vs H(x+.5, y+.5).
        dmax = 0.0; dsum = 0.0
        for vi, vh in ((A30_i, A30_h), (B0_i, B0_h), (B1_i, B1_h)):
            I = lerp_line(vi, yk_i, ys)
            H = lerp_line(vh, yk_h, ys + 0.5)
            dd = np.abs(I - H).max(axis=1)
            dmax = max(dmax, float(dd.max())); dsum += float(dd.mean()) / 3
        k = (cls, "par" if par else "anti")
        acc[k]["n"] += wt; acc[k]["exact"] += wt * (dmax == 0.0); acc[k]["mean"] += wt * dsum; acc[k]["max"] = max(acc[k]["max"], dmax)
for k in sorted(acc):
    a = acc[k]
    print(f"{k[0]:22s} {k[1]:5s} borders={int(a['n']):7d} exact={100*a['exact']/a['n']:6.2f}% mean|I-Hshift|={a['mean']/a['n']:6.2f} max={a['max']:6.1f}")
