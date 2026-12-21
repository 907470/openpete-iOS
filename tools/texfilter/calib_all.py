#!/usr/bin/env python3
"""calib_all.py <game> <census_attract_dir> <dump>...

Population calibration of the runtime continuity mask: every runtime moby
group (textured triangles of one mid / mordinal in one dump) whose
(page, depth, sorted UV triple) multiset equals a census block's exactly
(every textured face drawn). For each such group the runtime edge classes
(vertices by exact screen position and view-Z, model_census.uv_class on
the two sides) are compared with the census block's mesh-edge classes;
the runtime count of continuous edges is reduced by the block's textured
quads (the quad diagonal, a runtime edge the census does not count). The
mask bits on both sides of every runtime shared edge are compared with
the class. Prints per-class totals and the disagreements.
"""
import collections
import glob
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import model_census as mc  # noqa: E402
import calib  # noqa: E402


def blocks(d, game):
    idx = collections.defaultdict(list)
    for fn in sorted(glob.glob(os.path.join(d, "models-*.json"))):
        for b in json.load(open(fn))["blocks"]:
            tris = collections.Counter()
            nq = 0
            for f in b["faces"]:
                if not f[5]:
                    continue
                quad = mc.topo(f, game)
                nq += quad
                u, v = f[11:15], f[15:19]
                for t in ([(0, 1, 2), (1, 3, 2)] if quad else [(0, 1, 2)]):
                    tris[((f[6], f[7], f[10]), tuple(sorted((u[k], v[k]) for k in t)))] += 1
            if not tris:
                continue
            C = collections.Counter()
            mc.analyse_block(b, game, C)
            ec = collections.Counter({k[2]: n for k, n in C.items() if k[1] == "edge"})
            idx[tuple(sorted(tris.items()))].append((b["cls"], nq, ec))
    return idx


def main():
    game, cdir = sys.argv[1], sys.argv[2]
    idx = blocks(cdir, game)
    agree = disagree = 0
    groups = 0
    classes = collections.Counter()
    rows_out = []
    tot_mok = [0, 0]
    ctot = collections.Counter()
    for dp in sys.argv[3:]:
        for gid, rows in calib.runtime_groups(dp).items():
            sig = tuple(sorted(calib.rt_sig(rows).items()))
            cand = idx.get(sig)
            if not cand:
                continue
            cls, nq, ec = cand[0]
            E = calib.rt_edges(rows)
            R = collections.Counter()
            mok = mbad = 0
            for key, inc in E.items():
                if len(inc) == 1:
                    R["boundary"] += 1
                    continue
                if len(inc) > 2:
                    R["nonmanifold"] += 1
                    continue
                (i, e), (j, f) = inc
                ri, rj = rows[i], rows[j]

                def orient(r, e):
                    pa = (r[f"sx{e}"], r[f"sy{e}"], r[f"z{e}"])
                    ua, ub = calib.uv_at(r, e), calib.uv_at(r, (e + 1) % 3)
                    return [ua, ub] if pa == key[0] else [ub, ua]
                mi = (ri["tpx"], ri["tpy"], ri["cx"], ri["cy"], ri["bpp"])
                mj = (rj["tpx"], rj["tpy"], rj["cx"], rj["cy"], rj["bpp"])
                cl = mc.uv_class(orient(ri, e), orient(rj, f), mi, mj)
                R[cl] += 1
                want = 1 if cl == "continuous" else 0
                if ((int(ri["mask"]) >> e) & 1) == want and ((int(rj["mask"]) >> f) & 1) == want:
                    mok += 1
                else:
                    mbad += 1
            R["continuous"] -= nq
            # Census boundary and nonmanifold edges count untextured faces'
            # edges too; a census nonmanifold edge (3+ faces, any textured)
            # can be a two-sided textured edge at runtime. Agreement: each
            # textured class's runtime count lies between the census count
            # and the census count plus the census nonmanifold count, with
            # the excesses summing to at most that.
            census_shared = dict(ec)
            nm = ec.get("nonmanifold", 0)
            ex = 0
            same = R.get("nonmanifold", 0) <= nm
            for k in ("continuous", "inconsistent", "translated", "matdiff", "adjacent1"):
                d = R.get(k, 0) - ec.get(k, 0)
                same &= d >= 0
                ex += max(d, 0)
            same &= ex <= nm
            tot_mok[0] += mok
            tot_mok[1] += mbad
            for k in ("continuous", "inconsistent", "translated", "matdiff", "adjacent1"):
                ctot[k] += R.get(k, 0)
            groups += 1
            classes[cls] += 1
            agree += same
            disagree += not same
            if not same or mbad:
                rows_out.append((os.path.basename(dp), gid, cls, dict(census_shared), dict(R), mbad))
            rows_out_ok = (mok, mbad)
    print(f"{game}: exact-signature groups {groups} over {len(classes)} classes; "
          f"edge classes agree {agree}, differ {disagree}; runtime shared-edge classes {dict(ctot)} "
          f"(continuous less quad diagonals); mask matches the class on {tot_mok[0]} shared edges, "
          f"not on {tot_mok[1]}")
    for r in rows_out[:20]:
        print("  differs:", r)
    return 0 if groups else 1


if __name__ == "__main__":
    sys.exit(main())
