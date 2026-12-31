"""Judge one row of check_shadow_player_weight.sh from its three runs' pictures.

usage: shadow_player_weight.py GAME BK2 VBLS STEM FLOOR LEAST MOST
The pictures are STEM-off/<vbl>-vk.png, STEM-classic/ and STEM-high/. The criterion
is described in the harness. Exit 0 PASS, 1 FAIL or VACUOUS.
"""
import sys

import numpy as np
from PIL import Image


def picture(stem, leg, vbl):
    """One capture as signed integers."""
    return np.asarray(Image.open("%s-%s/%s-vk.png" % (stem, leg, vbl)).convert("RGB")).astype(np.int64)


def main(argv):
    game, bk2, vbls, stem = argv[1:5]
    floor, least, most = int(argv[5]), float(argv[6]), float(argv[7])
    failed = 0
    for vbl in vbls.split(","):
        off = picture(stem, "off", vbl)
        fan, smooth = (int(np.maximum(off - picture(stem, leg, vbl), 0).sum()) for leg in ("classic", "high"))
        ratio = smooth / max(fan, 1)
        verdict = "VACUOUS" if fan < floor else "PASS" if least <= ratio <= most else "FAIL"
        failed |= verdict != "PASS"
        print("[shadow-player-weight] game=%s bk2=%s vbl=%s fan=%d smooth=%d ratio=%.2f verdict=%s" % (
            game, bk2, vbl, fan, smooth, ratio, verdict))
    return failed


if __name__ == "__main__":
    sys.exit(main(sys.argv))
