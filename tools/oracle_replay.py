#!/usr/bin/env python3
"""What openpete says about replaying a golden, stored per golden and compared exactly.

A replayed run is deterministic: which sidecars it loaded, how many waits,
queries, reads, seeds, VBLANK positions, libspu calls and GTE commands it met,
answered or left over depend on the golden, the game and openpete's timing,
not on the renderer, the window or the build. games/<game>/manifest/replay.txt
holds those numbers for each golden and timing:

  [psxtrace-demo-20k clock]
  loaded schedule waited VSync rows and = 29409 763691 175 23
  ended clock vblpos delivered covered late = 11188 10687 76 ...

A line is named by its group and its first words, and holds every number of
its text in order. A run says exactly the stored lines; one that is missing,
twice there, new or with another number is a finding. `loaded` lines come
before the first record, so a short run that was asked for says the same ones,
and says each `ended` line once with numbers of its own.

  oracle_replay.py show LOG FILE ROW     what differs from the stored block
  oracle_replay.py write LOG FILE ROW RESULT CAUSE
                                         store the block of a full run, reviewed
                                         as a change like any other

`write` takes a log only with RESULT, the gate's verdict of that very log
(OPENPETE_ORACLE_LOG and OPENPETE_ORACLE_RESULT of one run): every check it owes
ran, the stored numbers are all it found, and nothing was added to the row.
CAUSE is a sentence that says what moved the numbers; it is stored with them as
`cause: ...`.

ROW is "GOLDEN TIMING", and "GOLDEN TIMING VBLS" for a run that is always ended at
that VBLANK count: a run ended there is held to the `ended` lines too.
"""
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oracle_rows  # noqa: E402  (the path is set above)

HEADER = """# How a green run replays each golden: every number openpete prints about it, by
# golden and timing. Written by `python3 tools/oracle_replay.py write` from a run
# the gate judged, and reviewed as a change; no number is edited by hand.
# docs/src/developer/psx-oracle.md, "The replay's numbers".
"""
# The lines that depend on the golden and on nothing a renderer change moves.
# A `gte row:` or `vbl row:` belongs to the list of tolerated differences.
# What openpete's own VSync and SPU clock did is no stored number: the judge holds it to the recording (check_own_vsync, check_own_spu_clock).
LINE = re.compile(r"((?:psxtrace: +(?!schedule: own (?:VSync|SPU clock): )(?:schedule|clock replay|clock|loop|card|vbl deltas|gte|anchor armed): "
                  r"|cdrom: controller|delivery: (?:held: |D=)|input-log: slot-0 staging: ).*)$", re.M)
# A srand call whose own argument was not the reference's seed, which replaced it.
SEED = re.compile(r"(thunks: schedule: srand\(.*)$", re.M)
READ = re.compile(r"(cd: schedule: .*)$", re.M)
# Lines whose order and place count as well as their number, each digested: a read's call, its announcement and the record
# and VBL its completion reached the game in, a music stream's start, and what the verifier absorbed.
PLACED = (("disc reads completed", re.compile(r"((?:thunks: CdRead sectors=|cd: schedule: |cd: read complete ).*)$", re.M)),
          ("music streams started", re.compile(r"(music: stream start: .*)$", re.M)),
          ("transients and bursts", re.compile(r"psxtrace: (CD-load transient absorbed: .*|\w+ burst: .*)$", re.M)))
# What the golden was opened as, and the policy its VBLANK deltas were judged by.
OPENED = re.compile(r"psxtrace: opened .*?: (v\d+ frames=\d+ regions=\d+ flags=\S+ has_ram=\d anchor_pc=\S+ table=\S+)")
POLICY = re.compile(r"psxtrace: vbl deltas: policy=(\w+)")
# The last line before the first record.
START = "psxtrace: anchor armed: "
NUMBER = re.compile(r"0x[0-9A-Fa-f]+|\b[0-9a-f]{16}\b|(?<![\w.])-?\d+(?!\w)")
ROW = re.compile(r"(loaded|ended) ([A-Za-z][^=]*?) = (.*)")


# The file a line was read from, which may have a space in its name; `answered from the reference's rows` is no path.
PATH = re.compile(r" from (?:[A-Za-z]:|\.{0,2}[/\\]|\w[^ ]*[/\\]).*$| from \S+$")
# Where and why a run stopped at a divergence, whole.
STOP = re.compile(r"psxtrace: DIVERGED (\(.*)$", re.M)
# A line a run says only once it has started a stream, which one cut short need not have.
LATE = {("ended", "cdrom controller streams CdlReadS compared with")}


class Malformed(Exception):
    """A stored block or a log that cannot be read."""


def name_of(line):
    """Return the name of a replay line: its first words, numbers and paths left out."""
    words = re.findall(r"[A-Za-z]\w*", NUMBER.sub(" ", re.sub(r"policy=\w+", "", line.replace("psxtrace:", "", 1))))
    return " ".join(words[:6])


def read_log(log):
    """Return {(group, name): numbers} of the replay lines in LOG, or raise Malformed when one is twice there."""
    out, group = {}, "loaded"
    for line in LINE.findall(log):
        text = PATH.sub("", line)
        key = (group, name_of(text))
        if key in out:
            raise Malformed(f"the log says twice: {' '.join(key)}")
        out[key] = " ".join(NUMBER.findall(text))
        if START in line:
            group = "ended"
    if group == "loaded":
        raise Malformed("the log does not say that the anchor was armed")
    for group, name, form in (("loaded", "golden", OPENED), ("ended", "vbl deltas policy", POLICY)):
        out[(group, name)] = " ".join(form.findall(log)) or "none"
    stops = STOP.findall(log) + re.findall(r"psxtrace: schedule: consumed .*FAILED: (.*)$", log, re.M)
    if stops:
        out[("ended", "stop")] = "; ".join(stops)
    for name, lines in (("disc reads", READ.findall(log)), *((name, form.findall(log)) for name, form in PLACED), ("srand arguments replaced", SEED.findall(log))):
        out[("ended", name)] = f"{len(lines)} {hashlib.sha256(chr(10).join(lines).encode()).hexdigest()[:16]}"
    return out


def read_file(path):
    """Return {row: {(group, name): numbers}} of a replay.txt; an absent file holds none."""
    return read_blocks(path)[0]


def read_blocks(path):
    """Return the rows of a replay.txt as read_file does, and {row: the cause stored with it}."""
    out, causes, block, row = {}, {}, None, ""
    for line in Path(path).read_text().splitlines() if Path(path).exists() else []:
        if not line or line.startswith("#"):
            continue
        if line[0] == "[" and line[-1] == "]" and line[1:-1] not in out:
            row = line[1:-1]
            block = out[row] = {}
            continue
        if line.startswith("cause: ") and block == {} and row not in causes:
            causes[row] = line[len("cause: "):]
            continue
        m = ROW.fullmatch(line)
        if not m or block is None or (m[1], m[2]) in block:
            raise Malformed(f"{path}: {line!r} is no row, or twice there")
        block[(m[1], m[2])] = m[3]
    return out, causes


def write_file(path, rows, causes=None):
    """Write ROWS to PATH, each with its cause where CAUSES has one."""
    out = [HEADER]
    for row in sorted(rows):
        why = (causes or {}).get(row)
        out.append(f"[{row}]\n" + (f"cause: {why}\n" if why else "") + "".join(f"{group} {name} = {numbers}\n" for (group, name), numbers in rows[row].items()))
    Path(path).write_text("\n".join(out))


def differences(stored, seen, short=False, gte=True):
    """Return one line per difference between a STORED block and what a run said.

    A run cut SHORT says every `ended` line with other numbers. A run without the GTE row (GTE false) does not say its lines."""
    out = []
    for key in dict.fromkeys([*stored, *seen]):
        want, got = stored.get(key), seen.get(key)
        if not gte and key[1].startswith("gte ") and got is None:
            continue
        if short and got is None and key in LATE:
            continue
        same = want == got if not short or key[0] == "loaded" else (want is None) == (got is None)
        if not same:
            out.append(f"{' '.join(key)}: stored {'nothing' if want is None else want}, in the run {'nothing' if got is None else got}")
    return out


def held(log, path, row, result):
    """Raise Malformed unless RESULT is the gate's verdict of LOG for ROW of the file at PATH, whole and with no finding but the stored numbers."""
    try:
        said = json.loads(Path(result).read_text())
        name, _, judged = said["replay"].rpartition(":")
        others = sorted({f["check"] for f in said["findings"]} - {"replay"})
        whole = said["owed"] == said["ran"] and "replay" in said["ran"]
        # Every record is compared under the first; a runahead row names its depth.
        ahead = re.search(r" runahead (\d+)$", row)
        own = {"PSXTRACE_KEEP_GOING=1", *(("--runahead", ahead[1], f"--runahead={ahead[1]}") if ahead else ())}
        added = [w for w in said["with"] if w not in own] + said["allowed"]
        records = said["records"], said["golden_records"]
    except (ValueError, KeyError, TypeError) as e:
        raise Malformed(f"{result} is no verdict of the gate: {e!r}") from e
    if said["log"] != hashlib.sha256(Path(log).read_bytes()).hexdigest():
        raise Malformed(f"{result} is not the verdict of {log}")
    if judged != row or Path(name).resolve() != Path(path).resolve():
        raise Malformed(f"the run was judged by {judged} of {name}, not by {row} of {path}")
    if not whole:
        raise Malformed("a check the run owes did not run: " + (" ".join(sorted({*said["owed"]} - {*said["ran"]})) or "none is named"))
    if others:
        raise Malformed("the gate found more than the stored numbers, which comes first: " + " ".join(others))
    if added:
        raise Malformed("the run is not the row as it stands; it was given: " + "; ".join(added))
    if records[0] < 1 or not re.search(r" (?:stock|clock) \d+$", row) and records[0] != records[1]:
        raise Malformed(f"the run compared {records[0]} of {records[1]} records")


def main():
    """Run the command and return the exit code: 0 the same or written, 1 a difference shown, 2 an unusable input."""
    if len(sys.argv) != {"show": 5, "write": 7}.get(sys.argv[1] if len(sys.argv) > 1 else ""):
        print("usage: oracle_replay.py show LOG FILE ROW | write LOG FILE ROW RESULT CAUSE", file=sys.stderr)
        return 2
    verb, log, path, row = sys.argv[1:5]
    try:
        text = Path(log).read_text(errors="replace")
        (rows, causes), seen = read_blocks(path), read_log(text)
        # A run to the golden's end, or one ended at the VBLANK count its row is named by.
        limit = re.fullmatch(r".* (?:stock|clock) ([1-9]\d*)", row)
        if not re.search(r"^openpete-exit: reason=" + ("frame-limit" if limit else "psxtrace-eof") + r"\b", text, re.M):
            raise Malformed("the run ended " + (f"otherwise than at VBLANK {limit[1]}" if limit else "before the golden did"))
        if verb == "write":
            held(log, path, row, sys.argv[5])
            causes[row] = oracle_rows.sentence(sys.argv[6])
    except (OSError, Malformed, oracle_rows.Refused) as e:
        print(f"oracle_replay: {e}", file=sys.stderr)
        return 2
    found = differences(rows.get(row, {}), seen)
    print("\n".join(found) or "the run says what is stored")
    if verb == "show":
        return 1 if found else 0
    if found:
        rows[row] = seen
        write_file(path, rows, causes)
    return 0


if __name__ == "__main__":
    sys.exit(main())
