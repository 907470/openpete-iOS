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
  oracle_replay.py write LOG FILE ROW    store the block of a full run,
                                         reviewed as a change like any other

ROW is "GOLDEN TIMING", and "GOLDEN TIMING VBLS" for a run that is always ended at
that VBLANK count: a run ended there is held to the `ended` lines too.
"""
import hashlib
import re
import sys
from pathlib import Path

HEADER = """# How a green run replays each golden: every number openpete prints about it, by
# golden and timing. Written by `python3 tools/oracle_replay.py write LOG FILE ROW`
# and reviewed as a change; no number is edited by hand.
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
    out, block = {}, None
    for line in Path(path).read_text().splitlines() if Path(path).exists() else []:
        if not line or line.startswith("#"):
            continue
        if line[0] == "[" and line[-1] == "]" and line[1:-1] not in out:
            block = out[line[1:-1]] = {}
            continue
        m = ROW.fullmatch(line)
        if not m or block is None or (m[1], m[2]) in block:
            raise Malformed(f"{path}: {line!r} is no row, or twice there")
        block[(m[1], m[2])] = m[3]
    return out


def write_file(path, rows):
    """Write ROWS to PATH."""
    out = [HEADER]
    for row in sorted(rows):
        out.append(f"[{row}]\n" + "".join(f"{group} {name} = {numbers}\n" for (group, name), numbers in rows[row].items()))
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


def main():
    """Run the command and return the exit code: 0 the same or written, 1 a difference shown, 2 an unusable input."""
    if len(sys.argv) != 5 or sys.argv[1] not in ("show", "write"):
        print("usage: oracle_replay.py show|write LOG FILE ROW", file=sys.stderr)
        return 2
    verb, log, path, row = sys.argv[1:]
    try:
        text = Path(log).read_text(errors="replace")
        rows, seen = read_file(path), read_log(text)
        # A run to the golden's end, or one ended at the VBLANK count its row is named by.
        limit = re.fullmatch(r".* (?:stock|clock) ([1-9]\d*)", row)
        if not re.search(r"^openpete-exit: reason=" + ("frame-limit" if limit else "psxtrace-eof") + r"\b", text, re.M):
            raise Malformed("the run ended " + (f"otherwise than at VBLANK {limit[1]}" if limit else "before the golden did"))
    except (OSError, Malformed) as e:
        print(f"oracle_replay: {e}", file=sys.stderr)
        return 2
    found = differences(rows.get(row, {}), seen)
    print("\n".join(found) or "the run says what is stored")
    if verb == "show":
        return 1 if found else 0
    rows[row] = seen
    write_file(path, rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
