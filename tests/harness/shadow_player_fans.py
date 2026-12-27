"""Judge one present of check_shadow_player_fans.sh.

usage: shadow_player_fans.py LOG VBL FANS MARGIN WITH.png WITHOUT.png
The criterion is described in the harness. Exit 0 PASS, 1 FAIL or VACUOUS.
"""
import re
import sys

from PIL import Image, ImageChops

FAN = re.compile(r"\[shadow-fan f=(\d+)\] .* fan=(\d+) box=(\S+)")
SCREEN_W = 512.0   # PSX screen columns a capture's width shows
TOP = 8.0          # PSX screen rows above a capture's first row


def fans(path, vbl):
    """The boxes of the fans fed at a VBL, by index, and the number of lines."""
    boxes, lines = {}, 0
    with open(path, errors="replace") as f:
        for line in f:
            m = FAN.search(line)
            if m and int(m[1]) == vbl:
                boxes[int(m[2])] = [float(v) for v in m[3].split(",")]
                lines += 1
    return boxes, lines


def in_pixels(box, size):
    """A box on the PSX screen as pixel bounds of a 4:3 capture of 224 rows."""
    kx, ky = size[0] / SCREEN_W, size[1] / 224.0
    return (round(box[0] * kx), round((box[1] - TOP) * ky), round(box[2] * kx), round((box[3] - TOP) * ky))


def main(argv):
    log, vbl, want, margin = argv[1], int(argv[2]), int(argv[3]), int(argv[4])
    a, b = (Image.open(p).convert("RGB") for p in argv[5:7])
    head = "[shadow-player-fans] vbl=%d" % vbl
    boxes, lines = fans(log, vbl)
    if lines != want or sorted(boxes) != list(range(want)) or a.size != b.size:
        print("%s VACUOUS: %d fans at indices %s, asked for %d" % (head, lines, sorted(boxes), want))
        return 1
    bands = ImageChops.difference(a, b).split()
    changed = ImageChops.lighter(ImageChops.lighter(bands[0], bands[1]), bands[2]).point(lambda v: 255 if v else 0)
    ok, counts, rest = True, [], changed.copy()
    for k in range(want):
        x0, y0, x1, y1 = in_pixels(boxes[k], a.size)
        area = (x1 - x0) * (y1 - y0)
        n = changed.crop((x0, y0, x1, y1)).histogram()[255]
        ok &= area > 0 and n * 10 >= area
        counts.append("%d/%d" % (n, area))
        rest.paste(0, (x0 - margin, y0 - margin, x1 + margin, y1 + margin))
    stray = rest.histogram()[255]
    ok &= stray == 0
    print("%s fans=%d changed=%s stray=%d verdict=%s" % (head, want, ",".join(counts), stray, "PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
