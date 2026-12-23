#!/usr/bin/env python3
"""Whether the sidecars of a golden can be what a capture writes.

  sidecar_check.py GOLDEN      exit 0 when every sidecar is sound, else 2

A golden is held to the bytes it was accepted with, so a capture that went
wrong must not be accepted: golden_manifest.py runs this before it writes a
manifest, oracle_goldens.py before it pins a digest. A sound sidecar names its
kind, ends in a whole line, holds a row at least, and every row has its
columns, a number of its own, a record and a tick not below the row before,
and no tick of 0. The trace's records are numbered without a gap, and its .gte
holds one row for each. A .cdirq numbers its commands (C), interrupts (I) and reads (R)
each for itself. The .cdctl dump is left out: openpete does not read it.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.psxtrace_format import FLAG_VBL_STAMP, read_header, read_records  # noqa: E402

# extension: least columns, the tick column the rows are written in order of.
# A .vsync row is written when the wait returns, after the queries inside it.
FORMS = {"vsync": (8, 6), "loads": (10, 3), "srand": (4, None), "cdsync": (8, 7), "vblpos": (10, 10), "spuq": (8, 6),
         "spureg": (9, 8), "padcmd": (5, None), "sio0": (4, None), "rcnt2": (5, None), "card": (4, None),
         "watch": (6, None), "cdirq": (5, None)}


def trace_problem(path):
    """Return what is wrong with the records of the trace at PATH or with their .gte rows, or None."""
    with open(path, "rb") as fp:
        header = read_header(fp)
        records = [(r.frame_no, r.pad2) for r in read_records(fp, header)]
    if len(records) != header.frame_count or [n for n, _ in records] != list(range(len(records))):
        return "its records are not numbered from 0 to its count"
    if header.flags & FLAG_VBL_STAMP and any(b < a for (_, a), (_, b) in zip(records, records[1:])):
        return "a record's VBLANK count is below the one before"
    gte = Path(f"{path}.gte")
    rows = [line.split() for line in gte.read_text().splitlines() if line[:1] != "#"] if gte.exists() else []
    if gte.exists() and ([row[0] for row in rows] != [str(n) for n in range(len(rows))] or not len(records) - 1 <= len(rows) <= len(records)
                         or any(len(row) != 6 for row in rows)):
        return "its .gte rows are not one per record, in order"
    return None


def problem(path):
    """Return what is wrong with the sidecar at PATH, or None."""
    kind = path.name.rsplit(".", 1)[1]
    least, column = FORMS[kind]
    text = path.read_text(errors="replace")
    if not text.startswith("psxtrace-" + kind):
        return f"does not begin with psxtrace-{kind}"
    if not text.endswith("\n"):
        return "ends inside a row"
    if kind == "cdirq":
        return next(filter(None, (rows_problem(kind, [line[1:] for line in text.splitlines() if line[:1] == part], least, column) for part in "CI")), None) \
            or rows_problem(kind, [line[1:] for line in text.splitlines() if line[:1] == "R"], least, column, False)
    return rows_problem(kind, [line for line in text.splitlines() if line[:1] not in ("#", "p")], least, column)


def rows_problem(kind, lines, least, column, needed=True):
    """Return what is wrong with the rows LINES of one numbering of a sidecar, or None; none at all is wrong when NEEDED."""
    seen, record, tick = set(), 0, 1
    for line in lines:
        row = line.split()
        try:
            number, at = int(row[0]), int(row[1])
            when = int(row[column]) if column and len(row) > column and row[column] != "-" else tick
        except (IndexError, ValueError):
            return f"row {line[:80]!r} cannot be read"
        if len(row) < least:
            return f"row {line[:80]!r} has {len(row)} columns of {least}"
        if kind != "vsync" and at < record or number in seen or when < tick:
            return f"row {line[:80]!r} is out of order, twice there or at tick 0"
        seen.add(number)
        record, tick = at, when
    return None if seen or not needed else "holds no row"


def problems(golden):
    """Return one line per unsound sidecar of the trace at GOLDEN."""
    golden = Path(golden)
    paths = [Path(f"{golden}.{kind}") for kind in FORMS]
    found = [(golden.name, trace_problem(golden))] + [(p.name, problem(p)) for p in paths if p.exists()]
    return [f"{name}: {what}" for name, what in found if what]


def main():
    """Check the golden named on the command line and return the exit code."""
    if len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
        print("usage: sidecar_check.py GOLDEN", file=sys.stderr)
        return 2
    found = problems(sys.argv[1])
    print("\n".join(found) or "every sidecar is sound")
    return 2 if found else 0


if __name__ == "__main__":
    sys.exit(main())
