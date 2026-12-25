#!/usr/bin/env python3
"""Model walk over the census dumps of one game: UV continuity per shared mesh
edge, triangle UV boxes that overlap texels another face draws, flat axes.

Usage: model_census.py <dump_dir> <game> <out_dir> [--show FB]
       model_census.py --holes <dump_dir> <game>
       model_census.py --holes-selftest

<game> picks the face topology: spyro-1 (a fresh face with a fourth vertex
distinct from the other three is a quad, every other face a triangle) or
spyro-2 / spyro-3 (a face with i2 == i3 is a triangle, else a quad). A quad is
drawn as (v0, v1, v2) + (v1, v3, v2); its mesh edges are v0-v1, v1-v3, v3-v2,
v2-v0. Faceblocks are counted once per distinct content. Removes its output
before the run and refuses to report on zero faces.

--holes counts, per class (moby, simple, spyro), the textured faces whose drawn
texels hold a transparent one, opaque and blended faces apart, over every
distinct pair of a face and its texels: `none`, `part` (transparent and solid),
`all` (every texel transparent), `dark` (every word of the face's palette is
transparent: its art was not in VRAM at the dump; left out of the share). Faces
of a block the decoder did not end cleanly on, and faces whose page word names no
PSX page, are left out and counted. It reads
vram-<level>-<sig>.bin beside each models dump. Where the dump holds the port's own
count of transparent texels in the face's UV box, the tool's count of the same
box is compared on every face, and a mismatch fails the run. A dump's rejected
model-table entries (`bad`) are listed by reason. The faces with holes are
listed by class and faceblock, most first. A class with zero textured faces is
refused; Spyro 1's simple models hold no textured face and are not a class of
it.
"""
import collections
import glob
import hashlib
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from texdecode import load_vram, words  # noqa: E402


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


def face_mat(f):
    """(page x, page y, depth, CLUT word) of a dumped face, texdecode's material."""
    return f[6], f[7], f[10], (f[8] >> 4) | (f[9] << 6)


def clean_block(b, game):
    """Whether the decoder kept step with the faceblock: its `align` word is 0 (ended on the
    byte count) or, on Spyro 1, 1 (on the generous end bound); 2 is a lost step."""
    return b.get("align", 0) in ((0, 1) if game == "spyro-1" else (0,))


def on_vram(f):
    """Whether a textured face names a PSX page: depth 32 marks a page word that does not."""
    return f[5] and f[10] in (4, 8, 16)


def face_kind(b, game):
    """The class of a faceblock: moby, simple or spyro."""
    return "spyro" if game == "spyro-1" and b["kind"] == "moby" and b["cls"] == 0 else b["kind"]


def drawn_words(vr, f, game):
    """The words of the texels a face's triangles draw, and the UV box's words."""
    mat, u, v = face_mat(f), f[11:15], f[15:19]
    m = np.zeros((257, 257), bool)
    for t in ([(0, 1, 2), (1, 3, 2)] if topo(f, game) else [(0, 1, 2)]):
        r = tri_texels([(u[k], v[k]) for k in t])
        if r:
            m[r[1]:r[1] + r[2].shape[0], r[0]:r[0] + r[2].shape[1]] |= r[2]
    y, x = np.nonzero(m)
    if not len(x):   # zero area: the corners' texels
        x, y = np.array(u), np.array(v)
    bx, by = np.meshgrid(np.arange(min(u), max(u)), np.arange(min(v), max(v)))
    return words(vr, mat, x, y), words(vr, mat, bx, by)


def palette_dark(vr, f):
    """Whether every word of the face's palette is the transparent one."""
    n = {4: 16, 8: 256}.get(f[10])
    return n is not None and not vr[f[9], f[8]:f[8] + n].any()


def hole_state(w):
    """none, part or all, by the transparent words among w."""
    n = int((w == 0).sum())
    return "none" if n == 0 else "all" if n == w.size else "part"


def bad_reason(e, game):
    """Why a rejected model-table entry is no model: its class, pointer and leading word."""
    if game == "spyro-1" and e[0] >= 512:
        return "past the 512 entries of the table"
    return "leading word 0" if e[2] == 0 else "leading word is no count"


def holes(d, game, out=print):
    """Prints the hole census; returns 0, or 1 on a refusal or a decoder mismatch."""
    C, seen, where = collections.Counter(), set(), collections.Counter()
    bad, skipped, checked, wrong = collections.Counter(), collections.Counter(), 0, 0
    for fn in sorted(glob.glob(os.path.join(d, "**", "models-*.json"), recursive=True)):
        vf = os.path.join(os.path.dirname(fn), os.path.basename(fn).replace("models-", "vram-").replace(".json", ".bin"))
        if not os.path.exists(vf):
            continue
        j, vr = json.load(open(fn)), load_vram(vf)
        for e in j.get("bad", []):
            bad[bad_reason(e, game)] += 1
        for b in j["blocks"]:
            kind = face_kind(b, game)
            if not clean_block(b, game):
                skipped["faces of a block the decoder did not end cleanly on"] += len(b["faces"])
                continue
            for f in b["faces"]:
                if not on_vram(f):
                    skipped["textured faces that name no PSX page"] += bool(f[5])
                    continue
                w, box = drawn_words(vr, f, game)
                if len(f) > 23 and f[23] >= 0:
                    checked += 1
                    wrong += f[23] != int((box == 0).sum())
                key = (kind, tuple(f[5:20]), w.tobytes())
                if key in seen:
                    continue
                seen.add(key)
                st = "dark" if palette_dark(vr, f) else hole_state(w)
                C[kind, "blended" if f[19] else "opaque", st] += 1
                if st == "part":
                    where[kind, "blended" if f[19] else "opaque", b["cls"], os.path.basename(fn)[7:-5], b["fb"],
                          (f[6], f[7])] += 1
    out(f"model holes {game}: distinct faces {len(seen)}; port decoder checked on {checked} faces, {wrong} mismatches")
    rc = 1 if wrong else 0
    for kind in ("moby", "spyro") if game == "spyro-1" else ("moby", "simple", "spyro"):
        if not sum(n for k, n in C.items() if k[0] == kind and k[2] != "dark"):
            out(f"  {kind}: REFUSED (zero textured faces with art)")
            rc = 1
            continue
        for bl in ("opaque", "blended"):
            n = {s: C[kind, bl, s] for s in ("none", "part", "all", "dark")}
            tot = n["none"] + n["part"] + n["all"]
            out(f"  {kind:6s} {bl:7s} faces {tot} none {n['none']} part {n['part']} all {n['all']} dark {n['dark']}"
                f" share with a hole {100.0 * n['part'] / tot if tot else 0:.3f}%")
    for k, n in skipped.items():
        out(f"  left out: {n} {k}")
    for k, n in bad.most_common():
        out(f"  rejected table entries: {n} {k}")
    for k, n in where.most_common(12):
        out(f"  holes: {k[0]} {k[1]} class {k[2]} level {k[3]} faceblock {k[4]:#x} page {k[5]}: {n} faces")
    return rc


def holes_selftest():
    """A planted hole in one opaque face of synthetic art must be found, and a
    wrong port count refused; returns 0 on success."""
    import tempfile
    vr = np.zeros((512, 1024), np.uint16)
    vr[0:64, 0:16] = 0x1111
    vr[480, 0:16] = np.arange(16) + 0x4210
    face = [0, 1, 2, 3, 1, 1, 0, 0, 0, 480, 4, 0, 31, 0, 31, 0, 0, 31, 31, 0, 0, 0, 0, 0]
    got = []
    for planted, port in ((False, 0), (True, 1), (True, 0)):
        v = vr.copy()
        if planted:
            v[5, 2] = 0x1101   # texel (9, 5): index 0, whose palette word is cleared
            v[480, 0] = 0
        with tempfile.TemporaryDirectory() as t:
            v.tofile(os.path.join(t, "vram-1-a.bin"))
            fs = [face[:23] + [port]]
            json.dump({"level": 1, "bad": [[600, 0, 0]], "blocks": [
                {"kind": "moby", "cls": c, "fb": 16, "faces": fs} for c in (0, 1)]}, open(os.path.join(t, "models-1-a.json"), "w"))
            lines = []
            got.append((holes(t, "spyro-1", lines.append), sum("part 1" in x for x in lines)))
    want = [(0, 0), (0, 2), (1, 2)]
    print(f"model_census holes selftest: {'PASS' if got == want else f'FAIL {got}'}")
    return got != want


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
    if sys.argv[1:] == ["--holes-selftest"]:
        return 1 if holes_selftest() else 0
    if len(sys.argv) == 4 and sys.argv[1] == "--holes":
        return holes(sys.argv[2], sys.argv[3])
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
