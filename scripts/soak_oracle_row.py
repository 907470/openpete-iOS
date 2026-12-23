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
divergence at or past the cut, or at the event of a listed session.

The verdict counts records below the cut: the issue record of the first
read still open at the trace's end (no completion row, so the replay
issues it with no completion callback), or FRAMES with none. A hard
divergence at or past the cut is reported and does not fail the session.

Verdict (the pass criterion): PASS when the booted card's level byte is the
session's level, at least --min-resident records below the cut and the
first hard divergence are resident in the level (the level word equal to
the level and the load stage resident), no hard divergence and no GTE hash
mismatch falls below the cut, the card openpete left equals the
reference's, the verify run consumed every record or stopped at a hard
divergence past the cut, and the capture's final pass mispredicted no lead.
VACUOUS when a D4 engagement counter is zero (records compared, resident
records, VBLANKs delivered, libspu calls, SPU register accesses, consume
groups closed, off-centre stick rows). FAIL otherwise. A run stopped by a
hard divergence below the cut reports the resident records it compared and
is not held to the minimum.

KNOWN when games/<game>/soak-known.txt lists the session, the run stopped at
the event the list names (its record and both command counts), that is the
only mismatch it met, and no other reason stands. A listed session that passes is a FAIL: its row is stale.

Exit 0 PASS or KNOWN, 2 FAIL (an input that is missing or cannot be read
included), 3 VACUOUS.
"""
import argparse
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
        if p and not line.startswith("#") and p[-1] == "pending" and len(p) > 1 and p[1].isdigit():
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


def known_event(path, level, seed):
    """Returns (record, reference commands, openpete commands) of a listed session's first event, or None."""
    for line in read(path).splitlines():
        p = line.split()
        if len(p) == 5 and not line.startswith("#") and p[:2] == [level, str(seed)]:
            return tuple(int(x) for x in p[2:])
    return None


# What a run that stops at a divergence says about the stop itself.
STOPPED = {"exit", "records", "verifier"}


def gate_reasons(path, code, stop_allowed):
    """Returns (reasons, vacuous reasons) of the gate's verdict file, for the exit code the gate returned.

    With stop_allowed the findings in STOPPED are left to the caller, which
    has established where and why the run stopped. A verdict that is missing,
    malformed, short, or not the exit code's is a reason."""
    try:
        result = json.loads(read(path))
        verdict, findings = result["verdict"], [(f["level"], f["check"], f["text"]) for f in result["findings"]]
        if result["exit"] != code or result["owed"] != result["ran"] or not result["ran"]:
            return [f"the gate's verdict file does not match its exit code {code}"], []
    except (ValueError, KeyError, TypeError) as e:
        return [f"the gate returned {code} and no verdict to read ({type(e).__name__})"], []
    if verdict not in ("PASS", "FAIL", "VACUOUS") or (verdict == "PASS") == bool(findings):
        return [f"the gate's verdict is {verdict} with {len(findings)} finding(s)"], []
    kept = [f for f in findings if not (stop_allowed and f[0] == "FAIL" and f[1] in STOPPED)]
    return [f"gate: {t}" for level, _, t in kept if level != "VACUOUS"], [f"gate: {t}" for level, _, t in kept if level == "VACUOUS"]


def judge(why, vac, known, log):
    """Returns the verdict and its reasons, given the reasons against the run and its listed event."""
    if vac:
        return "VACUOUS", why
    if known is None:
        return ("FAIL" if why else "PASS"), why
    if not why:
        return "FAIL", ["listed in soak-known.txt and passes: take its row out"]
    first = re.search(r"gte event: record (\d+) ops ref=(\d+) op=(\d+)", log)
    at = {f"hard divergence at record {known[0]} region <total>", f"GTE hash mismatch from record {known[0]}"}
    single = re.findall(r"gte: records=\d+ mismatches=(\d+)", log)[-1:] == ["1"]
    if first and tuple(int(x) for x in first.groups()) == known and single and set(why) == at:
        return "KNOWN", why
    return "FAIL", why + [f"not the event soak-known.txt names: record {known[0]}, commands {known[1]} against {known[2]}"]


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
    elif not eof and not first_hard:
        why.append(f"the replay consumed {consumed} of {a.frames} records")

    gte_first = last(r"gte: records=\d+ mismatches=\d+ .*first_mismatch=(\S+)", log, default="-")
    gte_mism = int(last(r"gte: records=\d+ mismatches=(\d+)", log, default="0"))
    if gte_first not in ("-", None) and gte_first.isdigit() and int(gte_first) < limit:
        why.append(f"GTE hash mismatch from record {gte_first}")

    card = last(r"\[psx-oracle\] card image: (.*)$", out, default="no comparison")
    if not card.startswith("identical"):
        why.append(f"card image: {card}")
    card_short = "identical" if card.startswith("identical") else card.split(" from ")[0]

    resident, live, on_level, resident_from = 0, 0, 0, None
    end = min(limit, first_hard[0] if first_hard else limit)
    for line in read(os.path.join(d, "check", "level.rows")).splitlines():
        p = line.split()
        if len(p) == 5 and not line.startswith("#") and int(p[0]) < end and int(p[2]) == a.level:
            on_level += 1
            if p[4] == "1":
                resident += 1
                live += p[3] == "1"
                resident_from = int(p[0]) if resident_from is None else resident_from
    if resident < a.min_resident and not (first_hard and first_hard[0] < limit):
        why.append(f"{resident} resident records below the cut, fewer than {a.min_resident}")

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

    known = known_event(os.path.join(a.repo, "games", a.game, "soak-known.txt"), a.level_name, a.seed)
    stopped = "openpete-exit: reason=psxtrace-divergence" in log
    past_cut = first_hard is not None and first_hard[0] >= limit
    at_known = known is not None and first_hard is not None and first_hard[0] == known[0]
    gate_why, gate_vac = gate_reasons(os.path.join(d, "check", "verdict.json"), a.gate_exit, stopped and (past_cut or at_known))
    # A strict row's mismatch count is the listed event itself.
    if at_known and gte_mism == 1:
        gate_why = [w for w in gate_why if not w.startswith("gate: gte: 1 mismatching record(s)")]
    why += gate_why
    vac += gate_vac
    verdict, why = judge(why, vac, known, log)
    fh = f"{first_hard[0]}:{first_hard[1]}" if first_hard else "-"
    print(f"[soak-oracle] row: game={a.game} level={a.level_name}({a.level}) seed={a.seed} verdict={verdict} "
          f"level_byte={level_byte} records={consumed}/{a.frames} cut={cut if cut is not None else '-'} "
          f"resident={resident} live={live} on_level={on_level} "
          f"resident_from={resident_from if resident_from is not None else '-'} first_hard={fh} card={card_short} "
          f"lead_misses={lead_misses} passes={passes} "
          f"groups={closed}/{groups} vblpos={vblpos} spuq={spuq} spureg={spureg} gte_mism={gte_mism} "
          f"off_centre={off} new_funcs={nf if nf is not None else '?'}")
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
