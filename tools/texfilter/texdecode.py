"""Decode of PSX VRAM texels as the terrain renderer reads them (census VRAM dumps).

load_vram reads a 1024x512 16-bit little-endian dump; words returns the 16-bit
colour word of page coordinates (u, v) through page, bit depth and CLUT (ladder
row 0: the CLUT row the material names); rgb expands 5-bit channels to 8 bits
the way the renderer does ((c << 3) | (c >> 2)). Tile holds one tile's decoded
box with its median interior step.
"""
import numpy as np

VW, VH = 1024, 512


def load_vram(fn):
    """The VRAM image of a census dump as a (512, 1024) uint16 array."""
    a = np.fromfile(fn, dtype="<u2")
    if a.size != VW * VH:
        raise ValueError(f"{fn}: {a.size} words")
    return a.reshape(VH, VW)


def words(vr, mat, us, vs):
    """16-bit texel words at page coords (us, vs) (int arrays, any shape); mat is
    (tpx, tpy, bpp, clut word)."""
    tpx, tpy, bpp, clut = mat
    us = np.asarray(us) & 0xFF
    vs = np.asarray(vs) & 0xFF
    rows = (tpy + vs) % VH
    if bpp == 16:
        return vr[rows, (tpx + us) % VW]
    clx, cly = (clut & 0x3F) * 16, (clut >> 6) & 0x1FF
    if bpp == 8:
        w = vr[rows, (tpx + (us >> 1)) % VW]
        idx = (w >> (8 * (us & 1))) & 0xFF
    else:
        w = vr[rows, (tpx + (us >> 2)) % VW]
        idx = (w >> (4 * (us & 3))) & 0xF
    return vr[cly, (clx + idx) % VW]


def rgb(w):
    """8-bit RGB (last axis) of 15-bit colour words."""
    w = np.asarray(w).astype(np.int32)
    r, g, b = w & 31, (w >> 5) & 31, (w >> 10) & 31
    return np.stack([(r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2)], axis=-1)


def maxch(a, b):
    """Max-channel absolute difference of two colour arrays (last axis RGB)."""
    return np.abs(np.asarray(a, np.float32) - np.asarray(b, np.float32)).max(axis=-1)


class Tile:
    """A tile's decoded box: C[v - v0, u - u0] (float RGB) and W (words) for u in
    u0..u1, v in v0..v1, with the median interior step between drawn texels
    (u0..u1-1) along u (med_u), v (med_v) and both (med)."""
    __slots__ = ("mat", "u0", "u1", "v0", "v1", "W", "C", "med_u", "med_v", "med")

    def __init__(self, vr, mat, u0, u1, v0, v1):
        self.mat, self.u0, self.u1, self.v0, self.v1 = mat, u0, u1, v0, v1
        uu, vv = np.meshgrid(np.arange(u0, u1 + 1), np.arange(v0, v1 + 1))
        self.W = words(vr, mat, uu, vv)
        self.C = rgb(self.W).astype(np.float32)
        self._medians()

    @classmethod
    def from_colours(cls, mat, u0, v0, C, W=None):
        """A tile from given colours C[v, u] (synthetic inputs); W defaults to 1
        (opaque, non-sentinel) everywhere."""
        t = cls.__new__(cls)
        t.mat, t.u0, t.v0 = mat, u0, v0
        t.u1, t.v1 = u0 + C.shape[1] - 1, v0 + C.shape[0] - 1
        t.C = np.asarray(C, np.float32)
        t.W = np.ones(C.shape[:2], np.uint16) if W is None else W
        t._medians()
        return t

    def _medians(self):
        du = np.abs(self.C[:-1, 1:-1] - self.C[:-1, :-2]).max(axis=-1)
        dv = np.abs(self.C[1:-1, :-1] - self.C[:-2, :-1]).max(axis=-1)
        self.med_u = float(np.median(du)) if du.size else 0.0
        self.med_v = float(np.median(dv)) if dv.size else 0.0
        self.med = float(np.median(np.concatenate([du.ravel(), dv.ravel()]))) if du.size + dv.size else 0.0

    def c(self, u, v):
        return self.C[v - self.v0, u - self.u0]

    def w(self, u, v):
        return self.W[v - self.v0, u - self.u0]
