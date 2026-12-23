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

from cover_identity import bare_base, img, info_word, layer_counts, same_shape, strips


def main():
    """Compare two pictures and print the counts."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("a", "b", "layers", "word0"):
        ap.add_argument(n)
    ap.add_argument("--expect-diff", action="store_true")
    a = ap.parse_args()
    shots = pa, pb, layers, word0 = [img(p) for p in (a.a, a.b, a.layers, a.word0)]
    same_shape(shots)
    base, size = bare_base(layers), pa.shape[0] * pa.shape[1]
    under = rest = step = layered = holes = 0
    engaged = dict.fromkeys((1, 2, 3), 0)
    for rows in strips(pa.shape):
        d = np.abs(pa[rows].astype(np.int64) - pb[rows]).max(axis=-1)
        blended = layer_counts(layers[rows], base)[0] > 0
        b0, b1, valid = info_word(word0[rows])
        on = valid & ((b0 & 3) != 0)
        step = max(step, int(d.max()))
        layered += int(blended.sum())
        under += int((d[blended] > 0).sum())
        rest += int((d[~blended] > 0).sum())
        holes += int((on & ((b1 & 15) != 15)).sum())
        for k in engaged:
            engaged[k] += int((on & ((b0 & 3) == k)).sum())
    print(f"differ: {under + rest} of {size} px, largest step {step}; under a blended layer {under} of "
          f"{layered}, elsewhere {rest} of {size - layered}")
    print(f"engaged: {sum(engaged.values())} blended textured px (ABR 0 {engaged[1]}, "
          f"B+F or B+F/4 {engaged[2]}, B-F {engaged[3]}), {holes} with a transparent tap")
    if not any(engaged.values()):
        print("cover_diff: no blended textured pixel in the picture: the comparison proves nothing", file=sys.stderr)
        return 3
    if a.expect_diff:
        return 0 if under and not rest else 1
    return 0 if under + rest == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
