#!/usr/bin/env python3
"""A last step of the move script: a file that takes code the present-thread harness copies joins ring_sources.txt.

usage: ring_sources.py --after DIR --moves FILE

tests/sched/present/extract_ring.py copies the functions of RING_FUNCTIONS and the declarations of RING_DECLS out of the
files ring_sources.txt lists. The new path of a moved name that either list names is added there, below the file it left.
Reads and writes the tree --after alone. Exit 0.
"""
import argparse
import ast
import os
import re
import sys

LIST = "tests/sched/present/ring_sources.txt"
EXTRACT = "tests/sched/present/extract_ring.py"


def copied_names(script):
    """Return the identifiers of extract_ring.py's two lists of ring code."""
    lists = [ast.literal_eval(n.value) for n in ast.parse(script).body
             if isinstance(n, ast.Assign) and n.targets[0].id in ("RING_FUNCTIONS", "RING_DECLS")]
    return set(re.findall(r"\w+", " ".join(sum(lists, []))))


def joined(text, moves, names):
    """Return the list's text with the new path of each copied name that left a listed file."""
    for name, old, new in moves:
        lines = text.splitlines()
        if name in names and old in lines and new not in lines:
            lines.insert(lines.index(old) + 1, new)
            text = "\n".join(lines) + "\n"
    return text


def main(argv):
    """Extend the list and return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--after", required=True)
    ap.add_argument("--moves", required=True)
    a = ap.parse_args(argv)

    def read(path):
        with open(os.path.join(a.after, path), encoding="utf-8", newline="") as f:
            return f.read()

    with open(a.moves, encoding="utf-8") as f:
        moves = [ln.split("\t") for ln in f.read().splitlines()]
    text = joined(read(LIST), moves, copied_names(read(EXTRACT)))
    with open(os.path.join(a.after, LIST), "w", encoding="utf-8", newline="") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
