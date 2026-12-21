"""Texel-space step and profile of a terrain border, from the decoded tiles of its sides.

Steps are max-channel differences in 8-bit levels between the texels each
candidate joins at the border of tiles A and B: s30 = |T30_A - T0_B| (nearest,
and the drawn-texel bound), s31 = |T31_A - T0_B| (integer centres, art bound,
4ib), sh = |mean(T30_A, T31_A) - T0_B| (half-integer centres, art bound, 3i);
the slope of a side is the step between its border texel and the next one
inward. Acc accumulates any of them as a histogram in half levels.
"""
import collections

import numpy as np

from borderwalk import axis_side
from texdecode import maxch


def edge_values(tile, s, m):
    """Per sample j of m along side s of tile: the colours at the border under nearest
    (the last drawn texel), the integer art bound (4ib) and the half-integer art bound
    (3i); the words involved (sentinel test); the interior steps along the border's
    normal; the tile's median step on that axis; the side's position (max, min, mid,
    diag); and the slope, the step between the border texel nearest shows and the next
    texel inward (the local slope the profile compares a border step with)."""
    mat, (u0, u1, v0, v1), P, Q, R = s
    ax = axis_side(s)
    t = (np.arange(m) + 0.5) / m
    if ax is not None:
        a, pos, c, a0, a1 = ax
        al = np.floor(a0 + (a1 - a0) * t).astype(np.int64)
        lo, hi = (v0, v1) if a == "u" else (u0, u1)
        al = np.clip(al, lo, hi - 1)
        lo_p, hi_p = (u0, u1) if a == "u" else (v0, v1)
        if pos == "max":
            kn, ki = hi_p - 1, hi_p
        elif pos == "min":
            kn, ki = lo_p, lo_p
        else:
            inward_up = (R[0] if a == "u" else R[1]) > c
            kn = c if inward_up else c - 1
            ki = c
        if a == "u":
            g = lambda k: tile.C[al - v0, k - u0]  # noqa: E731
            gw = lambda k: tile.W[al - v0, k - u0]  # noqa: E731
            steps = np.abs(tile.C[al - v0, 1:u1 - u0] - tile.C[al - v0, 0:u1 - u0 - 1]).max(axis=-1)
            med = tile.med_u
        else:
            g = lambda k: tile.C[k - v0, al - u0]  # noqa: E731
            gw = lambda k: tile.W[k - v0, al - u0]  # noqa: E731
            steps = np.abs(tile.C[1:v1 - v0, al - u0] - tile.C[0:v1 - v0 - 1, al - u0]).max(axis=-1).T
            med = tile.med_v
        cn, ci = g(kn), g(ki)
        nst = steps.shape[1]
        if pos == "max":
            ks = hi_p - 2 - lo_p
        elif pos == "min":
            ks = 0
        else:
            ks = kn - lo_p if kn == c else kn - 1 - lo_p
        slope = steps[:, min(max(ks, 0), nst - 1)] if nst else np.zeros(m, np.float32)
        if pos == "max":
            ch = (g(hi_p - 1) + g(hi_p)) * 0.5
            ws = np.stack([gw(hi_p - 1), gw(hi_p)])
        else:
            ch = ci
            ws = np.stack([gw(kn), gw(ki)])
        return cn, ci, ch, ws, steps, med, pos, slope
    # Diagonal edge: general evaluation.
    P, Q, R = np.array(P, float), np.array(Q, float), np.array(R, float)
    pts = P[None, :] + (Q - P)[None, :] * t[:, None]
    d = R[None, :] - pts
    d /= np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-9)
    nn = np.floor(pts + 1e-3 * d).astype(np.int64)
    nu = np.clip(nn[:, 0], u0, u1 - 1)
    nv = np.clip(nn[:, 1], v0, v1 - 1)
    cn = tile.C[nv - v0, nu - u0]

    def bil(p):
        fu, fv = np.floor(p[:, 0]), np.floor(p[:, 1])
        au, av = p[:, 0] - fu, p[:, 1] - fv
        ua = np.clip(fu.astype(np.int64), u0, u1)
        ub = np.clip(fu.astype(np.int64) + 1, u0, u1)
        va = np.clip(fv.astype(np.int64), v0, v1)
        vb = np.clip(fv.astype(np.int64) + 1, v0, v1)
        C = tile.C
        r = (C[va - v0, ua - u0] * ((1 - au) * (1 - av))[:, None] + C[va - v0, ub - u0] * (au * (1 - av))[:, None]
             + C[vb - v0, ua - u0] * ((1 - au) * av)[:, None] + C[vb - v0, ub - u0] * (au * av)[:, None])
        W = tile.W
        ws = np.stack([W[va - v0, ua - u0], W[va - v0, ub - u0], W[vb - v0, ua - u0], W[vb - v0, ub - u0]])
        return r, ws
    ci, w1 = bil(pts)
    ch, w2 = bil(pts - 0.5)
    ws = np.concatenate([w1, w2, tile.W[nv - v0, nu - u0][None]])
    su = np.abs(tile.C[nv - v0, np.minimum(nu + 1, u1 - 1) - u0] - cn).max(axis=-1)
    sv = np.abs(tile.C[np.minimum(nv + 1, v1 - 1) - v0, nu - u0] - cn).max(axis=-1)
    steps = np.stack([su, sv], axis=1)
    return cn, ci, ch, ws, steps, tile.med, "diag", steps.max(axis=1)


# ---------------------------------------------------------------- accumulation
class Acc:
    """Histogram accumulator of one class (values in half 8-bit levels, 0..510)."""
    NB = 512

    def __init__(self):
        self.h = {k: np.zeros(self.NB, np.int64) for k in ("s30", "s31", "sh", "int")}
        self.n = collections.Counter()

    def add(self, k, vals, wt):
        b = np.clip(np.rint(np.asarray(vals, np.float64) * 2).astype(np.int64), 0, self.NB - 1).ravel()
        self.h[k] += np.bincount(b, minlength=self.NB) * wt

    def stats(self, k):
        h = self.h[k]
        n = h.sum()
        if n == 0:
            return (0, float("nan"), float("nan"), float("nan"))
        x = np.arange(self.NB) / 2.0
        c = np.cumsum(h)
        med = x[np.searchsorted(c, (n + 1) / 2.0)]
        p90 = x[np.searchsorted(c, 0.9 * n)]
        return (int(n), float(med), float((h * x).sum() / n), float(p90))


def border_pairs(tiles, sA, sB):
    """Texel steps of one border between sides sA and sB, tiles(side) giving each side's
    Tile; None when a side is missing or has zero length. The max side, when one side is
    max, is taken as A (swap tells whether the sides were exchanged). Per sample along
    the border: s30 (nearest), s31 (4ib), sh (3i), the sentinel flag, interior steps and
    the slope on each side."""
    if sA is None or sB is None:
        return None
    axA, axB = axis_side(sA), axis_side(sB)
    posA = axA[1] if axA else "diag"
    posB = axB[1] if axB else "diag"
    # Normalise: A is the max side when one side is max.
    swap = posB == "max" and posA != "max"
    if swap:
        sA, sB, posA, posB = sB, sA, posB, posA
    tA, tB = tiles(sA), tiles(sB)

    def along(s):
        P, Q = s[2], s[3]
        return max(abs(Q[0] - P[0]), abs(Q[1] - P[1]))
    m = max(along(sA), along(sB))
    if m <= 0:
        return None
    nA, iA, hA, wA, stA, medA, pA, slA = edge_values(tA, sA, m)
    nB, iB, hB, wB, stB, medB, pB, slB = edge_values(tB, sB, m)
    s30 = maxch(nA, nB)
    s31 = maxch(iA, iB)
    sh = maxch(hA, hB)
    transp = (wA == 0).any(axis=0) | (wB == 0).any(axis=0)
    return dict(s30=s30, s31=s31, sh=sh, transp=transp, stA=stA, stB=stB, medA=medA, medB=medB,
                slopeA=slA, slopeB=slB, swap=swap,
                pair=f"{pA}|{pB}")
