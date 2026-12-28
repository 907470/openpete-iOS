#!/usr/bin/env python3
"""A last step of the move script: the thread-role rows of moved code go to its new file.

usage: thread_role_rows.py --before DIR --after DIR --moves FILE --renames FILE

baselines/thread-roles/{unannotated,deferred}.tsv key a row by file, function and name, and the tables of
openpete_thread_roles.h name a static by its file's basename (`c:<basename>@F@<function>`). A row of a name in --moves
takes the new file and, from --renames, the new name; a function's local statics go with the function. Its note opens
with `moved from <file>:<function>:<name>`, which the pre-commit hook checks against the row that leaves. What moved,
and that it moved unchanged, is the caller's claim: check_move.py and compare_objects.py judge the move.

Reads and writes the tree --after alone. Exit 0, or 1 with nothing written when a row stands at its new place already.
"""
import argparse
import os
import re
import sys

LISTS = ("baselines/thread-roles/unannotated.tsv", "baselines/thread-roles/deferred.tsv")
ROLES_H = "core/include/openpete_thread_roles.h"
FROM = re.compile(r"moved from [^:\s]+:[^:\s]+:[^:\s;]+(?:; )?")


def table(path):
    """Return the tab-separated rows of a file."""
    with open(path, encoding="utf-8") as f:
        return [tuple(ln.split("\t")) for ln in f.read().splitlines() if ln]


def carried(cols, moves, names):
    """Return a row as it reads after the move, or the row itself when the move does not take it."""
    path, function, name, *rest = cols
    local = function not in ("", "-")
    to = moves.get((function if local else name, path))
    if to is None:
        return cols
    rest += [""] * (3 - len(rest))
    note = FROM.sub("", rest[2], count=1)
    rest[2] = f"moved from {path}:{function or '-'}:{name}" + (f"; {note}" if note else "")
    return [to, names.get(function, function) if local else function, name if local else names.get(name, name), *rest]


def carry_list(text, moves, names):
    """Return (a list's text with its rows carried and sorted, rows carried)."""
    head, rows, n = [], [], 0
    for line in text.splitlines():
        cols = line.split("\t")
        if line.startswith("#") or cols[0] == "file" or len(cols) < 3:
            head.append(line)
            continue
        new = carried(cols, moves, names)
        n += new is not cols
        rows.append(new)
    keys = [tuple(r[:3]) for r in rows]
    twice = sorted({k for k in keys if keys.count(k) > 1}) if n else []
    if twice:
        raise ValueError("a row stands there already: " + ", ".join(":".join(k) for k in twice))
    return "\n".join(head + ["\t".join(r) for r in sorted(rows)]) + "\n", n


def carry_usrs(text, moves, names, read):
    """Return (the roles header with the names of moved statics carried, names carried)."""
    n = 0
    for (name, path), to in moves.items():
        was, now = f'"c:{os.path.basename(path)}@F@{name}"', names.get(name, name)
        if was not in text:
            continue
        static = re.search(rf"^static\b[^;{{}}()]*\b{re.escape(now)}\s*\(", read(to), re.M)
        new = f'"c:{os.path.basename(to) if static else ""}@F@{now}"'
        n += text.count(was)
        text = text.replace(was, new)
    return text, n


def main(argv):
    """Carry the rows and return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for a in ("before", "after", "moves", "renames"):
        ap.add_argument("--" + a, required=True)
    a = ap.parse_args(argv)
    moves = {(n, old): new for n, old, new in table(a.moves)}
    names = dict(table(a.renames))

    def read(path):
        with open(os.path.join(a.after, path), encoding="utf-8", newline="") as f:
            return f.read()

    out = {}
    try:
        for p in LISTS:
            out[p] = carry_list(read(p), moves, names)
    except ValueError as e:
        print(f"thread-role rows: {p}: {e}")
        return 1
    out[ROLES_H] = carry_usrs(read(ROLES_H), moves, names, read)
    for p, (text, n) in out.items():
        if n:
            with open(os.path.join(a.after, p), "w", encoding="utf-8", newline="") as f:
                f.write(text)
    print("thread-role rows: " + ", ".join(f"{os.path.basename(p)} {n}" for p, (_, n) in out.items()))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
