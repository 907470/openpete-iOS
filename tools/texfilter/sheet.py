#!/usr/bin/env python3
"""sheet.py <dir> <key> <x,y,w,h> <zoom> <out> <diffA> <diffB> <var>...

A grid of crops of <dir>/v<var>-<key>-vk.png (capture.sh tags v<variant>), upscaled without
filtering, four to a row, the last panel |diffA - diffB| x4 in red. Refuses
when the two diff inputs are identical (a vacuous comparison).
"""
import sys
from PIL import Image, ImageChops, ImageDraw

NAMES = {"0": "nearest", "1t": "1t bilinear half-int, unbounded", "3": "3 half-int, drawn texels",
         "3i": "3i half-int, art", "4i": "4i bilinear int, unbounded", "4ib": "4ib bilinear int, art",
         "u": "untextured"}


def main():
    d, key, box, zoom, out, da, db = sys.argv[1:8]
    vars_ = sys.argv[8:]
    x, y, w, h = (int(v) for v in box.split(","))
    zoom = int(zoom)
    load = lambda v: Image.open(f"{d}/v{v}-{key}-vk.png").convert("RGB").crop((x, y, x + w, y + h))
    ims = [load(v) for v in vars_]
    diff = ImageChops.difference(load(da), load(db))
    if diff.getbbox() is None:
        sys.exit(f"sheet: {da} and {db} are identical in the crop")
    heat = diff.convert("L").point(lambda v: min(255, v * 4))
    heat = Image.merge("RGB", (heat, Image.new("L", heat.size), Image.new("L", heat.size)))
    panels = ims + [heat]
    labels = [NAMES.get(v, v) for v in vars_] + [f"|{da} - {db}| x4"]
    W, H = w * zoom, h * zoom
    cols = 4
    rows = (len(panels) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (W + 4), rows * (H + 18)), (24, 24, 24))
    dr = ImageDraw.Draw(sheet)
    for i, (p, l) in enumerate(zip(panels, labels)):
        cx, cy = (i % cols) * (W + 4), (i // cols) * (H + 18)
        sheet.paste(p.resize((W, H), Image.NEAREST), (cx, cy + 18))
        dr.text((cx + 3, cy + 3), l, fill=(255, 255, 255))
    sheet.save(out)
    print(out, sheet.size)


if __name__ == "__main__":
    main()
