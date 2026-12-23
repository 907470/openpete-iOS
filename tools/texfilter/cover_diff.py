#!/usr/bin/env python3
"""cover_diff.py A.png B.png LAYERS.png WORD0.png [--expect-diff] - two terrain
pictures of one present compared, with the proof that blended coverage ran.

LAYERS is census 10 and WORD0 census 9:0 of the same present
(OPENPETE_TERRAIN_TEXCENSUS, terrain_cover_census.glsl), all drawn with
--render-paths terrain. Prints the pixels that differ, split into pixels under
a blended layer and the rest, and the engaged pixels: those whose top fragment
is a blended face's that read a texture, by blend class (ABR 0, B+F or B+F/4,
B-F), and those with a transparent tap.

Exit 3 when no blended textured pixel is engaged, whatever the pictures say:
such a pair cannot show a coverage change. Else 0 when no pixel differs, 1 when
one does; under --expect-diff (a control) 0 when pixels differ under blended
layers and none elsewhere, 1 otherwise.
"""
import argparse
import sys

import numpy as np

from cover_identity import img, info_word, layer_counts


def main():
    """Compare two pictures and print the counts."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("a", "b", "layers", "word0"):
        ap.add_argument(n)
    ap.add_argument("--expect-diff", action="store_true")
    a = ap.parse_args()
    pa, pb = img(a.a), img(a.b)
    d = np.abs(pa - pb).max(axis=-1)
    layers, _, _ = layer_counts(img(a.layers))
    b0, b1, valid = info_word(img(a.word0))
    engaged = valid & ((b0 & 3) != 0)
    under, rest = int((d[layers > 0] > 0).sum()), int((d[layers == 0] > 0).sum())
    print(f"differ: {under + rest} of {d.size} px, largest step {int(d.max())}; under a blended layer {under} of "
          f"{int((layers > 0).sum())}, elsewhere {rest} of {int((layers == 0).sum())}")
    print(f"engaged: {int(engaged.sum())} blended textured px (ABR 0 {int((engaged & ((b0 & 3) == 1)).sum())}, "
          f"B+F or B+F/4 {int((engaged & ((b0 & 3) == 2)).sum())}, B-F {int((engaged & ((b0 & 3) == 3)).sum())}), "
          f"{int((engaged & ((b1 & 15) != 15)).sum())} with a transparent tap")
    if not engaged.any():
        print("cover_diff: no blended textured pixel in the picture: the comparison proves nothing", file=sys.stderr)
        return 3
    if a.expect_diff:
        return 0 if under and not rest else 1
    return 0 if under + rest == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
