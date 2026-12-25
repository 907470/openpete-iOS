#!/usr/bin/env python3
"""tap_census.py [--oob] DIR TAG - tally the terrain census pixels of every capture
DIR/<pin>/<TAG>-<key>-vk.png (pose_cap.sh names; terrain_shade.glsl ter_census).
A census pixel has B == (R*37 + G*11 + 90) & 255 and R == 0x80 or R odd.
R: 0x80 not the VRAM path; else 1 | 2 word unset | 4 U out of block | 8 V
out of block | 16 tap differs from the stock fetch | 32 scrolled | 64
64-row ring | 128 the filtered colour differs by >= 1 level from the
partner bound's. G (filter census): 1 filter ran | taps << 1 (bits 1-3) | 16
moved by the bound | 32 outside the art after the bound | 64 fell back to
nearest | 128 an STP-excluded tap. G under --oob (OPENPETE_TERRAIN_TEXCENSUS=3):
0 in block; else 128 | 64 max side | pixels outside the UV range * 8 (cap 63).
Engagement: exit 1 when no census pixel lies on the VRAM path, the only one the
tallies read."""
import sys, os, re, collections
import numpy as np
from PIL import Image

oob = '--oob' in sys.argv
args = [a for a in sys.argv[1:] if not a.startswith('--')]
if len(args) != 2:
    sys.exit(__doc__)
d, tag = args
T = collections.Counter()
G = collections.Counter()
O = collections.Counter()
per = []
tot_pix = tot_cen = tot_collide = 0
oob_rows = []
for pin in sorted(os.listdir(d)):
    pd = os.path.join(d, pin)
    if not os.path.isdir(pd):
        continue
    for f in sorted(os.listdir(pd)):
        m = re.fullmatch(re.escape(tag) + r'-(\d+)-vk\.png', f)
        if not m:
            continue
        A = np.asarray(Image.open(os.path.join(pd, f)).convert('RGB')).astype(np.int32)
        R, Gc, B = A[..., 0], A[..., 1], A[..., 2]
        chk = (R * 37 + Gc * 11 + 90) & 255
        cand = (B == chk)
        isc = cand & ((R == 0x80) | ((R & 1) == 1))
        tot_collide += int((cand & ~isc).sum())
        tot_pix += R.size; tot_cen += int(isc.sum())
        r = R[isc]; g = Gc[isc]
        T.update(r.tolist())
        vram = (r & 1) == 1
        if oob:
            sel = vram & (((r & 12) != 0))
            for rr, gg in zip(r[sel].tolist(), g[sel].tolist()):
                O[(rr & 12, rr & 32, gg & 64, gg & 63)] += 1
            ys, xs = np.nonzero(isc & ((R & 1) == 1) & ((R & 12) != 0))
            for y, x in zip(ys.tolist(), xs.tolist()):
                oob_rows.append((pin, m.group(1), x, y, int(R[y, x]), int(Gc[y, x])))
        else:
            G.update(g[vram].tolist())
        per.append((pin, m.group(1), int(isc.sum()), int(vram.sum()), int(((r & 12) != 0).sum())))
for p in per:
    print(f"{p[0]} {p[1]}: census={p[2]} vram={p[3]} out_of_block={p[4]}")
vram = sum(v for k, v in T.items() if k & 1)
bit = lambda b: sum(v for k, v in T.items() if (k & 1) and (k & b))
print(f"TOTAL pixels={tot_pix} census={tot_cen} vram={vram} nonvram={T.get(0x80, 0)} "
      f"check_collisions={tot_collide}")
for name, b in (('unset', 2), ('uout', 4), ('vout', 8), ('tapdiff', 16), ('scrolled', 32), ('ring64', 64),
                ('bound_ab_differs', 128)):
    print(f"  R {name}: {bit(b)}")
if oob:
    print("out-of-block detail (axis bits 4 U 8 V, scrolled, maxside, px*8):")
    for k, v in sorted(O.items()):
        print(f"  axis={k[0]} scrolled={bool(k[1])} maxside={bool(k[2])} px8={k[3]}: {v}")
    edge = sum(v for k, v in O.items() if k[3] <= 8)
    print(f"  within 1 px of the UV range: {edge} of {sum(O.values())}")
    with open(os.path.join(d, f"{tag}-oob-pixels.tsv"), 'w') as fh:
        fh.write("pin key x y R G\n")
        for row in oob_rows:
            fh.write(" ".join(map(str, row)) + "\n")
else:
    ran = sum(v for k, v in G.items() if k & 1)
    print(f"  G filter ran: {ran} of {vram}")
    taps = collections.Counter()
    for k, v in G.items():
        if k & 1:
            taps[(k >> 1) & 7] += v
    print("  contributing taps:", dict(sorted(taps.items())))
    for name, b in (('moved', 16), ('outside_art', 32), ('fell_back', 64), ('stp_excluded', 128)):
        c = sum(v for k, v in G.items() if (k & 1) and (k & b))
        print(f"  G {name}: {c} ({100.0 * c / max(ran, 1):.4f}% of filtered)")
if not vram:
    print(f"NOT ENGAGED: {tot_cen} census pixels, none on the VRAM path")
sys.exit(0 if vram else 1)
