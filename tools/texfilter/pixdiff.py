#!/usr/bin/env python3
"""pixdiff.py DIR TAG_A TAG_B [--engaged] - exact RGB diff of every capture
DIR/<pin>/<TAG_A>-<key>-vk.png against DIR/<pin>/<TAG_B>-<key>-vk.png (pose_cap.sh
names). Prints per image the differing pixels, the mean absolute difference
and the maximum channel difference, and a total. Exit 1 when a key has one
side only or nothing was compared; with --engaged also when any image pair is
identical (a filtered arm that did not engage)."""
import sys, os, re
import numpy as np
from PIL import Image

args = [a for a in sys.argv[1:] if not a.startswith('--')]
engaged = '--engaged' in sys.argv
if len(args) != 3:
    sys.exit(__doc__)
d, ta, tb = args
tot = px = n = ident = 0
miss = []
for pin in sorted(os.listdir(d)):
    pd = os.path.join(d, pin)
    if not os.path.isdir(pd):
        continue
    ka = {m.group(1) for f in os.listdir(pd) if (m := re.fullmatch(re.escape(ta) + r'-(\d+)-vk\.png', f))}
    kb = {m.group(1) for f in os.listdir(pd) if (m := re.fullmatch(re.escape(tb) + r'-(\d+)-vk\.png', f))}
    miss += [f"{pin}/{k}" for k in sorted(ka ^ kb)]
    for k in sorted(ka & kb, key=int):
        A = np.asarray(Image.open(os.path.join(pd, f"{ta}-{k}-vk.png")).convert('RGB')).astype(np.int32)
        B = np.asarray(Image.open(os.path.join(pd, f"{tb}-{k}-vk.png")).convert('RGB')).astype(np.int32)
        if A.shape != B.shape:
            print(f"{pin} {k}: SHAPE {A.shape} vs {B.shape}"); miss.append(f"{pin}/{k}"); continue
        m = np.abs(A - B).max(axis=2)
        dd = int((m > 0).sum())
        n += 1; tot += dd; px += m.size; ident += dd == 0
        print(f"{pin} {k}: {dd} of {m.size} differ ({100.0 * dd / m.size:.3f}%) "
              f"mean|d| {np.abs(A - B).mean():.4f} max {int(m.max())}" + ("  IDENTICAL" if dd == 0 else ""))
print(f"TOTAL {ta} vs {tb}: images={n} pixels={px} differing={tot} ({100.0 * tot / max(px, 1):.4f}%) "
      f"identical_images={ident} missing={len(miss)} {miss[:6]}")
sys.exit(1 if (miss or n == 0 or (engaged and ident)) else 0)
