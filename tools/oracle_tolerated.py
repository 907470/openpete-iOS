#!/usr/bin/env python3
"""The oracle's lists of tolerated differences: games/<game>/manifest/tolerated/.

A golden with known differences has one file per row of the gate:
<golden>.toml, <golden>-clock.toml for its clock row, <reference>-<golden>.toml
for a golden of a reference this checkout builds, and soak/<session>.toml for
a soak session. It holds every record at which openpete differs from the
golden, each with the values of both sides, under the cause that explains it:

  [measured]  the golden's digest and record count, and the build
  [causes]    a name and a sentence for each cause used below
  [gte]       "REC ops/hash/written ops/hash/written"   reference, openpete
  [vbl]       "REC reference openpete"                  VBLs since the last record
  [bursts]    "REGION FIRST LAST digest"                a burst outside a load
  [regions]   REGION = "count first last digest"        every tolerated region
  [counts]    NAME = N                                  on a clock row, what of the
              reference's openpete did not make: accesses_not_made (SPU
              registers), calls_not_made (libspu calls with the same record,
              site and arguments)

A digest folds openpete's hash of the region at each differing record. A run
must produce exactly these rows (tools/oracle_verdict.py), so an entry admits
one difference and not another at the same place.

  oracle_tolerated.py show LOG FILE       what the run and the file differ in
  oracle_tolerated.py rewrite LOG FILE [--cause NAME=TEXT] [--assign REGEX=NAME]
                                          write the run's rows to the file

LOG is the gate's log of a complete run (OPENPETE_ORACLE_LOG), made with
PSXTRACE_KEEP_GOING=1 when the list does not hold yet. `rewrite` prints the
difference first. A row keeps the cause its record had; a new one takes the
first --assign whose REGEX matches `CLASS ROW`, else it goes under `unnamed`,
which the gate refuses. A cause that was looked for and not found is
`unknown`, with a sentence that says what is known: the verdict line counts
those rows, baselines/oracle/unknown-causes.tsv holds each list to its number,
and `rewrite` raises one only with --more-unknown. Nothing runs this for you: a rewrite is a change to
review, row by row, and no hash is edited by hand.
"""
import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

try:
    import tomllib  # py 3.11+
except ModuleNotFoundError:  # pragma: no cover
    import tomli as tomllib  # type: ignore

ROOT = Path(__file__).resolve().parents[1]
CLASSES = ("gte", "vbl", "bursts")
UNNAMED = "unnamed"      # not looked at: refused
UNKNOWN = "unknown"      # looked at and not explained: counted, and the count may only fall
LIMITS = ROOT / "baselines/oracle/unknown-causes.tsv"
SIDE = r"\d+/[0-9a-f]{16}/[0-9a-f]{16}"
FORM = {
    "gte": re.compile(rf"(?P<rec>\d+) {SIDE} {SIDE}"),
    "vbl": re.compile(r"(?P<rec>\d+) -?\d+ -?\d+"),
    "bursts": re.compile(r"(?P<region>\S+) (?P<rec>\d+) (?P<last>\d+) [0-9a-f]{16}"),
    "regions": re.compile(r"(?P<count>\d+) (?P<rec>\d+) (?P<last>\d+) [0-9a-f]{16}"),
}
COUNTS = ("accesses_not_made", "calls_not_made")
LOG_WORD = {"gte": "gte", "vbl": "vbl", "bursts": "burst"}

HEADER = """# Every record at which openpete differs from this golden, with the values of
# both sides. Written by `python3 tools/oracle_tolerated.py rewrite LOG FILE`
# from a complete run and reviewed as a change; no value is edited by hand.
# docs/src/developer/psx-oracle.md, "Tolerated differences".
"""


class Malformed(Exception):
    """A list or a log that cannot be used."""


def golden_digest(golden):
    """Return the SHA-256 of the golden's trace and its GTE sidecar, which the rows are measured against."""
    h = hashlib.sha256()
    for path in (str(golden), str(golden) + ".gte"):
        with open(path, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                h.update(block)
    return h.hexdigest()


def key(cls, row):
    """Return what identifies a row's place: its region, if any, and its first record."""
    m = FORM[cls].fullmatch(row)
    return (int(m["rec"]), m.groupdict().get("region") or "")


def read_list(path):
    """Return the file at PATH as {measured, causes, gte, vbl, bursts: {row: cause}, regions}, or raise Malformed."""
    try:
        data = tomllib.loads(Path(path).read_text())
    except (OSError, ValueError) as e:
        raise Malformed(f"{path}: {e}") from e
    if set(data) - {"measured", "causes", "regions", "counts", *CLASSES} or not isinstance(data.get("measured"), dict):
        raise Malformed(f"{path}: unknown or missing table")
    out = {"measured": data["measured"], "causes": data.get("causes", {}), "regions": data.get("regions", {})}
    if set(out["measured"]) != {"golden", "records", "build"}:
        raise Malformed(f"{path}: [measured] holds golden, records and build")
    out["counts"] = data.get("counts", {})
    if set(out["counts"]) - set(COUNTS) or any(type(n) is not int or n <= 0 for n in out["counts"].values()):
        raise Malformed(f"{path}: [counts] holds {' and '.join(COUNTS)}, numbers above 0")
    for region, row in out["regions"].items():
        if not isinstance(row, str) or not FORM["regions"].fullmatch(row):
            raise Malformed(f"{path}: [regions] {region}: {row!r}")
    for cls in CLASSES:
        out[cls] = {}
        for cause, rows in data.get(cls, {}).items():
            for row in rows if isinstance(rows, list) else [None]:
                if not isinstance(row, str) or not FORM[cls].fullmatch(row) or row in out[cls]:
                    raise Malformed(f"{path}: [{cls}] {cause}: {row!r} is malformed or listed twice")
                out[cls][row] = cause
    return out


def unknown(listed):
    """Return how many of a list's rows stand under `unknown`."""
    return sum(cause == UNKNOWN for cls in CLASSES for cause in listed[cls].values())


def read_limits():
    """Return {list's path in the repository: the most rows it may hold under `unknown`}."""
    lines = LIMITS.read_text().splitlines() if LIMITS.exists() else []
    return {p: int(n) for p, n in (line.split("\t") for line in lines if line and not line.startswith("#"))}


def keep_limit(path, count, more):
    """Store COUNT as the limit of the list at PATH; raise Malformed when it is more than before and MORE is not set."""
    name = str(Path(path).resolve().relative_to(ROOT))
    limits = read_limits()
    if count > limits.get(name, 0) and not more:
        raise Malformed(f"{name}: {count} rows of unknown cause, {limits.get(name, 0)} before; --more-unknown accepts it")
    limits[name] = count
    LIMITS.parent.mkdir(parents=True, exist_ok=True)
    LIMITS.write_text("# rows of unknown cause per list of tolerated differences; tools/oracle_tolerated.py writes it\n"
                      + "".join(f"{p}\t{n}\n" for p, n in sorted(limits.items()) if n))


def unexplained(listed):
    """Return the causes used by a list's rows that have no sentence, `unnamed` always among them."""
    used = {cause for cls in CLASSES for cause in listed[cls].values()}
    return sorted(c for c in used if c == UNNAMED or not str(listed["causes"].get(c, "")).strip())


def clock_counts(log):
    """Return (covered, late, unmatched) of the last clock line in LOG, or None: how the replay of the reference's timing went."""
    row = re.findall(r"clock: vblpos delivered=\d+ covered=(\d+) late=(\d+) .*? spuq charged=\d+ unmatched=(\d+) ", log)
    return tuple(map(int, row[-1])) if row else None


def read_clock_counts(path):
    """Return {golden name: (covered, late, unmatched)} of a clock-counts.tsv; an absent file holds none."""
    rows = [line.split("\t") for line in Path(path).read_text().splitlines() if line and not line.startswith("#")] if Path(path).exists() else []
    out = {row[0]: tuple(map(int, row[1:])) for row in rows}
    if len(out) != len(rows) or any(len(row) != 3 for row in out.values()):
        raise Malformed(f"{path}: a golden twice, or a row that is not a name and three numbers")
    return out


def store_clock_counts(path, name, counts):
    """Write COUNTS as the row of golden NAME in PATH."""
    rows = dict(read_clock_counts(path), **{name: counts})
    Path(path).write_text("# How a green clock row replays each golden's timing: VBLANKs covered by a wait, VBLANKs late,\n"
                          "# libspu calls without their row; `tools/oracle_tolerated.py clock LOG FILE NAME` writes it.\n"
                          + "".join("\t".join(map(str, (n, *row))) + "\n" for n, row in sorted(rows.items())))


def read_log(log):
    """Return the rows of a run's LOG text: {gte, vbl, bursts: [rows], regions: {region: row}, counts}, or raise Malformed."""
    out = {}
    for cls, word in LOG_WORD.items():
        out[cls] = re.findall(rf"psxtrace: {word} row: (.*?)(?: NOT LISTED)?$", log, re.M)
        bad = [row for row in out[cls] if not FORM[cls].fullmatch(row)]
        if bad:
            raise Malformed(f"the log's {word} row {bad[0]!r} is malformed")
    made = re.findall(r" unmade=(\d+) of \d+;.* spureg charged=(\d+) of (\d+)", log)
    calls, charged, accesses = map(int, made[-1]) if made else (0, 0, 0)
    out["counts"] = {name: n for name, n in zip(COUNTS, (accesses - charged, calls)) if n}
    out["regions"] = {}
    for region, row in re.findall(r"psxtrace: region row: (\S+) (.*)$", log, re.M):
        if not FORM["regions"].fullmatch(row) or region in out["regions"]:
            raise Malformed(f"the log's region row {region} {row!r} is malformed or there twice")
        out["regions"][region] = row
    return out


def differences(listed, seen, records=None):
    """Return the sentences that say where the rows SEEN differ from the ones LISTED; none when they are the same.

    RECORDS is the record count of a run cut short: rows that lie past what it
    settled are not owed, and a region's row is a bound on its count."""
    out = []
    for cls in CLASSES:
        owed = [r for r in listed[cls] if records is None or settled(cls, r, records)]
        left = list(seen[cls])
        for row in owed:
            if row in left:
                left.remove(row)
            else:
                out.append(f"{cls}: listed and not in the run: {row}")
        out += [f"{cls}: in the run and not listed: {row}" for row in left]
    if records is None and listed["counts"] != seen["counts"]:
        out += [f"counts: {name}: listed {listed['counts'].get(name, 0)}, in the run {seen['counts'].get(name, 0)}"
                for name in COUNTS if listed["counts"].get(name, 0) != seen["counts"].get(name, 0)]
    for region in sorted(set(listed["regions"]) | set(seen["regions"])):
        want, got = listed["regions"].get(region), seen["regions"].get(region)
        if records is not None and (got is None or (want and within(got, want))):
            continue
        if want != got:
            out.append(f"regions: {region}: listed {want or 'nowhere'}, in the run {got or 'nowhere'}")
    return out


def within(got, want):
    """Whether a region's row of a run cut short can become the listed one: the same first record and no more of them."""
    a, b = (FORM["regions"].fullmatch(row) for row in (got, want))
    return a["rec"] == b["rec"] and int(a["count"]) <= int(b["count"]) and int(a["last"]) <= int(b["last"])


def settled(cls, row, records):
    """Whether a run of RECORDS records has seen the whole of a row: a burst heals, and an interval closes, one record later."""
    m = FORM[cls].fullmatch(row)
    end = int(m.groupdict().get("last") or m["rec"])
    return end <= records - (1 if cls == "vbl" else 2)


def build_id():
    """Return the content of the code a build of this tree has: the ids of core/ and games/ and PsyCross's pin."""
    def git(*args):
        """Run git in the tree and return its output."""
        return subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True, text=True).stdout.strip()
    if git("status", "--porcelain", "--", "core", "games/common", "third_party/PsyCross"):
        raise Malformed("core/, games/common/ or PsyCross has uncommitted changes: the build has no id")
    return "core %s, games/common %s, PsyCross %s" % tuple(
        git("rev-parse", "HEAD:" + p)[:12] for p in ("core", "games/common", "third_party/PsyCross"))


def carry_causes(old, seen, assign):
    """Return {class: {row: cause}} for the rows SEEN: the old cause of the row's place, else an assigned one, else `unnamed`."""
    out = {}
    for cls in CLASSES:
        before = {key(cls, row): cause for row, cause in old[cls].items()}
        out[cls] = {}
        for row in sorted(seen[cls], key=lambda r, c=cls: key(c, r)):
            named = next((name for rx, name in assign if re.search(rx, f"{cls} {row}")), UNNAMED)
            out[cls][row] = before.get(key(cls, row), named)
    return out


def format_list(listed):
    """Return the file's text."""
    quote = json.dumps
    out = [HEADER, "[measured]"] + [f"{k} = {quote(listed['measured'][k])}" for k in ("golden", "records", "build")]
    used = {cause for cls in CLASSES for cause in listed[cls].values()}
    out += ["", "[causes]"] + [f"{c} = {quote(listed['causes'].get(c, ''))}" for c in sorted(used)]
    for cls in CLASSES:
        out += ["", f"[{cls}]"]
        for cause in sorted(set(listed[cls].values())):
            rows = [f"    {quote(row)}," for row, c in listed[cls].items() if c == cause]
            out += [f"{cause} = ["] + rows + ["]"]
    out += ["", "[regions]"] + [f"{quote(region)} = {quote(row)}" for region, row in sorted(listed["regions"].items())]
    out += ["", "[counts]"] + [f"{k} = {n}" for k, n in listed["counts"].items()]
    return "\n".join(out) + "\n"


def complete_run(log):
    """Return (golden's path, record count) of a LOG that ran to the golden's end with nothing but unlisted rows, or raise Malformed."""
    opened = re.findall(r"psxtrace: opened (\S+): v\d+ frames=(\d+) ", log)
    summary = re.findall(r"psxtrace: summary: records=(\d+) frames_compared=(\d+) not_compared=0 skipped=0 ", log)
    if len(opened) != 1 or not summary or "openpete-exit: reason=psxtrace-eof" not in log or "psxtrace: verifier end: " not in log:
        raise Malformed("the log is not of a run that reached its golden's end")
    if {summary[-1][0], summary[-1][1]} != {opened[0][1]}:
        raise Malformed(f"the run compared {summary[-1][1]} of {opened[0][1]} records")
    failed = re.findall(r"psxtrace:   hard fail: (\S+)", log)
    if failed and not failed[-1].startswith("ratchet"):
        raise Malformed(f"the run failed with {failed[-1]}, which no list admits")
    return opened[0][0], int(opened[0][1])


def main():
    """Run the command and return the exit code: 0 the same, 1 a difference shown, 2 an unusable input."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("verb", choices=("show", "rewrite", "clock"))
    ap.add_argument("log")
    ap.add_argument("file")
    ap.add_argument("name", nargs="?", help="with `clock`: the golden's name in the clock-counts.tsv FILE")
    ap.add_argument("--cause", action="append", default=[], metavar="NAME=TEXT", help="the sentence for a cause")
    ap.add_argument("--more-unknown", action="store_true", help="accept more rows of unknown cause than before")
    ap.add_argument("--assign", action="append", default=[], metavar="REGEX=NAME", help="the cause of new rows that match")
    a = ap.parse_args()
    try:
        log = Path(a.log).read_text(errors="replace")
        golden, records = complete_run(log)
        if a.verb == "clock":
            if not a.name or clock_counts(log) is None:
                raise Malformed("a name and the log of a clock row are needed")
            store_clock_counts(a.file, a.name, clock_counts(log))
            return 0
        seen = read_log(log)
        old = read_list(a.file) if Path(a.file).exists() else dict({c: {} for c in CLASSES}, causes={}, regions={}, counts={})
        found = differences(old, seen)
        print("\n".join(found) or "the run and the list hold the same rows")
        if a.verb == "show":
            return 1 if found else 0
        new = carry_causes(old, seen, [tuple(x.rsplit("=", 1)) for x in a.assign])
        new["causes"] = dict(old["causes"], **dict(x.split("=", 1) for x in a.cause))
        new["regions"], new["counts"] = seen["regions"], seen["counts"]
        new["measured"] = {"golden": golden_digest(golden), "records": records, "build": build_id()}
        keep_limit(a.file, unknown(new), a.more_unknown)
    except (OSError, ValueError, Malformed) as e:
        print(f"oracle_tolerated: {e}", file=sys.stderr)
        return 2
    Path(a.file).parent.mkdir(parents=True, exist_ok=True)
    Path(a.file).write_text(format_list(new))
    print(f"oracle_tolerated: wrote {a.file}: " + ", ".join(f"{len(new[c])} {c}" for c in CLASSES) + f", {len(new['regions'])} regions; {unknown(new)} of unknown cause")
    if unexplained(new):
        print("oracle_tolerated: the gate refuses it until these causes are explained: " + " ".join(unexplained(new)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
