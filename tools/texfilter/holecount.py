#!/usr/bin/env python3
"""holecount.py [--control] [--top N] DIR|PNG... : pixels of the scene hole census.

The captures are native screenshots under OPENPETE_SCENE_HOLECENSUS=1
(core/rhi/shaders/psx_scene_census.glsl): every visible pixel of an opaque
textured scene face holds R = code, G = 0xC5, B = (R * 53 + 17) & 255. Code
bits 0-3 are the class, bit 4 a transparent and a solid texel among the bounded
taps (mixed), bit 5 a transparent nearest texel, bit 6 the same as bit 4 over
all four taps, bit 7 solid weight under one half. Codes with flags that cannot
stand together are no marker.

Per class: textured pixels, mixed pixels, those of them nearest draws and those
filtering would add, and mixed pixels without a bound. Then the decision
figures: mixed pixels of model faces (moby, spyro, reflection) over every
textured scene pixel, in total and at the worst captures. 2D primitives draw
with the plain stages and carry no mark, so no figure holds them. A run without
a marked model pixel is refused.

--control: the captures are of OPENPETE_SCENE_HOLECENSUS=2, whose every model
pixel with a solid tap must be mixed; exit 1 when one is not.
--stock: the captures are stock; counts pixels that carry the marker by chance.
"""
import argparse
import collections
import glob
import os
import sys

import numpy as np
from PIL import Image

CLS = {1: "moby", 2: "walk", 3: "spyro", 4: "flame", 5: "particle", 6: "sky", 7: "shadow", 8: "tracer", 9: "portal",
       10: "reflection", 11: "hud3d", 12: "hudmoby", 13: "untagged"}
FLAGS = (0, 64, 80, 112, 208, 240)   # the flag bits a code can hold: 16 needs 64, 32 and 128 need 16
CONTROL = FLAGS + (16,)               # the control marks a fragment mixed whose taps are all solid
MODEL = ("moby", "spyro", "reflection")


def count(path, flags=FLAGS):
    """The counters of one capture, keyed (class name, figure); flags are the flag bits taken as a mark."""
    a = np.asarray(Image.open(path).convert("RGB")).astype(np.int32)
    r = a[..., 0]
    m = (a[..., 1] == 197) & (a[..., 2] == ((r * 53 + 17) & 255)) & np.isin(r & 240, flags) & np.isin(r & 15, tuple(CLS))
    C = collections.Counter()
    h = np.bincount(r[m], minlength=256)
    for code in np.nonzero(h)[0].tolist():
        n, c = int(h[code]), CLS.get(code & 15, "unknown")
        C[c, "px"] += n
        C[c, "mixed"] += n if code & 16 else 0
        C[c, "drawn"] += n if code & 48 == 16 else 0
        C[c, "added"] += n if code & 48 == 48 else 0
        C[c, "gone"] += n if code & 160 == 128 else 0      # nearest draws it, one half does not
        C[c, "new"] += n if code & 160 == 32 else 0        # one half draws it, nearest does not
        C[c, "free"] += n if code & 64 else 0
    return C


def model(C, k, classes=MODEL):
    """Figure k summed over the model classes, or over those named."""
    return sum(C[c, k] for c in classes)


def scene(C):
    """Every marked pixel."""
    return sum(n for (_, k), n in C.items() if k == "px")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--control", action="store_true")
    ap.add_argument("--stock", action="store_true")
    ap.add_argument("--top", type=int, default=6)
    ap.add_argument("paths", nargs="+")
    a = ap.parse_args()
    files = [f for p in a.paths for f in (sorted(glob.glob(os.path.join(p, "s__*.png"))) if os.path.isdir(p) else [p])]
    each = [(f, count(f, CONTROL if a.control else FLAGS)) for f in files]
    T = sum((C for _, C in each), collections.Counter())
    if a.stock:
        print(f"stock: {scene(T)} pixels carry the marker in {len(files)} captures")
        return 0
    if not model(T, "px"):
        print(f"holecount: REFUSED (no marked model pixel in {len(files)} captures)")
        return 1
    for c in sorted({c for c, _ in T}):
        print(f"{c:10s} px {T[c, 'px']} mixed {T[c, 'mixed']} (drawn {T[c, 'drawn']} added {T[c, 'added']}) "
              f"{100.0 * T[c, 'mixed'] / T[c, 'px']:.4f}% unbounded {T[c, 'free']}")
    live = [(f, C) for f, C in each if scene(C)]
    print(f"total: captures {len(files)}, with scene pixels {len(live)}; model mixed {model(T, 'mixed')} of {scene(T)} "
          f"textured scene pixels = {100.0 * model(T, 'mixed') / scene(T):.4f}%; of model pixels "
          f"{100.0 * model(T, 'mixed') / model(T, 'px'):.4f}%")
    for name, cl in (("spyro", ("spyro",)), ("mobys", ("moby",)), ("reflection", ("reflection",))):
        seen = [C for _, C in live if model(C, "px", cl)]
        worst = max((model(C, "mixed", cl) / model(C, "px", cl) for C in seen), default=0.0)
        most = max((model(C, "mixed", cl) / scene(C) for C in seen), default=0.0)
        own = model(T, "px", cl)
        print(f"  {name} apart: in {len(seen)} captures; mixed {model(T, 'mixed', cl)} = "
              f"{100.0 * model(T, 'mixed', cl) / scene(T):.4f}% of scene pixels, "
              f"{100.0 * model(T, 'mixed', cl) / own if own else 0:.4f}% of its own {own}; worst capture "
              f"{100 * most:.3f}% of scene, {100 * worst:.3f}% of its own")
    print(f"cut-outs at one half: {model(T, 'gone')} model pixels go, {model(T, 'new')} come")
    share = lambda C: model(C, "mixed") / scene(C)   # noqa: E731
    print(f"captures at or over 1%: {sum(share(C) >= 0.01 for _, C in live)}")
    for f, C in sorted(live, key=lambda e: -share(e[1]))[:a.top]:
        print(f"  by share {100 * share(C):.3f}% mixed {model(C, 'mixed')} of {scene(C)} {f}")
    for f, C in sorted(live, key=lambda e: -model(e[1], "mixed"))[:a.top]:
        print(f"  by count {model(C, 'mixed')} of {scene(C)} {f}")
    if a.control and model(T, "mixed") != model(T, "px"):
        print(f"control FAILED: {model(T, 'px') - model(T, 'mixed')} model pixels not mixed")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
