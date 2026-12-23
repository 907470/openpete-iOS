#!/usr/bin/env python3
"""Model walk over the census dumps of one game: UV continuity per shared mesh
edge, triangle UV boxes that overlap texels another face draws, flat axes.

Usage: model_census.py <dump_dir> <game> <out_dir> [--show FB]

<game> picks the face topology: spyro-1 (a fresh face with a fourth vertex
distinct from the other three is a quad, every other face a triangle) or
spyro-2 / spyro-3 (a face with i2 == i3 is a triangle, else a quad). A quad is
drawn as (v0, v1, v2) + (v1, v3, v2); its mesh edges are v0-v1, v1-v3, v3-v2,
v2-v0. Faceblocks are counted once per distinct content. Removes its output
before the run and refuses to report on zero faces.
"""
import collections
import glob
import hashlib
import json
import os
import sys

import numpy as np


def load_blocks(d, want_align=0):
    blocks, seen, levels = [], {}, 0
    meta = collections.Counter()
    for fn in sorted(glob.glob(os.path.join(d, "**", "models-*.json"), recursive=True)):
        try:
            j = json.load(open(fn))
        except json.JSONDecodeError as e:
            print(f"model_census: {fn}: bad JSON ({e})", file=sys.stderr)
            continue
        levels += 1
        meta["animated_models"] += j["animated_models"]
        meta["simple_models"] += j["simple_models"]
        meta["bad_models"] += j["bad_models"]
        for b in j["blocks"]:
            meta["blocks_raw"] += 1
            if b["align"] != want_align and b["kind"] != "simple":
                meta["blocks_misaligned"] += 1
            h = hashlib.sha1(json.dumps(b["faces"]).encode()).hexdigest()
            if h in seen:
                continue
            seen[h] = 1
            b["_level"] = j["level"]
            blocks.append(b)
    return blocks, levels, meta


def topo(f, game):
    i0, i1, i2, i3, fresh = f[0], f[1], f[2], f[3], f[4]
    if game == "spyro-1":
        quad = fresh and i3 not in (i0, i1, i2)
    else:
        quad = i2 != i3
    return quad


def tri_texels(p, flat_ok=True):
    """Drawn-texel mask of one UV triangle over its bounding box: texel (x, y)
    is drawn when the open unit square [x, x+1] x [y, y+1] meets the triangle
    interior with positive area. Returns (x0, y0, mask) or None for zero area."""
    (ax, ay), (bx, by), (cx, cy) = p
    area2 = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
    if area2 == 0:
        return None
    x0, x1 = min(ax, bx, cx), max(ax, bx, cx)
    y0, y1 = min(ay, by, cy), max(ay, by, cy)
    xs = np.arange(x0, x1)
    ys = np.arange(y0, y1)
    if len(xs) == 0 or len(ys) == 0:
        return None
    X, Y = np.meshgrid(xs, ys)
    ok = np.ones(X.shape, dtype=bool)
    s = 1 if area2 > 0 else -1
    for (px, py), (qx, qy) in (((ax, ay), (bx, by)), ((bx, by), (cx, cy)), ((cx, cy), (ax, ay))):
        # inward normal of edge p->q
        nx, ny = -(qy - py) * s, (qx - px) * s
        off = nx * px + ny * py
        # max projection of the square's corners on n
        mx = nx * X + np.maximum(0, nx) + ny * Y + np.maximum(0, ny)
        ok &= mx > off
    return x0, y0, ok


def uv_class(ua, ub, ma, mb):
    if ma != mb:
        return "matdiff"
    dP = (ub[0][0] - ua[0][0], ub[0][1] - ua[0][1])
    dQ = (ub[1][0] - ua[1][0], ub[1][1] - ua[1][1])
    if dP != dQ:
        return "inconsistent"
    if dP == (0, 0):
        return "continuous"
    if sorted((abs(dP[0]), abs(dP[1]))) == [0, 1]:
        return "adjacent1"
    return "translated"


def analyse_block(b, game, C, show=False):
    faces = b["faces"]
    kind = b["kind"]
    if game == "spyro-1" and b["cls"] == 0:
        kind = "spyro"
    edges = collections.defaultdict(list)
    tris = []   # (face index, uv triangle, page key)
    pages = collections.defaultdict(lambda: np.zeros((256, 256), dtype=np.int32))
    own = []
    for fi, f in enumerate(faces):
        tex = f[5]
        quad = topo(f, game)
        C[(kind, "faces", "quad" if quad else "tri", "tex" if tex else "untex")] += 1
        if not tex:
            continue
        mat = (f[6], f[7], f[8], f[9], f[10])
        page = (f[6], f[7], f[10])
        u = f[11:15]
        v = f[15:19]
        idx = f[0:4]
        corners = [0, 1, 2, 3] if quad else [0, 1, 2]
        us = [u[k] for k in corners]
        vs = [v[k] for k in corners]
        su, sv = max(us) - min(us), max(vs) - min(vs)
        C[(kind, "span", "quad" if quad else "tri", su, sv)] += 1
        if su == 0 or sv == 0:
            C[(kind, "flat", "quad" if quad else "tri")] += 1
        if quad:
            ed = [(0, 1), (1, 3), (3, 2), (2, 0)]
            tt = [(0, 1, 2), (1, 3, 2)]
        else:
            ed = [(0, 1), (1, 2), (2, 0)]
            tt = [(0, 1, 2)]
        for a, c in ed:
            ia, ic = idx[a], idx[c]
            if ia == ic:
                continue
            key = (min(ia, ic), max(ia, ic))
            uva, uvc = (u[a], v[a]), (u[c], v[c])
            edges[key].append((fi, ia, uva, ic, uvc, mat))
        m = np.zeros((256, 256), dtype=bool)
        for t in tt:
            p = [(u[k], v[k]) for k in t]
            r = tri_texels(p)
            tris.append((fi, quad, p, page))
            if r is None:
                continue
            x0, y0, ok = r
            sub = m[y0:y0 + ok.shape[0], x0:x0 + ok.shape[1]]
            sub |= ok[:sub.shape[0], :sub.shape[1]]
        own.append((fi, page, m))
        pages[page] += m
    # untextured faces still form edges with textured ones
    for fi, f in enumerate(faces):
        if f[5]:
            continue
        quad = topo(f, game)
        idx = f[0:4]
        ed = [(0, 1), (1, 3), (3, 2), (2, 0)] if quad else [(0, 1), (1, 2), (2, 0)]
        for a, c in ed:
            ia, ic = idx[a], idx[c]
            if ia == ic:
                continue
            edges[(min(ia, ic), max(ia, ic))].append((fi, ia, None, ic, None, None))
    for key, lst in edges.items():
        texd = [e for e in lst if e[5] is not None]
        if len(lst) == 1:
            C[(kind, "edge", "boundary")] += 1
            continue
        if len(lst) > 2:
            C[(kind, "edge", "nonmanifold")] += 1
            continue
        if len(texd) < 2:
            C[(kind, "edge", "untextured-side")] += 1
            continue
        A, B = texd
        # orient both to (key[0], key[1])
        def uv_at(e, vert):
            return e[2] if e[1] == vert else e[4]
        ua = [uv_at(A, key[0]), uv_at(A, key[1])]
        ub = [uv_at(B, key[0]), uv_at(B, key[1])]
        cl = uv_class(ua, ub, A[5], B[5])
        C[(kind, "edge", cl)] += 1
        if show:
            print("edge", key, A[0], B[0], ua, ub, A[5] == B[5], cl)
    # overlap: per drawn triangle, its box (min..max-1 per axis, min alone on a flat axis)
    ownmap = {fi: (page, m) for fi, page, m in own}
    for fi, quad, p, page in tris:
        us = [q[0] for q in p]
        vs = [q[1] for q in p]
        x0, x1 = min(us), max(us)
        y0, y1 = min(vs), max(vs)
        xe = x1 if x1 > x0 else x0 + 1
        ye = y1 if y1 > y0 else y0 + 1
        _, m = ownmap[fi]
        boxm = np.zeros((256, 256), dtype=bool)
        boxm[y0:ye, x0:xe] = True
        foreign = boxm & ~m
        cls = "quadhalf" if quad else "tri"
        C[(kind, "box", cls, "total")] += 1
        if foreign.any():
            C[(kind, "box", cls, "box-exceeds-own")] += 1
            others = pages[page] - m.astype(np.int32)
            hit = foreign & (others > 0)
            if hit.any():
                C[(kind, "box", cls, "overlaps-other-face")] += 1
                C[(kind, "box", cls, "overlap-texels")] += int(hit.sum())
    if any(f[5] for f in faces):
        C[(kind, "blocks", "textured")] += 1


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 64
    d, game, o = sys.argv[1], sys.argv[2], sys.argv[3]
    show = sys.argv[5] if len(sys.argv) > 5 and sys.argv[4] == "--show" else None
    os.makedirs(o, exist_ok=True)
    out = os.path.join(o, "model-census.json")
    if os.path.exists(out):
        os.remove(out)
    blocks, levels, meta = load_blocks(d, 1 if game == "spyro-1" else 0)
    C = collections.Counter()
    for b in blocks:
        if show is not None and str(b["fb"]) != show:
            continue
        analyse_block(b, game, C, show is not None)
    nf = sum(v for k, v in C.items() if k[1] == "faces")
    if nf == 0:
        print("model_census: REFUSED (zero faces)")
        return 1
    json.dump({"levels": levels, "unique_blocks": len(blocks), **dict(meta),
               "counts": {"|".join(map(str, k)): v for k, v in sorted(C.items(), key=lambda kv: str(kv[0]))}},
              open(out, "w"), indent=1)
    assert os.path.exists(out)
    print(f"levels {levels} unique blocks {len(blocks)} meta {dict(meta)}")
    for k, v in sorted(C.items(), key=lambda kv: str(kv[0])):
        if k[1] == "span":
            continue
        print(k, v)
    for kind in ("moby", "simple", "spyro"):
        sp = collections.Counter()
        for k, v in C.items():
            if k[0] == kind and k[1] == "span":
                for s in k[3:5]:
                    sp[s] += v
        print(kind, "span histogram (per axis, top 24):", sp.most_common(24))
    return 0


if __name__ == "__main__":
    sys.exit(main())
