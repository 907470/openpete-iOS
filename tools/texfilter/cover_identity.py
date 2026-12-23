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


STRIP = 64   # rows compared at a time


def img(path):
    """The capture as an (H, W, 3) uint8 array."""
    return np.asarray(Image.open(path).convert("RGB"))


def strips(shape):
    """The row slices, top to bottom, that a comparison of pictures of this shape works through."""
    return [slice(y, min(y + STRIP, shape[0])) for y in range(0, shape[0], STRIP)]


def same_shape(shots):
    """Exit unless every capture has the first one's shape: a strip of a smaller one would be compared in silence."""
    if any(s.shape != shots[0].shape for s in shots):
        sys.exit("cover_identity: the captures differ in size: " + ", ".join(str(s.shape[:2]) for s in shots))


def word(a):
    """A census capture's 24-bit words, R the low byte."""
    a = a.astype(np.int64)
    return a[..., 0] | (a[..., 1] << 8) | (a[..., 2] << 16)


def rgb5(w):
    """The straight colour, 0 to 1, of 15-bit colour words, as ter_decode555 expands them."""
    c = np.stack([w & 31, (w >> 5) & 31, (w >> 10) & 31], axis=-1)
    return ((c << 3) | (c >> 2)) / 255.0


def bare_base(a):
    """The clear colour of a whole census 10 capture: the least R, G and B where no opaque terrain covers, 0 where terrain covers everything.

    Opaque terrain writes black and a layer adds 8 to R and G, so blue stays 0
    on terrain and stays the clear colour's elsewhere.
    """
    bare = a[..., 2] != 0
    return a[bare].min(axis=0).astype(np.int64) if bare.any() else np.zeros(3, np.int64)


def layer_counts(a, base):
    """The blended layers and the drawn ones per pixel of rows of a census 10 capture, and the mask of pixels no opaque terrain covers, which count from base (bare_base of the whole capture)."""
    bare = a[..., 2] != 0
    n = a.astype(np.int64) - np.where(bare[..., None], base, 0)
    if (n[..., :2] % 8).any():
        sys.exit("cover_identity: the layer capture holds other draws than terrain, or a clear colour without blue")
    return n[..., 0] // 8, n[..., 1] // 8, bare


def info_word(a):
    """The two flag bytes of census word 0 per pixel and the mask of pixels that carry it (check byte)."""
    info = word(a)
    b0, b1 = info & 255, (info >> 8) & 255
    return b0, b1, ((info >> 16) == ((b0 * 37 + b1 * 11 + 90) & 255)) & ((b0 & 128) != 0)


class Captures:
    """The 18 census captures of one present, whole, a byte a channel; Census decodes them a strip of rows at a time."""

    def __init__(self, d, prefix):
        """Read the captures of directory d whose names start with prefix."""
        self.words = [img(os.path.join(d, f"{prefix}9_{k}.png")) for k in range(16)]
        self.layers = img(os.path.join(d, f"{prefix}10.png"))
        self.behind = img(os.path.join(d, f"{prefix}11.png"))
        self.base = bare_base(self.layers)
        same_shape([*self.words, self.layers, self.behind])


class Census:
    """The fields of the coverage census of one present, per pixel of some of its rows."""

    def __init__(self, shots, rows):
        """Decode the rows (a slice) of the captures shots."""
        w = [a[rows].astype(np.int64) for a in shots.words]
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
        self.layers, self.drawn, self.background = layer_counts(shots.layers[rows], shots.base)
        self.behind = shots.behind[rows].astype(np.int64)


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


LEFT_OUT = ("more than one layer", "no census word", "both STP classes", "a tap clamps", "result clamps", "auxiliary bank")
CLASSES = ((1, "avg", "ABR 0"), (2, "add", "B+F or B+F/4"), (3, "sub", "B-F"))


class Tally:
    """What the strips add up to: counts, and per compared pixel, top to bottom, its error and its marks."""

    def __init__(self):
        """Start at nothing."""
        self.blended = self.stale = self.hidden = 0
        self.left_out = dict.fromkeys(LEFT_OUT, 0)
        self.wdiff = None   # the largest weight difference, None before a drawn pixel is compared
        self.marks = {}     # mark name to a list of boolean arrays over the compared pixels
        self.err = []

    def add(self, use, err, **marks):
        """Append one strip's compared pixels (the mask use) with their errors and marks."""
        self.err.append(err[use])
        for k, m in marks.items():
            self.marks.setdefault(k, []).append(m[use])

    def close(self):
        """Join the strips' arrays."""
        self.err = np.concatenate(self.err)
        self.marks = {k: np.concatenate(v) for k, v in self.marks.items()}


def tally_strip(t, c, pic, vr, a):
    """Compare one strip of the picture with the computed composite: c its census, pic its rows, vr the texture memory, a the options. Adds to t and returns the strip's errors, 0 where not compared."""
    w0, w1, held = tap_texels(c, vr)
    solid, stp = w0 != 0, (w0 >> 15) != 0
    stale = held & ((solid != c.solid) | (stp != c.stp))
    wsum = (c.w * solid).sum(-1)
    wdiff = np.maximum(np.abs(c.weights[..., 0] / 255.0 - wsum), np.abs(c.weights[..., 1] / 255.0 - (1.0 - wsum)))
    behind = c.behind / 255.0
    comp = composite(c.cls, shades(c, w0, w1), stp, behind, a.quarter)
    comp = np.where(solid[..., None], comp, behind[..., None, :])
    want = np.clip((comp * c.w[..., None]).sum(axis=2), 0.0, 1.0) * 255.0

    blended = c.layers > 0
    edge = ((c.cls == 2)[..., None, None] & (comp > 1.0)) | ((c.cls == 3)[..., None, None] & (comp < 0.0))
    edge = (edge & solid[..., None]).any(axis=(2, 3))
    undrawn = (c.layers == 1) & (c.drawn == 0)
    want = np.where(undrawn[..., None], c.behind, want)
    out = np.zeros(blended.shape, dtype=bool)
    t.blended += int(blended.sum())
    for name, m in zip(LEFT_OUT, (c.layers > 1, (c.layers == 1) & (c.drawn > 0) & ((c.cls == 0) | ~c.valid), ~undrawn & c.mixed,
                                  ~undrawn & c.clamped, ~undrawn & edge, ~undrawn & ~held.all(-1))):
        m = m & blended & ~out
        out |= m
        t.left_out[name] += int(m.sum())
    use = blended & ~out
    drawn = use & ~undrawn
    t.stale += int(stale[drawn].sum())
    if drawn.any():
        t.wdiff = max(t.wdiff or 0.0, float(wdiff[drawn].max()))
    between = (c.cov > 0) & (c.cov < 1)
    t.hidden += int((blended & ~undrawn & (c.layers == 1) & between & (c.clamped | edge)).sum())
    err = np.abs(pic - want).max(axis=-1)
    gap = np.abs(nearest_cover(c, comp, solid, behind) - want).max(axis=-1) if a.expect_fail else np.zeros(use.shape)
    t.add(use, err, partial=drawn & between, full=drawn & (c.cov >= 1), undrawn=undrawn, near_cut=drawn & c.near_cut,
          neighbour=drawn & c.neighbour, must=drawn & between & (gap > a.tol + 1.0),
          **{name: drawn & (c.cls == k) for k, name, _ in CLASSES})
    return np.where(use, err, 0.0)


def report(t, a, heat, size):
    """Print the counts of tally t over a picture of size pixels, write the error picture heat when one is asked for, and return the exit code."""
    print(f"blended pixels {t.blended} of {size}")
    for name in LEFT_OUT:
        print(f"  left out, {name}: {t.left_out[name]}")
    print(f"  taps whose class in the texture memory is not the census's: {t.stale}")
    if t.wdiff is not None:
        print(f"  census weights ws and wt less the host's: at most {t.wdiff:.4f}")
    print(f"  of the pixels with coverage in (0, 1), hidden by a clamp: {t.hidden}")
    err, marks = t.err, t.marks
    if not err.size:
        print("cover_identity: no pixel compared", file=sys.stderr)
        return 2
    for name, e in (("compared", err), ("  coverage in (0, 1)", err[marks["partial"]]), ("  coverage 1", err[marks["full"]]),
                    ("  no solid tap, the picture behind", err[marks["undrawn"]]),
                    ("  nearest texel transparent", err[marks["near_cut"]]), ("  a tap from a neighbour", err[marks["neighbour"]])):
        if e.size:
            print(f"{name}: {e.size} px, over {a.tol:g}: {int((e > a.tol).sum())}, max {e.max():.2f}, "
                  f"mean {e.mean():.3f}, p99.9 {np.percentile(e, 99.9):.2f}")
        else:
            print(f"{name}: 0 px")
    for _, claim, name in CLASSES:
        print(f"  class {name}: {int(marks[claim].sum())} px, partial {int((marks['partial'] & marks[claim]).sum())}")
    unproven = [claim for _, claim, _ in CLASSES if claim in a.claim.split(",") and not (marks["partial"] & marks[claim]).any()]
    if unproven:
        print(f"cover_identity: no partial pixel of class {', '.join(unproven)}: not proven", file=sys.stderr)
        return 3
    if a.heat:
        Image.fromarray(heat).save(a.heat)
    return verdict(err, marks, a)


def verdict(err, marks, a):
    """Print the verdict, or the control's, over the compared pixels' errors and marks and return the exit code."""
    partial = int(marks["partial"].sum())
    if a.expect_fail:
        n_must, missed = int(marks["must"].sum()), int((err[marks["must"]] > a.tol).sum())
        print(f"control: misses {missed} of the {n_must} pixels where it has to, of {partial} partial")
        if not n_must:
            print("cover_identity: no pixel tells the two forms apart: the control proves nothing", file=sys.stderr)
            return 3
        return 0 if missed == n_must else 1
    bad = int((err > a.tol).sum())
    ok = bad == 0 and partial >= a.min_partial
    print(f"verdict: {'PASS' if ok else 'FAIL'} ({bad} over, {partial} partial, minimum {a.min_partial})")
    return 0 if ok else 1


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
    shots, pic, vr = Captures(a.dir, a.prefix), img(a.picture), load_vram(a.vram)
    same_shape([shots.layers, pic])
    t = Tally()
    heat = np.zeros(pic.shape[:2] if a.heat else (0, 0), np.uint8)
    for rows in strips(pic.shape):
        err = tally_strip(t, Census(shots, rows), pic[rows].astype(np.int64), vr, a)
        if a.heat:
            heat[rows] = np.clip(err * 32, 0, 255).astype(np.uint8)
    t.close()
    return report(t, a, heat, pic.shape[0] * pic.shape[1])


if __name__ == "__main__":
    sys.exit(main())
