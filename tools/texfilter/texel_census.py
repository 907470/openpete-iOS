#!/usr/bin/env python3
"""Texel-space census of terrain texture borders over the census dumps of one game.

Usage: texel_census.py <dump_dir> <out_dir>

Reads every terrain-*.json under <dump_dir> with its vram-*.bin (the VRAM
model at the record dump), vramlate-*.bin (the same ~510 canonical builds
later), calib-*.bin (the C decoder's 32x32 RGBA of every record's far and q0
entry) and scroll-*.json. Walks the same borders terrain_census.py walks
(perspective eligibility), decodes both sides' edge texels through page,
CLUT (ladder row 0, the record's own CLUT) and bit depth, and writes
<out_dir>/texel-*.txt and texel-summary.json. Removes its outputs first,
asserts them after, refuses a zero count. Levels are merged in load order, so every
listing is independent of TEXEL_JOBS.
"""
import collections
import json
import multiprocessing
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import borderwalk as bw  # noqa: E402
import terrain_census as tc  # noqa: E402
from borderwalk import axis_side, side, quad_side, tri_sub_side  # noqa: E402,F401
from borderwalk import box as ebox  # noqa: E402
from bordersteps import Acc, border_pairs, edge_values  # noqa: E402,F401
from texdecode import VW, VH, Tile, load_vram, maxch, rgb, words  # noqa: E402,F401


CLASS_ORDER = ["quadrant", "cell32", "cellQ", "cell32-xquad", "cellQ-xquad", "tri2-sub-xtile", "tri4-sub-xtile",
               "face-sameRecSameOri", "face-sameRecOtherOri", "face-otherRec"]


def level_borders(L, game):
    """Yield (tier, class, uvclass, sideA, sideB) for every border of the level with UVs on
    both sides at tiers far, nearLQ, near2, cells (perspective) and cellsA (affine);
    split sub-triangle pairs on one tile are left out."""
    lv = bw.Level(L, game)
    for tname, tier, affine in (("far", "far", False), ("nearLQ", "nearLQ", False), ("near2", "near2", False),
                                ("cells", "cells", False), ("cellsA", "cells", True)):
        for b in bw.walk(lv, tier, affine, sametile=False):
            if b.sA is None or b.sB is None:
                continue
            yield tname, ("face-" + b.cls) if b.kind == "face" else b.cls, b.uc, b.sA, b.sB


# ---------------------------------------------------------------- texel-31 sanity, late VRAM, scroll
def tile_set(L):
    """Unique 31-span entries of the level: (mat, box) -> [(record, entry key)]."""
    out = collections.defaultdict(list)
    for R in L["records"]:
        for E in R["entries"]:
            b = ebox(E["u"], E["v"])
            if b[1] - b[0] == 31 and b[3] - b[2] == 31:
                out[(tc.mat_of(E), b)].append((R["n"], E["k"], R["scroll"]))
    return out


def t31_check(tile):
    C, W = tile.C, tile.W
    res = []
    for ax in ("u", "v"):
        if ax == "u":
            l31, l30, l29 = C[:, -1], C[:, -2], C[:, -3]
            w31, w30 = W[:, -1], W[:, -2]
        else:
            l31, l30, l29 = C[-1, :], C[-2, :], C[-3, :]
            w31, w30 = W[-1, :], W[-2, :]
        d = float(maxch(l31, l30).mean())
        d29 = float(maxch(l30, l29).mean())
        const31 = bool((w31 == w31[0]).all())
        const30 = bool((w30 == w30[0]).all())
        tr31 = int((w31 == 0).sum())
        tr30 = int((w30 == 0).sum())
        res.append(dict(ax=ax, d=d, d29=d29, const=const31 and not const30, tr31=tr31, tr30=tr30))
    return res


def process_level(job):
    """Census of one level; returns its partial accumulators (merged by main)."""
    L, game = job
    acc = collections.defaultdict(Acc)
    share = collections.defaultdict(collections.Counter)
    t31rows, late_rows, calib_rows, scroll_rows = [], [], collections.Counter(), []
    calib_bad = []
    if True:
        lname = os.path.basename(os.path.dirname(L["_file"]))
        vr = load_vram(L["_file"].replace("terrain-", "vram-").replace(".json", ".bin"))
        lf = L["_file"].replace("terrain-", "vramlate-").replace(".json", ".bin")
        vrl = load_vram(lf) if os.path.exists(lf) else None
        cache = {}

        def tiles(s, vr=vr, cache=cache):
            key = (s[0], s[1])
            t = cache.get(key)
            if t is None:
                b = s[1]
                t = cache[key] = Tile(vr, s[0], b[0], b[1], b[2], b[3])
            return t

        # Calibration against the C decoder (texrec_blit32) for every record's far and q0.
        cf = L["_file"].replace("terrain-", "calib-").replace(".json", ".bin")
        if os.path.exists(cf):
            raw = np.fromfile(cf, dtype=np.uint8)
            rec = 16 + 4096
            recs = {R["n"]: R for R in L["records"]}
            for i in range(raw.size // rec):
                hdr = raw[i * rec:i * rec + 16].view("<i4")
                px = raw[i * rec + 16:(i + 1) * rec].reshape(32, 32, 4)
                N, k, mu, mv = (int(x) for x in hdr)
                E = tc.entry_map(recs[N])["far" if k == 0 else "q0"]
                b = ebox(E["u"], E["v"])
                calib_rows["tiles"] += 1
                if (b[0], b[2]) != (mu, mv):
                    calib_rows["origin_mismatch"] += 1
                uu, vv = np.meshgrid(np.arange(mu, mu + 32), np.arange(mv, mv + 32))
                w = words(vr, tc.mat_of(E), uu, vv)
                c = rgb(w)
                a = np.where(w == 0, 0, np.where(w & 0x8000, 128, 255))
                mine = np.concatenate([c, a[..., None]], axis=-1).astype(np.uint8)
                nbad = int((mine != px).any(axis=-1).sum())
                calib_rows["texels"] += 1024
                calib_rows["texels_bad"] += nbad
                if nbad and len(calib_bad) < 10:
                    calib_bad.append((lname, N, k, nbad))

        # Borders, deduplicated within the level.
        uniq = collections.Counter()
        for tier, cls, uc, sA, sB in level_borders(L, game):
            key = (tier, cls, uc, sA, sB)
            uniq[key] += 1
        for (tier, cls, uc, sA, sB), wt in uniq.items():
            r = border_pairs(tiles, sA, sB)
            if r is None:
                share[(tier, cls)]["skipped"] += wt
                continue
            ok = ~r["transp"]
            npair = int(ok.sum())
            share[(tier, cls)]["borders"] += wt
            share[(tier, cls)]["pairs_transparent"] += int(r["transp"].sum()) * wt
            share[(tier, cls)]["pair:" + r["pair"]] += wt
            if npair == 0:
                continue
            s30, s31, sh = r["s30"][ok], r["s31"][ok], r["sh"][ok]
            med = r["medA"]
            for key in ((tier, cls), (tier, cls, uc), (tier, cls, "pair:" + r["pair"])):
                A = acc[key]
                A.add("s30", s30, wt)
                A.add("s31", s31, wt)
                A.add("sh", sh, wt)
                A.add("int", np.concatenate([r["stA"][ok].ravel(), r["stB"][ok].ravel()]), wt)
                C = share[key]
                C["pairs"] += npair * wt
                C["lt"] += int((s31 < s30).sum()) * wt
                C["eq"] += int((s31 == s30).sum()) * wt
                C["le_med"] += int((s31 <= med).sum()) * wt
                C["gt2"] += int((s31 > 2 * s30).sum()) * wt
                C["sh_lt"] += int((sh < s30).sum()) * wt
                C["seg"] += wt
                C["seg_lt"] += int(s31.mean() < s30.mean()) * wt
                C["seg_gt"] += int(s31.mean() > s30.mean()) * wt
                C["seg_gt2"] += int(s31.mean() > 2 * s30.mean()) * wt

        # Texel-31 sanity and late-VRAM drift over the level's 31-span tiles.
        for (mat, b), users in tile_set(L).items():
            t = tiles((mat, b))
            for chk in t31_check(t):
                t31rows.append(dict(level=lname, lvl=L["level"], users=users[:4], nusers=len(users), mat=mat, box=b,
                                    med=t.med, **chk))
            if vrl is not None:
                tl = Tile(vrl, mat, b[0], b[1], b[2], b[3])
                nd = int((tl.W != t.W).sum())
                late_rows.append((lname, L["level"], users[0], mat, b, nd, any(u[2] for u in users)))

        # Scroll: rows read over the observed phases.
        for R in L["records"]:
            if not R["scroll"]:
                continue
            accs = [int(a) for a in L["_acc_seen"].get(str(R["n"]), [R["acc"]])]
            for E in R["entries"]:
                k = E["k"]
                b = ebox(E["u"], E["v"])
                span = b[3] - b[2]
                row = tc.entry_row(k)
                P = 32 if row is None else 64
                base_now = tc.lq_base(R["acc"]) if row is None else tc.hq_base(R["acc"], row)
                unb = (b[2] - base_now) & 0xFF
                u_lo, u_hi = b[0], b[1]
                uu = np.arange(u_lo, u_hi + 1)

                def rowc(rv, E=E, uu=uu):
                    return words(vr, tc.mat_of(E), uu, np.full_like(uu, rv & 0xFF))
                offs_read = set()
                past = collections.Counter()
                for a in accs:
                    if row is None:
                        bb, f = a >> 2, (a & 3) / 4.0
                    else:
                        bb, f = tc.hq_base(a, row), (a & 1) / 2.0
                    first = unb + bb
                    last = first + span - 1 + (1 if f > 0 else 0)
                    for rr in range(first, last + 1):
                        offs_read.add(rr - unb)
                    pr = last + 1
                    off = pr - unb
                    if off < P:
                        past["in-ring"] += 1
                    elif (rowc(pr) == rowc(unb + (off % P))).all():
                        past["periodic-copy"] += 1
                    else:
                        past["foreign"] += 1
                    # The integer-centre art-bound tap at the max edge with a fraction reads row last+1 too.
                scroll_rows.append(dict(level=lname, rec=R["n"], k=k, span=span, ring=P, unb=unb, nphase=len(accs),
                                        read=(min(offs_read), max(offs_read)), wrap256=unb + max(offs_read) > 255,
                                        past=dict(past)))
    return dict(acc=dict(acc), share=dict(share), t31rows=t31rows, late_rows=late_rows, calib_rows=calib_rows,
                scroll_rows=scroll_rows, calib_bad=calib_bad, late=vrl is not None)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 64
    d, o = sys.argv[1], sys.argv[2]
    os.makedirs(o, exist_ok=True)
    outs = {k: os.path.join(o, f"texel-{k}.txt") for k in ("borders", "uvclass", "t31", "scroll", "late", "calib")}
    outs["summary"] = os.path.join(o, "texel-summary.json")
    for p in outs.values():
        if os.path.exists(p):
            os.remove(p)
    game = os.path.basename(os.path.normpath(d))
    levels = tc.load_levels(d)
    levels = [L for L in levels if os.path.exists(L["_file"].replace("terrain-", "vram-").replace(".json", ".bin"))]
    if not levels:
        print("texel_census: REFUSED (zero levels with a VRAM dump)")
        return 1
    for L in levels:
        sf = L["_file"].replace("terrain-", "scroll-")
        L["_acc_seen"] = json.load(open(sf))["tiles"] if os.path.exists(sf) else {}

    acc = collections.defaultdict(Acc)        # (tier, class) and (tier, class, uvclass)
    share = collections.defaultdict(collections.Counter)
    t31rows, late_rows, calib_rows, scroll_rows = [], [], collections.Counter(), []
    calib_bad = []
    nlev = 0
    nlev = len(levels)
    nlate = 0
    with multiprocessing.Pool(int(os.environ.get("TEXEL_JOBS", "6"))) as pool:
        for res in pool.imap(process_level, [(L, game) for L in levels]):
            for k, a in res["acc"].items():
                for s in a.h:
                    acc[k].h[s] += a.h[s]
            for k, c in res["share"].items():
                share[k].update(c)
            t31rows += res["t31rows"]
            late_rows += res["late_rows"]
            calib_rows.update(res["calib_rows"])
            scroll_rows += res["scroll_rows"]
            calib_bad += res["calib_bad"][:max(0, 10 - len(calib_bad))]
            nlate += int(res["late"])


    # ------------------------------------------------------------ write
    tot = sum(v["borders"] for k, v in share.items() if len(k) == 2)
    if tot == 0:
        print("texel_census: REFUSED (zero borders)")
        return 1

    def fmt(st):
        n, med, mean, p90 = st
        return f"{med:5.1f} {mean:6.2f} {p90:6.1f}"

    def pct(a, b):
        return f"{100.0 * a / b:5.1f}" if b else "  n/a"

    lines = [f"game {game}  levels {nlev}  borders {tot}",
             "per tier and class: borders (segments, deduplicated by content within a level and weighted by count), "
             "texel pairs (sentinel-free); s30 / s31 / sh / interior: median mean p90 (8-bit levels, max channel); "
             "shares over texel pairs: s31<s30, s31==s30, s31<=median interior (tile A), s31>2*s30, sh<s30; "
             "segment shares: mean s31 < mean s30, mean s31 > mean s30, > 2x"]
    hdr = (f"{'tier':6} {'class':22} {'borders':>8} {'pairs':>9} {'transp':>7} | {'s30 med mean p90':>18} | "
           f"{'s31':>18} | {'sh':>18} | {'interior':>18} | {'31<30':>5} {'=':>5} {'<=med':>5} {'>2x':>5} {'sh<30':>5} | "
           f"{'seg<':>5} {'seg>':>5} {'seg>2x':>6}")
    lines.append(hdr)
    for tier in ("far", "nearLQ", "near2", "cells", "cellsA"):
        for cls in CLASS_ORDER:
            k = (tier, cls)
            if k not in share:
                continue
            S, A = share[k], acc[k]
            p = S["pairs"]
            lines.append(f"{tier:6} {cls:22} {S['borders']:8d} {p:9d} {S['pairs_transparent']:7d} | "
                         f"{fmt(A.stats('s30')):>18} | {fmt(A.stats('s31')):>18} | {fmt(A.stats('sh')):>18} | "
                         f"{fmt(A.stats('int')):>18} | {pct(S['lt'], p)} {pct(S['eq'], p)} {pct(S['le_med'], p)} "
                         f"{pct(S['gt2'], p)} {pct(S['sh_lt'], p)} | {pct(S['seg_lt'], S['seg'])} "
                         f"{pct(S['seg_gt'], S['seg'])} {pct(S['seg_gt2'], S['seg'])}")
    with open(outs["borders"], "w") as f:
        f.write("\n".join(lines) + "\n")
    lines2 = [hdr]
    for k in sorted((k for k in share if len(k) == 3), key=lambda k: (k[0], CLASS_ORDER.index(k[1]) if k[1] in CLASS_ORDER else 99, k[2])):
        S, A = share[k], acc[k]
        p = S["pairs"]
        if not p:
            continue
        lines2.append(f"{k[0]:6} {k[1] + '/' + k[2]:40} {S['seg']:8d} {p:9d} | {fmt(A.stats('s30')):>18} | "
                      f"{fmt(A.stats('s31')):>18} | {fmt(A.stats('sh')):>18} | {fmt(A.stats('int')):>18} | "
                      f"{pct(S['lt'], p)} {pct(S['eq'], p)} {pct(S['le_med'], p)} {pct(S['gt2'], p)} {pct(S['sh_lt'], p)} | "
                      f"{pct(S['seg_lt'], S['seg'])} {pct(S['seg_gt'], S['seg'])} {pct(S['seg_gt2'], S['seg'])}")
    with open(outs["uvclass"], "w") as f:
        f.write("\n".join(lines2) + "\n")

    # Texel-31 sanity: one row per (level-unique tile, axis); tiles deduplicated across levels by content.
    seen = {}
    for r in t31rows:
        key = (r["mat"], r["box"], r["ax"], round(r["d"], 3), r["tr31"])
        if key not in seen:
            seen[key] = r
    rows = list(seen.values())
    ntile_ax = len(rows)
    out_ratio = [r for r in rows if r["d"] > 4 * max(r["med"], 0.0) and r["d"] > 0]
    out_ratio_flat = [r for r in out_ratio if r["med"] == 0]
    out_29 = [r for r in rows if r["d"] > 4 * max(r["d29"], 1.0)]
    const = [r for r in rows if r["const"]]
    tr_new = [r for r in rows if r["tr31"] > r["tr30"]]
    tr_all = [r for r in rows if r["tr31"] == 32]
    out_floor = [r for r in rows if r["d"] > 4 * max(r["med"], 8.0)]
    worst = sorted(rows, key=lambda r: -(r["d"] / max(r["med"], r["d29"], 8.0)))[:20]
    L3 = [f"tile-axes {ntile_ax} (unique by page, CLUT, box, axis)",
          "d = mean over the line of max-channel |T31 - T30|; med = tile median interior step (drawn texels, both axes)",
          f"d > 4*med: {len(out_ratio)} ({pct(len(out_ratio), ntile_ax)}%)",
          f"  of which the tile's median interior step is 0: {len(out_ratio_flat)}",
          f"d > 4*max(d29, 1) (d29 = mean |T30 - T29| on the same line): {len(out_29)} ({pct(len(out_29), ntile_ax)}%)",
          f"d > 4*max(med, 8) (8 = one 5-bit level): {len(out_floor)} ({pct(len(out_floor), ntile_ax)}%)",
          f"line 31 constant where line 30 is not: {len(const)}",
          f"line 31 has more sentinel (transparent) texels than line 30: {len(tr_new)}; line 31 all sentinel: {len(tr_all)}",
          "worst 20 by d / max(med, d29, 8): level lvl users(record,entry,scrolled) tpx tpy bpp clut(clx,cly) box(u0,u1,v0,v1) axis "
          "vram_xy_of_line31 d med tr31 tr30 const"]
    for r in worst:
        (tpx, tpy, bpp, clut), (u0, u1, v0, v1) = r["mat"], r["box"]
        div = {16: 1, 8: 2, 4: 4}[bpp]
        if r["ax"] == "u":
            vx = f"x={tpx + u1 // div} y={tpy + v0}..{tpy + v1}"
        else:
            vx = f"x={tpx + u0 // div}..{tpx + u1 // div} y={tpy + v1}"
        L3.append(f"{r['level']} {r['lvl']} {r['users']} n={r['nusers']} {tpx} {tpy} {bpp} {clut}({(clut & 63) * 16},{(clut >> 6) & 511}) "
                  f"{r['box']} {r['ax']} {vx} d={r['d']:.1f} d29={r['d29']:.1f} med={r['med']:.1f} tr31={r['tr31']} tr30={r['tr30']} const={r['const']}")
    if const:
        L3.append("constant line-31 tiles (first 20):")
        for r in const[:20]:
            L3.append(f"  {r['level']} {r['users']} {r['mat']} {r['box']} {r['ax']} d={r['d']:.1f} med={r['med']:.1f}")
    with open(outs["t31"], "w") as f:
        f.write("\n".join(L3) + "\n")

    # Late VRAM drift.
    nl = len(late_rows)
    nch = [r for r in late_rows if r[5]]
    L4 = [f"levels with a late dump {nlate} of {nlev}; 31-span tiles compared (per level) {nl}; tiles whose words changed between the record dump and ~510 builds later: {len(nch)}"]
    for r in nch[:40]:
        L4.append(f"  {r[0]} lvl={r[1]} {r[2]} mat={r[3]} box={r[4]} words_changed={r[5]} scrolled={r[6]}")
    with open(outs["late"], "w") as f:
        f.write("\n".join(L4) + "\n")

    # Scroll.
    L5 = ["level rec entry span ring unbased_v phases rows_read(offset from unbased v) wraps_page past_row_classes"]
    agg = collections.Counter()
    for r in scroll_rows:
        L5.append(f"{r['level']} {r['rec']} {r['k']} {r['span']} {r['ring']} {r['unb']} {r['nphase']} "
                  f"{r['read'][0]}..{r['read'][1]} {r['wrap256']} {r['past']}")
        for kk, v in r["past"].items():
            agg[("lq" if r["ring"] == 32 else "hq", kk)] += v
        agg[("lq" if r["ring"] == 32 else "hq", "entries")] += 1
        agg[("lq" if r["ring"] == 32 else "hq", "read_beyond_own_32_block")] += int(r["read"][1] > 31)
        agg[("lq" if r["ring"] == 32 else "hq", "read_beyond_ring")] += int(r["read"][1] >= r["ring"])
    L5.insert(0, "aggregate " + json.dumps({f"{a}:{b}": v for (a, b), v in sorted(agg.items())}))
    with open(outs["scroll"], "w") as f:
        f.write("\n".join(L5) + "\n")

    with open(outs["calib"], "w") as f:
        f.write(json.dumps(dict(calib_rows)) + "\n")
        for b in calib_bad:
            f.write(f"mismatch {b}\n")

    json.dump({"levels": nlev, "borders": tot,
               "share": {"|".join(k): dict(v) for k, v in share.items()},
               "stats": {"|".join(k): {s: acc[k].stats(s) for s in ("s30", "s31", "sh", "int")} for k in acc},
               "calib": dict(calib_rows), "t31": {"tile_axes": ntile_ax, "ratio_gt4": len(out_ratio), "ratio_gt4_flat": len(out_ratio_flat), "gt4_d29": len(out_29), "gt4_floor8": len(out_floor),
                                                  "const": len(const), "tr_new": len(tr_new)},
               "late_changed": len(nch), "late_compared": nl, "scroll": {f"{a}:{b}": v for (a, b), v in agg.items()}},
              open(outs["summary"], "w"), indent=1)
    for p in outs.values():
        assert os.path.exists(p), p
    if calib_rows["tiles"] == 0:
        print("texel_census: calibration REFUSED (zero calib tiles)")
        return 1
    print(open(outs["borders"]).read())
    print(open(outs["calib"]).read())
    return 0


if __name__ == "__main__":
    sys.exit(main())
