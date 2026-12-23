#!/usr/bin/env python3
"""keydiff.py PRE POST POST3I - pipeline-key proofs from three pipe_keys.sh runs.
Each run's pipe-key log lines name every key it compiled with its stage names
and declared constant ids. Reports (1) pre nearest against post nearest: the
changed keys by stage pair, each changed key's fragment stage expected to be a
terrain colour stage (terrain.frag or terrain_nofold.frag, which compile the
filter bodies in); (2) post nearest against post 3i: the changed keys, each
expected to declare constant 10; (3) counts. A stage pair compiling to several
keys (render passes, depth classes) is compared as a multiset: a changed key
replaces another of the same stages and link kind, so a stage pair with fewer
keys in the later run has lost some. Exit 1 on an unexpected or a lost key, on a
run without keys, and when nothing engages: no key of a post run declares
constant 10, or the filter changes no key."""
import sys, re, collections

COLOUR_FS = {'terrain.frag.spv', 'terrain_nofold.frag.spv'}


def load(d):
    rows = {}
    for line in open(f"{d}/run.log", errors='replace'):
        m = re.search(r'pipe-key: key=([0-9a-f]+) vs=(\S+) fs=(\S+) declared=(\S+) link=(\d)', line)
        if m:
            rows[int(m.group(1), 16)] = (m.group(2), m.group(3), int(m.group(4), 16), int(m.group(5)))
    return rows


def compare(a, b, label, expect):
    ka, kb = set(a), set(b)
    same = ka & kb
    only_b = kb - ka
    only_a = ka - kb
    bad = [(hex(k), *b[k][:2], hex(b[k][2])) for k in only_b if not expect(b[k])]
    fam = collections.Counter(b[k][:2] for k in only_b)
    print(f"== {label}: keys a={len(ka)} b={len(kb)} unchanged={len(same)} changed(in b only)={len(only_b)} "
          f"a only={len(only_a)} unexpected={len(bad)}")
    for p, n in sorted(fam.items()):
        print(f"   {n:4d} {p[0]} {p[1]}")
    fama = collections.Counter(a[k][:2] for k in only_a)
    print("   a-only stage pairs:")
    for p, n in sorted(fama.items()):
        print(f"   {n:4d} {p[0]} {p[1]}")
    for r in bad[:20]:
        print("   UNEXPECTED", *r)
    kind = lambda rows: collections.Counter((v[0], v[1], v[3]) for v in rows.values())
    lost = kind(a) - kind(b)
    for (vs, fs, link), n in sorted(lost.items()):
        print(f"   LOST {n} {vs} {fs} link={link}")
    return len(bad) + sum(lost.values()), len(only_b)


pre, post, post3i = (load(d) for d in sys.argv[1:4])
if not (pre and post and post3i):
    print("no pipe-key lines in a run"); sys.exit(1)
d10, d10f = (sum(1 for v in r.values() if v[2] >> 10 & 1) for r in (post, post3i))
print(f"keys declaring id 10: post nearest {d10}, post 3i {d10f}")
nbad, _ = compare(pre, post, "pre nearest -> post nearest (changed must have a terrain colour fragment stage)",
               lambda r: r[1] in COLOUR_FS)
nbad3i, moved = compare(post, post3i, "post nearest -> post 3i (changed must declare id 10)",
                        lambda r: bool(r[2] >> 10 & 1))
if not (d10 and d10f and moved):
    print("NOT ENGAGED: no key declares constant 10, or the filter changed no key"); sys.exit(1)
sys.exit(1 if nbad + nbad3i else 0)
