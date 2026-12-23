#!/usr/bin/env python3
"""cutcount.py [--control] PNG... : counts from the terrain coverage view.

The view is OPENPETE_TERRAIN_TEXCENSUS=4 (core/rhi/shaders/terrain_cutview.frag):
the retained terrain's colour pipelines draw blending off and paint, per
pixel, R = code, G = 0xC3, B = (R * 37 + 90) & 255. Code bits 0-1 the
nearest texel's class by the stock alpha (0 cut out, 1 STP half, 2 opaque,
3 other alpha), bits 2-3 the face's blend class (0 opaque), bit 4 a
texture-pack or mod-texture entry, bit 5 untextured.

Per image and in total: marked pixels; pixels on blended faces by texel
class, and on opaque faces; pack pixels; and the coverage edges, the
4-neighbour pixel pairs on blended faces whose texel classes differ
(cut-out against drawn, STP half against opaque). A pixel counts only when
G and B carry the marker. Refuses a run with zero marked pixels.

--control: the same images must be stock captures (no view); reports the
pixels that carry the marker by coincidence, the collision bound of the
count, and refuses nothing.
"""
import sys
from collections import Counter

import numpy as np
from PIL import Image

CLS = ("cut", "stp", "opaque", "other")


def load(p):
    """Return the image as an int32 RGB array."""
    return np.asarray(Image.open(p).convert("RGB")).astype(np.int32)


def marked(a):
    """Return the code array and the mask of pixels that carry the marker."""
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    return r, (g == 195) & (b == ((r * 37 + 90) & 255))


def count(path):
    """Return the counters of one capture."""
    r, m = marked(load(path))
    c = Counter()
    c["pixels"] = r.size
    c["marked"] = int(m.sum())
    tex = m & ((r & 32) == 0)
    blend = tex & (((r >> 2) & 3) != 0)
    opaq = tex & (((r >> 2) & 3) == 0)
    pack = tex & ((r & 16) != 0)
    cls = r & 3
    for k, name in enumerate(CLS):
        c["blend_" + name] = int((blend & ~pack & (cls == k)).sum())
        c["opaque_" + name] = int((opaq & ~pack & (cls == k)).sum())
    c["blend_pixels"] = int(blend.sum())
    c["opaque_pixels"] = int(opaq.sum())
    c["pack_pixels"] = int(pack.sum())
    c["pack_blend"] = int((blend & pack).sum())
    c["untextured"] = int((m & ((r & 32) != 0)).sum())
    vram_blend = blend & ~pack
    for name, (a, b) in {"h": ((slice(None), slice(1, None)), (slice(None), slice(None, -1))),
                         "v": ((slice(1, None), slice(None)), (slice(None, -1), slice(None)))}.items():
        both = vram_blend[a] & vram_blend[b]
        diff = both & (cls[a] != cls[b])
        c["edge_pairs_" + name] = int(both.sum())
        c["edge_cov_" + name] = int(diff.sum())
        lo = np.minimum(cls[a], cls[b])
        hi = np.maximum(cls[a], cls[b])
        c["edge_cut_" + name] = int((diff & (lo == 0)).sum())
        c["edge_stp_opaque_" + name] = int((diff & (lo == 1) & (hi == 2)).sum())
    return c


def pct(a, b):
    """Return a share as a percentage string."""
    return f"{100.0 * a / b:.3f}%" if b else "n/a"


def report(name, c):
    """Print one line set for a counter."""
    vb = sum(c["blend_" + n] for n in CLS)
    print(f"{name}: marked {c['marked']} of {c['pixels']}; blended VRAM {vb}"
          f" (cut {c['blend_cut']} {pct(c['blend_cut'], vb)}, stp {c['blend_stp']} {pct(c['blend_stp'], vb)},"
          f" opaque {c['blend_opaque']} {pct(c['blend_opaque'], vb)}, other {c['blend_other']});"
          f" opaque-face VRAM cut {c['opaque_cut']} of {sum(c['opaque_' + n] for n in CLS)};"
          f" pack {c['pack_pixels']} (blended {c['pack_blend']}); untextured {c['untextured']}")
    pairs = c["edge_pairs_h"] + c["edge_pairs_v"]
    cov = c["edge_cov_h"] + c["edge_cov_v"]
    print(f"  blended coverage edges: {cov} of {pairs} pairs ({pct(cov, pairs)}): cut-vs-drawn"
          f" {c['edge_cut_h'] + c['edge_cut_v']}, stp-vs-opaque {c['edge_stp_opaque_h'] + c['edge_stp_opaque_v']}")


def main(argv):
    """Count every capture named on the command line."""
    control = argv[:1] == ["--control"]
    paths = argv[1:] if control else argv
    if not paths:
        print(__doc__)
        return 64
    tot = Counter()
    for p in paths:
        c = count(p)
        tot.update(c)
        if control:
            print(f"{p}: marker by coincidence {c['marked']} of {c['pixels']}")
        else:
            report(p, c)
    if control:
        print(f"total: marker by coincidence {tot['marked']} of {tot['pixels']}")
        return 0
    report("total", tot)
    if tot["marked"] == 0:
        print("cutcount: zero marked pixels: the view did not engage", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
