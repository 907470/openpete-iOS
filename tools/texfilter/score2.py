#!/usr/bin/env python3
"""score2.py <game> <pin A|B> [--captures DIR] [--out TSV] [--vars V,V,...] [--rank V]:
seam energy of the seam2.sh captures, the seam-energy table per game and pin set.

Input: DIR/<game>-<pin>/<window>/v<var>-<key>-vk.png (DIR defaults to
$TEXFILTER_OUT/seam2, see tfpaths.py) for var in 0 (nearest), u
(untextured mask) and the --vars variants (default 1t,3,3i,4i,4ib), at every
window and key of seam2-windows.tsv; scores each filtered capture against the nearest capture
of the same sample with the untextured capture's steps masked (seam.score).
No score is cached or read back.

Per sample: in-level when not near-black and its 80x56 thumbnail is not
repeated by five or more other samples; a filtered capture pixel-identical
to the nearest one is refused (not engaged) and the sample is left out of
every column; a sample with any capture missing is an error. Writes the
table (default DIR/seam2-<game>-<pin>.tsv; the recorded tables are
results/seam2/) and prints the summary: median and mean per variant, the
pairwise win counts (a < b: samples where a scores lower than b) and the ten
samples with the highest score under --rank (default the first variant).
"""
import argparse
import os
import sys
import numpy as np
from PIL import Image
T = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, T)
import seam  # noqa: E402
import tfpaths  # noqa: E402

ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
ap.add_argument("game")
ap.add_argument("pin", choices=["A", "B"])
ap.add_argument("--captures", default=os.path.join(tfpaths.OUT, "seam2"))
ap.add_argument("--out")
ap.add_argument("--vars", default="1t,3,3i,4i,4ib")
ap.add_argument("--rank")
a = ap.parse_args()
S = a.captures
VARS = [v for v in a.vars.split(",") if v]
if not VARS:
    sys.exit("score2: --vars names no variant")
RANK = a.rank or VARS[0]
if RANK not in VARS:
    sys.exit(f"score2: --rank {RANK} is not in --vars")
game, pin = a.game, a.pin
root = f'{S}/{game}-{pin}'
samples = []
# The sample list is the window table's, never a glob: a window directory can
# hold captures of keys an earlier window definition listed.
for line in open(f'{T}/seam2-windows.tsv'):
    if line.startswith('#'):
        continue
    g, w, _, keys = line.split()
    if g == game:
        samples += [(w, int(k)) for k in keys.split(',')]
samples.sort(key=lambda s: s[1])
if not samples:
    sys.exit(f'score2: no window of {game} in seam2-windows.tsv')
path = lambda w, v, k: f'{root}/{w}/v{v}-{k}-vk.png'
miss = [path(w, v, k) for w, k in samples for v in ['0', 'u'] + VARS if not os.path.exists(path(w, v, k))]
if miss:
    sys.exit(f'score2: {len(miss)} captures missing, first {miss[0]}')

thumb = lambda a: np.asarray(Image.fromarray(a.astype(np.uint8)).convert('L').resize((80, 56)), np.float32)
rows, thumbs, refused, blank = [], [], {v: 0 for v in VARS}, 0
for w, k in samples:
    N, U = seam.load(path(w, '0', k)), seam.load(path(w, 'u', k))
    sc, eng = {}, True
    if np.array_equal(N, U):
        if (N != N[0, 0]).any():
            sys.exit(f'score2: untextured capture equals nearest at {w} {k} (--notex not engaged)')
        blank += 1; rows.append((w, k, False, sc)); thumbs.append(thumb(N)); continue
    for v in VARS:
        F = seam.load(path(w, v, k))
        if np.array_equal(F, N):
            refused[v] += 1; eng = False; continue
        sc[v] = seam.score(F, N, U)[0]
    rows.append((w, k, eng, sc))
    thumbs.append(thumb(N))
Tm = np.stack(thumbs)
rep = np.array([(np.abs(Tm - t).mean(axis=(1, 2)) < 5.0).sum() - 1 >= 5 for t in Tm])
inl = ~rep & (Tm.mean(axis=(1, 2)) > 8.0)

out = a.out or f'{S}/seam2-{game}-{pin}.tsv'
with open(out, 'w') as o:
    o.write('# seam energy, ' + game + ' pin set ' + pin + ' (seam2.sh, score2.py); '
            'engaged = no filtered capture pixel-identical to nearest\n')
    o.write('window\tkey\tin_level\tengaged\t' + '\t'.join(VARS) + '\n')
    for (w, k, eng, sc), il in zip(rows, inl):
        o.write(f'{w}\t{k}\t{int(il)}\t{int(eng)}\t' + '\t'.join(f'{sc[v]:.2f}' if v in sc else '-' for v in VARS) + '\n')

use = [r for r, il in zip(rows, inl) if il and r[2]]
print(f'{game} pin {pin}: samples {len(rows)}, in-level {int(inl.sum())}, in-level and engaged {len(use)}; '
      f'blank (one flat colour) {blank}; refused as identical to nearest: ' + ', '.join(f'{v} {refused[v]}' for v in VARS))
if not use:
    sys.exit('score2: zero engaged in-level samples (VACUOUS)')
col = {v: np.array([r[3][v] for r in use]) for v in VARS}
for v in VARS:
    print(f'  {v:5s} median {np.median(col[v]):7.2f}  mean {col[v].mean():7.2f}')
n = len(use)
print('  ' + ';  '.join(f'{x} < {y}: {int((col[x] < col[y]).sum())} of {n}'
                        for i, x in enumerate(VARS) for y in VARS[i + 1:]))
print(f'  seamiest under {RANK} (window key | ' + ' '.join(VARS) + '):')
for i in np.argsort(-col[RANK])[:10]:
    w, k, _, sc = use[i]
    print(f'    {w} {k:6d} | ' + ' '.join(f'{sc[v]:6.1f}' for v in VARS))
print('wrote', out)
