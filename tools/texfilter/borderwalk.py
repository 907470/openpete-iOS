"""Terrain face and border geometry over the census dumps (terrain-*.json).

One walk serves every border tool: terrain_census.py (counts), texel_census.py
(texel steps), border_ramp.py, border_sense.py, border_shift.py and borderclass.py (classes).

A face is a sector face of the census dump (quad: corners TL, TR, BL, BR; split
triangle: corners A, B, C). A border is a segment of an edge between two
texture tiles, at one tier: 'far' (the far LQ entry), 'nearLQ' (the near LQ
entry), 'near2' (the four quadrant entries, or the split triangles of tier 2),
'cells' (the sixteen cell entries, or the split triangles of tier 4). Kinds:
  face    an edge shared by exactly two faces (cut into 1, 2 or 4 segments by
          the tier's subdivision)
  inside  an edge between two entries of one face's record (quadrant, cell,
          split sub-triangle)
  single  an edge of one face only: a silhouette of the mesh, or the short or
          long member of a T-junction (two collinear edges from one vertex)
  multi   an edge shared by three or more faces
  degenerate  a zero-length edge, or an edge one face holds twice (a collapsed face)
A side is (material, box, P, Q, R): material (tpx, tpy, bpp, clut), the entry's
UV box (u0, u1, v0, v1), the UVs at the segment's two end points P and Q (in one
world order for both sides) and the UV of the side's opposite corner R (its
inward direction).
"""
import collections
import glob
import hashlib
import json
import math
import os
import sys

TRIROT = [[0, 1, 2], [1, 3, 0], [3, 2, 1], [2, 0, 3]]   # GT3 corners into [TL,TR,BL,BR]
LOGICAL = [(0, 0), (1, 0), (0, 1), (1, 1)]                # TL, TR, BL, BR in record units
# The 15-node split-triangle grid: node -> (row toward C, column along A->B).
NT4_RC = [(0, 0), (0, 1), (0, 2), (0, 3), (0, 4), (1, 0), (1, 1), (1, 2),
          (1, 3), (2, 0), (2, 1), (2, 2), (3, 0), (3, 1), (4, 0)]
TIERS = ("far", "nearLQ", "near2", "cells")
PERIOD = {"far": 31, "nearLQ": 31, "near2": 31, "cells": 15}


def content_key(j):
    """Identity of a terrain dump's content without its run-local fields."""
    return hashlib.sha1(json.dumps({"r": j["records"], "s": j["sectors"]}, sort_keys=True).encode()).hexdigest()


def load_levels(d, seen=None):
    """Every terrain-*.json under d (recursive), identical content counted once (also
    against the keys already in seen, a dict that receives this call's keys)."""
    out = []
    seen = {} if seen is None else seen
    for fn in sorted(glob.glob(os.path.join(d, "**", "terrain-*.json"), recursive=True)):
        raw = open(fn, "rb").read()
        try:
            j = json.loads(raw)
        except json.JSONDecodeError as e:
            print(f"borderwalk: {fn}: bad JSON ({e})", file=sys.stderr)
            continue
        key = content_key(j)
        if key in seen:
            seen[key].append(fn)
            continue
        seen[key] = [fn]
        j["_file"] = fn
        out.append(j)
    return out


def box(us, vs):
    return min(us), max(us), min(vs), max(vs)


def mat_of(E):
    return (E["tpx"], E["tpy"], E["bpp"], E["clut"])


def entry_map(R):
    return {E["k"]: E for E in R["entries"]}


def lerp2(a, b, t):
    return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)


# ---------------------------------------------------------------- faces
class Face:
    __slots__ = ("sec", "idx", "quad", "corners", "tex", "hq", "rot", "w3", "flip", "pos")


def faces_of(L, game):
    """The level's faces with world corner positions."""
    out = []
    for S in L["sectors"]:
        V = S["v"]
        for fi, f in enumerate(S["f"]):
            i0, i1, i2, i3, tb, hq, rot, w3, flip, abe = f
            if max(i0, i1, i2, i3) >= len(V):
                continue
            F = Face()
            F.sec, F.idx = S["i"], fi
            F.quad = i2 != i3
            F.tex = tb  # -1 untextured on Spyro 1
            F.hq, F.rot, F.w3, F.flip = hq, rot, w3, flip
            F.corners = [i0, i1, i3, i2] if F.quad else [i0, i1, i3]
            F.pos = [tuple(V[i]) for i in F.corners]
            out.append(F)
    return out


def logical(F, k):
    """Record-unit coordinate of corner k of F (quad TL..BR, triangle A, B, C)."""
    if F.quad:
        return LOGICAL[k]
    return LOGICAL[TRIROT[F.rot & 3][k]]


def face_edges(F):
    if F.quad:
        return [(0, 1), (1, 3), (3, 2), (2, 0)]
    return [(0, 1), (1, 2), (2, 0)]


def rec_index(L, F):
    return F.tex & 0x7F if F.tex != -1 else None


def eligible(L, F, tier, recs, affine):
    """Whether F draws at the tier (perspective or affine cell mapping)."""
    if F.tex == -1:
        return False
    if tier in ("far", "nearLQ"):
        return True
    excl, t2f = L["near_flag_excl"], L["near_flag_tier2"]
    if excl and (F.w3 & excl):
        return False
    if tier == "near2":
        return True
    if t2f and (F.w3 & t2f):
        return False
    R = recs.get(rec_index(L, F))
    if R is None:
        return False
    if F.quad:
        if not L["hq_cells4"]:
            return False
        return affine or bool(R["hires_rec"])
    if L["hq_tri4_sub"]:
        return affine
    return affine or bool(R["hires_rec"])


def splits(tier, quad):
    return {"far": 1, "nearLQ": 1, "near2": 2, "cells": 4}[tier]


def tri_split(R_tris, rot, t2):
    return [t for t in R_tris if t["rot"] == rot and t["t2"] == t2]


def tri_node(k_corner_a, k_corner_b, t):
    """15-node index on the triangle edge from corner a to corner b at parameter t (quarters).
    Corners: 0 = A = node 0, 1 = B = node 4, 2 = C = node 14."""
    rc = {0: (0, 0), 1: (0, 4), 2: (4, 0)}
    ra, ca = rc[k_corner_a]
    rb, cb = rc[k_corner_b]
    r = round(ra + (rb - ra) * t / 4.0)
    c = round(ca + (cb - ca) * t / 4.0)
    return NT4_RC.index((r, c))


# ---------------------------------------------------------------- sides
def uv_class(ua, ub, mat_a, mat_b, period):
    """UV relation of two sides at the border's end points: matdiff, inconsistent
    (the two end points differ by different offsets), continuous, adjacent1,
    wrap (offset by the period), translated."""
    if mat_a != mat_b:
        return "matdiff"
    dP = (ub[0][0] - ua[0][0], ub[0][1] - ua[0][1])
    dQ = (ub[1][0] - ua[1][0], ub[1][1] - ua[1][1])
    if dP != dQ:
        return "inconsistent"
    if dP == (0, 0):
        return "continuous"
    if sorted((abs(dP[0]), abs(dP[1]))) == [0, 1]:
        return "adjacent1"
    if sorted((abs(dP[0]), abs(dP[1]))) == [0, period]:
        return "wrap"
    return "translated"


def quad_side(E_list, lp, lq, n):
    """Side of the n x n subdivided quad between logical points lp, lq."""
    mx, my = (lp[0] + lq[0]) / 2.0, (lp[1] + lq[1]) / 2.0
    cx, cy = min(int(mx * n), n - 1), min(int(my * n), n - 1)
    E = E_list[cy * n + cx]
    res = []
    for (x, y) in (lp, lq):
        k = round(y * n - cy) * 2 + round(x * n - cx)
        res.append((E["u"][k], E["v"][k]))
    b = box(E["u"], E["v"])
    return (mat_of(E), b, res[0], res[1], ((b[0] + b[1]) / 2.0, (b[2] + b[3]) / 2.0))


def grid_side(E, ka):
    """Side of a grid entry E along its corner pair ka, inward point the box centre."""
    b = box(E["u"], E["v"])
    return (mat_of(E), b, (E["u"][ka[0]], E["v"][ka[0]]), (E["u"][ka[1]], E["v"][ka[1]]),
            ((b[0] + b[1]) / 2.0, (b[2] + b[3]) / 2.0))


def tri_sub_side(subs, na, nb):
    """Side of the split sub-triangle holding nodes na and nb, inward point its third node."""
    for t in subs:
        nodes = [t["a"], t["b"], t["c"]]
        if na in nodes and nb in nodes:
            ia, ib = nodes.index(na), nodes.index(nb)
            ic = 3 - ia - ib
            return ((t["tpx"], t["tpy"], t["bpp"], t["clut"]), box(t["u"], t["v"]),
                    (t["u"][ia], t["v"][ia]), (t["u"][ib], t["v"][ib]), (t["u"][ic], t["v"][ic]))
    return None


def side(L, F, recs, tier, ka, kb, t0, t1):
    """Side of face F along corner ka -> kb between edge parameters t0, t1, at the tier."""
    R = recs.get(rec_index(L, F))
    if R is None:
        return None
    em = entry_map(R)
    if F.quad:
        la, lb = LOGICAL[ka], LOGICAL[kb]
        lp, lq = lerp2(la, lb, t0), lerp2(la, lb, t1)
        if tier in ("far", "nearLQ"):
            return quad_side([em["far" if tier == "far" else "near"]], lp, lq, 1)
        if tier == "near2":
            return quad_side([em["q0"], em["q1"], em["q2"], em["q3"]], lp, lq, 2)
        if "c0" not in em:
            return None
        return quad_side([em[f"c{i}"] for i in range(16)], lp, lq, 4)
    if tier in ("far", "nearLQ"):
        E = em["far" if tier == "far" else "near"]
        trc = TRIROT[F.rot & 3]
        kc = 3 - ka - kb
        uv = lambda k: (E["u"][trc[k]], E["v"][trc[k]])  # noqa: E731
        return (mat_of(E), box(E["u"], E["v"]), uv(ka), uv(kb), uv(kc))
    t2 = 1 if tier == "near2" else 0
    subs = tri_split(R["tris"], F.rot & 3, t2)
    return tri_sub_side(subs, tri_node(ka, kb, t0 * 4), tri_node(ka, kb, t1 * 4))


def axis_side(s):
    """('u'|'v', 'max'|'min'|'mid', c, along0, along1) for a side whose segment lies on
    a constant u or v, else None (a border along no tile axis)."""
    mat, (u0, u1, v0, v1), P, Q, R = s
    if P[0] == Q[0] and P[1] != Q[1]:
        c = P[0]
        pos = "max" if c == u1 else ("min" if c == u0 else "mid")
        return ("u", pos, c, P[1], Q[1])
    if P[1] == Q[1] and P[0] != Q[0]:
        c = P[1]
        pos = "max" if c == v1 else ("min" if c == v0 else "mid")
        return ("v", pos, c, P[0], Q[0])
    return None


# ---------------------------------------------------------------- adjacency
def edge_map(F):
    """World edge (sorted end points) -> [(face index, corner a, corner b)]."""
    emap = collections.defaultdict(list)
    for fi, f in enumerate(F):
        for (a, b) in face_edges(f):
            k = (min(f.pos[a], f.pos[b]), max(f.pos[a], f.pos[b]))
            emap[k].append((fi, a, b))
    return emap


def _gcd3(d):
    """d divided by the gcd of its components, sign made canonical; (0, 0, 0) unchanged."""
    if d == (0, 0, 0):
        return d
    g = math.gcd(math.gcd(abs(d[0]), abs(d[1])), abs(d[2]))
    d = tuple(x // g for x in d)
    for x in d:                       # canonical sign: first nonzero component positive
        if x:
            return d if x > 0 else tuple(-y for y in d)
    return d


def tjunction_edges(emap):
    """Edges that overlap another edge along one line over a positive length (an edge
    with two neighbours along it, or the pieces of such an edge): the set of edge keys.
    Lines are grouped by Pluecker key (unit integer direction, moment d x p), exact on
    integer world coordinates."""
    lines = collections.defaultdict(list)
    for k in emap:
        p, q = k
        d = _gcd3((q[0] - p[0], q[1] - p[1], q[2] - p[2]))
        if d == (0, 0, 0):
            continue
        m = (d[1] * p[2] - d[2] * p[1], d[2] * p[0] - d[0] * p[2], d[0] * p[1] - d[1] * p[0])
        t0 = d[0] * p[0] + d[1] * p[1] + d[2] * p[2]
        t1 = d[0] * q[0] + d[1] * q[1] + d[2] * q[2]
        lines[(d, m)].append((min(t0, t1), max(t0, t1), k))
    out = set()
    for segs in lines.values():
        if len(segs) < 2:
            continue
        segs.sort()
        hi, hik = segs[0][1], segs[0][2]
        for a, b, k in segs[1:]:
            if a < hi:                  # overlaps the furthest-reaching earlier segment
                out.add(k)
                out.add(hik)
            if b > hi:
                hi, hik = b, k
    return out


class Border:
    """One border segment; fa, fb are faces (fb None for kind single and multi)."""
    __slots__ = ("tier", "kind", "cls", "uc", "sA", "sB", "fa", "fb", "seg", "nseg", "ekey", "tj")

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))


def face_class(L, A, B, a0, a1, b0, b1):
    """sameRecSameOri, sameRecOtherOri or otherRec for faces A, B sharing corners
    a0-a1 of A and b0-b1 of B (b oriented to start at A's a0)."""
    sameRec = rec_index(L, A) == rec_index(L, B)
    dP = tuple(x - y for x, y in zip(logical(B, b0), logical(A, a0)))
    dQ = tuple(x - y for x, y in zip(logical(B, b1), logical(A, a1)))
    sameOri = dP == dQ and sorted(map(abs, dP)) == [0, 1]
    return "sameRecSameOri" if (sameRec and sameOri) else ("sameRecOtherOri" if sameRec else "otherRec")


class Level:
    """A level's faces, records, edge map and T-junction set, built once."""

    def __init__(self, L, game):
        self.L, self.game = L, game
        self.recs = {R["n"]: R for R in L["records"]}
        self.F = faces_of(L, game)
        self.emap = edge_map(self.F)
        self.tj = tjunction_edges(self.emap)


def walk(lv, tier, affine, single=False, sametile=True):
    """Yield every Border of the level at the tier. Face borders whose side has no
    UVs at the tier carry sA or sB None. single: also edges of one face, of three or
    more faces and of zero length (kind single / multi / degenerate, sB None); sametile: include split
    sub-triangle pairs on one tile (class tri*-sub-sametile)."""
    L, recs, F = lv.L, lv.recs, lv.F
    period = PERIOD[tier]
    for k, lst in lv.emap.items():
        if len(lst) == 2 and lst[0][0] == lst[1][0]:
            # one face holding the edge twice (a collapsed triangle)
            if single and eligible(L, F[lst[0][0]], tier, recs, affine):
                yield Border(tier=tier, kind="degenerate", cls=None, uc=None, sA=None, sB=None, fa=F[lst[0][0]],
                             fb=None, seg=0, nseg=1, ekey=k, tj=k in lv.tj)
            continue
        if len(lst) != 2:
            if not single:
                continue
            for (fa, a0, a1) in lst:
                A = F[fa]
                if not eligible(L, A, tier, recs, affine):
                    continue
                n = splits(tier, A.quad)
                for s in range(n):
                    kind = "degenerate" if k[0] == k[1] else ("single" if len(lst) == 1 else "multi")
                    yield Border(tier=tier, kind=kind, cls=None, uc=None,
                                 sA=side(L, A, recs, tier, a0, a1, s / n, (s + 1) / n), sB=None, fa=A, fb=None,
                                 seg=s, nseg=n, ekey=k, tj=k in lv.tj)
            continue
        (fa, a0, a1), (fb, b0, b1) = lst
        A, B = F[fa], F[fb]
        if not (eligible(L, A, tier, recs, affine) and eligible(L, B, tier, recs, affine)):
            continue
        if A.pos[a0] != B.pos[b0]:
            b0, b1 = b1, b0
        cls = face_class(L, A, B, a0, a1, b0, b1)
        n = splits(tier, A.quad)
        for s in range(n):
            t0, t1 = s / n, (s + 1) / n
            sA = side(L, A, recs, tier, a0, a1, t0, t1)
            sB = side(L, B, recs, tier, b0, b1, t0, t1)
            uc = None
            if sA is not None and sB is not None:
                per = period
                if tier == "cells":
                    per = 31 if recs[rec_index(L, A)]["hires_rec"] else 15
                uc = uv_class([sA[2], sA[3]], [sB[2], sB[3]], sA[0], sB[0], per)
            yield Border(tier=tier, kind="face", cls=cls, uc=uc, sA=sA, sB=sB, fa=A, fb=B,
                         seg=s, nseg=n, ekey=k, tj=k in lv.tj)
    if tier in ("far", "nearLQ"):
        return
    for f in F:
        if not eligible(L, f, tier, recs, affine):
            continue
        R = recs.get(rec_index(L, f))
        em = entry_map(R)
        if f.quad:
            n = 2 if tier == "near2" else 4
            ents = [em["q0"], em["q1"], em["q2"], em["q3"]] if n == 2 else [em[f"c{i}"] for i in range(16)]
            for r in range(n):
                for c in range(n):
                    for (dr, dc) in ((0, 1), (1, 0)):
                        r2, c2 = r + dr, c + dc
                        if r2 >= n or c2 >= n:
                            continue
                        EA, EB = ents[r * n + c], ents[r2 * n + c2]
                        ka, kb = ((1, 3), (0, 2)) if dc == 1 else ((2, 3), (0, 1))
                        sA, sB = grid_side(EA, ka), grid_side(EB, kb)
                        if n == 2:
                            kind, per = "quadrant", 31
                        else:
                            crossq = (r >> 1) != (r2 >> 1) or (c >> 1) != (c2 >> 1)
                            kind = ("cell32" if R["hires_rec"] else "cellQ") + ("-xquad" if crossq else "")
                            per = 31 if R["hires_rec"] else 15
                        uc = uv_class([sA[2], sA[3]], [sB[2], sB[3]], sA[0], sB[0], per)
                        yield Border(tier=tier, kind="inside", cls=kind, uc=uc, sA=sA, sB=sB, fa=f, fb=f,
                                     seg=0, nseg=1, ekey=None, tj=False)
        else:
            t2 = 1 if tier == "near2" else 0
            subs = tri_split(R["tris"], f.rot & 3, t2)
            for i in range(len(subs)):
                for j in range(i + 1, len(subs)):
                    A, B = subs[i], subs[j]
                    same_tile = A["eoff"] == B["eoff"]
                    if same_tile and not sametile:
                        continue
                    na, nb = [A["a"], A["b"], A["c"]], [B["a"], B["b"], B["c"]]
                    sh = [x for x in na if x in nb]
                    if len(sh) != 2:
                        continue
                    sA = tri_sub_side([A], sh[0], sh[1])
                    sB = tri_sub_side([B], sh[0], sh[1])
                    kind = ("tri2-sub" if t2 else "tri4-sub") + ("-sametile" if same_tile else "-xtile")
                    uc = uv_class([sA[2], sA[3]], [sB[2], sB[3]], sA[0], sB[0], 31 if t2 else 15)
                    yield Border(tier=tier, kind="inside", cls=kind, uc=uc, sA=sA, sB=sB, fa=f, fb=f,
                                 seg=0, nseg=1, ekey=None, tj=False)
