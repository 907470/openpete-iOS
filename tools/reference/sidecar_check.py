#!/usr/bin/env python3
"""Whether the sidecars of a golden can be what a capture writes.

  sidecar_check.py GOLDEN      exit 0 when every sidecar is sound, else 2

A golden is held to the bytes it was accepted with, so a capture that went
wrong must not be accepted: golden_manifest.py runs this before it writes a
manifest, oracle_goldens.py before it pins a digest. A sound sidecar names its
kind and ends in a whole line; its rows have the columns of their kind, are
numbered without a gap, name a record and a tick not below the row before and
no tick of 0, and are as many as its last line says. The trace's records are
numbered without a gap, and its .gte holds one row for each. A .cdirq numbers
its commands (C), interrupts (I) and reads (R) each for itself. The .cdctl
dump is left out: openpete does not read it.
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.psxtrace_format import FLAG_VBL_STAMP, read_header, read_records  # noqa: E402

# One letter a column: d a number, x a hexadecimal one, h a hash, w a word, D X W the same
# or `-` where the recorder has nothing to say; `*` lets more columns follow.
# A tick is always a number.
COLUMN = {"d": r"-?\d+", "x": r"0x[0-9A-Fa-f]+", "w": r"[a-z]+", "D": r"-?\d+|-", "X": r"0x[0-9A-Fa-f]+|-", "W": r"[a-z]+|\d+|-", "h": r"[0-9a-f]{16}"}
# kind: columns, those a row may end before, the tick column its rows are written
# in order of (a .vsync row when its wait returns, after the queries inside it),
# whether the numbering has no gap, and the trailer's name for the row count.
# A row of the kinds in RUNS stands for as many calls as the named column says;
# the queries a recorder skips are in a .vsync trailer alone, among its calls
# (`earlier`) or beside them (`ares`).
# A run is at least 1 and no longer than the loaders of core/diag/psxtrace_schedule.c
# take: SCHED_POLL_RUN_MAX for a poll, what 32 bits hold for a query, one for a
# wait, and for the VBLANKs of .sio0 what is left below SCHED_VBL_MAX.
RUNS = {"vsync": 8, "cdsync": 5, "spuxfer": 5, "sio0": 3}
LONGEST = {"cdsync": 65536, "spuxfer": 65536}
VBL_MAX = 1 << 26


def longest(kind, row):
    """Return the longest run ROW of KIND can stand for."""
    if kind == "sio0":
        return VBL_MAX - int(row[2])
    return LONGEST.get(kind, 0xFFFFFFFF if kind != "vsync" or row[2] == "-1" else 1)


FORMS = {
    "vsync": ("dddddddddx", 2, 6, False, "calls"),
    "loads": ("ddddddxxDDDDW", 3, 3, True, "reads issued"),
    "srand": ("dddx", 0, None, True, "calls"),
    "cdsync": ("ddddddxd", 0, 7, False, "calls"),
    "spuxfer": ("ddddddxd", 0, 7, False, "calls"),
    "vblpos": ("dddwxXdXDDdXDD", 3, 10, True, "rows"),
    "spuq": ("dddwxxd*", 0, 6, True, "rows"),
    "spureg": ("ddddwxxXd", 0, 8, True, "rows"),
    "padcmd": ("ddddx", 0, None, True, "commands"),
    "sio0": ("dddd", 0, None, True, "served"),
    "rcnt2": ("dddxx", 0, None, True, "reads"),
    "card": ("dddd*", 0, None, True, "starts"),
    "mem": ("ddh", 0, None, True, "rows"),
    "evcb": ("ddxx", 0, None, True, "words"),
    "watch": ("dddxxxd", 1, None, True, "writes"),
    "cdirq C": ("dddxxd*", 0, None, True, "commands"),
    "cdirq I": ("ddddd*", 0, None, True, "interrupts"),
    "cdirq R": ("dddxdx", 0, None, True, "reads"),
}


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
                         or not all(re.fullmatch(r"\d+ \d+( (0|[0-9a-f]{16})){3} \d+", " ".join(row)) for row in rows)):
        return "its .gte rows are not one per record, in order"
    return None


def pattern(kind):
    """Return the regular expression a row of KIND matches whole."""
    columns, optional, *_ = FORMS[kind]
    more = columns.endswith("*")
    parts = [f"(?:{COLUMN[c]})" for c in columns.rstrip("*")]
    fixed = parts[:len(parts) - optional]
    tail = "".join(f"(?: {p}" for p in parts[len(fixed):]) + ")?" * optional
    return re.compile(" ".join(fixed) + tail + (r"(?: \S+)*" if more else ""))


# How many fields a libspu call of each kind has, as the loader reads them.
SPUQ_FIELDS = {"setkey": (9,), "keystatus": (8,), "allkeys": (8,), "voiceattr": (9, 22), "spuwrite": (10, 11)}
CARD_STEPS = 65536   # SCHED_CARD_STEPS_MAX
UNREAD = {
    "loads": lambda row, last: (row[8] == "-") != (row[-1] in ("pending", "reissued")) or row[8] == "-" and row[8:12] != ["-"] * 4,
    "card": lambda row, last: len(row) > 4 and not int(row[4]) == len(row) - 5 <= CARD_STEPS or not all(x.isdigit() for x in row),
    "padcmd": lambda row, last: not 0 <= int(row[2]) < VBL_MAX,
    "sio0": lambda row, last: not 0 <= int(row[2]) < VBL_MAX or last is not None and int(row[2]) < int(last[2]) + int(last[3]),
    "spuq": lambda row, last: len(row) not in SPUQ_FIELDS.get(row[3], ()),
    "vsync": lambda row, last: int(row[5]) <= 0,
}


def rows_problem(kind, lines, trailer):
    """Return what is wrong with the rows LINES of KIND, or None."""
    _, _, column, gapless, counted = FORMS[kind]
    form, record, tick, seen, calls = pattern(kind), 0, 1, set(), 0
    run, last, unread = RUNS.get(kind), None, UNREAD.get(kind, lambda *_: False)
    for line in lines:
        text = " ".join(line.split())
        if not form.fullmatch(text):
            return f"row {line[:80]!r} is not of the form {FORMS[kind][0]}"
        row = text.split(" ")
        number, at, when = int(row[0]), int(row[1]), int(row[column]) if column else tick
        if gapless and number != len(seen):
            return f"row {line[:80]!r} is not number {len(seen)}"
        if number in seen or kind != "vsync" and at < record or when < tick:
            return f"row {line[:80]!r} is out of order, twice there or at tick 0"
        seen.add(number)
        record, tick = at, when
        length = int(row[run]) if run is not None and len(row) > run else 1
        if not 1 <= length <= longest(kind, row):
            return f"row {line[:80]!r} stands for {length} calls"
        if unread(row, last):
            return f"row {line[:80]!r} is not one openpete's loader reads whole"
        calls, last = calls + length, row
    skipped = sum(int(n) for n in re.findall(r"\b(?:pending|dropped|query_skipped)=(\d+)", trailer))
    said = re.search(rf"\b{counted}=(\d+)", trailer)
    if not said or int(said[1]) not in (calls, calls + skipped):
        return f"accounts for {calls}, its last line says {counted}={said[1] if said else 'nothing'}"
    return None


def problem(path):
    """Return what is wrong with the sidecar at PATH, or None."""
    kind = path.name.rsplit(".", 1)[1]
    text = path.read_text(errors="replace")
    if not text.startswith("psxtrace-" + kind):
        return f"does not begin with psxtrace-{kind}"
    if not text.endswith("\n"):
        return "ends inside a row"
    lines = text.splitlines()[1:]
    trailer = lines[-1] if lines and lines[-1].startswith("# ") else ""
    rows = [line for line in lines if line and line[0] != "#"]
    if not rows:
        return "holds no row"
    if kind != "cdirq":
        return rows_problem(kind, rows, trailer)
    if any(line[:2] not in ("C ", "I ", "R ") for line in rows):
        return "holds a row that is no command, interrupt or read"
    return next(filter(None, (rows_problem(f"cdirq {part}", [line[2:] for line in rows if line[0] == part], trailer) for part in "CIR")), None)


def problems(golden):
    """Return one line per unsound sidecar of the trace at GOLDEN."""
    golden = Path(golden)
    paths = [Path(f"{golden}.{kind}") for kind in dict.fromkeys(k.split()[0] for k in FORMS)]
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
