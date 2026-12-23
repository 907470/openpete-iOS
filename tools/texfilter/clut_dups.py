#!/usr/bin/env python3
"""Census of CLUT entries that share a colour word, and of the adjacent texel
pairs where an equality key by CLUT index and one by colour word disagree.

Usage: clut_dups.py <dump_root> <out_dir> [--games spyro-1,spyro-2,spyro-3]
                    [--exclude-models <dir>/<level>,...]
       clut_dups.py --selftest

<dump_root>/<game>/ holds census dumps (any depth): terrain-<level>-<sig>.json,
models-<level>-<sig>.json, vram-<level>-<sig>.bin, vramlate-<level>-<sig>.bin.
Identical terrain dumps count once (borderwalk.content_key); a models dump
counts once per (level, sig, content) and a faceblock once per level.

Regions: a terrain region is a distinct entry rectangle (page, CLUT, depth,
UV box, inclusive) of a record at least one textured face references,
weighted by that face count; a model region is a distinct textured face UV
footprint (the texels its triangles cover, model_census.tri_texels), weighted
by the number of faces with it. Pairs are horizontal and vertical neighbours
inside a region. Keys: idx (CLUT index), w16 (16-bit word), w15 (word without
the STP bit; the transparent sentinel 0 is its own class). A disagreeing pair
has different indices and an equal word under the key.

Fog ladder (terrain LQ entries, the 4-bpp far/near halves): rows 1..15 below
the base CLUT row are read through the same decoder; a merge is a pair whose
w15 differs on row 0 and is equal on row r, a split the reverse.
Late VRAM: the same regions decoded from vramlate-*.bin, where present.

Regions whose every texel is the sentinel (art not in VRAM at the dump) are
counted as unloaded and left out. --exclude-models <dir>/<level>[,...] leaves
out the models dump of that level in that dump directory (a faceblock decode
the dump itself flags, bad_models).

Writes <out_dir>/clut-dups.txt and clut-dups.json (counts only). Removes them
first, asserts them after; exits 1 on zero CLUTs or zero pairs examined, or
on an index read the CLUT lookup does not reproduce.
"""
import collections
import glob
import hashlib
import json
import multiprocessing
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import borderwalk as bw  # noqa: E402
from model_census import tri_texels  # noqa: E402
from texdecode import VW, VH, load_vram, words  # noqa: E402

GAMES = ("spyro-1", "spyro-2", "spyro-3")
LADDER_ROWS = 15
SENT15 = 0x8000  # w15 class of the transparent sentinel (no 15-bit word maps there)


def clut_xy(clut):
    """VRAM (x, y) of a CLUT word's first entry."""
    return (clut & 0x3F) * 16, (clut >> 6) & 0x1FF


def nent(bpp):
    """CLUT entries addressed at a bit depth."""
    return 16 if bpp == 4 else 256


def row_shift(clut, r):
    """The CLUT word r rows below clut (the ladder row r)."""
    x, y = clut_xy(clut)
    return (x >> 4) | (((y + r) % VH) << 6)


class Decoder:
    """Index and word reads of one VRAM image through texdecode.words. The index
    is read by placing the identity in a scratch copy's CLUT row, so the page
    read, depth and wrap are texdecode's own; a region whose page read covers
    that CLUT row segment yields indices the real lookup contradicts and is
    counted in bad_index and left out."""

    def __init__(self, vr):
        self.vr = vr
        self.scratch = vr.copy()

    def read(self, mat, us, vs):
        tpx, tpy, bpp, clut = mat
        W = words(self.vr, mat, us, vs).astype(np.int64)
        if bpp == 16:
            return None, W, True
        x, y = clut_xy(clut)
        cols = (x + np.arange(nent(bpp))) % VW
        self.scratch[y, cols] = np.arange(nent(bpp), dtype=np.uint16)
        I = words(self.scratch, mat, us, vs).astype(np.int64)
        self.scratch[y, cols] = self.vr[y, cols]
        ok = bool((self.vr[y, (x + I) % VW].astype(np.int64) == W).all())
        return I, W, ok


def w15(W):
    """Colour class without the STP bit; the sentinel 0 is its own class."""
    return np.where(W == 0, SENT15, W & 0x7FFF)


def neighbour_pairs(A, M):
    """(a, b) value arrays of every horizontal and vertical pair of A inside mask M."""
    h = M[:, :-1] & M[:, 1:]
    v = M[:-1, :] & M[1:, :]
    return (np.concatenate([A[:, :-1][h], A[:-1, :][v]]),
            np.concatenate([A[:, 1:][h], A[1:, :][v]]))


def pair_counts(I, W, M):
    """Pair counts of one region: pairs, idx_diff, dis16, dis16_t (both sentinel),
    dis15, dis15_t."""
    ia, ib = neighbour_pairs(I, M)
    wa, wb = neighbour_pairs(W, M)
    d = ia != ib
    e16 = wa == wb
    e15 = w15(wa) == w15(wb)
    t = (wa == 0) & (wb == 0)
    return dict(pairs=int(ia.size), idx_diff=int(d.sum()), dis16=int((d & e16).sum()),
                dis16_t=int((d & e16 & t).sum()), dis15=int((d & e15).sum()), dis15_t=int((d & e15 & t).sum()))


def ladder_counts(dec, mat, us, vs, I, W, M):
    """Merges and splits of w15 equality on ladder rows 1..15 against row 0,
    over pairs with different indices."""
    ia, ib = neighbour_pairs(I, M)
    w0a, w0b = (w15(x) for x in neighbour_pairs(W, M))
    d = ia != ib
    e0 = (w0a == w0b) & d
    n0 = (w0a != w0b) & d
    any_m = np.zeros(ia.shape, bool)
    any_s = np.zeros(ia.shape, bool)
    c = collections.Counter()
    for r in range(1, LADDER_ROWS + 1):
        m2 = (mat[0], mat[1], mat[2], row_shift(mat[3], r))
        Wr = words(dec.vr, m2, us, vs).astype(np.int64)
        ra, rb = (w15(x) for x in neighbour_pairs(Wr, M))
        er = ra == rb
        mg, sp = n0 & er, e0 & ~er
        c["lad_merge_rows"] += int(mg.sum())
        c["lad_split_rows"] += int(sp.sum())
        any_m |= mg
        any_s |= sp
    c["lad_pairs"] = int(ia.size)
    c["lad_idx_diff"] = int(d.sum())
    c["lad_dis15_row0"] = int(e0.sum())
    c["lad_merge_any"] = int(any_m.sum())
    c["lad_split_any"] = int(any_s.sum())
    return c


def clut_stats(vr, clut, bpp, used):
    """Duplicate counts of one CLUT row: over all entries and over the used ones."""
    x, y = clut_xy(clut)
    n = nent(bpp)
    row = vr[y, (x + np.arange(n)) % VW].astype(np.int64)
    c = collections.Counter()
    for tag, sel in (("all", np.arange(n)), ("used", np.array(sorted(used), dtype=np.int64))):
        R = row[sel]
        nz = R[R != 0]
        if (R == 0).sum() >= 2:
            c[f"sentdup_{tag}"] += 1
        for key, vals in (("16", nz), ("15", nz & 0x7FFF)):
            g = collections.Counter(vals.tolist())
            sizes = [s for s in g.values() if s >= 2]
            if sizes:
                c[f"dup{key}_{tag}"] += 1
            for s in sizes:
                c[f"gs{key}_{tag}_{min(s, 9)}"] += 1
            c[f"dupent{key}_{tag}"] += sum(sizes)
        c[f"ent_{tag}"] += len(R)
    return c


def ladder_partition(vr, clut, bpp, used):
    """Whether the w15 equality partition of the used entries differs on any
    ladder row 1..15 from row 0."""
    sel = np.array(sorted(used), dtype=np.int64)
    if sel.size < 2:
        return False
    x, y = clut_xy(clut)

    def part(r):
        R = w15(vr[(y + r) % VH, (x + sel) % VW].astype(np.int64))
        return R[:, None] == R[None, :]
    p0 = part(0)
    return any((part(r) != p0).any() for r in range(1, LADDER_ROWS + 1))


def analyse_regions(regions, vr, vrl, C, cls):
    """Accumulate pair, CLUT, ladder and late-VRAM counts of regions into C.
    regions: {(mat, shape key): (us, vs, M, weight, ladder)}."""
    dec = Decoder(vr)
    decl = Decoder(vrl) if vrl is not None else None
    used = collections.defaultdict(set)
    ladder_cluts = set()
    for (mat, _), (us, vs, M, wt, lad) in regions.items():
        if mat[2] == 16:
            C[f"{cls}|direct_regions"] += 1
            continue
        I, W, ok = dec.read(mat, us, vs)
        if not ok:
            C[f"{cls}|bad_index"] += 1
            continue
        if not W[M].any():
            C[f"{cls}|unloaded_regions"] += 1
            C[f"{cls}|unloaded_faces"] += wt
            continue
        used[(mat[3], mat[2], mat[0], mat[1])].update(np.unique(I[M]).tolist())
        pc = pair_counts(I, W, M)
        C[f"{cls}|regions"] += 1
        C[f"{cls}|regions_w"] += wt
        for k, v in pc.items():
            C[f"{cls}|u_{k}"] += v
            C[f"{cls}|w_{k}"] += v * wt
        if lad:
            ladder_cluts.add((mat[3], mat[2]))
            for k, v in ladder_counts(dec, mat, us, vs, I, W, M).items():
                C[f"{cls}|{k}"] += v
        if decl is not None:
            Il, Wl, okl = decl.read(mat, us, vs)
            if okl:
                ia, ib = neighbour_pairs(I, M)
                la, lb = neighbour_pairs(Il, M)
                wa, wb = neighbour_pairs(W, M)
                xa, xb = neighbour_pairs(Wl, M)
                same_idx = (ia == la) & (ib == lb)
                d = ia != ib
                f0 = d & (w15(wa) == w15(wb))
                f1 = d & (w15(xa) == w15(xb))
                C[f"{cls}|late_regions"] += 1
                C[f"{cls}|late_pairs"] += int(ia.size)
                C[f"{cls}|late_idx_changed"] += int((~same_idx).sum())
                C[f"{cls}|late_word_changed"] += int(((wa != xa) | (wb != xb)).sum())
                C[f"{cls}|late_dis_flip"] += int((same_idx & (f0 != f1)).sum())
    for (clut, bpp, tpx, tpy), u in used.items():
        C[f"{cls}|cluts"] += 1
        for k, v in clut_stats(vr, clut, bpp, u).items():
            C[f"{cls}|{k}"] += v
    lu = collections.defaultdict(set)
    for (clut, bpp, _, _), u in used.items():
        if (clut, bpp) in ladder_cluts:
            lu[(clut, bpp)] |= u
    for (clut, bpp), u in lu.items():
        C[f"{cls}|lad_cluts"] += 1
        C[f"{cls}|lad_cluts_partition_change"] += int(ladder_partition(vr, clut, bpp, u))
    if vrl is not None:
        for (clut, bpp, _, _) in used:
            x, y = clut_xy(clut)
            cols = (x + np.arange(nent(bpp))) % VW
            C[f"{cls}|late_cluts"] += 1
            C[f"{cls}|late_cluts_changed"] += int((vr[y, cols] != vrl[y, cols]).any())


def terrain_regions(L, game, C):
    """Distinct entry rectangles of referenced records, weighted by face count."""
    nrec = len(L["records"])
    refs = collections.Counter()
    for F in bw.faces_of(L, game):
        r = bw.rec_index(L, F)
        if r is not None and r < nrec:
            refs[r] += 1
    regions = {}
    for R in L["records"]:
        wt = refs.get(R["n"], 0)
        if not wt:
            continue
        seen = set()
        for E in R["entries"]:
            mat = bw.mat_of(E)
            b = bw.box(E["u"], E["v"])
            if (mat, b) in seen:
                continue
            seen.add((mat, b))
            if mat[2] == 16:
                C["terrain|direct_faces"] += wt
            key = (mat, b)
            if key in regions:
                regions[key][3] += wt
                continue
            uu, vv = np.meshgrid(np.arange(b[0], b[1] + 1), np.arange(b[2], b[3] + 1))
            regions[key] = [uu, vv, np.ones(uu.shape, bool), wt, E["k"] in ("far", "near")]
        C["terrain|faces"] += wt
    return {k: tuple(v) for k, v in regions.items()}


def model_regions(M, game, C):
    """Distinct textured face footprints of the dump's faceblocks (each block
    once), weighted by face count."""
    regions = {}
    seen = set()
    for b in M["blocks"]:
        h = hashlib.sha1(json.dumps(b["faces"]).encode()).hexdigest()
        if h in seen:
            continue
        seen.add(h)
        for f in b["faces"]:
            if not f[5]:
                continue
            C["models|faces"] += 1
            tpx, tpy, cx, cy, bpp = f[6], f[7], f[8], f[9], f[10]
            if bpp == 16:
                C["models|direct_faces"] += 1
            mat = (tpx, tpy, bpp, (cx >> 4) | (cy << 6))
            if game == "spyro-1":
                quad = f[4] and f[3] not in (f[0], f[1], f[2])
            else:
                quad = f[2] != f[3]
            u, v = f[11:15], f[15:19]
            tris = [(0, 1, 2), (1, 3, 2)] if quad else [(0, 1, 2)]
            key = (mat, tuple(u), tuple(v), quad)
            if key in regions:
                regions[key][3] += 1
                continue
            x0, x1, y0, y1 = min(u), max(u), min(v), max(v)
            Mk = np.zeros((y1 - y0 + 1, x1 - x0 + 1), bool)
            for t in tris:
                r = tri_texels([(u[k] - x0, v[k] - y0) for k in t])
                if r is None:
                    continue
                tx, ty, ok = r
                Mk[ty:ty + ok.shape[0], tx:tx + ok.shape[1]] |= ok
            if not Mk.any():
                C["models|faces_no_texels"] += 1
                continue
            uu, vv = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
            regions[key] = [uu, vv, Mk, 1, False]
    return {(k[0], k[1:]): tuple(v) for k, v in regions.items()}


def side_files(fn, kind):
    base = fn.replace(f"/{kind}-", "/vram-").replace(".json", ".bin")
    late = fn.replace(f"/{kind}-", "/vramlate-").replace(".json", ".bin")
    return base, (late if os.path.exists(late) else None)


def job(args):
    """One dump file: (game, kind, file) -> (game, Counter, level name)."""
    game, kind, fn = args
    C = collections.Counter()
    j = json.load(open(fn))
    vf, lf = side_files(fn, kind)
    if not os.path.exists(vf):
        C[f"{kind}|no_vram"] += 1
        return game, C, None
    vr = load_vram(vf)
    vrl = load_vram(lf) if lf else None
    regs = terrain_regions(j, game, C) if kind == "terrain" else model_regions(j, game, C)
    C[f"{kind}|levels"] += 1
    analyse_regions(regs, vr, vrl, C, kind)
    return game, C, os.path.basename(os.path.dirname(fn)) + f"/{j['level']}"


def collect_jobs(root, game, exclude=()):
    """Terrain dumps deduplicated by content, model dumps by (level, sig, content)."""
    jobs, seen, mseen = [], set(), set()
    for fn in sorted(glob.glob(os.path.join(root, game, "**", "terrain-*.json"), recursive=True)):
        k = bw.content_key(json.load(open(fn)))
        if k in seen:
            continue
        seen.add(k)
        jobs.append((game, "terrain", fn))
    for fn in sorted(glob.glob(os.path.join(root, game, "**", "models-*.json"), recursive=True)):
        j = json.load(open(fn))
        if f"{os.path.basename(os.path.dirname(fn))}/{j['level']}" in exclude:
            continue
        k = (j["level"], j["sig"], hashlib.sha1(json.dumps(j["blocks"]).encode()).hexdigest())
        if k in mseen:
            continue
        mseen.add(k)
        jobs.append((game, "models", fn))
    return jobs


def pct(a, b):
    return f"{100.0 * a / b:.4f}%" if b else "n/a"


def table(C, scope):
    """Text rows of one scope's counters."""
    out = []
    for cls in ("terrain", "models"):
        g = lambda k: C.get(f"{cls}|{k}", 0)  # noqa: E731
        out.append(f"[{scope} {cls}] dumps {g('levels')}  textured faces {g('faces')}  "
                   f"16-bit direct faces {g('direct_faces')} (regions {g('direct_regions')})  "
                   f"regions {g('regions')} (bad index {g('bad_index')}, faces without texels {g('faces_no_texels')}, "
                   f"unloaded regions {g('unloaded_regions')} / faces {g('unloaded_faces')})")
        n = g("cluts")
        out.append(f"  CLUTs in use (page/CLUT/depth) {n}")
        for tag in ("all", "used"):
            out.append(f"    entries={tag:4}: with a w16 dup {g('dup16_' + tag)} ({pct(g('dup16_' + tag), n)}), "
                       f"with a w15 dup {g('dup15_' + tag)} ({pct(g('dup15_' + tag), n)}), "
                       f"with >=2 sentinel entries {g('sentdup_' + tag)} ({pct(g('sentdup_' + tag), n)}); "
                       f"entries in a dup group w16 {g('dupent16_' + tag)}, w15 {g('dupent15_' + tag)} "
                       f"of {g('ent_' + tag)}")
            for key in ("16", "15"):
                h = " ".join(f"{s if s < 9 else '9+'}:{g(f'gs{key}_{tag}_{s}')}" for s in range(2, 10)
                             if g(f"gs{key}_{tag}_{s}"))
                out.append(f"      w{key} group sizes (non-sentinel) {h or '-'}")
        for wtag, lab in (("u", "distinct regions"), ("w", "weighted by faces")):
            P, D = g(f"{wtag}_pairs"), g(f"{wtag}_idx_diff")
            out.append(f"  pairs ({lab}) {P}, index differs {D} ({pct(D, P)})")
            for key in ("16", "15"):
                x, t = g(f"{wtag}_dis{key}"), g(f"{wtag}_dis{key}_t")
                out.append(f"    idx differs, w{key} equal: {x} = {pct(x, P)} of pairs, {pct(x, D)} of idx-differ "
                           f"pairs; of them both sentinel {t}; excluding sentinel {x - t} = {pct(x - t, P)} / "
                           f"{pct(x - t, D)}")
        if g("lad_pairs"):
            P, D = g("lad_pairs"), g("lad_idx_diff")
            out.append(f"  fog ladder (LQ regions, rows 1..{LADDER_ROWS}): pairs {P}, idx differs {D}, "
                       f"w15-dup on row 0 {g('lad_dis15_row0')}; merge on any row {g('lad_merge_any')} "
                       f"({pct(g('lad_merge_any'), D)} of idx-differ), split on any row {g('lad_split_any')}; "
                       f"row-pair sums merge {g('lad_merge_rows')} split {g('lad_split_rows')} of {D * LADDER_ROWS}; "
                       f"ladder CLUTs {g('lad_cluts')}, used-entry partition changes on a row {g('lad_cluts_partition_change')}")
        if g("late_regions"):
            out.append(f"  late VRAM (~510 builds later): regions {g('late_regions')}, pairs {g('late_pairs')}, "
                       f"index changed {g('late_idx_changed')}, word changed {g('late_word_changed')}, "
                       f"w15-disagreement flips at unchanged indices {g('late_dis_flip')}; "
                       f"CLUTs changed {g('late_cluts_changed')} of {g('late_cluts')}")
    return out


def run(root, out, games, exclude=()):
    os.makedirs(out, exist_ok=True)
    txt, js = os.path.join(out, "clut-dups.txt"), os.path.join(out, "clut-dups.json")
    for f in (txt, js):
        if os.path.exists(f):
            os.remove(f)
    per = {g: collections.Counter() for g in games}
    names = {g: set() for g in games}
    alljobs = []
    for g in games:
        jobs = collect_jobs(root, g, exclude)
        if not jobs:
            print(f"clut_dups: {g}: no dumps under {root}/{g}", file=sys.stderr)
        alljobs += jobs
    with multiprocessing.Pool(int(os.environ.get("CLUT_JOBS", "6"))) as p:
        for g, C, name in p.imap_unordered(job, alljobs, chunksize=1):
            per[g] += C
            if name:
                names[g].add(name)
    tot = collections.Counter()
    for C in per.values():
        tot += C
    lines = []
    for g in games:
        lines.append(f"{g}: dump directories {len({n.split('/')[0] for n in names[g]})}, "
                     f"level numbers {len({n.split('/')[1] for n in names[g]})}")
        lines += table(per[g], g)
    lines += table(tot, "total")
    nclut = tot["terrain|cluts"] + tot["models|cluts"]
    npair = tot["terrain|u_pairs"] + tot["models|u_pairs"]
    bad = tot["terrain|bad_index"] + tot["models|bad_index"]
    if exclude:
        lines.append(f"excluded models dumps: {','.join(sorted(exclude))}")
    lines.append(f"engagement: CLUTs {nclut}, pairs {npair}, bad index reads {bad}")
    open(txt, "w").write("\n".join(lines) + "\n")
    json.dump({"games": {g: dict(per[g]) for g in games}, "total": dict(tot)}, open(js, "w"), indent=1,
              sort_keys=True)
    assert os.path.exists(txt) and os.path.exists(js)
    print("\n".join(lines))
    if nclut == 0 or npair == 0:
        print("clut_dups: REFUSED (zero CLUTs or zero pairs)")
        return 1
    if bad:
        print("clut_dups: REFUSED (index reads the CLUT lookup does not reproduce)")
        return 1
    return 0


# ---------------------------------------------------------------- self-test
def selftest():
    """Synthetic VRAM with known duplicates, a 4-bpp region, ladder rows, a
    late image and a 16-bit direct region; exits 1 on a miss."""
    fails = []

    def check(name, got, want):
        if got != want:
            fails.append(f"{name}: got {got} want {want}")

    vr = np.zeros((VH, VW), np.uint16)
    clx, cly = 32, 480
    clut = (clx >> 4) | (cly << 6)
    E = [0, 0, 0x1234, 0x1234, 0x9234, 0x0001, 0x0002] + [0x100 + i for i in range(9)]
    vr[cly, clx:clx + 16] = E
    for r in range(1, LADDER_ROWS + 1):
        vr[cly + r, clx:clx + 16] = E
    vr[cly + 3, clx + 3] = 0x1235          # row 3 splits 2/3
    vr[cly + 5, clx + 6] = 0x0001          # row 5 merges 5/6
    tpx, tpy = 64, 0
    idx = [[2, 3, 4, 5], [0, 1, 3, 6]]
    for v, row in enumerate(idx):
        w = 0
        for u, i in enumerate(row):
            w |= i << (4 * u)
        vr[tpy + v, tpx] = w
    mat = (tpx, tpy, 4, clut)
    uu, vv = np.meshgrid(np.arange(0, 4), np.arange(0, 2))
    M = np.ones(uu.shape, bool)
    dec = Decoder(vr)
    I, W, ok = dec.read(mat, uu, vv)
    check("index ok", ok, True)
    check("index", I.tolist(), idx)
    pc = pair_counts(I, W, M)
    check("pairs", pc, dict(pairs=10, idx_diff=10, dis16=2, dis16_t=1, dis15=4, dis15_t=1))
    lc = ladder_counts(dec, mat, uu, vv, I, W, M)
    check("ladder", (lc["lad_dis15_row0"], lc["lad_merge_any"], lc["lad_split_any"],
                     lc["lad_merge_rows"], lc["lad_split_rows"]), (4, 1, 3, 1, 3))
    cs = clut_stats(vr, clut, 4, set(range(7)))
    check("clut all", (cs["dup16_all"], cs["dup15_all"], cs["sentdup_all"], cs["gs16_all_2"], cs["gs15_all_3"]),
          (1, 1, 1, 1, 1))
    check("clut used", (cs["dupent16_used"], cs["dupent15_used"], cs["ent_used"]), (2, 3, 7))
    check("partition", ladder_partition(vr, clut, 4, set(range(7))), True)
    check("partition none", ladder_partition(vr, clut, 4, {7, 8}), False)
    # Region set through analyse_regions with a late image (entry 5 cycles to entry 6's word)
    # and a 16-bit direct region.
    vrl = vr.copy()
    vrl[cly, clx + 5] = 0x0002
    C = collections.Counter()
    regs = {(mat, (0, 3, 0, 1)): (uu, vv, M, 3, True),
            ((128, 0, 16, 0), (0, 0, 0, 0)): (uu[:1, :1], vv[:1, :1], M[:1, :1], 1, False)}
    regs[((tpx, 8, 4, clut), (0, 3, 0, 1))] = (uu, vv, M, 1, False)   # page rows 8..9 hold index 0: all sentinel
    analyse_regions(regs, vr, vrl, C, "t")
    check("unloaded", C["t|unloaded_regions"], 1)
    check("regions", (C["t|regions"], C["t|direct_regions"], C["t|cluts"]), (1, 1, 1))
    check("weighted", (C["t|w_pairs"], C["t|w_dis15"]), (30, 12))
    check("late", (C["t|late_dis_flip"], C["t|late_cluts_changed"], C["t|late_word_changed"]), (1, 1, 2))
    # Overlap: a CLUT inside the page row the region reads is refused.
    vb = vr.copy()
    mat2 = (tpx, tpy, 4, (tpx >> 4) | (tpy << 6))
    _, _, ok2 = Decoder(vb).read(mat2, uu, vv)
    check("overlap refused", ok2, False)
    # Model footprint: one quad 4x4 texels.
    Cm = collections.Counter()
    Mj = {"blocks": [{"faces": [[0, 1, 2, 3, 1, 1, tpx, tpy, clx, cly, 4, 0, 3, 0, 3, 0, 0, 2, 2, 0, 0, 0, 0]]}]}
    mr = model_regions(Mj, "spyro-2", Cm)
    check("model regions", (len(mr), Cm["models|faces"]), (1, 1))
    k = next(iter(mr))
    check("model footprint", int(mr[k][2].sum()), 6)
    # Refusal: an empty dump root.
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        rc = run(os.path.join(d, "none"), os.path.join(d, "out"), ["spyro-1"])
    check("refusal on zero", rc, 1)
    if fails:
        print("selftest: FAIL\n  " + "\n  ".join(fails))
        return 1
    print("selftest: PASS (index, pairs, ladder, CLUT groups, partition, weights, unloaded, late, overlap, model, refusal)")
    return 0


def main():
    a = sys.argv[1:]
    if a[:1] == ["--selftest"]:
        return selftest()
    if len(a) < 2:
        print(__doc__)
        return 64
    games = list(GAMES)
    if "--games" in a:
        games = a[a.index("--games") + 1].split(",")
    exclude = set(a[a.index("--exclude-models") + 1].split(",")) if "--exclude-models" in a else set()
    return run(a[0], a[1], games, exclude)


if __name__ == "__main__":
    sys.exit(main())
