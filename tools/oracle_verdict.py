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
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oracle_replay as replay  # noqa: E402
import oracle_tolerated as tolerated  # noqa: E402

SCHEMA = 4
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
    "replay": (str, "FILE:ROW, the stored numbers of how this golden is replayed"),
    "windowed": (bool, "the windowed row"),
    "ram_guard": (bool, "the sub-tick RAM guard is armed"),
    "reextract": (bool, "the re-extract row"),
    "native_feed": (bool, "the native renderer is fed"),
    "terrain_cache": (bool, "the terrain cache is on: forced, or a Windows exe on its GPU"),
    "sector_filled": (str, "`engaged` for a call that asks for filled sector visibility, `walked` where it is the default, else `-`"),
    "runahead": (int, "the forwarded --runahead depth"),
    "scan_watch": (bool, "the anti-piracy store watch is armed"),
    "ident_audit": (bool, "OPENPETE_IDENT_AUDIT is set"),
    "card_left": (str, "the card openpete left, `-` for none"),
    "card_reference": (str, "the card the reference left, `-` when its capture exported none"),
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


def vacuous(text):
    """A finding that makes the run VACUOUS."""
    return (VACUOUS, text, "")


def check_entry(run):
    """The run entered through the EXE header's entry, the crt0."""
    header = re.search(r"PSX EXE: pc=(0x[0-9A-Fa-f]+)", run.log)
    first = re.search(r"game fiber: dispatching (0x[0-9A-Fa-f]+)", run.log)
    if not header or not first or header[1] != first[1]:
        return [fail(f"dispatched entry {first[1] if first else 'none'} is not the EXE entry {header[1] if header else 'none'}")]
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
    """The run attached one recompiled module, the one beside the program."""
    attached = run.log.count("shared recomp module attached: ")
    if attached != 1 or run.want["module_ran"] != run.want["module"]:
        return [fail(f"the run attached {attached} recompiled module(s), of digest {run.want['module_ran'][:16]}; the program's own is {run.want['module'][:16]}")]
    return []


def check_exit(run):
    """The process ended by itself with code 0, at the trace's end or at the limit asked for."""
    out = []
    code = run.want["exit_code"]
    run.note(f"exit code={code}")
    if code != 0:
        # A verifier that stops at a divergence ends the process with 2.
        stopped = code == 2 and run.reason in ("psxtrace-divergence", "psxtrace-eof")
        out.append(fail(f"the run exited with code {code} (reason {run.reason or 'none'})", "stopped" if stopped else ""))
    allowed = {"psxtrace-eof"} | ({"frame-limit"} if run.want["truncate"] else set())
    if run.reason not in allowed:
        out.append(fail(f"the run ended with reason {run.reason or 'none'}, not {' or '.join(sorted(allowed))}",
                        "stopped" if run.reason == "psxtrace-divergence" else ""))
    return out


def check_records(run):
    """Every record the run consumed was compared, none was passed over, and a full run consumed them all.

    Where the golden has a hash of further RAM for each record, all of those were compared too and none differed."""
    want = run.want["records"]
    if run.records < 0:
        return [fail("no summary line: the verifier did not report")]
    out = []
    if run.records != want and (run.reason == "psxtrace-eof" or not run.want["truncate"]):
        out.append(fail(f"the run consumed {run.records} of {want} records", "stopped" if run.reason == "psxtrace-divergence" else ""))
    if run.want["truncate"] and run.records != run.want["reach"]:
        out.append(fail(f"the run consumed {run.records} records in {run.want['truncate']} VBLs; by the golden's stamps it is {run.want['reach']}"))
    if run.records > want:
        out.append(fail(f"the run consumed {run.records} records, the golden holds {want}"))
    if run.compared <= 0:
        out.append(vacuous("no record was compared"))
    elif run.compared != run.records or run.left_out != [0, 0]:
        out.append(fail(f"of {run.records} records {run.compared} were compared, {run.left_out[0]} not compared and {run.left_out[1]} passed over"))
    if re.search(r"psxtrace: schedule: memory: \d+ hashes", run.log):
        row = run.last(r"psxtrace: schedule: memory: (\d+ records compared, \d+ differ)")
        run.note(f"level memory: {row or 'no end line'}")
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
    return []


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
    # The verifier cuts a path at `/` alone, so openpete.exe names the list by its whole Windows path.
    named = (run.last(r"ratchet: key=(.*?) armed=") or "").rsplit("\\", 1)[-1]
    if named != list_name(path) or run.fields(row, "armed", "new") != [1, 0]:
        out.append(fail(f"ratchet: the run was not held to {path} alone, or met a row it does not hold"))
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


def check_replay(run):
    """What openpete says about replaying the golden is what is stored for it: every line, once, with the same numbers."""
    path, _, row = run.want["replay"].rpartition(":")
    try:
        stored, seen = replay.read_file(path).get(row), replay.read_log(run.log)
    except (OSError, replay.Malformed) as e:
        return [fail(f"replay: {e}")]
    if not stored:
        return [fail(f"replay: {path} holds nothing for {row}; tools/oracle_replay.py writes it from a run that was looked at")]
    try:
        unstored, wrong = replay.pending(row, stored, seen, run.want["golden"], run.records), []
    except replay.Malformed as e:
        return [fail(f"replay: {e}")]
    for key, numbers, why in unstored:
        seen.pop(key, None)
        if why:
            wrong.append(f"{' '.join(key)} = {numbers}: {why}")
        else:
            run.note(f"replay: not stored yet for {row}: {' '.join(key)} = {numbers}, as recorded")
    found = wrong + replay.differences(stored, seen, short=run.want["truncate"] > 0 and not run.complete, gte=run.want["gte"])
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
    """The shared CD body ran; a full run cleared and kept the RT bit within the recipe's bounds."""
    row = run.row(r"music: summary: ")
    if not row:
        return [fail("music routing: no summary line (the body never ran)")]
    run.note(row)
    cleared, reads = run.fields(row, "mode_rt_cleared", "reads_rt_clear")
    if min(cleared, reads) < 0:
        return [fail("music routing: unreadable summary line")]
    if not run.complete:
        return []
    least, most = run.want["music_rt_cleared_min"], run.want["music_rt_clear_max"]
    if least < 0 or most < 0:
        return [fail(f"music routing: the recipe lacks MODE_RT_CLEARED_MIN or READS_RT_CLEAR_MAX; measured {cleared} and {reads}")]
    if cleared < least or reads > most:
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
    armed = run.log.count("runahead: armed: leading presentation by")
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
        run.note("card image: the capture exported none; not compared")
        return []
    try:
        left = Path(run.want["card_left"]).read_bytes()
        reference = Path(run.want["card_reference"]).read_bytes()
    except OSError as e:
        return [fail(f"card image: {e}")]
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


def check_windowed(run):
    """The present thread presented sub-tick scenes with its write refusal armed, and lost none."""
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
        out.append(vacuous("windowed: no sub-tick scene was presented; the run verified the canonical path only"))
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


def check_complaints(run):
    """Show the run's error and warning lines; none of them decides."""
    seen = {}
    for line in re.findall(r"^ *[\d.]+ (\[(?:error|warn) *\] .*)", run.log, re.M):
        kind = re.sub(r"0x[0-9A-Fa-f]+|\d+", "N", line)
        seen.setdefault(kind, [0, line])[0] += 1
    for n, line in list(seen.values())[:20]:
        run.note(f"the run says {n} time(s): {line[:240]}")
    if len(seen) > 20:
        run.note(f"the run says {len(seen) - 20} more kinds of errors and warnings")
    return []


# What openpete prints when a part of it engaged, by the check that judges it.
# A log that shows one the row does not owe is a gate that forgot to ask.
ENGAGED = {
    "schedule": r"psxtrace: schedule: \d+ waited VSync rows and",
    "scan-watch": r"\[s3-scan\] watch: ",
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
    "card": r"memcard: loaded card 0 from \S*psx-oracle-card\.",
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
            "reference_id": want["reference_id"], "binary": want["binary"], "module": want["module_ran"], "disc": want["disc"], "with": want["with"], "records": run.records, "compared": run.compared, "golden_records": want["records"],
            "owed": owed, "ran": ran, "unknown_causes": run.unknown, "findings": findings, "notes": run.notes, "allowed": want["allowed"]}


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
    return {"schema": SCHEMA, "verdict": FAIL, "exit": EXIT[FAIL], "game": "-", "golden": "-", "reference_id": "-", "binary": "-", "module": "-", "disc": "-", "with": [], "records": -1,
            "compared": -1, "golden_records": -1, "owed": [], "ran": [], "unknown_causes": 0, "notes": [], "allowed": [],
            "findings": [{"level": FAIL, "check": "input", "text": reason, "kind": ""}]}


def cmd_judge(args):
    """Judge a log, print the notes, the findings and the verdict line, and return the exit code."""
    if args.out:
        Path(args.out).unlink(missing_ok=True)
    try:
        want = read_expectation(args.expectation)
        try:
            log = Path(args.log).read_text(errors="replace")
        except OSError as e:
            raise Unreadable(f"log {args.log}: {e}") from e
        result = judge(want, log)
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
