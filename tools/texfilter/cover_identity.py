#!/usr/bin/env python3
"""cover_identity.py DIR PICTURE VRAM [options] - blended coverage against the
bilinear mean of the nearest composite, computed on the host.

Under filter value 2 (OPENPETE_TEXFILTER=3i) a blended terrain fragment is
drawn at filtered coverage (core/rhi/shaders/terrain_cover.glsl). With one STP
class under its four taps and no clamped term, the target must then hold

    sum over the taps of weight * what a nearest fragment of that texel leaves

where a transparent texel leaves the picture behind and a solid one its
shaded colour blended with it. This tool computes that sum per pixel from the
censuses and the texture memory and compares PICTURE with it.

DIR holds captures of one present, terrain alone (--render-paths terrain):
  <prefix>9_0.png .. <prefix>9_15.png  OPENPETE_TERRAIN_TEXCENSUS=9:0 to 9:15
                (terrain_cover_census.glsl lists the words)
  <prefix>10.png  census 10, the blended layers
  <prefix>11.png  census 11, the picture behind the blended terrain
PICTURE is the capture under test. VRAM is a texture-memory dump of the level
(OPENPETE_TEXCENSUS_DIR vram-*.bin, 1024x512 words).

Options: --prefix P (default "") names the capture files; --tol N the
tolerance in 8-bit levels (default 2); --min-partial N the least number of
compared pixels with coverage strictly between 0 and 1 (default 50000);
--expect-fail is the control, for a capture of filter value 6 (3ic), which
keeps the nearest texel's coverage: the host predicts that form too, and
PICTURE has to miss the coverage form's prediction at every partial pixel
where the two predictions are more than the tolerance and one level of
rounding apart; --claim avg,add,sub names the blend
classes the run is to prove (default add), each of which needs a compared
partial pixel; --quarter reads class 2, which the census gives B+F and B+F/4
alike, as B+F/4; --heat OUT.png writes the error times 32.

Left out, each counted: pixels of more than one blended layer, of both STP
classes, with a tap whose fog or modulation clamps, with a tap whose sum
passes 1 under an additive blend or 0 under a subtractive one, and with a tap in the
auxiliary texture bank, which the dump does not hold.

Exit 0 when every compared pixel is within the tolerance and the partial
pixels reach the minimum, 1 otherwise, 2 when nothing was compared, 3 when a
claimed blend class has no partial pixel, or the control no pixel where it has
to miss, whatever the errors say.
"""
import argparse
import os
import sys

import numpy as np
from PIL import Image

from texdecode import VW, load_vram


def img(path):
    """The capture as an (H, W, 3) int64 array."""
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int64)


def word(a):
    """A census capture's 24-bit words, R the low byte."""
    return a[..., 0] | (a[..., 1] << 8) | (a[..., 2] << 16)


def rgb5(w):
    """The straight colour, 0 to 1, of 15-bit colour words, as ter_decode555 expands them."""
    c = np.stack([w & 31, (w >> 5) & 31, (w >> 10) & 31], axis=-1)
    return ((c << 3) | (c >> 2)) / 255.0


def layer_counts(a):
    """The blended layers and the drawn ones per pixel of a census 10 capture, and the mask of pixels no opaque terrain covers.

    Opaque terrain writes black and a layer adds 8 to R and G, so blue stays 0
    on terrain and stays the clear colour's elsewhere; there the counts start
    at the least R and G, the bare background's.
    """
    bare = a[..., 2] != 0
    base = a[bare].min(axis=0) if bare.any() else np.zeros(3, np.int64)
    n = a - np.where(bare[..., None], base, 0)
    if (n[..., :2] % 8).any():
        sys.exit("cover_identity: the layer capture holds other draws than terrain, or a clear colour without blue")
    return n[..., 0] // 8, n[..., 1] // 8, bare


def info_word(a):
    """The two flag bytes of census word 0 per pixel and the mask of pixels that carry it (check byte)."""
    info = word(a)
    b0, b1 = info & 255, (info >> 8) & 255
    return b0, b1, ((info >> 16) == ((b0 * 37 + b1 * 11 + 90) & 255)) & ((b0 & 128) != 0)


class Census:
    """The fields of the coverage census of one present, per pixel."""

    def __init__(self, d, prefix):
        """Read the 18 captures of directory d whose names start with prefix."""
        w = [img(os.path.join(d, f"{prefix}9_{k}.png")) for k in range(16)]
        b0, b1, self.valid = info_word(w[0])
        self.cls = np.where(self.valid, b0 & 3, 0)
        self.lad = (b0 & 4) != 0
        self.clamped = (b0 & 8) != 0
        self.neighbour = (b0 & 32) != 0
        self.near_cut = (b0 & 64) != 0
        self.solid = np.stack([(b1 >> k) & 1 for k in range(4)], axis=-1) != 0
        self.stp = np.stack([(b1 >> (4 + k)) & 1 for k in range(4)], axis=-1) != 0
        self.mixed = (self.solid & self.stp).any(-1) & (self.solid & ~self.stp).any(-1)
        self.weights = w[1]
        self.cov = word(w[2]) / 16777215.0
        f = word(w[3])
        fu, fv = ((f & 4095) + 0.5) / 4096.0, ((f >> 12) + 0.5) / 4096.0
        self.w = np.stack([(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv], axis=-1)
        self.addr = np.stack([word(w[4 + k]) for k in range(4)], axis=-1)
        self.clut = np.stack([word(w[8 + k]) for k in range(4)], axis=-1)
        self.fac = ((w[12] << 8) | w[13]) / 65535.0 * 8.0
        self.off = ((w[14] << 8) | w[15]) / 65535.0 * 8.0 - 4.0
        self.layers, self.drawn, self.background = layer_counts(img(os.path.join(d, f"{prefix}10.png")))
        self.behind = img(os.path.join(d, f"{prefix}11.png"))


def tap_texels(c, vr):
    """The colour words (H, W, 4) of the taps, the next ladder row's, and the mask of taps in the dump."""
    col, row = c.addr & 1023, (c.addr >> 10) & 1023
    slot, bpp = (c.addr >> 20) & 3, (c.addr >> 22) & 3
    cx, cy = (c.clut & 63) * 16, (c.clut >> 6) & 1023
    held = (row < 512) & ((bpp == 2) | (cy < 512))
    iw = vr[np.where(held, row, 0), col].astype(np.int64)
    bits = np.where(bpp == 1, 8, 4)
    idx = np.where(bpp == 2, 0, (iw >> (slot * bits)) & ((1 << bits) - 1))
    cy = np.where(held, cy, 0)
    x = (cx + idx) % VW
    word0 = np.where(bpp == 2, iw, vr[cy, x])
    word1 = np.where(bpp == 2, iw, vr[(cy + 1) & 511, x])
    return word0, word1, held


def shades(c, w0, w1):
    """Each tap's colour after the ladder lerp, the fog's affine and the modulation (H, W, 4, 3)."""
    fr = (((c.clut >> 16) & 255) / 255.0) * c.lad[..., None]
    a, b = rgb5(w0), rgb5(w1)
    lerp = np.where((w1 != 0)[..., None], a + (b - a) * fr[..., None], a)
    return lerp * c.fac[..., None, :] + c.off[..., None, :]


def composite(cls, shade, stp, behind, quarter):
    """What a nearest fragment of each tap leaves over behind (0 to 1), by blend class (1 ABR 0, 2 B+F, or B+F/4 where quarter, 3 B-F)."""
    b = behind[..., None, :]
    alpha = np.where(stp, 0.5, 1.0)[..., None]
    k = cls[..., None, None]
    return np.where(k == 1, shade * alpha + b * (1 - alpha), np.where(k == 2, b + shade * (0.25 if quarter else 1.0), b - shade))


def nearest_cover(c, comp, solid, behind):
    """What the form with nearest coverage leaves (0 to 255): the taps' mean at full strength, or the picture behind where the nearest texel is transparent."""
    w = c.w * solid
    mean = (comp * w[..., None]).sum(axis=2) / np.maximum(w.sum(-1), 1e-9)[..., None]
    return np.clip(np.where(c.near_cut[..., None], behind, mean), 0.0, 1.0) * 255.0


def main():
    """Compare one picture with the computed composite and print the counts."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir")
    ap.add_argument("picture")
    ap.add_argument("vram")
    ap.add_argument("--prefix", default="")
    ap.add_argument("--tol", type=float, default=2.0)
    ap.add_argument("--min-partial", type=int, default=50000)
    ap.add_argument("--expect-fail", action="store_true")
    ap.add_argument("--claim", default="add", help="comma list of avg, add, sub")
    ap.add_argument("--quarter", action="store_true")
    ap.add_argument("--heat")
    a = ap.parse_args()
    c = Census(a.dir, a.prefix)
    pic = img(a.picture)
    w0, w1, held = tap_texels(c, load_vram(a.vram))
    solid, stp = w0 != 0, (w0 >> 15) != 0
    stale = held & ((solid != c.solid) | (stp != c.stp))
    wsum = (c.w * solid).sum(-1)
    wdiff = np.maximum(np.abs(c.weights[..., 0] / 255.0 - wsum), np.abs(c.weights[..., 1] / 255.0 - (1.0 - wsum)))
    shade = shades(c, w0, w1)
    behind = c.behind / 255.0
    comp = composite(c.cls, shade, stp, behind, a.quarter)
    comp = np.where(solid[..., None], comp, behind[..., None, :])
    want = np.clip((comp * c.w[..., None]).sum(axis=2), 0.0, 1.0) * 255.0

    blended = c.layers > 0
    edge = ((c.cls == 2)[..., None, None] & (comp > 1.0)) | ((c.cls == 3)[..., None, None] & (comp < 0.0))
    edge = (edge & solid[..., None]).any(axis=(2, 3))
    out = np.zeros(blended.shape, dtype=bool)
    print(f"blended pixels {int(blended.sum())} of {blended.size}")
    undrawn = (c.layers == 1) & (c.drawn == 0)
    want = np.where(undrawn[..., None], c.behind, want)
    for name, m in (("more than one layer", c.layers > 1), ("no census word", (c.layers == 1) & (c.drawn > 0) & ((c.cls == 0) | ~c.valid)),
                    ("both STP classes", ~undrawn & c.mixed), ("a tap clamps", ~undrawn & c.clamped),
                    ("result clamps", ~undrawn & edge), ("auxiliary bank", ~undrawn & ~held.all(-1))):
        m = m & blended & ~out
        out |= m
        print(f"  left out, {name}: {int(m.sum())}")
    use = blended & ~out
    print(f"  taps whose class in the texture memory is not the census's: {int(stale[use & ~undrawn].sum())}")
    if (use & ~undrawn).any():
        print(f"  census weights ws and wt less the host's: at most {wdiff[use & ~undrawn].max():.4f}")
    held_back = blended & ~undrawn & (c.layers == 1) & (c.cov > 0) & (c.cov < 1) & (c.clamped | edge)
    print(f"  of the pixels with coverage in (0, 1), hidden by a clamp: {int(held_back.sum())}")
    err = np.abs(pic - want).max(axis=-1)
    partial = use & ~undrawn & (c.cov > 0) & (c.cov < 1)
    n, np_ = int(use.sum()), int(partial.sum())
    if not n:
        print("cover_identity: no pixel compared", file=sys.stderr)
        return 2
    for name, m in (("compared", use), ("  coverage in (0, 1)", partial), ("  coverage 1", use & ~undrawn & (c.cov >= 1)),
                    ("  no solid tap, the picture behind", use & undrawn),
                    ("  nearest texel transparent", use & ~undrawn & c.near_cut),
                    ("  a tap from a neighbour", use & ~undrawn & c.neighbour)):
        e = err[m]
        if e.size:
            print(f"{name}: {e.size} px, over {a.tol:g}: {int((e > a.tol).sum())}, max {e.max():.2f}, "
                  f"mean {e.mean():.3f}, p99.9 {np.percentile(e, 99.9):.2f}")
        else:
            print(f"{name}: 0 px")
    for k, name in ((1, "ABR 0"), (2, "B+F or B+F/4"), (3, "B-F")):
        print(f"  class {name}: {int((use & ~undrawn & (c.cls == k)).sum())} px, partial {int((partial & (c.cls == k)).sum())}")
    unproven = [n for k, n in ((1, "avg"), (2, "add"), (3, "sub"))
                if n in a.claim.split(",") and not (partial & (c.cls == k)).any()]
    if unproven:
        print(f"cover_identity: no partial pixel of class {', '.join(unproven)}: not proven", file=sys.stderr)
        return 3
    if a.heat:
        Image.fromarray(np.where(use, np.clip(err * 32, 0, 255), 0).astype(np.uint8)).save(a.heat)
    bad = int((err[use] > a.tol).sum())
    if a.expect_fail:
        gap = np.abs(nearest_cover(c, comp, solid, behind) - want).max(axis=-1)
        must = partial & (gap > a.tol + 1.0)
        n_must, missed = int(must.sum()), int((err[must] > a.tol).sum())
        print(f"control: misses {missed} of the {n_must} pixels where it has to, of {np_} partial")
        if not n_must:
            print("cover_identity: no pixel tells the two forms apart: the control proves nothing", file=sys.stderr)
            return 3
        return 0 if missed == n_must else 1
    ok = bad == 0 and np_ >= a.min_partial
    print(f"verdict: {'PASS' if ok else 'FAIL'} ({bad} over, {np_} partial, minimum {a.min_partial})")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
