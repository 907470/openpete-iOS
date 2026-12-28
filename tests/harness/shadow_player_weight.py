"""Measure one row of check_shadow_player_weight.sh from its three runs' pictures.

usage: shadow_player_weight.py GAME BK2 VBLS STEM FLOOR
The pictures are STEM-off/<vbl>-vk.png, STEM-classic/ and STEM-high/. The figures
are described in the harness. Exit 0 measured, 1 VACUOUS.
"""
import sys

import numpy as np
from PIL import Image


def picture(stem, leg, vbl):
    """One capture as signed integers."""
    return np.asarray(Image.open("%s-%s/%s-vk.png" % (stem, leg, vbl)).convert("RGB")).astype(np.int64)


def main(argv):
    game, bk2, vbls, stem = argv[1:5]
    floor = int(argv[5])
    vacuous = 0
    for vbl in vbls.split(","):
        off = picture(stem, "off", vbl)
        fan, ell = (int(np.maximum(off - picture(stem, leg, vbl), 0).sum()) for leg in ("classic", "high"))
        vacuous |= fan < floor
        print("[shadow-player-weight] game=%s bk2=%s vbl=%s fan=%d ellipse=%d ratio=%.2f verdict=%s" % (
            game, bk2, vbl, fan, ell, ell / max(fan, 1), "VACUOUS" if fan < floor else "MEASURED"))
    return int(vacuous)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
