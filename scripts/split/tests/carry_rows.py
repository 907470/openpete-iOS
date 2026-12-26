#!/usr/bin/env python3
"""A last step for the move script's tests: give each row of baselines/rows.tsv its name's new file and name."""
import os
import sys


def table(path):
    """Return the tab-separated rows of a file."""
    with open(path, encoding="utf-8") as f:
        return [ln.split("\t") for ln in f.read().splitlines()]


before, moves, renames = sys.argv[1:]
to = {n: new for n, _, new in table(moves)}
names = dict(table(renames))
rows = table(os.path.join(before, "baselines/rows.tsv"))
with open("baselines/rows.tsv", "w", encoding="utf-8") as out:
    out.writelines(f"{to.get(n, p)}\t{names.get(n, n)}\n" for p, n in rows)
