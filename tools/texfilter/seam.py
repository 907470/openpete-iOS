#!/usr/bin/env python3
"""seam.py - zero-width colour steps of a filtered capture, the seam metric.

A magnified bilinear image is continuous and piecewise linear: along a row
or column each 1-pixel difference is no larger than the larger of its two
neighbours. A seam (a polygon edge where the filtered texture jumps) is a
1-pixel difference with smaller differences on both sides. For the filtered
image F and the nearest image N of the same renderer and tick:

  step   s = |F[i+1]-F[i]| - max(|F[i]-F[i-1]|, |F[i+2]-F[i+1]|)   (max over RGB)
  excess e = max(0, s - T0)
  gate     the 9-wide window of N around i holds at least EQ_MIN equal
           neighbour pairs (the texture is magnified 3 px per texel or more)
  textured both sides of the step show texel edges in N (an untextured
           facet, a HUD glyph or the sky on either side drops the step)
  exclude  the 15x15 patch means of F ten pixels to either side differ by
           more than T_PATCH (a silhouette or a change of material, in every mode)

Scores, per image: energy = sum(e_x)/(255 H) + sum(e_y)/(255 W), the seam
length in screen heights and widths weighted by step size, times 1000;
coverage = the share of positions the gate and the exclusion keep.

  seam.py score F N            -> energy coverage
  seam.py map F N OUT.png      -> F with the kept excess painted red
  seam.py selftest             -> calibration on synthetic images
"""
import sys
import numpy as np
from PIL import Image
from scipy.ndimage import uniform_filter

T0, EQ_TOL, EQ_MIN, T_PATCH = 6.0, 2.0, 0.66, 20.0
TEX_MIN = 0.04

def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)

def _axis(F, N):
    """Excess map of steps between columns i and i+1 (shape H x W-1)."""
    d = np.abs(F[:, 1:] - F[:, :-1]).max(axis=2)
    nb = np.zeros_like(d)
    nb[:, 1:-1] = np.maximum(d[:, :-2], d[:, 2:])
    nb[:, 0] = d[:, 1]; nb[:, -1] = d[:, -2]
    e = np.maximum(0.0, d - nb - T0)
    eq = (np.abs(N[:, 1:] - N[:, :-1]).max(axis=2) <= EQ_TOL).astype(np.float32)
    gate = uniform_filter(eq, size=(1, 9), mode="nearest") >= EQ_MIN
    B = uniform_filter(F, size=(15, 15, 1), mode="nearest")
    pd = np.full_like(d, 1e9)
    pd[:, 9:-10] = np.abs(B[:, 20:] - B[:, :-20]).max(axis=2)[:, :pd.shape[1] - 19]
    # Textured on both sides: the nearest image holds texel edges in the
    # 11x11 windows centred seven pixels to either side of the step.
    tex = np.zeros(N.shape[:2], np.float32)
    tex[:, :-1] = np.maximum(tex[:, :-1], (np.abs(N[:, 1:] - N[:, :-1]).max(axis=2) > T0))
    tex[:-1, :] = np.maximum(tex[:-1, :], (np.abs(N[1:, :] - N[:-1, :]).max(axis=2) > T0))
    D = uniform_filter(tex, size=11, mode="nearest")
    both = np.zeros(d.shape, bool)
    both[:, 7:-8] = (np.minimum(D[:, :-15], D[:, 15:]) >= TEX_MIN)[:, :both.shape[1] - 15]
    keep = gate & (pd <= T_PATCH) & both
    return e * keep, keep

def raw_steps(U):
    """Steps of an image with no gate or exclusion, as (x map, y map)."""
    def ax(F):
        d = np.abs(F[:, 1:] - F[:, :-1]).max(axis=2)
        nb = np.zeros_like(d)
        nb[:, 1:-1] = np.maximum(d[:, :-2], d[:, 2:])
        nb[:, 0] = d[:, 1]; nb[:, -1] = d[:, -2]
        return np.maximum(0.0, d - nb - T0)
    return ax(U), ax(U.transpose(1, 0, 2)).T

def _unfiltered(F, N):
    """Steps between two pixels the filter left unchanged (both within 1 of
    the nearest image): an untextured facet, a HUD glyph, a silhouette."""
    same = np.abs(F - N).max(axis=2) <= 1.0
    return same[:, 1:] & same[:, :-1]

def score(F, N, U=None, drop_unfiltered=False):
    """U, when given, is the untextured capture of the same renderer and
    tick: a step within two pixels of one of its steps is dropped."""
    H, W = F.shape[:2]
    ex, kx = _axis(F, N)
    ey, ky = _axis(F.transpose(1, 0, 2), N.transpose(1, 0, 2))
    if drop_unfiltered:
        ex = ex * ~_unfiltered(F, N)
        ey = ey * ~_unfiltered(F.transpose(1, 0, 2), N.transpose(1, 0, 2))
    if U is not None:
        from scipy.ndimage import maximum_filter
        ux, uy = raw_steps(U)
        m = np.zeros((H, W), bool)
        m[:, :-1] |= ux > 0; m[:-1, :] |= uy > 0
        m = maximum_filter(m, size=5)
        ex = ex * ~m[:, :-1]; ey = ey * ~m[:-1, :].T
    energy = 1000.0 * (ex.sum() / (255.0 * H) + ey.sum() / (255.0 * W))
    cover = 0.5 * (kx.mean() + ky.mean())
    return float(energy), float(cover), ex, ey.T

def paint(F, ex, ey, out):
    m = np.zeros(F.shape[:2], np.float32)
    m[:, :-1] = np.maximum(m[:, :-1], ex); m[:-1, :] = np.maximum(m[:-1, :], ey)
    img = F.copy() * 0.6
    hit = m > 0
    img[hit] = [255, 0, 0]
    Image.fromarray(img.clip(0, 255).astype(np.uint8)).save(out)

def selftest():
    rng = np.random.default_rng(1)
    from scipy.ndimage import gaussian_filter
    tex = gaussian_filter(rng.normal(0, 1, (24, 32, 3)), (1.5, 1.5, 0))
    tex = (120 + 60 * tex / np.abs(tex).max()).astype(np.float32)   # correlated, like a stone or grass tile
    m = 8
    near = np.repeat(np.repeat(tex, m, 0), m, 1)
    big = np.asarray(Image.fromarray(tex.astype(np.uint8)).resize((32 * m, 24 * m), Image.BILINEAR), np.float32)
    e0, c0, _, _ = score(big, near)
    # A tile seam: the right half restarts the texture 4 texels on, so the
    # content jumps at column 128 while both sides keep the same statistics.
    seam = np.concatenate([big[:, :128], big[:, 160:]], axis=1)
    e1, c1, _, _ = score(seam, np.concatenate([near[:, :128], near[:, 160:]], axis=1))
    jump = np.abs(seam[:, 128] - seam[:, 127]).max(axis=1)
    bound = 1000.0 * np.maximum(0.0, jump - T0).sum() / (255.0 * seam.shape[0])
    en, cn, _, _ = score(near, near)                   # nearest: every texel edge is a step
    H = big.shape[0]
    print(f"seamless bilinear x{m}: energy {e0:.3f} coverage {c0:.2f}  (expect ~0)")
    print(f"same with a content jump at one column: energy {e1:.3f}  (upper bound {bound:.3f})")
    print(f"nearest x{m}: energy {en:.1f}  (expect large)")
    ok = e0 < 0.5 and 0.25 * bound < e1 <= bound + 0.5 and en > 5 * e1
    print("selftest", "PASS" if ok else "FAIL")
    return 0 if ok else 1

if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "selftest":
        sys.exit(selftest())
    F, N = load(sys.argv[2]), load(sys.argv[3])
    e, c, ex, ey = score(F, N)
    if cmd == "map":
        paint(F, ex, ey, sys.argv[4])
    print(f"{e:.3f} {c:.3f}")
