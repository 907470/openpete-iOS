#!/usr/bin/env python3
"""Terrain record walk and border walk over the census dumps of one game.

Usage: terrain_census.py <dump_dir> <out_dir> [--handcheck]

Reads every terrain-*.json under <dump_dir> (one per level load the census
build wrote; identical content is counted once), writes
<out_dir>/terrain-records.json and <out_dir>/terrain-borders.json and prints
the summary tables. Removes its outputs before the run and refuses to report
on a zero count.
"""
import collections
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from borderwalk import (box, faces_of, load_levels, logical, face_edges, rec_index,  # noqa: E402,F401
                        entry_map, uv_class, mat_of, tri_split, tri_node, lerp2, eligible, splits,
                        TRIROT, LOGICAL, NT4_RC)
import borderwalk as bw  # noqa: E402


def dihedral(u, v):
    """Name the map from logical corners [TL,TR,BL,BR] to the tile's UV box corners."""
    u0, u1, v0, v1 = box(u, v)
    corners = set(zip(u, v))
    if corners != {(u0, v0), (u1, v0), (u0, v1), (u1, v1)} or u0 == u1 or v0 == v1:
        return "nonrect"
    m = []
    for k in range(4):
        m.append((0 if u[k] == u0 else 1, 0 if v[k] == v0 else 1))
    names = {
        ((0, 0), (1, 0), (0, 1), (1, 1)): "id",
        ((1, 0), (0, 0), (1, 1), (0, 1)): "flipU",
        ((0, 1), (1, 1), (0, 0), (1, 0)): "flipV",
        ((1, 1), (0, 1), (1, 0), (0, 0)): "rot180",
        ((0, 0), (0, 1), (1, 0), (1, 1)): "transpose",
        ((1, 0), (1, 1), (0, 0), (0, 1)): "rot90",
        ((0, 1), (0, 0), (1, 1), (1, 0)): "rot270",
        ((1, 1), (1, 0), (0, 1), (0, 0)): "antitranspose",
    }
    return names.get(tuple(m), "other")


def lq_base(acc):
    return (acc & 0x7F) >> 2


def hq_base(acc, r):
    return (((acc & 0x7F) >> 1) + 16 * r) & 0x3F


def entry_row(k):
    """Scroll row code of an entry: None for the LQ halves (TSV_LQ), else the HQ row."""
    if k in ("far", "near"):
        return None
    if k[0] == "q":
        return (int(k[1]) >> 1) * 2
    if k[0] == "c":
        return int(k[1:]) >> 2
    return None


# ---------------------------------------------------------------- record walk
def record_walk(levels, game):
    T = collections.Counter()
    spans = collections.Counter()
    orient = collections.Counter()
    origin = collections.Counter()
    origin_scrolled = collections.Counter()
    flat = collections.Counter()
    tri_spans = collections.Counter()
    tri_flat = collections.Counter()
    cell_kind = collections.Counter()
    scroll_recs = 0
    scroll_after = collections.Counter()
    lq_ori = collections.Counter()
    nrec = 0
    for L in levels:
        acc_seen = L.get("_acc_seen", {})
        for R in L["records"]:
            nrec += 1
            sc = R["scroll"]
            if sc:
                scroll_recs += 1
            for E in R["entries"]:
                k = E["k"]
                cls = k if k in ("far", "near") else ("quad" if k[0] == "q" else "cell")
                if cls == "cell":
                    cls = "cell32" if E["hires"] else ("cellQ" if E["quarter"] else "cell16-other")
                    cell_kind[cls] += 1
                if k == "far":
                    lq_ori[E.get("u_ori", 0) != 0] += 1
                u, v = E["u"], E["v"]
                a, b, c, d = box(u, v)
                su, sv = b - a, d - c
                T[cls] += 1
                spans[(cls, su, sv)] += 1
                if su == 0 or sv == 0:
                    flat[cls] += 1
                orient[(cls, dihedral(u, v))] += 1
                origin[(cls, a % 32 == 0, c % 32 == 0)] += 1
                if sc:
                    row = entry_row(k)
                    base_now = lq_base(R["acc"]) if row is None else hq_base(R["acc"], row)
                    unb = (c - base_now) & 0xFF
                    origin_scrolled[(cls, "unbased", a % 32 == 0, unb % 32 == 0)] += 1
                    accs = acc_seen.get(str(R["n"]), [R["acc"]])
                    res = set()
                    for ac in accs:
                        bb = lq_base(ac) if row is None else hq_base(ac, row)
                        res.add((unb + bb) % 32)
                    scroll_after[(cls, len(res), 0 in res, len(accs))] += 1
            for t in R["tris"]:
                u, v = t["u"], t["v"]
                a, b, c, d = box(u, v)
                key = "tri2" if t["t2"] else "tri4"
                tri_spans[(key, b - a, d - c)] += 1
                if b == a or c == d:
                    tri_flat[key] += 1
                T[key] += 1
                origin[(key, a % 16 == 0, c % 16 == 0)] += 1
    return dict(records=nrec, entries=T, spans=spans, orient=orient, origin=origin,
                origin_scrolled=origin_scrolled, scroll_after=scroll_after, flat=flat,
                tri_spans=tri_spans, tri_flat=tri_flat, cell_kind=cell_kind,
                scroll_records=scroll_recs, lq_ori=lq_ori)


# ---------------------------------------------------------------- border walk
def border_walk(L, game, affine, detail=None):
    """Border counts of one level at every tier: keys (tier, face|inside, class, uv class),
    (tier, face, class, nouv) for a face border with a side lacking UVs, and the edge
    counts (edges, shared2 | nonmanifold | single)."""
    lv = bw.Level(L, game)
    out = collections.Counter()
    vals = [len(v) for v in lv.emap.values()]
    out[("edges", "shared2")] = sum(1 for n in vals if n == 2)
    out[("edges", "nonmanifold")] = sum(1 for n in vals if n > 2)
    out[("edges", "single")] = sum(1 for n in vals if n == 1)
    for tier in bw.TIERS:
        for b in bw.walk(lv, tier, affine):
            if b.kind == "face" and (b.sA is None or b.sB is None):
                out[(tier, "face", b.cls, "nouv")] += 1
                continue
            out[(tier, b.kind, b.cls, b.uc)] += 1
            if detail is not None and b.kind == "face" and detail[0] == b.fa.sec and len(detail[1]) < 400:
                detail[1].append((tier, b.fa.sec, b.fa.idx, b.fb.sec, b.fb.idx, b.cls, b.uc, b.sA, b.sB))
    return out, len(lv.F)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 64
    d, o = sys.argv[1], sys.argv[2]
    os.makedirs(o, exist_ok=True)
    outs = [os.path.join(o, "terrain-records.json"), os.path.join(o, "terrain-borders.json")]
    for p in outs:
        if os.path.exists(p):
            os.remove(p)
    levels = load_levels(d)
    if not levels:
        print("terrain_census: REFUSED (zero levels)")
        return 1
    game = os.path.basename(os.path.normpath(d))
    # Scroll accumulators observed per level (scroll-*.json beside the terrain dump).
    for L in levels:
        sf = L["_file"].replace("terrain-", "scroll-")
        if os.path.exists(sf):
            try:
                L["_acc_seen"] = json.load(open(sf))["tiles"]
            except Exception:
                pass
    rw = record_walk(levels, game)
    if rw["records"] == 0:
        print("terrain_census: REFUSED (zero records)")
        return 1
    tot = collections.Counter()
    per_level = {}
    for affine in (False, True):
        for L in levels:
            c, nf = border_walk(L, game, affine)
            per_level[(L["level"], L["sig"], affine)] = (nf, c)
            for k, v in c.items():
                tot[(affine,) + k] += v
    if sum(v for k, v in tot.items() if k[1] != "edges") == 0:
        print("terrain_census: REFUSED (zero borders)")
        return 1

    def ser(c):
        return {("|".join(map(str, k)) if isinstance(k, tuple) else str(k)): v
                for k, v in sorted(c.items(), key=lambda kv: str(kv[0]))}
    json.dump({"levels": [(L["level"], L["sig"], L["texCnt"], len(L["sectors"])) for L in levels],
               **{k: ser(v) if isinstance(v, collections.Counter) else v for k, v in rw.items()}},
              open(outs[0], "w"), indent=1)
    json.dump({"total": ser(tot),
               "per_level": {f"{k[0]}-{k[1]}-{'affine' if k[2] else 'persp'}": {"faces": v[0], **ser(v[1])}
                             for k, v in per_level.items()}},
              open(outs[1], "w"), indent=1)
    for p in outs:
        assert os.path.exists(p), p
    print(f"levels {len(levels)} records {rw['records']} scroll-records {rw['scroll_records']}")
    for k in ("entries", "flat", "cell_kind", "lq_ori", "tri_flat"):
        print(k, dict(rw[k]))
    print("spans", dict(rw["spans"].most_common(30)))
    print("tri_spans", dict(rw["tri_spans"].most_common(20)))
    print("orient", dict(rw["orient"]))
    print("origin", dict(rw["origin"]))
    print("origin_scrolled", dict(rw["origin_scrolled"]))
    print("scroll_after", dict(rw["scroll_after"]))
    for k, v in sorted(tot.items(), key=lambda kv: str(kv[0])):
        print("border", k, v)
    return 0


if __name__ == "__main__":
    sys.exit(main())
