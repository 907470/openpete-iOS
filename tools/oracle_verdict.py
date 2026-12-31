#!/usr/bin/env python3
"""The oracle gate's verdict: the only place that decides one.

tests/harness/check_psx_oracle.sh prepares a run, writes what the run owes to
an expectation file, launches openpete and hands the expectation and the log
to `judge`, whose exit code is the gate's.

  oracle_verdict.py expect FILE KEY=VALUE...   write an expectation; refuses an
                                               unknown, missing or malformed key
  oracle_verdict.py judge FILE LOG [--out JSON]

Every check a row owes returns a list of findings. The worst finding is the
verdict, so no check can lift another's result:

  exit 0  PASS       every record compared, every owed check ran, no finding
  exit 2  FAIL       a difference, a fault, or anything that cannot be read
  exit 3  VACUOUS    something the row owes never engaged
  exit 4  TRUNCATED  no finding in a run the caller asked to be short; never a
                     full row's result
  exit 5  ALTERED    no finding in a run under a declared escape, which changes
                     what is judged; never a full row's result

What the gate asks for and what openpete did are held against each other both
ways: a part that is owed and did not engage is VACUOUS, and one that engaged
and is not owed is a FAIL, so a gate that forgets to ask is seen.

A missing, empty or malformed expectation, a field it does not know, a log
without the verifier's end line, a check that raises and a row whose owed
checks did not all run are each a FAIL. The verdict line carries the count of
the checks that ran against the count the row owes.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oracle_replay as replay  # noqa: E402
import oracle_tolerated as tolerated  # noqa: E402

SCHEMA = 5
PASS, FAIL, VACUOUS, TRUNCATED, ALTERED = "PASS", "FAIL", "VACUOUS", "TRUNCATED", "ALTERED"
EXIT = {PASS: 0, FAIL: 2, VACUOUS: 3, TRUNCATED: 4, ALTERED: 5}
TAG = "[psx-oracle]"

# The expectation's fields: name -> (type, what it says).
FIELDS = {
    "game": (str, "the game slug"),
    "golden": (str, "the golden's path"),
    "opened": (str, "the path openpete was given for it"),
    "golden_build": (str, "the id in the golden's header"),
    "reference": (str, "the reference that captured it"),
    "reference_id": (str, "that reference's id"),
    "records": (int, "records the golden holds and a full run consumes"),
    "truncate": (int, "VBLs after which the caller asked the run to stop, 0 for a full run"),
    "reach": (int, "records the golden's VBL stamps give for that limit, which a short run consumes; 0 for a full run"),
    "exit_code": (int, "the game process's exit code"),
    "gte": (bool, "the GTE hash row runs"),
    "tolerated": (str, "the list of tolerated differences: its file, `strict` for none tolerated, `-` when the run was held to no list"),
    "clock": (bool, "the clock row"),
    "load_windows": (bool, "regions may differ only inside the golden's load windows"),
    "schedule": (bool, "the golden carries the reference's schedule"),
    "boot_waits": (int, "the waits its .vsync holds in record 0, whose counter owes no comparison"),
    "memory": (bool, "the golden carries a hash of further RAM for each record"),
    "replay": (str, "FILE:ROW, the stored numbers of how this golden is replayed"),
    "windowed": (bool, "the windowed row"),
    "mods": (bool, "the caller gave the run mods: a forwarded --mods-dir"),
    "ram_guard": (bool, "the sub-tick RAM guard is armed"),
    "reextract": (bool, "the re-extract row"),
    "native_feed": (bool, "the native renderer is fed"),
    "terrain_cache": (bool, "the terrain cache is on: forced, or a Windows exe on its GPU"),
    "sector_filled": (str, "`engaged` for a call that asks for filled sector visibility, `walked` where it is the default, else `-`"),
    "runahead": (int, "the forwarded --runahead depth"),
    "scan_watch": (bool, "the anti-piracy store watch is armed"),
    "ident_audit": (bool, "OPENPETE_IDENT_AUDIT is set"),
    "card_left": (str, "the card openpete left, `-` for none"),
    "card_reference": (str, "the card the reference left, `-` when the row names none, which fails it"),
    "music_rt_cleared_min": (int, "least mode_rt_cleared of a full run, -1 when the recipe has none"),
    "music_rt_clear_max": (int, "most reads_rt_clear of a full run, -1 when the recipe has none"),
    "constant_regions": (dict, "regions the recipe declares constant, with their reasons"),
    "constant_reason": (str, "the reason every region may be constant, `-` for none"),
    "allowed": (list, "declared escapes in force"),
    "with": (list, "flags and variables the caller added to the row's own"),
    "binary": (str, "the digest of the program that ran"),
    "module": (str, "the digest of the recompiled module beside it"),
    "module_ran": (str, "the digest of the module the run attached, `-` for none"),
    "disc": (str, "the digest of the disc it read"),
}


class Unreadable(Exception):
    """An input that cannot be judged."""


def parse_value(kind, text):
    """Return TEXT as a value of KIND: bools are 0 or 1, lists and dicts JSON."""
    if kind is bool:
        if text not in ("0", "1"):
            raise ValueError("not 0 or 1")
        return text == "1"
    if kind is int:
        return int(text)
    if kind is str:
        if not text:
            raise ValueError("empty")
        return text
    value = json.loads(text)
    if not isinstance(value, kind):
        raise ValueError(f"not a {kind.__name__}")
    return value


def check_expectation(data):
    """Raise Unreadable unless DATA is a complete expectation of known fields."""
    if not isinstance(data, dict) or data.get("schema") != SCHEMA:
        raise Unreadable("expectation: not an object of schema %d" % SCHEMA)
    names = set(data) - {"schema"}
    if names - set(FIELDS):
        raise Unreadable("expectation: unknown field(s) " + " ".join(sorted(names - set(FIELDS))))
    if set(FIELDS) - names:
        raise Unreadable("expectation: missing field(s) " + " ".join(sorted(set(FIELDS) - names)))
    for name, (kind, _) in FIELDS.items():
        # bool is an int to isinstance; the types are compared exactly.
        if type(data[name]) is not kind:
            raise Unreadable(f"expectation: {name} is not a {kind.__name__}")
    if data["records"] <= 0 or data["truncate"] < 0 or data["runahead"] < 0:
        raise Unreadable("expectation: records, truncate or runahead out of range")
    if (data["reach"] > 0) != (data["truncate"] > 0) or data["reach"] > data["records"]:
        raise Unreadable("expectation: reach does not go with truncate")


def read_expectation(path):
    """Return the expectation at PATH, or raise Unreadable."""
    try:
        data = json.loads(Path(path).read_text())
    except (OSError, ValueError) as e:
        raise Unreadable(f"expectation {path}: {e}") from e
    check_expectation(data)
    return data


class Run:
    """One run's log and expectation, with the lines the checks print."""

    def __init__(self, want, log):
        """Hold the expectation WANT and the text LOG of the run."""
        self.want, self.log, self.notes, self.unknown, self.read = want, log, [], 0, set()
        self.records = self.number(self.last(r"psxtrace: summary: records=(\d+)"))
        self.compared = self.number(self.last(r"psxtrace: summary: records=\d+ frames_compared=(\d+)"))
        self.left_out = self.fields(self.row(r"psxtrace: summary: "), "not_compared", "skipped")
        self.reason = self.last(r"^openpete-exit: reason=(\S+)")
        self.complete = self.reason == "psxtrace-eof" and self.records == want["records"]

    @staticmethod
    def number(text):
        """Return TEXT as an int, or -1 when there is none."""
        return int(text) if text else -1

    def last(self, pattern):
        """Return the first group of the one match of PATTERN, or ''; check_once refuses a second one."""
        self.read.add(pattern)
        found = re.findall(pattern, self.log, re.M)
        return found[-1] if found else ""

    def row(self, pattern):
        """Return the text from PATTERN on of the one line that has it, or ''."""
        return self.last("(" + pattern + ".*)")

    def fields(self, row, *names):
        """Return the numbers after `name=` in ROW, -1 for one that is absent."""
        out = []
        for name in names:
            m = re.search(r"(?:^|[\s(])" + re.escape(name) + r"=(-?\d+)", row)
            out.append(int(m[1]) if m else -1)
        return out

    def note(self, text):
        """Keep TEXT for the gate's output."""
        self.notes.append(text)


def fail(text, kind=""):
    """A finding that makes the run a FAIL; KIND names it for a caller that must tell findings of one check apart."""
    return (FAIL, text, kind)


def vacuous(text, kind=""):
    """A finding that makes the run VACUOUS; KIND as in fail()."""
    return (VACUOUS, text, kind)


def check_entry(run):
    """The run entered through the EXE header's entry, the crt0."""
    header = re.findall(r"PSX EXE: pc=(0x[0-9A-Fa-f]+)", run.log)
    first = re.findall(r"game fiber: dispatching (0x[0-9A-Fa-f]+)", run.log)
    if len(header) != 1 or header != first:
        return [fail(f"dispatched entry {' '.join(first) or 'none'} is not the EXE entry {' '.join(header) or 'none'}")]
    return []


def check_golden(run):
    """openpete opened the golden the row names, once, with its record count and id."""
    opened = re.findall(r"psxtrace: opened (.*?): v\d+ frames=(\d+) .*?\bbuild=(\S+)", run.log)
    if len(opened) != 1:
        return [fail(f"the run opened {len(opened)} goldens")]
    path, frames, build = opened[0]
    want = (run.want["opened"], str(run.want["records"]), run.want["golden_build"])
    return [] if (path, frames, build) == want else [fail(f"the run opened {path} ({frames} records, build {build}), not {' '.join(want)}")]


def check_module(run):
    """The run attached one recompiled module, the one beside the program; a digest that could not be read is no match."""
    attached = run.log.count("shared recomp module attached: ")
    read = all(re.fullmatch(r"[0-9a-f]{64}", run.want[name]) for name in ("module", "module_ran"))
    if attached != 1 or not read or run.want["module_ran"] != run.want["module"]:
        return [fail(f"the run attached {attached} recompiled module(s), of digest {run.want['module_ran'][:16]}; the program's own is {run.want['module'][:16]}")]
    return []


def check_exit(run):
    """The process ended by itself with code 0, at the trace's end or at the limit asked for, and the log goes to its last line."""
    code = run.want["exit_code"]
    run.note(f"exit code={code}")
    out = []
    said = run.fields(run.row(r"^openpete-exit: reason="), "frames", "code")
    if run.reason and said[1] != code:
        out.append(fail(f"the run says it ends with code {said[1]}, and ended with {code}"))
    out += [fail(text) for text in re.findall(r"^\[psx-oracle\] stopped: (.*)", run.log, re.M)]
    ends = re.findall(r"exit: reason=(\S+) frames=(\d+)", run.log)
    if len(ends) != 2 or ends[0] != ends[1]:
        out.append(fail(f"the run says its end {len(ends)} times, as {' and '.join(sorted({' '.join(e) for e in ends})) or 'nothing'}"))
    run.last(r"exit: last openpete_frame=(\d+)")
    # The program registers this line before any other it writes at its end. What it prints beside the log
    # reaches the file through another pipe on Windows, and may stand behind it.
    last = (LEVELLED.findall(run.log) or [("", "")])[-1][1]
    end = re.fullmatch(r"exit: last openpete_frame=(\d+)", last.strip())
    if not end or int(end[1]) != said[0]:
        out.append(fail(f"the log does not end with the run's last line: {last[-80:]!r}"))
    if code != 0:
        # A verifier that stops at a divergence ends the process with 2.
        stopped = code == 2 and run.reason in ("psxtrace-divergence", "psxtrace-eof")
        out.append(fail(f"the run exited with code {code} (reason {run.reason or 'none'})", "stopped" if stopped else ""))
    key = run.last(r"^openpete-exit: reason=frame-limit frames=\d+ key=(\d+) ")
    if run.reason == "frame-limit" and run.want["truncate"] and key != str(run.want["truncate"]):
        out.append(fail(f"the run ended by its limit at {key or 'no count'}, not at the {run.want['truncate']} asked for"))
    allowed = {"psxtrace-eof"} | ({"frame-limit"} if run.want["truncate"] else set())
    if run.reason not in allowed:
        out.append(fail(f"the run ended with reason {run.reason or 'none'}, not {' or '.join(sorted(allowed))}",
                        "stopped" if run.reason == "psxtrace-divergence" else ""))
    return out


def check_records(run):
    """Every record the run consumed was compared, none was passed over, and a full run consumed them all."""
    want = run.want["records"]
    if run.records < 0:
        return [fail("no summary line: the verifier did not report")]
    out = []
    if run.records != want and (run.reason == "psxtrace-eof" or not run.want["truncate"]):
        out.append(fail(f"the run consumed {run.records} of {want} records", "stopped" if run.reason == "psxtrace-divergence" else ""))
    differ, other = run.last(r"psxtrace: summary: .*hash_mismatches=(\d+)"), run.last(r"psxtrace: summary: .*first_non_neutral_div=(\S+)")
    ended = run.last(r"psxtrace: trace exhausted \((.*)\)")
    if ended != (f"consumed {run.records} records, {run.compared} compared, {differ} hash mismatches" if run.reason == "psxtrace-eof" else ""):
        out.append(fail(f"the run ended for {run.reason or 'no reason'} with {run.records} records and {differ} mismatches, and the golden's end says {ended or 'nothing'}"))
    if differ == "0" and other != "none":
        out.append(fail(f"no region differs, and the first that is not neutral is {other or 'not named'}"))
    # Lines of the log alone: `openpete-exit:` is printed beside it, through another pipe on Windows.
    marks = [run.log.find(mark) for mark in ("game fiber: dispatching", "psxtrace: trace exhausted (", "psxtrace: summary: ", "psxtrace: verifier end: ", "] exit: reason=")]
    marks = [at for at in marks if at >= 0]
    if marks != sorted(marks):
        out.append(fail("the run's last lines are not in their order"))
    if run.want["truncate"] and run.records != run.want["reach"]:
        out.append(fail(f"the run consumed {run.records} records in {run.want['truncate']} VBLs; by the golden's stamps it is {run.want['reach']}"))
    if run.records > want:
        out.append(fail(f"the run consumed {run.records} records, the golden holds {want}"))
    if run.compared <= 0:
        out.append(vacuous("no record was compared"))
    elif run.compared != run.records or run.left_out != [0, 0]:
        out.append(fail(f"of {run.records} records {run.compared} were compared, {run.left_out[0]} not compared and {run.left_out[1]} passed over"))
    return out


def check_level_memory(run):
    """The golden's hash of further RAM was loaded for every record it holds, compared at every record the run consumed, and none differed."""
    loaded = run.last(r"psxtrace: schedule: memory: (\d+) hashes over \d+ pieces of RAM, \d+ bytes")
    row = run.last(r"psxtrace: schedule: memory: (\d+ records compared, \d+ differ)")
    run.note(f"level memory: {row or 'no end line'}")
    out = []
    if loaded != str(run.want["records"]):
        out.append(fail(f"level memory: the golden holds {run.want['records']} hashes, the run loaded {loaded or 'none'}"))
    if row != f"{run.records} records compared, 0 differ":
        out.append(fail(f"level memory: of {run.records} records {row or 'none is said to be compared'}"))
    return out


# The hard failures that name a record at which the run and the golden differ.
DIVERGENCE = re.compile(r"(?:non-transient|unhealed|outside-load-window|memory|total-only|ratchet-gte|ratchet-vbl|ratchet-burst|vbl-delta) at frame=\d+ ")


def check_verifier(run):
    """The verifier reached its end and found nothing."""
    end = run.row(r"psxtrace: verifier end: ")
    if not end:
        return [fail("no end line of the verifier")]
    run.note(end.replace("psxtrace: ", "", 1))
    if not re.match(r"psxtrace: verifier end: clean \(hard_failed=0,", end):
        reason = run.last(r"psxtrace:   hard fail: (.*)")
        return [fail("the verifier failed: " + (reason or "no reason given"), "divergence" if DIVERGENCE.match(reason) else "")]
    return [fail("the verifier ended clean and names a hard failure")] if "psxtrace:   hard fail: " in run.log else []


def check_gte(run):
    """GTE commands were hashed on every compared interval, and a strict row has no mismatch."""
    row = run.row(r"gte: records=")
    if not row:
        return [vacuous("gte: no summary line")]
    run.note(row)
    rows, ops, ref_ops, skipped, mismatches = run.fields(row, "records", "ops_hashed", "ref_ops", "skipped", "mismatches")
    if min(rows, ops, ref_ops, skipped, mismatches) < 0:
        return [fail("gte: unreadable summary line")]
    out = []
    if rows == 0 or ops == 0 or ref_ops == 0:
        out.append(vacuous("gte: no command was hashed on a compared interval"))
    # Records k and k+1 close interval k, so a run of N compared records has N-1.
    if rows + skipped != run.records - 1:
        out.append(fail(f"gte: {rows} rows and {skipped} skipped do not make the {run.records - 1} intervals of the run"))
    if skipped:
        out.append(fail(f"gte: {skipped} intervals have no row in the golden's sidecar"))
    # Both sides count the commands of the compared intervals: apart without a row that says where, a count is wrong.
    if not mismatches and ops != ref_ops:
        out.append(fail(f"gte: {ops} commands hashed, the golden has {ref_ops}, and no record differs"))
    if mismatches != len(re.findall(r"psxtrace: gte row: ", run.log)):
        out.append(fail(f"gte: {mismatches} mismatching record(s) and another number of rows"))
    return out


def list_name(path):
    """Return the name the verifier gives a list: its file's name without `.toml`."""
    return Path(path).name.rsplit(".", 1)[0]


def check_tolerated(run):
    """The run differs from the golden in exactly the rows its list holds, and each has a cause."""
    row = run.row(r"ratchet: key=")
    path = run.want["tolerated"]
    if not row:
        return [fail("ratchet: no summary line")]
    run.note(row)
    out = []
    # A short run was asked for; any other that is not complete stopped by itself.
    part = {} if run.complete else {"records": run.records, "stopped": run.want["truncate"] == 0}
    named = run.last(r"ratchet: key=(.*?) armed=")
    if named != list_name(path) or run.fields(row, "armed", "new") != [1, 0]:
        out.append(fail(f"ratchet: the run was not held to {path} alone, or met a row it does not hold"))
    if re.search(r"^.*psxtrace: \w+ row: .* NOT LISTED$", run.log, re.M):
        out.append(fail("ratchet: a row is marked as not listed"))
    if run.complete and run.fields(row, "gte rows", "vbl rows", "bursts", "stale") != [
            *(len(re.findall(rf"psxtrace: {word} row: ", run.log)) for word in ("gte", "vbl", "burst")), 0]:
        out.append(fail("ratchet: its counts are not those of the run's rows, or a listed row did not come"))
    try:
        seen = tolerated.read_log(run.log)
        if path == "strict":
            nothing = {cls: {} for cls in tolerated.CLASSES}
            return out + [fail(f"a row that tolerates none: {text}") for text in tolerated.differences(nothing, seen, **part)[:10]]
        listed = tolerated.read_list(path)
        if listed["measured"]["golden"] != tolerated.golden_digest(run.want["golden"]) or listed["measured"]["records"] != run.want["records"]:
            out.append(fail(f"{path} was measured on another golden"))
    except (OSError, tolerated.Malformed) as e:
        return out + [fail(f"tolerated differences: {e}")]
    out += [fail(text) for text in tolerated.differences(listed, seen, **part)]
    if tolerated.unexplained(listed):
        out.append(fail(f"{path}: no cause is given for: " + " ".join(tolerated.unexplained(listed))))
    run.note("tolerated: %s: " % list_name(path) + ", ".join(f"{len(seen[c])} of {len(listed[c])} {c}" for c in tolerated.CLASSES))
    run.unknown = tolerated.unknown(listed)
    return out


CLOCK_ROW = re.compile(
    r"clock: vblpos delivered=(\d+) covered=(\d+) late=(\d+) skipped=(\d+) pending=(\d+) of (\d+);"
    r" spuq charged=(\d+) unmatched=(\d+) unmade=(\d+) of (\d+);.* spureg charged=(\d+) of (\d+)")


def check_clock(run):
    """Every recorded VBLANK position, libspu call and SPU register access of the reference is accounted for.

    A position is delivered, covered by a wait, late or skipped, and none is
    left at a full run's end; a libspu call is charged or not made. A call or a
    register access that openpete does not make is a difference of the run's, so
    its count is a row of the golden's list."""
    row = run.row(r"clock: vblpos delivered=")
    m = CLOCK_ROW.match(row)
    if not m:
        return [vacuous("clock replay: no summary line, or one that cannot be read")]
    run.note(row)
    delivered, covered, late, skipped, pending, positions, calls, _, unmade, all_calls, registers, all_registers = map(int, m.groups())
    if min(delivered, calls, registers) <= 0:
        return [vacuous("clock replay: a count is zero")]
    out = []
    if delivered + covered + late + skipped + pending != positions or registers > all_registers:
        out.append(fail("clock replay: the counts do not add up"))
    if not run.complete:
        return out
    if pending or skipped or calls + unmade != all_calls:
        out.append(fail(f"clock replay: {pending} positions left over, {skipped} skipped, {all_calls - calls - unmade} libspu calls unaccounted for"))
    return out


def asked_short(run):
    """Return whether the run was asked to end early this once; a row that always ends at that VBLANK has numbers, and a card, of its own."""
    return run.want["truncate"] > 0 and not run.complete and not run.want["replay"].endswith(f" {run.want['truncate']}")


def check_replay(run):
    """What openpete says about replaying the golden is what is stored for it: every line, once, with the same numbers.

    A run that always ends at the same VBLANK owes a row of its own, named by it, and is held to the numbers it ends with too."""
    path, _, row = run.want["replay"].rpartition(":")
    short = asked_short(run)
    try:
        stored, seen = replay.read_file(path).get(row), replay.read_log(run.log)
    except (OSError, replay.Malformed) as e:
        return [fail(f"replay: {e}")]
    if not stored:
        return [fail(f"replay: {path} holds nothing for {row}; tools/oracle_replay.py writes it from a run that was looked at")]
    found = replay.differences(stored, seen, short=short, gte=run.want["gte"])
    run.note(f"replay: {len(seen)} lines, {len(found)} other than stored for {row}")
    return [fail("replay: " + text) for text in found[:12]]


def check_load_windows(run):
    """The golden's load windows were in force, and none is open at a full run's end."""
    row = run.row(r"load windows: \d+ closed")
    if not row:
        return [fail("load windows: no summary line")]
    run.note(row)
    if run.number(run.last(r"load windows: (\d+) closed")) == 0:
        return [vacuous("load windows: none closed")]
    if run.complete and "one open at the end" in row:
        return [fail("load windows: one is open at the end")]
    return []


def check_schedule(run):
    """A golden with a schedule was consumed to its end: every wait, read and seed of the reference, and every
    hardware access of the game's own code that the golden records."""
    row = run.last(r"psxtrace: schedule: (consumed .*)")
    if not row:
        return [fail("schedule: no consumption summary")]
    run.note("schedule: " + row)
    loop = run.last(r"psxtrace: (loop: .*)")
    if loop:
        run.note(loop)
    m = re.match(r"consumed (\d+)/(\d+) waited VSync rows, (\d+)/(\d+) reads \(.*?\), (\d+)/(\d+) seeds", row)
    if not m or "FAILED" in row:
        return [fail("schedule: it failed, or its summary cannot be read")]
    left = [f"{m[i + 1]} {what}, {m[i]} consumed" for i, what in ((1, "waits"), (3, "reads"), (5, "seeds")) if m[i] != m[i + 1]]
    return ([fail("schedule: the reference made " + "; ".join(left))] if left else []) + replay_findings(run)


OWN_VSYNC = re.compile(r"schedule: own VSync: (\d+) of (\d+) waits compared, (\d+) of another length \(first in record \d+\), \d+ entered just before a VBLANK, "
                       r"(\d+) of (\d+) returns and (\d+) of (\d+) queries compared, (\d+) off the first one's distance \(first in record \d+\), (\d+) in flight at the end")


def check_own_vsync(run):
    """openpete's own VSync, which the recorded waits and counts stand in for, would have waited as long and counted alike, wherever the recording answered.

    What is owed a comparison is counted apart from what was compared, for each kind by itself, and the
    returns owed are no fewer than the recording's waits that were answered from record 1 on.
    A run ends where it yields to the host, which can be while the VBLANKs up to an answer are charged:
    that one answer never reached the game. A run that came to the golden's end did not end there."""
    row = run.last(r"psxtrace: (schedule: own VSync: .*)")
    m = OWN_VSYNC.fullmatch(row)
    if not m:
        return [fail(f"schedule: no whole line compares openpete's own waits and counter: {row or 'there is none'}")]
    waits, answered, longer, returns, returned, queries, queried, off, flying = map(int, m.groups())
    out = []
    consumed = re.match(r"psxtrace: schedule: consumed (\d+)/", run.last(r"(psxtrace: schedule: consumed .*)"))
    if not consumed or answered != int(consumed[1]):
        out.append(fail(f"schedule: {answered} waits were answered by the line of openpete's own VSync, {consumed[1] if consumed else 'none'} by the schedule's"))
    if returned < answered - run.want["boot_waits"]:
        out.append(fail(f"schedule: {returned} wait returns are owed a comparison; {answered} waits were answered, {run.want['boot_waits']} of them in record 0"))
    if flying:
        if flying > 1 or run.reason == "psxtrace-eof" or sorted((returned - returns, queried - queries)) != [0, 1]:
            out.append(fail(f"schedule: {flying} answer(s) of the recording in flight at the end of a run that ended for {run.reason or 'no reason'}"))
        returned, queried = returns, queries
    for kind, compared, owed in (("waits", waits, answered), ("wait returns", returns, returned), ("queries", queries, queried)):
        if not owed:
            out.append(vacuous(f"schedule: the recording answered none of openpete's {kind}"))
        elif compared != owed:
            out.append(fail(f"schedule: {compared} of openpete's own {kind} were compared, the recording answered {owed}"))
    return out + ([fail(row)] if longer or off else [])


# The least room the recorded waits leave for the distance between the samples play hands the SPU and the recorded clock. The
# VBLANK a wait returned in was taken after the wait's entry and no later than its return, and with the console's period the
# samples up to that VBLANK less its time are one constant. So the constant lies between the samples less the return's time and
# the samples less the entry's, for every wait: the spans have a point in common. The samples and both times are rounded down,
# which can move either end by less than one, so that whole numbers can miss each other by one.
SPU_ROOM = -1
OWN_SPU = re.compile(r"schedule: own SPU clock: (\d+) waits compared and (\d+) that lasted over no VBLANK; "
                     r"the distance to the recorded clock has (-?\d+) samples of room")


def check_own_spu_clock(run):
    """What play hands the SPU at each VBLANK, which the recorded clock stands in for, keeps step with that clock from wait to wait."""
    row = run.last(r"psxtrace: (schedule: own SPU clock: .*)")
    m = OWN_SPU.fullmatch(row)
    if not m:
        return [fail(f"schedule: no whole line compares openpete's own SPU clock: {row or 'there is none'}")]
    run.note(row)
    compared, none, room = map(int, m.groups())
    if not compared:
        return [vacuous("schedule: openpete's own SPU clock was compared at no wait")]
    vsync = OWN_VSYNC.fullmatch(run.last(r"psxtrace: (schedule: own VSync: .*)"))
    if not vsync or compared + none != int(vsync[4]):
        return [fail(f"schedule: openpete's own SPU clock was looked at in {compared + none} waits, its counter in {vsync[4] if vsync else 'none'}")]
    return [fail(row)] if room < SPU_ROOM else []


def replay_findings(run):
    """The game's own commands to the disc controller, its reads of it and of root counter 2 each met the reference's."""
    out = []
    for starts, ends, zeros in (
            (r"cdrom: controller replay: ", r"cdrom: controller: \d+ commands ",
             r"\((\d+) replayed from the reference, (\d+) answered from the table\); reads: \d+ replayed, (\d+) answered by the model, (\d+) of the reference's unmade;"),
            (r"schedule: \d+ game reads of root counter 2", r"schedule: root counter 2: ",
             r": (\d+)/\d+ game reads .*?, (\d+) read\(s\) with no row in their record, (\d+) row\(s\) passed unread")):
        if not re.search(starts, run.log):
            continue
        row = run.row(ends)
        counts = re.search(zeros, row)
        run.note(row or f"no row of {ends}")
        # The first number is what was met; the others say what was not.
        if not counts or any(int(n) for n in counts.groups()[1:]):
            out.append(fail("schedule: a hardware read or command of the game without the reference's row, or no row that says so"))
    return out


def check_regions(run):
    """Every region the reference changed was compared on changing values, or its constancy is declared."""
    found = re.findall(r"psxtrace: zero-change regions unjustified:(.*)", run.log)
    if not found:
        return [fail("region engagement: no zero-change summary line")]
    constant = set(found[-1].split()) - {"none"}
    declared = run.want["constant_regions"]
    if not declared and constant and run.want["constant_reason"] != "-":
        run.note(f"region engagement: constant over the run: {' '.join(sorted(constant))}; accepted by the recipe: {run.want['constant_reason']}")
        return []
    out = []
    for name in sorted(constant & set(declared)):
        run.note(f"region engagement: {name} constant over the run: {declared[name]}")
    if constant - set(declared):
        out.append(fail("region engagement: constant over the run without constant_ok or a recipe reason: " + " ".join(sorted(constant - set(declared)))))
    if set(declared) - constant:
        out.append(fail("region engagement: the recipe declares constant, the run changed: " + " ".join(sorted(set(declared) - constant))))
    return out


def check_music(run):
    """The shared CD body ran, and kept the RT bit no more often than the recipe allows; a full run cleared it as often as the recipe asks."""
    row = run.row(r"music: summary: ")
    if not row:
        return [fail("music routing: no summary line (the body never ran)")]
    run.note(row)
    cleared, reads = run.fields(row, "mode_rt_cleared", "reads_rt_clear")
    if min(cleared, reads) < 0:
        return [fail("music routing: unreadable summary line")]
    least, most = run.want["music_rt_cleared_min"], run.want["music_rt_clear_max"]
    if least < 0 or most < 0:
        return [fail(f"music routing: the recipe lacks MODE_RT_CLEARED_MIN or READS_RT_CLEAR_MAX; measured {cleared} and {reads}")]
    # What a whole run may do at most, a part of it may not exceed; the least is owed by a whole one alone.
    if run.complete and cleared < least or reads > most:
        return [fail(f"music routing: mode_rt_cleared={cleared} reads_rt_clear={reads}, expected at least {least} and at most {most}")]
    return []


def check_antipiracy(run):
    """No anti-piracy scan failed and no watched code byte was written; an armed watch reported."""
    bad = [line for line in run.log.split("\n") if "antipiracy: FAIL" in line]
    out = [fail("anti-piracy: " + line.strip()) for line in bad[:5]]
    if run.want["scan_watch"]:
        row = run.row(r"\[s3-scan\] watch: ")
        run.note(row or "anti-piracy: no exit row of the store watch")
        if run.fields(row, "hits") != [0]:
            out.append(fail("anti-piracy: the store watch did not report 0 hits"))
    return out


def check_native_feed(run):
    """The native renderer was fed at least one scene."""
    row = run.row(r"native-feed: captures=")
    run.note(row or "native feed: no exit row")
    return [] if run.fields(row, "fed")[0] > 0 else [vacuous("native feed: no scene was fed")]


def check_terrain_cache(run):
    """The terrain cache baked at least one sector."""
    row = run.row(r"tercache: bakes=")
    run.note(row or "terrain cache: no exit row")
    return [] if run.fields(row, "bakes")[0] > 0 else [vacuous("terrain cache: owed and no sector was baked")]


def check_sector_filled(run):
    """Filled sector visibility walked the levels and computed on the ticks that have visibility data.

    Where a call asks for it, a load window drew a sector the game's verdict
    hid; by default a run may show only levels where the fill adds none."""
    for line in re.findall(r"\[sector-filled-window\].*", run.log):
        run.note(line)
    row = run.last(r"^(sector-filled: .*)")
    run.note(row or "sector-filled: no exit row")
    engaged, walks, ticks, computes = run.fields(row, "engaged", "walks", "ticks", "computes")
    if walks <= 0 or ticks < 0 or (ticks > 0 and computes <= 0):
        return [vacuous("sector-filled: it never walked, or computed nothing on the ticks with visibility data")]
    if run.want["sector_filled"] == "engaged" and engaged <= 0:
        return [vacuous("sector-filled: no engaged load window")]
    return []


def check_runahead(run):
    """Runahead armed, stayed armed and speculated.

    The reference's schedule refuses every in-memory state load, so each
    refusal line marks one speculation whose VBLs became the run."""
    armed = len(re.findall(rf"runahead: armed: leading presentation by {run.want['runahead']}\b", run.log))
    disarmed = run.log.count("runahead: disarmed")
    speculated = run.log.count("in-memory state load refused")
    run.note(f"runahead: depth={run.want['runahead']} armed={armed} disarmed={disarmed} speculations={speculated}"
             " (rollbacks refused under the reference schedule)")
    return [] if armed and not disarmed and speculated else [vacuous("runahead: the leg ran no speculation")]


def check_ident_audit(run):
    """The presentation audit composed at least one present."""
    rows = len(re.findall(r"^\[ident-audit ", run.log, re.M))
    run.note(f"ident-audit: {rows} presents composed")
    return [] if rows else [vacuous("ident-audit: native never composed")]


def check_card(run):
    """openpete read the scratch card, and the card it left equals the card the reference left, byte for byte."""
    if not re.search(ENGAGED["card"], run.log, re.M):
        return [vacuous("card image: openpete never loaded the row's card")]
    if run.want["card_reference"] == "-":
        return [fail("card image: the recipe plays on a card and names none that the reference left (CARD1_END)")]
    try:
        left = Path(run.want["card_left"]).read_bytes()
        reference = Path(run.want["card_reference"]).read_bytes()
    except OSError as e:
        return [fail(f"card image: {e}")]
    if asked_short(run):
        run.note("card image: not compared, since the run was asked to end before the recording")
        return []
    differ = sum(a != b for a, b in zip(left, reference)) + abs(len(left) - len(reference))
    if differ or not reference:
        return [fail(f"card image: {differ} byte(s) differ from {run.want['card_reference']}")]
    run.note(f"card image: identical to {run.want['card_reference']}")
    return []


def check_ram_guard(run):
    """The sub-tick RAM guard armed presents and saw no store into guest RAM."""
    row = run.row(r"RAM guard: armed_presents=")
    armed, hits = run.fields(row, "armed_presents", "hits")
    lines = re.findall(r".*GUEST RAM WRITTEN.*", run.log)
    run.note(f"{row or 'RAM guard: no exit row'}; guard_lines={len(lines)}")
    if lines or hits > 0:
        return [fail(f"RAM guard: guest RAM written inside a guarded present: {(lines or ['no line'])[0].strip()}")]
    return [vacuous("RAM guard: it armed no present")] if armed <= 0 or hits < 0 else []


def count(row, pattern):
    """Return the number PATTERN captures in ROW, or -1."""
    m = re.search(pattern, row)
    return int(m[1]) if m else -1


def scene_accounting(run, presents, ring):
    """Every published scene and every rendered one is accounted for.

    A published scene leaves the ring rendered, declined at render or
    superseded; a rendered one is presented, declined by the swapchain,
    discarded with its stage or dropped to drain the queue. The rows are
    printed after the present thread is joined, so both sums are exact."""
    published = count(ring, r"scene-ring: (\d+) scene\(s\) published")
    rendered = count(ring, r" published, (\d+) presented")
    superseded = count(ring, r"(\d+) superseded unpresented")
    presented = count(presents, r"present-thread: (\d+) scene\(s\) presented")
    refused = count(presents, r"(\d+) refused by the swapchain")
    declined = count(presents, r"(\d+) render\(s\) refused")
    discarded = count(presents, r"(\d+) staged frame\(s\) discarded")
    dropped = count(presents, r"(\d+) dropped to drain the queue")
    if min(published, rendered, superseded, presented, refused, declined, discarded, dropped) < 0:
        return [fail("scene accounting: unreadable scene-ring or present-thread row")]
    lost = published - rendered - declined - superseded
    staged = rendered - presented - refused - discarded - dropped
    run.note(f"accounting: published={published} rendered={rendered} render_refused={declined} superseded={superseded} residual={lost};"
             f" presented={presented} swapchain_refused={refused} discarded={discarded} late_drops={dropped} residual={staged}")
    return [fail("accounting: the scene counts do not reconcile")] if lost or staged else []


# How many scenes between ticks a windowed run has to present, against the number of its ticks (several may lie between two). Measured: 81 to 99 for
# 100 ticks on a quiet machine, 69 to 78 bound to three cores, 0.3 to 19 beside sixteen busy loops on sixteen cores: openpete then leaves these
# scenes out, and the row has not run what it is for.
SUBTICK_SHARE = 0.05

# How long a windowed run's threads wait for a core in each second they run when the machine has too few for them, by the launcher's last line
# (run_to_its_end.py). It never lets a run pass: one that had too few cores has decided nothing and is VACUOUS, whoever took them.
# Measured: 0.08 to 0.12 on a quiet machine, 0.41 to 0.48 bound to three cores, 1.7 to 5.9 beside the loops, whether those give way or not.
# That is one run a load and game, on one machine of sixteen cores; every windowed run notes its figure, so another machine shows whether the limit holds.
WAITED = 1.0
CORES = re.compile(r"\n\[psx-oracle\] cores: the run's threads ran (\d+\.\d) s and waited (\d+\.\d) s for a core, over \d+ s\n\Z")


def waited(run):
    """Return the seconds the run's threads waited for a core in each second they ran, or None when the log's last line does not say."""
    said = CORES.search(run.log)
    return float(said[2]) / float(said[1]) if said and float(said[1]) else None


def cores_said(share):
    """Put what waited() returned into words."""
    return "nothing says how long its threads waited for a core" if share is None else f"its threads waited {share:.2f} s for a core in each second they ran"


def few_scenes(run, text):
    """The finding for a windowed run with too few scenes between ticks, of a kind of its own where the threads had too few cores: that one may come right alone."""
    share = waited(run)
    kind = "too-few-cores" if share is not None and share >= WAITED else "few-scenes"
    return vacuous(f"{kind}: windowed: {text}; {cores_said(share)}", kind)


def check_windowed(run):
    """The present thread presented sub-tick scenes, SUBTICK_SHARE of the number of ticks at least, with its write refusal armed, and lost none."""
    presents = run.row(r"present-thread: \d+ scene\(s\) presented")
    ring = run.row(r"scene-ring: \d+ scene\(s\) published")
    presented = count(presents, r"present-thread: (\d+) scene")
    intermediate = count(presents, r"(\d+) intermediate scene\(s\) presented")
    reextracts = run.number(run.last(r"sub-tick: (\d+) re-extract\(s\) presented"))
    run.note(f"windowed engagement: presented={presented} re_extracts={reextracts} intermediate={intermediate}")
    out = []
    if "present-thread: started" not in run.log or presented <= 0:
        out.append(vacuous("windowed: the present thread never presented"))
    if reextracts <= 0 or intermediate <= 0:
        out.append(few_scenes(run, "no sub-tick scene was presented; the run verified the canonical path only"))
    elif intermediate < SUBTICK_SHARE * run.records:
        out.append(few_scenes(run, f"{intermediate} scenes between ticks were presented over {run.records} ticks, fewer than {100 * SUBTICK_SHARE:.0f} for 100"))
    if "present-ram: write refusal armed" not in run.log:
        out.append(vacuous("windowed: the present thread's write refusal never armed"))
    return out + scene_accounting(run, presents, ring)


def check_reextract(run):
    """Every part of the headless re-extract engaged and none wrote guest RAM."""
    row = run.row(r"headless-rex: re-extracts=")
    run.note(row or "re-extract: no headless-rex exit row")
    counts = run.fields(row, "re-extracts", "view_opens", "view_restores", "spans")
    counts += run.fields(run.row(r"RAM guard: armed_presents="), "armed_windows")
    return [vacuous("re-extract: an engagement count is zero")] if min(counts) <= 0 else []


def check_once(run):
    """Every line a check read is there once: a second one is another run's, or a part that ran twice."""
    return [fail(f"{n} lines of the kind {pattern!r}, one is read") for pattern in sorted(run.read)
            if (n := len(re.findall(pattern, run.log, re.M))) > 1]


# A line of the port's log, whatever stream its start was written behind.
LEVELLED = re.compile(r"\d\.\d+ \[(\w+) *\] (.*)")
# What a line outside the log is held to say: that something went wrong.
OUTSIDE = re.compile(r"(?<![/\\])\b(?:WARNING|ERROR|FAILED|error|(?<!\b0 )failed)\b(?![/\\])|allocation refused|could not grow")


def stop_lines(run):
    """Return the two complaints a run may write as it stops at a divergence: the failure the verifier names, and the schedule's when that is why."""
    if run.reason != "psxtrace-divergence":
        return []
    reasons = re.findall(r"psxtrace:   hard fail: (.*? at frame=\d+ region=-?\d+ \(.*?\))", run.log)
    if len(reasons) != 1:
        return []
    kind, place = reasons[0].split(" at frame=", 1)
    schedule = re.findall(r"psxtrace: schedule: consumed .*FAILED: (.*?)$", run.log, re.M)
    return [f"psxtrace: DIVERGED ({kind}) at frame={place}"] + [f"psxtrace: schedule: {text}" for text in schedule[:1]]


def check_stop(run):
    """A run that stops at a divergence says so once and alike: one failure, by the verifier's end, its reason and the error line, at the last record consumed."""
    found = re.findall(r"psxtrace: DIVERGED \((.*?)\) at frame=(\d+) region=(-?\d+) \((.*?)\) op=0x(\w{16}) oracle=0x(\w{16}) \(record (\d+)\)$", run.log, re.M)
    if run.reason != "psxtrace-divergence":
        return [fail("the run names a divergence and did not stop at it")] if found else []
    out, end = [], run.row(r"psxtrace: verifier end: ")
    if len(found) != 1 or run.log.count("psxtrace: DIVERGED ") != 1:
        return [fail(f"the run stopped at a divergence and names {len(found)}")]
    reason, frame, region, name, ours, reference, record = found[0]
    if re.findall(r"psxtrace:   hard fail: (.*)", run.log) != [f"{reason} at frame={frame} region={region} ({name})"]:
        out.append(fail("the verifier's one hard failure is not the divergence the run stopped at"))
    if not end.startswith("psxtrace: verifier end: failed (hard_failed=1,"):
        out.append(fail(f"the verifier did not end with one failure: {end or 'no line'}"))
    if int(record) != run.records or int(frame) + 1 != run.records or int(region) >= 0 and ours == reference:
        out.append(fail(f"the divergence at record {frame} of region {region} is not that of the last of {run.records} records"))
    schedule = re.findall(r"psxtrace: schedule: consumed .*FAILED: (.*?)$", run.log, re.M)
    if schedule and run.log.count(f"[error] psxtrace: schedule: {schedule[0]}\n") != 1:
        out.append(fail(f"the schedule failed, and no error line says so once: {schedule[0]}"))
    return out


# The windowed row runs against the wall clock. This one warning says that the loop came late, not whether the machine or openpete itself held it up;
# the ticks are as many and the same. Once at the start is the rule, 339 ms at most; with others on 7 of 16 cores it was five times and 421 ms.
# More than LATE_LOOPS, or a longer one, is a FAIL, or, where the threads waited for a core as long as WAITED says, a run that decided nothing.
# What openpete says of all of them at its end has to be what the lines come to, or some are missing.
LATE_LOOP = re.compile(r"pacer: sim slip: host stalled (\d+\.\d) ms \(dropped (\d+) VBL period\(s\) of wall time\)")
LATE_TOTALS = re.compile(r"\[info \] pacer: slip totals: sim (\d+) event\(s\) / (\d+) period\(s\) discarded; ")
LATE_LOOPS, LATE_MS = 10, 1000


def late_loops(run, late):
    """Note how often a windowed run's loop came LATE, a list of milliseconds, and return the finding when that is more than is let pass."""
    share = waited(run)
    text = f"the loop came late for the wall clock {len(late)} time(s), by {max(late, default=0):.1f} ms at most; {cores_said(share)}"
    run.note(f"windowed: {text}")
    if len(late) <= LATE_LOOPS and max(late, default=0) <= LATE_MS:
        return []
    beyond = f"windowed: {text}: more than {LATE_LOOPS} times or {LATE_MS} ms"
    return [vacuous(f"too-few-cores: {beyond}", "too-few-cores") if share is not None and share >= WAITED else fail(beyond)]


def late_totals(run, periods):
    """Return the finding when openpete's own totals are not those of the lines, one a late loop, whose dropped PERIODS are given: a line is missing or cut.

    A run in which nothing came late, the loop or a picture, has no totals."""
    here, said = (len(periods), sum(periods)), [(int(events), int(dropped)) for events, dropped in LATE_TOTALS.findall(run.log)]
    if said == [here] or not said and not periods:
        return []
    return [fail(f"windowed: {here[0]} line(s) of a late loop with {here[1]} dropped period(s); openpete's totals at its end: "
                 + (", ".join(f"{events} with {dropped}" for events, dropped in said) or "none"))]


# What openpete says of a mod that runs as it asked to: advice to its author, or a time by the wall clock. A run that was given mods may say it.
# Its other warnings about mods tell of one that was not loaded, or not as it asked, and the run is then not the one that was wanted.
MOD_ADVICE = {name: re.compile(text.replace("ID", r"([\w.-]+)").replace("ADDR", "0x[0-9A-F]{8}")) for name, text in {
    "overrides by a fixed address": r"mods: ID uses raw-tier addresses: unstable across engine/decomp updates and region-pinned",
    "uses an old name": r'mod:ID: "[^"]+" is a legacy raw alias \(function has been renamed\) - resolved to ADDR; update the mod to the stable name',
    "binds every overlay": r"mod:ID: override at ADDR in the overlay window binds every overlay with a function there \(api pin \d+, below \d+\): deprecated;"
                           r" bind one overlay with override_ovl",
    "binds another function on another game": r'mod:ID: \w+\([^()]*\) from a mod built for every game \(openpete_mod_game "\*"\): on [\w-]+ it binds what this game has there,'
                                             r" a different function on another game",
    "draws what vk does not show": r"mod:ID: override targets PSX render function \S+ \(ADDR\): the native renderer \(--renderer vk\) draws the world from gamestate and does"
                                   r" not rasterize the PSX ordering table, so visual changes here won't appear under vk\. Draw via the mod draw API for native visuals, or run"
                                   r" --renderer psycross to see this path\.",
    "takes long in a tick": r"mods: ID: \d+\.\d\d ms/tick average over the last window \(budget \d+\.\d\) - this mod is slowing the sim thread",
    "takes long to end": r"mod:ID: shutdown hook \([^()]*\) took \d+ ms, over the \d+ ms budget: signal the mod's threads and join them without waiting on more work",
}.items()}


def mod_advice(run, lines):
    """Note what openpete advises of the mods a run was given, and return LINES without it."""
    left, said = [], {}
    for level, text in lines:
        about = next(((name, m[1]) for name, form in MOD_ADVICE.items() if level == "warn" and (m := form.fullmatch(text))), None)
        if about:
            said.setdefault(about[0], []).append(about[1])
        else:
            left.append((level, text))
    for name, mods in said.items():
        run.note(f"mods: openpete warns {len(mods)} time(s) of a mod that {name}: {', '.join(sorted(set(mods)))}")
    return left


def check_complaints(run):
    """The run wrote no error and no warning, and as many of each as it says it wrote.

    The port's log and PsyCross's warnings and errors come out in one form; a line outside it that speaks of a failure is
    a complaint no one counted. Where the run stopped at a divergence, the one line that names it and the one that names
    the schedule's failure behind it are of that finding's kind, once each. A windowed run may say that its loop came
    late (LATE_LOOP), as often and by as much as late_loops() lets pass. A run that was given mods may give their authors
    advice (MOD_ADVICE); which and how often is noted."""
    said = re.findall(r"log: said (\d+) error\(s\) and (\d+) warning\(s\)", run.log)
    lines = [(m[1], m[2]) for m in LEVELLED.finditer(run.log) if m[1].startswith(("err", "warn"))]
    shown = tuple(str(sum(level.startswith(word) for level, _ in lines)) for word in ("err", "warn"))
    out = []
    if len(said) != 1:
        out.append(fail(f"the run says {len(said)} times how many errors and warnings it wrote"))
    elif said[0] != shown:
        out.append(fail(f"the run said {said[0][0]} error(s) and {said[0][1]} warning(s), and the log shows {shown[0]} and {shown[1]}"))
    # What stands on a line before the log's own text is another stream's.
    outside = ((line, line[:m.start()] if (m := LEVELLED.search(line)) else line) for line in run.log.splitlines())
    lines += [("no level", line) for line, text in outside if not line.startswith("[psx-oracle]") and OUTSIDE.search(text)]
    if run.want["windowed"]:
        late = [x for x in lines if x[0] == "warn" and LATE_LOOP.fullmatch(x[1])]
        lines = [x for x in lines if x not in late]
        late = [LATE_LOOP.fullmatch(text) for _, text in late]
        out += late_loops(run, [float(m[1]) for m in late]) + late_totals(run, [int(m[2]) for m in late])
    if run.want["mods"]:
        lines = mod_advice(run, lines)
    allowed, seen = stop_lines(run), {}
    for level, text in lines:
        stop = next((x for x in allowed if level == "error" and re.fullmatch(re.escape(x) + r"(?: op=0x\w+ oracle=0x\w+ \(record \d+\))?", text)), None)
        if stop:
            allowed.remove(stop)
        kind = "stopped" if stop else ""
        seen.setdefault((kind, level, re.sub(r"0x[0-9A-Fa-f]+|\d+", "N", text)), [0, f"[{level}] {text}"])[0] += 1
    out += [fail(f"the run says {n} time(s): {line[:240]}", kind) for (kind, _, _), (n, line) in seen.items()]
    return out[:20] + ([fail(f"and {len(out) - 20} more kinds of errors and warnings")] if len(out) > 20 else [])


def check_delivery(run):
    """Every VBLANK from the first record on was delivered where it fell due, and every position openpete converted was right."""
    held = run.last(r"delivery: held: .*; from the first record on=(\d+);")
    bad = re.findall(r"\d+/(\d+)", run.last(r"delivery: D=-?\d+; conversions with D>0 \(hits/bad\): (.*);"))
    if not held or len(bad) != 4:
        return [fail("no line says which VBLANKs were held, or how the positions were converted")]
    out = [fail(f"{held} VBLANK(s) were held back after the first record")] if int(held) else []
    return out + ([fail(f"positions converted wrongly: {' '.join(bad)} (wait, query, row skip, charge target)")] if any(map(int, bad)) else [])


def check_staging(run):
    """The pad the game was shown was the one the log has for it, on every tick checked."""
    row = run.last(r"input-log: (slot-0 staging: \d+ check\(s\), \d+ mismatch\(es\), .*)")
    if re.match(r"slot-0 staging: 0 check", row):
        return [vacuous(row)]
    return [] if re.match(r"slot-0 staging: \d+ check\(s\), 0 mismatch", row) else [fail(row or "no line says how the pad was staged")]


def check_sums(run):
    """The verifier's end lines say what its rows say: rows cannot be missing from a log whose sums still count them."""
    total, first = run.number(run.last(r"psxtrace: summary: .*hash_mismatches=(\d+)")), run.number(run.last(r"psxtrace: summary: .*first_div_frame=(\d+)"))
    end = run.row(r"psxtrace: verifier end: ")
    absorbed, gameplay, neutral = run.fields(end, "transients absorbed", "gameplay bursts", "neutral bursts")
    rows = [(int(n), int(rec)) for n, rec in re.findall(r"psxtrace: region row: \S+ (\d+) (\d+) \d+ ", run.log)]
    deltas = run.last(r"psxtrace: vbl deltas: policy=\w+ mismatches=(\d+)")
    streams = run.fields(run.row(r"music: summary: "), "stream_starts")[0]
    out = [fail(f"a region's row reaches beyond the {run.records} records compared: {row}") for row in re.findall(r"psxtrace: region row: (.*)", run.log)
           if not 0 <= int(row.split()[2]) <= int(row.split()[3]) < max(run.records, 0) or int(row.split()[1]) > int(row.split()[3]) - int(row.split()[2]) + 1]
    for what, sums, seen in (("region mismatches", total, sum(n for n, _ in rows)),
                             ("first differing record", first, min((rec for _, rec in rows), default=0)),
                             ("absorbed transients", absorbed, len(re.findall(r"psxtrace: CD-load transient absorbed:", run.log))),
                             ("gameplay bursts", gameplay, len(re.findall(r"psxtrace: gameplay burst: ", run.log))),
                             ("neutral bursts", neutral, len(re.findall(r"psxtrace: (?:gameplay_neutral|host_precision) burst:", run.log))),
                             ("music starts", streams, len(re.findall(r"music: stream start: ", run.log))),
                             ("VBLANK deltas", run.number(deltas) if deltas else 0, len(re.findall(r"psxtrace: vbl row: ", run.log)))):
        if sums != seen:
            out.append(fail(f"{what}: the end line says {sums}, the rows {seen}"))
    return out


# What openpete prints when a part of it engaged, by the check that judges it.
# A log that shows one the row does not owe is a gate that forgot to ask.
ENGAGED = {
    "schedule": r"psxtrace: schedule: \d+ waited VSync rows and",
    "scan-watch": r"\[s3-scan\] watch: ",
    "level-memory": r"psxtrace: schedule: memory: \d+ hashes",
    "gte": r"psxtrace: gte: records=",
    "tolerated": r"ratchet: key=.+ armed=1",
    "clock": r"clock: vblpos delivered=[1-9]",
    "load-windows": r"psxtrace: load windows: \d+ closed",
    "native-feed": r"native-feed: captures=\d+ fed=[1-9]",
    "terrain-cache": r"tercache: bakes=[1-9]",
    "sector-filled": r"^sector-filled: .*walks=[1-9]",
    "runahead": r"runahead: armed: leading presentation by",
    "ident-audit": r"^\[ident-audit ",
    "windowed": r"present-thread: started",
    "re-extract": r"headless-rex: re-extracts=[1-9]",
    "ram-guard": r"RAM guard: armed_presents=[1-9]|GUEST RAM WRITTEN",
    "card": r"memcard: loaded card 0 from .*psx-oracle-card\.",
}


def check_asked(run):
    """Nothing engaged that the row does not owe."""
    # A check only a full run owes is asked for by a short one's row too.
    owed = {name for name, owes, _ in CHECKS if owes(run.want, True)} | ({"scan-watch"} if run.want["scan_watch"] else set())
    unasked = [name for name, sign in ENGAGED.items() if name not in owed and re.search(sign, run.log, re.M)]
    return [fail("engaged and not owed: " + " ".join(unasked))] if unasked else []


# Every check: its name, when a row owes it, and what runs it. `complete` is
# whether the run reached the golden's end with every record.
CHECKS = (
    ("asked", lambda want, complete: True, check_asked),
    ("golden", lambda want, complete: True, check_golden),
    ("module", lambda want, complete: True, check_module),
    ("entry", lambda want, complete: True, check_entry),
    ("exit", lambda want, complete: True, check_exit),
    ("records", lambda want, complete: True, check_records),
    ("verifier", lambda want, complete: True, check_verifier),
    ("gte", lambda want, complete: want["gte"], check_gte),
    ("tolerated", lambda want, complete: want["tolerated"] != "-", check_tolerated),
    ("clock", lambda want, complete: want["clock"], check_clock),
    ("replay", lambda want, complete: True, check_replay),
    ("load-windows", lambda want, complete: want["load_windows"], check_load_windows),
    ("schedule", lambda want, complete: want["schedule"] and complete, check_schedule),
    ("own-vsync", lambda want, complete: want["schedule"], check_own_vsync),
    ("own-spu-clock", lambda want, complete: want["clock"], check_own_spu_clock),
    ("level-memory", lambda want, complete: want["memory"], check_level_memory),
    ("regions", lambda want, complete: complete, check_regions),
    ("music", lambda want, complete: True, check_music),
    ("antipiracy", lambda want, complete: True, check_antipiracy),
    ("native-feed", lambda want, complete: want["native_feed"], check_native_feed),
    ("terrain-cache", lambda want, complete: want["terrain_cache"], check_terrain_cache),
    ("sector-filled", lambda want, complete: want["sector_filled"] != "-", check_sector_filled),
    ("runahead", lambda want, complete: want["runahead"] > 0, check_runahead),
    ("ident-audit", lambda want, complete: want["ident_audit"], check_ident_audit),
    ("card", lambda want, complete: want["card_left"] != "-", check_card),
    ("windowed", lambda want, complete: want["windowed"], check_windowed),
    ("re-extract", lambda want, complete: want["reextract"], check_reextract),
    ("ram-guard", lambda want, complete: want["ram_guard"], check_ram_guard),
    ("sums", lambda want, complete: True, check_sums),
    ("delivery", lambda want, complete: True, check_delivery),
    ("staging", lambda want, complete: True, check_staging),
    ("stop", lambda want, complete: True, check_stop),
    ("complaints", lambda want, complete: True, check_complaints),
    # The last: it holds the lines the others have read.
    ("once", lambda want, complete: True, check_once),
)


def run_check(check, run):
    """Return the check's findings, or None when it did not run to its end."""
    try:
        found = check(run)
    except Exception as e:  # pylint: disable=broad-except
        run.note(f"{check.__name__}: {type(e).__name__}: {e}")
        return None
    return found if isinstance(found, list) else None


def judge(want, log, checks=CHECKS):
    """Return the verdict on LOG under the expectation WANT, as the object verdict.json holds."""
    run = Run(want, log)
    owed = [name for name, owes, _ in checks if owes(want, run.complete)]
    ran, findings = [], []
    for name, _, check in checks:
        if name not in owed:
            continue
        found = run_check(check, run)
        if found is None:
            continue
        ran.append(name)
        findings += [{"level": level, "check": name, "text": text, "kind": kind} for level, text, kind in found]
    if len(owed) < 12 or ran != owed:
        missing = [n for n in owed if n not in ran]
        findings.append({"level": FAIL, "check": "count", "kind": "", "text": "owed checks that did not run: " + (" ".join(missing) or "the row owes too few")})
    levels = {f["level"] for f in findings}
    clean = ALTERED if want["allowed"] else PASS if run.complete else TRUNCATED
    verdict = FAIL if FAIL in levels else VACUOUS if levels else clean
    return {"schema": SCHEMA, "verdict": verdict, "exit": EXIT[verdict], "game": want["game"], "golden": want["golden"],
            "reference_id": want["reference_id"], "log": "-", "binary": want["binary"], "module": want["module_ran"], "disc": want["disc"], "with": want["with"], "records": run.records, "compared": run.compared, "golden_records": want["records"],
            "replay": want["replay"], "owed": owed, "ran": ran, "unknown_causes": run.unknown, "findings": findings, "notes": run.notes, "allowed": want["allowed"]}


def verdict_line(result):
    """Return the one line that states the verdict; only a full green row's begins with `verdict: PASS`."""
    checks = f"checks {len(result['ran'])} of {len(result['owed'])}"
    span = f"{result['compared']} of {result['golden_records']}"
    if result["verdict"] == PASS:
        line = f"verdict: PASS ({checks}, {span} records compared)"
    elif result["verdict"] in (TRUNCATED, ALTERED):
        line = f"verdict: {result['verdict']}, no difference in {span} records ({checks})"
    else:
        line = f"verdict: {result['verdict']} ({checks}, {span} records compared, {len(result['findings'])} finding(s))"
    if result["unknown_causes"]:
        line += f"; {result['unknown_causes']} tolerated difference(s) of unknown cause"
    if result["with"]:
        line += "; with: " + one_line(" ".join(result["with"]))
    if result["allowed"]:
        line += "; allowed: " + one_line("; ".join(result["allowed"]))
    return line


def one_line(text):
    """Return TEXT with its control characters shown, so that it prints as one line."""
    return "".join(c if c.isprintable() else repr(c)[1:-1] for c in text)


def unreadable(reason):
    """Return the FAIL for an input that cannot be judged."""
    return {"schema": SCHEMA, "verdict": FAIL, "exit": EXIT[FAIL], "game": "-", "golden": "-", "reference_id": "-", "log": "-", "binary": "-", "module": "-", "disc": "-", "with": [], "records": -1,
            "compared": -1, "golden_records": -1, "replay": "-", "owed": [], "ran": [], "unknown_causes": 0, "notes": [], "allowed": [],
            "findings": [{"level": FAIL, "check": "input", "text": reason, "kind": ""}]}


def cmd_judge(args):
    """Judge a log, print the notes, the findings and the verdict line, and return the exit code."""
    if args.out:
        Path(args.out).unlink(missing_ok=True)
    try:
        want = read_expectation(args.expectation)
        try:
            raw = Path(args.log).read_bytes()
        except OSError as e:
            raise Unreadable(f"log {args.log}: {e}") from e
        result = judge(want, raw.decode(errors="replace").replace("\r\n", "\n"))
        result["log"] = hashlib.sha256(raw).hexdigest()
    except Unreadable as e:
        result = unreadable(str(e))
    if args.out:
        Path(args.out).write_text(json.dumps(result, indent=1) + "\n")
    if result["binary"] != "-":
        print(TAG, f"program {result['binary'][:16]}, module {result['module'][:16]}, disc {result['disc'][:16]}")
    # One line each: no text from outside can print a line that is not ours.
    for text in result["notes"]:
        print(TAG, one_line(text))
    for f in result["findings"]:
        print(f"{TAG} {f['level']} {f['check']}: {one_line(f['text'])}")
    print(TAG, verdict_line(result), flush=True)
    return result["exit"]


def cmd_expect(args):
    """Write an expectation from KEY=VALUE arguments and return the exit code."""
    Path(args.expectation).unlink(missing_ok=True)
    data = {"schema": SCHEMA}
    for pair in args.fields:
        name, eq, text = pair.partition("=")
        if not eq or name not in FIELDS or name in data:
            print(f"{TAG} expectation: unknown, repeated or malformed field: {pair}", file=sys.stderr)
            return EXIT[FAIL]
        try:
            data[name] = parse_value(FIELDS[name][0], text)
        except ValueError as e:
            print(f"{TAG} expectation: {name}={text}: {e}", file=sys.stderr)
            return EXIT[FAIL]
    try:
        check_expectation(data)
    except Unreadable as e:
        print(TAG, e, file=sys.stderr)
        return EXIT[FAIL]
    Path(args.expectation).write_text(json.dumps(data, indent=1) + "\n")
    return 0


def main():
    """Parse the command line and run the command."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    e = sub.add_parser("expect", help="write an expectation file")
    e.add_argument("expectation")
    e.add_argument("fields", nargs="*")
    e.set_defaults(run=cmd_expect)
    j = sub.add_parser("judge", help="judge a run's log")
    j.add_argument("expectation")
    j.add_argument("log")
    j.add_argument("--out", help="write the verdict as JSON")
    j.set_defaults(run=cmd_judge)
    args = ap.parse_args()
    sys.exit(args.run(args))


if __name__ == "__main__":
    main()
