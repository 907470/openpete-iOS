#!/usr/bin/env python3
"""Whether the sidecars of a golden can be what a capture writes.

  sidecar_check.py GOLDEN      exit 0 when every sidecar is sound, else 2
  sidecar_check.py --missing GOLDEN -- CAPTURE_ARGS
                               name the sidecars those options record that are not there

A golden is held to the bytes it was accepted with, so a capture that went
wrong must not be accepted: golden_manifest.py runs this before it writes a
manifest, oracle_goldens.py before it pins a digest. A sound sidecar names its
kind and ends in a whole line; its rows have the columns of their kind, are
numbered without a gap, name a record and a tick not below the row before and
no tick of 0, and are as many as its last line says. The trace's records are
numbered without a gap, and its .gte holds one row for each. A .cdirq numbers
its commands (C), interrupts (I) and reads (R) each for itself; the rows of a
.cardwin are commands. A card image is 128 KB, and a .wav is as long as its
header says and not silent. The .cdctl dump is left out: openpete does not
read it.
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
    "vblpos": ("dddwxXdXDDdXDDW", 4, 10, True, "rows"),
    "spuq": ("dddwxxd*", 0, 6, True, "rows"),
    "spureg": ("ddddwxxXd", 0, 8, True, "rows"),
    "padcmd": ("ddddx", 0, None, True, "commands"),
    "sio0": ("dddd", 0, None, True, "served"),
    "rcnt2": ("dddxx", 0, None, True, "reads"),
    "card": ("dddd*", 0, None, True, "starts"),
    "mem": ("ddh", 0, None, True, "rows"),
    "evcb": ("ddxx", 0, None, True, "words"),
    "movie": ("ddd", 0, None, True, "counts"),
    "watch": ("dddxxxd", 1, None, True, "writes"),
    "cdirq C": ("dddxxd*", 0, None, True, "commands"),
    "cdirq I": ("ddddd*", 0, None, True, "interrupts"),
    "cdirq R": ("dddxdx", 0, None, True, "reads"),
    "cardwin C": ("ddddddd", 0, 6, True, "commands"),
}
# The kinds whose rows begin with a letter that names their form.
LETTERED = {"cdirq": "CIR", "cardwin": "C"}


# The file beside the golden that each option of a recipe's CAPTURE_ARGS makes.
RECORDS = {"--cd-read-pc": "loads", "--vsync-pc": "vsync", "--srand-pc": "srand", "--watch-word": "watch", "--cd-irq": "cdirq", "--pad-cmds": "padcmd",
           "--cdsync-pc": "cdsync", "--spuxfer-pc": "spuxfer", "--sio0-word": "sio0", "--card-active": "card", "--card-window": "cardwin",
           "--event-table": "evcb", "--memory": "mem", "--rcnt2-pc": "rcnt2", "--vblpos": "vblpos", "--spuq": "spuq", "--spureg": "spureg"}
# Those the recordings of the earlier reference lack though their recipes have the option: a new capture owes them, and its manifest
# holds them from then on.
RECORDS_NOW = {**RECORDS, "--bk2": "movie", "--card-export-end": "card1-end.mcd", "--spu-dump": "wav"}


def missing(golden, capture_args, records=None):
    """Return the paths of the files a capture of GOLDEN with CAPTURE_ARGS makes, by RECORDS or the table given, that are not there."""
    records = RECORDS if records is None else records
    owed = [f"{golden}.{kind}" for kind in ["gte", *dict.fromkeys(records[a] for a in capture_args if a in records)]]
    return [path for path in owed if not Path(path).is_file()]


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


# How many fields a libspu call of each kind has, as the loader reads them; a spuwrite names the voices that sound, of which there are 24.
SPUQ_FIELDS = {"setkey": (9,), "keystatus": (8,), "allkeys": (8,), "voiceattr": (9, 22), "spuwrite": range(10, 10 + 24 + 1)}
# How many fields a .vblpos row has, by the file's version (load_vblpos).
VBLPOS_FIELDS = {"1": (10, 11), "2": (13, 14), "3": (15,)}
CARD_STEPS = 65536   # SCHED_CARD_STEPS_MAX
UNREAD = {
    "loads": lambda row, last: (row[8] == "-") != (row[-1] in ("pending", "reissued")) or row[8] == "-" and row[8:12] != ["-"] * 4,
    "card": lambda row, last: len(row) > 4 and not int(row[4]) == len(row) - 5 <= CARD_STEPS or not all(x.isdigit() for x in row),
    "padcmd": lambda row, last: not 0 <= int(row[2]) < VBL_MAX,
    "sio0": lambda row, last: not 0 <= int(row[2]) < VBL_MAX or last is not None and int(row[2]) < int(last[2]) + int(last[3]),
    "spuq": lambda row, last: len(row) not in SPUQ_FIELDS.get(row[3], ()),
    "vsync": lambda row, last: int(row[5]) <= 0,
}


def positions_problem(lines, version, trailer):
    """Return what is wrong with the .vblpos rows LINES as rows of VERSION, or None: their columns, and how many wait for a load or a store."""
    accesses = {"load": 0, "store": 0, "-": 0}
    for row in map(str.split, lines):
        named, access = [x != "-" for x in row[11:13]], row[14] if version == "3" and len(row) == 15 else None
        if len(row) not in VBLPOS_FIELDS.get(version, ()) or named and named[0] != named[1] or access is not None and (access not in accesses or named[0] != (access != "-")):
            return f"row {' '.join(row)[:80]!r} is not one of version {version}"
        accesses[access or ("load" if named and named[0] else "-")] += 1
    for word, access in (("read_resolved", "load"), ("store_resolved", "store")):
        said = re.search(rf"\b{word}=(\d+)", trailer)
        if (said or accesses[access]) and (not said or int(said[1]) != accesses[access]):
            return f"has {accesses[access]} rows at a {access}, its last line says {word}={said[1] if said else 'nothing'}"
    return None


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
    if kind not in LETTERED:
        return rows_problem(kind, rows, trailer) or (kind == "vblpos" and positions_problem(rows, text.split(None, 2)[1], trailer)) or None
    if any(line[0] not in LETTERED[kind] or line[1:2] != " " for line in rows):
        return "holds a row of no form it has"
    return next(filter(None, (rows_problem(f"{kind} {part}", [line[2:] for line in rows if line[0] == part], trailer) for part in LETTERED[kind])), None)


def image_problem(path):
    """Return what is wrong with the card image or the sound file at PATH, or None."""
    data = path.read_bytes()
    if path.suffix == ".mcd":
        return None if len(data) == 128 * 1024 else f"is {len(data)} bytes long, a card holds {128 * 1024}"
    if data[:4] != b"RIFF" or data[36:40] != b"data" or int.from_bytes(data[40:44], "little") != len(data) - 44:
        return "is not as long as its header says"
    return None if any(data[44:]) else "is silent"


def problems(golden):
    """Return one line per unsound sidecar of the trace at GOLDEN."""
    golden = Path(golden)
    paths = [Path(f"{golden}.{kind}") for kind in dict.fromkeys(k.split()[0] for k in FORMS)]
    found = [(golden.name, trace_problem(golden))] + [(p.name, problem(p)) for p in paths if p.exists()]
    images = [Path(f"{golden}{end}") for end in (".card1-end.mcd", ".wav")]
    found += [(p.name, image_problem(p)) for p in images if p.exists()]
    return [f"{name}: {what}" for name, what in found if what]


def main():
    """Check the golden named on the command line, or name what it lacks, and return the exit code."""
    if len(sys.argv) > 3 and sys.argv[1] == "--missing" and sys.argv[3] == "--":
        print("\n".join(missing(sys.argv[2], sys.argv[4:])))
        return 0
    if len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
        print("usage: sidecar_check.py GOLDEN", file=sys.stderr)
        return 2
    found = problems(sys.argv[1])
    print("\n".join(found) or "every sidecar is sound")
    return 2 if found else 0


if __name__ == "__main__":
    sys.exit(main())
