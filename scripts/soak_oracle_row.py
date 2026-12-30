#!/usr/bin/env python3
"""The verdict row of one soak oracle session, from its check's outputs.

Reads a session directory tests/harness/soak_oracle.sh wrote (D):
  recipe.conf      FRAMES, SOAK_LEVEL (the values are passed as arguments)
  fixture.mcr      the card the bless made
  trace.bin.card1.mcd  the card as the reference booted with it
  trace.bin.loads  the reference's CdRead rows; a row ending in `pending` is
                   a read still open at the trace's end
  capture.log      the capture script's bk2 line (lead passes); the tag before
                   it is the script's name for itself, and any is read, since
                   a stored log outlives a rename
  rec.bk2          the recorded consume-keyed movie
  check/verify.log openpete's verify log (OPENPETE_ORACLE_LOG)
  check/check.out  check_psx_oracle.sh's output
  check/verdict.json  its verdict (OPENPETE_ORACLE_RESULT); --gate-exit is
                   its exit code
  check/level.rows OPENPETE_SOAK_LEVEL_ROWS: record vbl level_word live
                   resident
  check/check.cov  OPENPETE_GUEST_COVER of the verify run
and prints one line:
  [soak-oracle] row: game=G level=NAME(N) seed=S verdict=V level_byte=B
    records=C/F cut=K resident=I live=V on_level=W resident_from=L
    first_hard=R:REGION card=... lead_misses=M
    passes=P groups=CLOSED/GROUPS vblpos=D spuq=Q spureg=G gte_mism=X
    off_centre=O new_funcs=U
then the reasons, one per line. resident counts the compared records below
the cut with the level word equal to the level and the game's load stage
reading resident (game_is_level_resident: Spyro 2 g_LoaderState, Spyro 3
loadStage, each -1; pause and menu screens included; the pass criterion's
count), live those of them where the game's live predicate
(game_is_gameplay_live) also holds (information only), on_level those with
the level word equal, resident_from the first resident record.

The gate's verdict comes first and this row only adds demands: VACUOUS
inside is VACUOUS here, and every finding of the gate stands, save the three
that say no more than that the run stopped where it did (the process's exit
code, the records consumed, the verifier's failure) when it stopped at a hard
divergence at or past the cut.

The verdict counts records below the cut: the issue record of the first
read still open at the trace's end (no completion row, so the replay
issues it with no completion callback), or FRAMES with none. A hard
divergence at or past the cut is reported and does not fail the session.

Verdict (the pass criterion): PASS when the booted card's level byte is the
session's level, at least --min-resident records below the cut and the
first hard divergence are resident in the level (the level word equal to
the level and the load stage resident; ACROSS_LEVELS below), no hard divergence and no GTE hash
mismatch falls below the cut, the card openpete left equals the
reference's, the verify run consumed every record or stopped at a hard
divergence past the cut, and the capture's final pass mispredicted no lead.
VACUOUS when a D4 engagement counter is zero (records compared, resident
records, VBLANKs delivered, libspu calls, SPU register accesses, consume
groups closed, off-centre stick rows). FAIL otherwise. A run stopped by a
hard divergence below the cut reports the resident records it compared and
is not held to the minimum.

The sessions of ACROSS_LEVELS leave their level for good and enter functions
no other session enters. For them alone the minimum counts the records
resident in any level; the session's own level must have as many of them as
the table says, and the row names each level with its records (levels=LEVEL:RECORDS,...). Every
other demand holds for them as for any session.

KNOWN in place of PASS when the session has a list of its own in
games/<game>/manifest/tolerated/soak/: the gate has then found the run to
differ from the recording in exactly the listed records, to its end, and
every demand above holds as for any session. A listed session that no longer
differs fails.

Exit 0 PASS or KNOWN, 2 FAIL (an input that is missing or cannot be read
included), 3 VACUOUS.
"""
import argparse
import hashlib
import json
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def read(path):
    """Returns the file's text, or '' when it is missing."""
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def last(pattern, text, group=1, default=None):
    """Returns the group of the last match of pattern in text, else default."""
    found = re.findall(pattern, text, re.M)
    if not found:
        return default
    m = found[-1]
    return m[group - 1] if isinstance(m, tuple) else m


def card_level(game, card):
    """Returns the save record's level byte on the card, or None."""
    if game == "spyro-2":
        import make_s2_progress_card as t
        off = t.file_offset(card)
        return None if off is None else card[off + t.HEADER + t.LEVEL]
    import make_s3_level_card as t
    r = t.record_offset(card)
    return None if r is None else card[r + t.LEVEL]


def pending_cut(loads):
    """Returns the issue record of the first read still open at the trace's end, or None."""
    for line in loads.splitlines():
        p = line.split()
        if len(p) > 8 and not line.startswith("#") and p[8] == "-" and p[1].isdigit():
            return int(p[1])
    return None


def off_centre_rows(movie):
    """Returns the movie's rows whose left stick is off centre."""
    with zipfile.ZipFile(movie) as z:
        text = z.read("Input Log.txt").decode(errors="replace")
    n = 0
    for line in text.splitlines():
        m = re.match(r"\|\s*\d+,[^|]*\|\s*(\d+),\s*(\d+),", line)
        if m and (int(m.group(1)), int(m.group(2))) != (128, 128):
            n += 1
    return n


def new_funcs(game, repo, cover, attract):
    """Returns the code functions the cover entered that the attract cover did not, or None."""
    if not (os.path.exists(cover) and os.path.exists(attract)):
        return None
    import guest_cover as gc
    units, zeros = gc.read_units(repo, game)
    code, _, _ = gc.classify(units, gc.read_text_map(repo, game), zeros)

    def funcs(path):
        out = set()
        for ov, addr, _ in gc.read_run(path)[1]:
            unit = gc.MAIN if addr in units[gc.MAIN] else ov
            if unit in code and addr in code[unit]:
                out.add((unit, addr))
        return out
    return len(funcs(cover) - funcs(attract))


def capture_passes(log):
    """Returns the text of a capture log's last bk2 line, or None when it has none."""
    found = re.findall(r"^\[capture-[a-z]+\] bk2: (.*)$", log, re.M)
    return found[-1] if found else None


# The kinds of finding that say no more than that the run stopped at a
# divergence: the verifier's failure that names its record, and the exit code,
# the reason and the short count that follow from it.
STOPPED = {"stopped", "divergence"}


def gate_reasons(path, code, stop_allowed):
    """Returns (reasons, vacuous reasons) of the gate's verdict file, for the exit code the gate returned.

    With stop_allowed the findings of a kind in STOPPED are left to the
    caller, which has established where the run stopped. A verdict that is missing,
    malformed, short, or not the exit code's is a reason."""
    try:
        result = json.loads(read(path))
        verdict, findings = result["verdict"], [(f["level"], f["kind"], f["text"]) for f in result["findings"]]
        if result["exit"] != code or result["owed"] != result["ran"] or not result["ran"]:
            return [f"the gate's verdict file does not match its exit code {code}"], []
    except (ValueError, KeyError, TypeError) as e:
        return [f"the gate returned {code} and no verdict to read ({type(e).__name__})"], []
    if verdict not in ("PASS", "FAIL", "VACUOUS") or (verdict == "PASS") == bool(findings):
        return [f"the gate's verdict is {verdict} with {len(findings)} finding(s)"], []
    kept = [f for f in findings if not (stop_allowed and f[0] == "FAIL" and f[1] in STOPPED)]
    return [f"gate: {t}" for level, _, t in kept if level != "VACUOUS"], [f"gate: {t}" for level, _, t in kept if level == "VACUOUS"]


def judge(why, vac, known):
    """Returns the verdict on a session: KNOWN stands for PASS when the gate held it to a list of its own."""
    return "VACUOUS" if vac else "FAIL" if why else "KNOWN" if known else "PASS"


def judged_log(check):
    """Returns what is wrong when CHECK/verify.log is not the log the gate's verdict was given on, else None."""
    try:
        with open(os.path.join(check, "verify.log"), "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(os.path.join(check, "verdict.json"), encoding="utf-8") as f:
            return None if json.load(f)["log"] == digest else "verify.log is not the log the gate judged"
    except (OSError, ValueError, KeyError) as e:
        return f"verify.log cannot be held to the gate's verdict: {e}"


def fnv(data):
    """Returns the FNV-1a-64 of DATA in hex, as core/runtime/soak_stop.c digests the rows it writes."""
    h = 0xCBF29CE484222325
    for byte in data:
        h = (h ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def level_rows(text, consumed, log):
    """Returns (the rows of level.rows as lists of numbers, what is wrong with them or None): the file LOG says it wrote, with one row for each of the CONSUMED records, in order."""
    lines = [line for line in text.splitlines() if line[:1] != "#"]
    said = re.findall(r"soak-level-rows: wrote (\d+) rows, digest ([0-9a-f]{16})$", log, re.M)
    if said != [(str(len(lines)), fnv(text.encode()))]:
        return [], f"level.rows is not the file the run wrote: {len(lines)} rows, digest {fnv(text.encode())}, and the run says {said or 'nothing'}"
    rows = [[int(x) for x in line.split()] for line in lines if re.fullmatch(r"\d+( -?\d+){4}", line)]
    whole = len(rows) == len(lines) and [row[0] for row in rows] == list(range(consumed)) and all(
        row[1] >= 0 and {row[3], row[4]} <= {0, 1} for row in rows) and all(a[1] <= b[1] for a, b in zip(rows, rows[1:]))
    return rows, None if whole else f"level.rows holds {len(lines)} rows that are not one for each of {consumed} records in order"


# The sessions whose minimum counts every level they pass through, each with the
# records it must still have in its own: what its recording holds before it
# leaves, rounded down to fifty.
ACROSS_LEVELS = {
    ("spyro-2", "dragon_shores", 3): 650, ("spyro-2", "metro_speedway", 1): 650, ("spyro-2", "ocean_speedway", 0): 800,
    ("spyro-3", "bamboo_terrace", 2): 550, ("spyro-3", "desert_ruins", 1): 250, ("spyro-3", "desert_ruins", 2): 900,
}


def residence(rows, end, level):
    """What the level rows below record `end` say: a dict of the records resident in each level, in the
    order entered, and of the session's own level those live, those with its word, and the first resident."""
    levels, live, on_level, first = {}, 0, 0, None
    for record, _, word, is_live, is_resident in rows:
        if record >= end:
            continue
        if is_resident == 1:
            levels[word] = levels.get(word, 0) + 1
        if word == level:
            on_level += 1
            if is_resident == 1:
                live += is_live == 1
                first = record if first is None else first
    return levels, live, on_level, first


def too_few(levels, level, least, own_least):
    """Why the resident records do not suffice, or None; OWN_LEAST is the session's in ACROSS_LEVELS, None for any other."""
    own = levels.get(level, 0)
    if own_least is None:
        return None if own >= least else f"{own} resident records below the cut, fewer than {least}"
    if own < own_least:
        return f"{own} resident records of level {level}, the session's own, fewer than {own_least}"
    total = sum(levels.values())
    return None if total >= least else f"{total} resident records in all levels below the cut, fewer than {least}"


def main():
    """Parses the arguments, derives the row and exits with the verdict's code."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--game", required=True)
    ap.add_argument("--dir", required=True)
    ap.add_argument("--level-name", required=True)
    ap.add_argument("--level", type=int, required=True)
    ap.add_argument("--seed", required=True)
    ap.add_argument("--frames", type=int, required=True)
    ap.add_argument("--attract", required=True, help="the attract-demo run's OPENPETE_GUEST_COVER file")
    ap.add_argument("--repo", default=".")
    ap.add_argument("--min-resident", type=int, default=1000)
    ap.add_argument("--known", action="store_true", help="the gate held the session to its own list of differences")
    ap.add_argument("--gate-exit", type=int, required=True, help="the gate's exit code")
    a = ap.parse_args()
    d = a.dir
    log = read(os.path.join(d, "check", "verify.log"))
    out = read(os.path.join(d, "check", "check.out"))
    cap = read(os.path.join(d, "capture.log"))
    if not log or not out or not cap:
        print(f"[soak-oracle] row: game={a.game} level={a.level_name}({a.level}) seed={a.seed} verdict=FAIL "
              "(no verify log, check output or capture log)")
        return 2
    bk2 = capture_passes(cap)
    if bk2 is None:
        print(f"[soak-oracle] row: game={a.game} level={a.level_name}({a.level}) seed={a.seed} verdict=FAIL "
              "(the capture log has no bk2 line this script can read)")
        return 2
    why, vac = [], []
    judged = judged_log(os.path.join(d, "check"))
    why += [judged] if judged else []

    with open(os.path.join(d, "trace.bin.card1.mcd"), "rb") as f:
        booted = f.read()
    with open(os.path.join(d, "fixture.mcr"), "rb") as f:
        fixture = f.read()
    level_byte = card_level(a.game, booted)
    if level_byte != a.level:
        why.append(f"the booted card's level byte is {level_byte}, not {a.level}")
    if booted != fixture:
        why.append("the card the reference booted differs from the fixture")

    cut = pending_cut(read(os.path.join(d, "trace.bin.loads")))
    limit = cut if cut is not None else a.frames

    hard = re.search(r"hard fail: (.*?) at frame=(\d+) region=(-?\d+) \(([^)]*)\)", log)
    first_hard = (int(hard.group(2)), hard.group(4)) if hard else None
    if first_hard is None and last(r"psxtrace: verifier end: (\w+)", log) == "failed":
        first_hard = (int(last(r"first_div_frame=(\d+)", log, default="0")), "unnamed")
    consumed = int(last(r"psxtrace: summary: records=(\d+)", log, default="0"))
    eof = "openpete-exit: reason=psxtrace-eof" in log
    if first_hard and first_hard[0] < limit:
        why.append(f"hard divergence at record {first_hard[0]} region {first_hard[1]}")
    elif first_hard and consumed != first_hard[0] + 1:
        why.append(f"the replay consumed {consumed} records and stopped at record {first_hard[0]}")
    elif not eof and not first_hard:
        why.append(f"the replay consumed {consumed} of {a.frames} records")

    gte_mism = int(last(r"gte: records=\d+ mismatches=(\d+)", log, default="0"))

    card = last(r"\[psx-oracle\] card image: (.*)$", out, default="no comparison")
    if not card.startswith("identical"):
        why.append(f"card image: {card}")
    card_short = "identical" if card.startswith("identical") else card.split(" from ")[0]

    end = min(limit, first_hard[0] if first_hard else limit)
    rows, wrong = level_rows(read(os.path.join(d, "check", "level.rows")), consumed, log)
    why += [wrong] if wrong else []
    across = ACROSS_LEVELS.get((a.game, a.level_name, int(a.seed)))
    levels, live, on_level, resident_from = residence(rows, end, a.level)
    resident = levels.get(a.level, 0)
    short = too_few(levels, a.level, a.min_resident, across)
    if short and not (first_hard and first_hard[0] < limit):
        why.append(short)

    lead_misses = int(last(r"lead_misses=(\d+)", bk2, default="-1"))
    passes = last(r"passes=(\d+)", bk2, default="?")
    groups = int(last(r" groups=(\d+)", bk2, default="0"))
    closed = int(last(r" closed=(\d+)", bk2, default="0"))
    if lead_misses != 0:
        why.append(f"the capture's final pass mispredicted {lead_misses} lead(s)")

    vblpos = int(last(r"clock: vblpos delivered=(\d+)", out, default="0"))
    spuq = int(last(r"spuq charged=(\d+)", out, default="0"))
    spureg = int(last(r"spureg charged=(\d+)", out, default="0"))
    off = off_centre_rows(os.path.join(d, "rec.bk2"))
    nf = new_funcs(a.game, a.repo, os.path.join(d, "check", "check.cov"), a.attract)
    for name, v in (("records compared", consumed), ("resident records", resident),
                    ("VBLANKs delivered", vblpos), ("libspu calls charged", spuq),
                    ("SPU register accesses charged", spureg), ("consume groups closed", closed),
                    ("off-centre stick rows", off)):
        if not v:
            vac.append(name)

    past_cut = first_hard is not None and first_hard[0] >= limit and "openpete-exit: reason=psxtrace-divergence" in log
    gate_why, gate_vac = gate_reasons(os.path.join(d, "check", "verdict.json"), a.gate_exit, past_cut)
    why += gate_why
    vac += gate_vac
    verdict = judge(why, vac, a.known)
    fh = f"{first_hard[0]}:{first_hard[1]}" if first_hard else "-"
    print(f"[soak-oracle] row: game={a.game} level={a.level_name}({a.level}) seed={a.seed} verdict={verdict} "
          f"level_byte={level_byte} records={consumed}/{a.frames} cut={cut if cut is not None else '-'} "
          f"resident={resident} live={live} on_level={on_level} "
          f"resident_from={resident_from if resident_from is not None else '-'} first_hard={fh} card={card_short} "
          f"lead_misses={lead_misses} passes={passes} "
          f"groups={closed}/{groups} vblpos={vblpos} spuq={spuq} spureg={spureg} gte_mism={gte_mism} "
          f"off_centre={off} new_funcs={nf if nf is not None else '?'}"
          + (f" levels={','.join(f'{n}:{c}' for n, c in levels.items())}" if across is not None else ""))
    for v in vac:
        print(f"[soak-oracle]   vacuous: {v if v.startswith('gate: ') else 'zero ' + v}")
    for w in why:
        print(f"[soak-oracle]   {w}")
    if first_hard and first_hard[0] >= limit:
        print(f"[soak-oracle]   information: hard divergence at record {first_hard[0]} region {first_hard[1]}, "
              f"at or past the cut {limit}")
    for info in re.findall(r"^\[psx-oracle\] (region engagement: .*)$", out, re.M):
        print(f"[soak-oracle]   information: {info}")
    return {"PASS": 0, "KNOWN": 0, "FAIL": 2, "VACUOUS": 3}[verdict]


if __name__ == "__main__":
    sys.exit(main())
