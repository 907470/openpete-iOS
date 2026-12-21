#!/usr/bin/env python3
"""calib.py <game> <cls> <census_attract_dir> <dump>...

Calibrates the runtime continuity mask (native_render.c tf_mask_build, dumped by
tf_dump) against model_census.py's edge classes for one moby class.

Census side: every block of class <cls> in the census dumps; its textured
faces become drawn triangles (a quad as (0,1,2) + (1,3,2), as the census
draws it), with mesh edges classified by model_census.uv_class.
Runtime side: in each dump, the textured moby triangles grouped by moby
identity (mid, else mordinal); a group matches a block when its multiset
of (page, depth, sorted UV triple) is a sub-multiset of the block's (the
CLUT is left out: the game recolours some models, gems among them, by
CLUT at draw time). Vertices
are identified by exact (sx, sy, view-Z). Each runtime edge shared by two
drawn triangles is classified with the same rule, and compared with the
mask bits the renderer computed for both sides.
"""
import collections
import csv
import glob
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import model_census as mc  # noqa: E402


def census_blocks(d, cls, game):
    out = []
    for fn in sorted(glob.glob(os.path.join(d, "models-*.json"))):
        j = json.load(open(fn))
        for b in j["blocks"]:
            if b["cls"] != cls:
                continue
            tris = collections.Counter()
            for f in b["faces"]:
                if not f[5]:
                    continue
                quad = mc.topo(f, game)
                mat = (f[6], f[7], f[10])
                u, v = f[11:15], f[15:19]
                for t in ([(0, 1, 2), (1, 3, 2)] if quad else [(0, 1, 2)]):
                    tris[(mat, tuple(sorted((u[k], v[k]) for k in t)))] += 1
            C = collections.Counter()
            mc.analyse_block(b, game, C)
            ec = {k[2]: n for k, n in C.items() if k[1] == "edge"}
            out.append((fn, b["fb"], tris, ec))
    return out


def runtime_groups(path):
    rows = list(csv.DictReader(open(path), delimiter="\t"))
    g = collections.defaultdict(list)
    for r in rows:
        if int(r["cat"]) not in (1, 3, 13):
            continue
        key = int(r["mid"]) or -int(r["mord"])
        g[key].append(r)
    return g


def rt_sig(rows):
    c = collections.Counter()
    for r in rows:
        mat = (int(r["tpx"]), int(r["tpy"]), int(r["bpp"]))
        uv = tuple(sorted((int(float(r[f"u{k}"])), int(float(r[f"v{k}"]))) for k in range(3)))
        c[(mat, uv)] += 1
    return c


def rt_edges(rows):
    """Per runtime edge (sorted vertex-position pair): incident (row, edge no)."""
    E = collections.defaultdict(list)
    for i, r in enumerate(rows):
        P = [(r[f"sx{k}"], r[f"sy{k}"], r[f"z{k}"]) for k in range(3)]
        for e in range(3):
            a, b = P[e], P[(e + 1) % 3]
            if a == b:
                continue
            E[tuple(sorted((a, b)))].append((i, e))
    return E


def uv_at(r, k):
    return (int(float(r[f"u{k}"])), int(float(r[f"v{k}"])))


def main():
    game, cls, cdir = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    blocks = census_blocks(cdir, cls, game)
    if not blocks:
        print("calib: no census block of class", cls)
        return 1
    tot = collections.Counter()
    matched = 0
    for dp in sys.argv[4:]:
        for gid, rows in runtime_groups(dp).items():
            sig = rt_sig(rows)
            hit = [b for b in blocks if not (sig - b[2])]
            if not hit:
                continue
            matched += 1
            E = rt_edges(rows)
            C = collections.Counter()
            for key, inc in E.items():
                if len(inc) == 1:
                    C["rt-boundary"] += 1
                    i, e = inc[0]
                    C["mask-set-on-boundary"] += (int(rows[i]["mask"]) >> e) & 1
                    continue
                if len(inc) > 2:
                    C["rt-nonmanifold"] += 1
                    continue
                (i, e), (j, f) = inc
                ri, rj = rows[i], rows[j]
                mi = (ri["tpx"], ri["tpy"], ri["cx"], ri["cy"], ri["bpp"])
                mj = (rj["tpx"], rj["tpy"], rj["cx"], rj["cy"], rj["bpp"])
                # orient both to the key's endpoint order
                def oriented(r, e, key):
                    pa = (r[f"sx{e}"], r[f"sy{e}"], r[f"z{e}"])
                    ua, ub = uv_at(r, e), uv_at(r, (e + 1) % 3)
                    return [ua, ub] if pa == key[0] else [ub, ua]
                cl = mc.uv_class(oriented(ri, e, key), oriented(rj, f, key), mi, mj)
                C["rt-" + cl] += 1
                bi = (int(ri["mask"]) >> e) & 1
                bj = (int(rj["mask"]) >> f) & 1
                want = 1 if cl == "continuous" else 0
                C["mask-agree" if (bi == want and bj == want) else "mask-DISAGREE"] += 1
            print(os.path.basename(dp), "group", gid, "tris", len(rows), "census-blocks", len(hit),
                  "census-edges", dict(hit[0][3]), "runtime", dict(C))
            tot.update(C)
    print("matched groups", matched, "total", dict(tot))
    return 0 if matched else 1


if __name__ == "__main__":
    sys.exit(main())
