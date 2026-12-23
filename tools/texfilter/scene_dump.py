"""What scene_taps.py and scene_identity.py share: the rows of a scene texel
dump, the classes of its triangles and their pixels.

The dump (OPENPETE_TF_DUMP, tf-<feed key>.tsv) has one row a textured triangle
of the composed scene: page, CLUT, depth, blend (0 opaque, 1 to 4 the PSX's
ABR 0 to 3), category, screen positions in PSX pixels, view-Z, UVs, then the
provenance tag, the feeder's bits (cbits), the two bound words and the vertex
colours."""
import numpy as np
from PIL import Image

PATHS = {3: "player", 4: "flame", 7: "shadow", 9: "portal"}   # top nibble of the tag
TRACERS = ("tracer ribbon", "tracer mesh", "zap")
MODEL_CATEGORIES = ("1", "6", "13")   # the categories a moby's faces draw in
FLAT_CATEGORIES = ("2", "4", "5")     # 2D layers, drawn at the nearest texel
CB_MOBY_ENV = 2                       # a reflection face


def rows(path):
    """The dump's triangles as dicts of strings."""
    with open(path) as f:
        lines = f.read().split("\n")
    head = lines[0].split("\t")
    return [dict(zip(head, x.split("\t"))) for x in lines[1:] if x]


def surface(r):
    """The surface class of a row, by the path that fed it."""
    tag = int(r["tag"], 16)
    path, low = tag >> 28, tag & 0xFFFF
    if int(r["cbits"], 16) & CB_MOBY_ENV:
        return "reflection"
    if path == 5:
        return "particle"
    if path == 8:
        return TRACERS[min(low, 2)]
    if path in PATHS:
        return PATHS[path]
    return "moby" if r["cat"] in MODEL_CATEGORIES else "other"


def bound(r):
    """The two bound words of a row and the kind they name: 0 none, 1 triangle, 2 rectangle."""
    w0, w1 = int(r["w0"], 16), int(r["w1"], 16)
    return w0, w1, w1 >> 19 & 3


def image(path):
    """A capture as (H, W, 3) floats, 0 to 1."""
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float64) / 255.0


def on_screen(r, W, H):
    """The three corners in the pixels of a W by H capture of the 512 by 240 screen, whose rows are centred."""
    return np.array([[float(r[f"sx{k}"]) * W / 512, (float(r[f"sy{k}"]) - (240 - H / 2) / 2) * 2] for k in range(3)])


def cover(s, W, H):
    """The pixels whose centre lies in screen triangle s: columns, rows, barycentrics, and whether the centre is off the edges; None without area on the screen."""
    x0, x1 = max(int(np.floor(s[:, 0].min())), 0), min(int(np.ceil(s[:, 0].max())) + 1, W)
    y0, y1 = max(int(np.floor(s[:, 1].min())), 0), min(int(np.ceil(s[:, 1].max())) + 1, H)
    area = (s[1, 0] - s[0, 0]) * (s[2, 1] - s[0, 1]) - (s[1, 1] - s[0, 1]) * (s[2, 0] - s[0, 0])
    if x0 >= x1 or y0 >= y1 or abs(area) < 1e-9:
        return None
    X, Y = np.meshgrid(np.arange(x0, x1), np.arange(y0, y1))
    px, py = X + 0.5 - s[0, 0], Y + 0.5 - s[0, 1]
    b1 = (px * (s[2, 1] - s[0, 1]) - py * (s[2, 0] - s[0, 0])) / area
    b2 = ((s[1, 0] - s[0, 0]) * py - (s[1, 1] - s[0, 1]) * px) / area
    b = np.stack([1 - b1 - b2, b1, b2], -1)
    k = (b >= 0).all(-1)
    return (X[k], Y[k], b[k], (b[k] > 1e-4).all(-1)) if k.any() else None
