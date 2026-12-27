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
  [regions]   "REGION COUNT FIRST LAST digest"          a tolerated region
  [counts]    "NAME N"                                  on a clock row, what of the
              reference's openpete did not make: accesses_not_made (SPU
              registers), calls_not_made (libspu calls with the same record,
              site and arguments)

Each table's keys are causes and its values arrays of rows.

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
which the gate refuses. A recording that ends inside a disc read differs from
there on in every run, which stops at that record: --cut RECORD writes the rows
before it, and of the counts the calls. A cause that was looked for and not found is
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
CLASSES = ("gte", "vbl", "bursts", "regions", "counts")
UNNAMED = "unnamed"      # not looked at: refused
UNKNOWN = "unknown"      # looked at and not explained: counted, and the count may only fall
LIMITS = ROOT / "baselines/oracle/unknown-causes.tsv"
SIDE = r"\d+/[0-9a-f]{16}/[0-9a-f]{16}"
FORM = {
    "gte": re.compile(rf"(?P<rec>\d+) {SIDE} {SIDE}"),
    "vbl": re.compile(r"(?P<rec>\d+) -?\d+ -?\d+"),
    "bursts": re.compile(r"(?P<region>\S+) (?P<rec>\d+) (?P<last>\d+) [0-9a-f]{16}"),
    "regions": re.compile(r"(?P<region>\S+) (?P<count>\d+) (?P<rec>\d+) (?P<last>\d+) [0-9a-f]{16}"),
    "counts": re.compile(r"(?P<region>accesses_not_made|calls_not_made) [1-9]\d*"),
}
LOG_WORD = {"gte": "gte", "vbl": "vbl", "bursts": "burst", "regions": "region"}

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
    m = FORM[cls].fullmatch(row).groupdict()
    # A region or a count has one row a run, whatever its first record is.
    return (0 if cls in ("regions", "counts") else int(m["rec"]), m.get("region") or "")


def read_list(path):
    """Return the file at PATH as {measured, causes, and {row: cause} for each of CLASSES}, or raise Malformed."""
    try:
        data = tomllib.loads(Path(path).read_text())
    except (OSError, ValueError) as e:
        raise Malformed(f"{path}: {e}") from e
    if set(data) - {"measured", "causes", *CLASSES} or not isinstance(data.get("measured"), dict):
        raise Malformed(f"{path}: unknown or missing table")
    out = {"measured": data["measured"], "causes": data.get("causes", {})}
    if set(out["measured"]) != {"golden", "records", "build"}:
        raise Malformed(f"{path}: [measured] holds golden, records and build")
    for cls in CLASSES:
        out[cls] = {}
        for cause, rows in data.get(cls, {}).items():
            for row in rows if isinstance(rows, list) else [None]:
                if not isinstance(row, str) or not FORM[cls].fullmatch(row) or row in out[cls]:
                    raise Malformed(f"{path}: [{cls}] {cause}: {row!r} is malformed or listed twice")
                out[cls][row] = cause
        if len({key(cls, row) for row in out[cls]}) != len(out[cls]):
            raise Malformed(f"{path}: [{cls}] lists one place twice")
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


def read_log(log):
    """Return {class: [rows]} of a run's LOG text, or raise Malformed."""
    out = {}
    for cls, word in LOG_WORD.items():
        out[cls] = re.findall(rf"psxtrace: {word} row: (.*?)(?: NOT LISTED)?$", log, re.M)
        bad = [row for row in out[cls] if not FORM[cls].fullmatch(row)]
        if bad or len({key(cls, row) for row in out[cls]}) != len(out[cls]):
            raise Malformed(f"the log's {word} rows: {bad[0]!r} is malformed" if bad else f"the log has two {word} rows of one place")
    made = re.findall(r" unmade=(\d+) of \d+;.* spureg charged=(\d+) of (\d+)", log)
    calls, charged, accesses = map(int, made[-1]) if made else (0, 0, 0)
    out["counts"] = [f"{name} {n}" for name, n in (("accesses_not_made", accesses - charged), ("calls_not_made", calls)) if n]
    return out


def differences(listed, seen, records=None, stopped=False):
    """Return the sentences that say where the rows SEEN differ from the ones LISTED; none when they are the same.

    RECORDS is the record count of a run cut short: rows that lie past what it
    settled are not owed, a region's row is a bound on its count and last
    record, and what the reference made to its end cannot be counted. A run
    STOPPED at a divergence made every call up to it, so its calls are compared;
    a region that begins to differ in its last record is the divergence itself."""
    out = []
    for cls in CLASSES:
        if records is not None and cls == "counts":
            calls = [[r for r in rows[cls] if r.startswith("calls_not_made ")] if stopped else [] for rows in (listed, seen)]
            out += [f"counts: listed {calls[0] or 'none'}, in the run {calls[1] or 'none'}"] if calls[0] != calls[1] else []
            continue
        owed = [r for r in listed[cls] if records is None or settled(cls, r, records)]
        left = [r for r in seen[cls] if not (stopped and cls == "regions" and int(FORM[cls].fullmatch(r)["rec"]) == records - 1)]
        for row in owed:
            same = next((r for r in left if r == row or cls == "regions" and records is not None and within(r, row, records)), None)
            if same:
                left.remove(same)
            else:
                out.append(f"{cls}: listed and not in the run: {row}")
        # A region that began to differ just before the cut is seen and not owed.
        if records is not None and cls == "regions":
            left = [r for r in left if not any(within(r, row, records) for row in listed[cls])]
        out += [f"{cls}: in the run and not listed: {row}" for row in left]
    return out


def within(got, want, records):
    """Whether a region's row of a run of RECORDS records can become the listed one: the listed one itself where its last record was reached, else the same region and first record, and no more of them."""
    a, b = (FORM["regions"].fullmatch(row) for row in (got, want))
    if int(b["last"]) <= records - 2:
        return got == want
    return (a["region"], a["rec"]) == (b["region"], b["rec"]) and int(a["count"]) <= int(b["count"]) and int(a["last"]) <= int(b["last"])


def settled(cls, row, records):
    """Whether a run of RECORDS records has seen the whole of a row: a burst heals, and an interval closes, one record later."""
    m = FORM[cls].fullmatch(row)
    end = int(m["rec"]) if cls == "regions" else int(m.groupdict().get("last") or m["rec"])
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
    return "\n".join(out) + "\n"


def before_cut(seen, cut):
    """Return the rows of SEEN that lie before record CUT, and of the counts the calls."""
    out = {cls: [r for r in seen[cls] if int(FORM[cls].fullmatch(r).groupdict().get("last") or key(cls, r)[0]) < cut] for cls in CLASSES if cls != "counts"}
    return dict(out, counts=[r for r in seen["counts"] if r.startswith("calls_not_made ")])


def cut_run(log, cut):
    """Return (golden's path, record count) of a LOG that compared every record before CUT, or raise Malformed."""
    opened = re.findall(r"psxtrace: opened (\S+): v\d+ frames=(\d+) ", log)
    summary = re.findall(r"psxtrace: summary: records=(\d+) frames_compared=(\d+) not_compared=0 skipped=0 ", log)
    if len(opened) != 1 or len(summary) != 1 or summary[0][0] != summary[0][1] or int(summary[0][0]) <= cut or "psxtrace: verifier end: " not in log:
        raise Malformed(f"the log is not of a run that compared every record up to {cut}")
    return opened[0][0], int(opened[0][1])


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
    ap.add_argument("verb", choices=("show", "rewrite"))
    ap.add_argument("log")
    ap.add_argument("file")
    ap.add_argument("--cause", action="append", default=[], metavar="NAME=TEXT", help="the sentence for a cause")
    ap.add_argument("--more-unknown", action="store_true", help="accept more rows of unknown cause than before")
    ap.add_argument("--assign", action="append", default=[], metavar="REGEX=NAME", help="the cause of new rows that match")
    ap.add_argument("--cut", type=int, metavar="RECORD", help="the record at which the recording's last read is open")
    a = ap.parse_args()
    try:
        log = Path(a.log).read_text(errors="replace")
        golden, records = complete_run(log) if a.cut is None else cut_run(log, a.cut)
        seen = read_log(log) if a.cut is None else before_cut(read_log(log), a.cut)
        old = read_list(a.file) if Path(a.file).exists() else dict({c: {} for c in CLASSES}, causes={})
        found = differences(old, seen)
        print("\n".join(found) or "the run and the list hold the same rows")
        if a.verb == "show":
            return 1 if found else 0
        new = carry_causes(old, seen, [tuple(x.rsplit("=", 1)) for x in a.assign])
        new["causes"] = dict(old["causes"], **dict(x.split("=", 1) for x in a.cause))
        new["measured"] = {"golden": golden_digest(golden), "records": records, "build": build_id()}
        keep_limit(a.file, unknown(new), a.more_unknown)
    except (OSError, ValueError, Malformed) as e:
        print(f"oracle_tolerated: {e}", file=sys.stderr)
        return 2
    Path(a.file).parent.mkdir(parents=True, exist_ok=True)
    Path(a.file).write_text(format_list(new))
    print(f"oracle_tolerated: wrote {a.file}: " + ", ".join(f"{len(new[c])} {c}" for c in CLASSES) + f"; {unknown(new)} of unknown cause")
    if unexplained(new):
        print("oracle_tolerated: the gate refuses it until these causes are explained: " + " ".join(unexplained(new)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
