#!/usr/bin/env python3
"""The verdict row of one play session, from the outputs of its check.

Reads the directory tests/harness/soak_oracle.sh writes for a session:
  verify.log    openpete's log of the run (OPENPETE_ORACLE_LOG)
  verdict.json  the gate's verdict (OPENPETE_ORACLE_RESULT); --gate-exit is its
                exit code
  level.rows    OPENPETE_SOAK_LEVEL_ROWS: record vbl level_word live resident
and the session's card and movie, and prints one line:
  [soak-oracle] row: game=G session=NAME level=N verdict=V records=C/F
    resident=I live=V on_level=W resident_from=L off_centre=O [levels=...]
then the reasons, one per line. records counts those compared and those the
recording holds. resident counts the compared records with the level word equal
to the level and the game's load stage reading resident (game_is_level_resident:
Spyro 2 g_LoaderState, Spyro 3 loadStage, each -1; pause and menu screens
included), live those of them where the game's live predicate
(game_is_gameplay_live) also holds (information only), on_level those with the
level word equal, resident_from the first resident record.

The gate's verdict comes first and this row only adds demands: VACUOUS inside is
VACUOUS here, and every finding of the gate stands. The gate has compared every
record, the replay's numbers and the card, or, for a session whose comparison ends
before its recording does (--compared), every record before that one, and its
verdict is then TRUNCATED.

PASS asks beside it that the card's level byte is the session's level, that the
run compared exactly the records it owes, that at least --min-resident of them
are resident in the level, and that the log and the level rows are those of the
run the gate judged. VACUOUS when no record is resident in any level, or the
movie never moves the stick.

The sessions of ACROSS_LEVELS leave their level for good and enter functions
no other session enters. For them alone the minimum counts the records
resident in any level; the session's own level must have as many of them as
the table says, and the row names each level with its records (levels=LEVEL:RECORDS,...). Every
other demand holds for them as for any session.

The list may shorten a session by the disc read that is open at its recording's end
(--golden, its .loads), and by nothing else.

Exit 0 PASS, 2 FAIL (an input that is missing or cannot be read included),
3 VACUOUS, 64 SKIP: the gate did not run (--gate-exit 64). --tell gives the verdict to
the run of tools/oracle_rows.py in that folder.
"""
import argparse
import hashlib
import json
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "../tools")]
import oracle_rows  # noqa: E402  (the path is set above)


def read(path):
    """Returns the file's text, or '' when it is missing."""
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def card_level(game, card):
    """Returns the save record's level byte on the card, or None."""
    if game == "spyro-2":
        import make_s2_progress_card as t
        off = t.file_offset(card)
        return None if off is None else card[off + t.HEADER + t.LEVEL]
    import make_s3_level_card as t
    r = t.record_offset(card)
    return None if r is None else card[r + t.LEVEL]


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


def gate_reasons(path, code, short):
    """Returns (reasons, vacuous reasons) of the gate's verdict file, for the exit code the gate returned.

    SHORT says that the run was asked to end early, whose clean verdict is
    TRUNCATED. A verdict that is missing, malformed, or not the exit code's is a
    reason."""
    try:
        result = json.loads(read(path))
        verdict, findings = result["verdict"], [(f["level"], f["text"]) for f in result["findings"]]
        if result["exit"] != code or result["owed"] != result["ran"] or not result["ran"]:
            return [f"the gate's verdict file does not match its exit code {code}"], []
    except (ValueError, KeyError, TypeError) as e:
        return [f"the gate returned {code} and no verdict to read ({type(e).__name__})"], []
    clean = ("TRUNCATED", 4) if short else ("PASS", 0)
    if (verdict, code) != clean and (verdict not in ("FAIL", "VACUOUS") or not findings) or (verdict, code) == clean and findings:
        return [f"the gate's verdict is {verdict} with {len(findings)} finding(s), and {clean[0]} is owed"], []
    return [f"gate: {t}" for level, t in findings if level != "VACUOUS"], [f"gate: {t}" for level, t in findings if level == "VACUOUS"]


def judge(why, vac):
    """Returns the verdict on a session."""
    return "VACUOUS" if vac else "FAIL" if why else "PASS"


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
    "dragon_shores-s3": 700, "metro_speedway-s1": 650, "ocean_speedway-s0": 800, "ocean_speedway-s12-longer": 400,
    "bamboo_terrace-s2": 550, "desert_ruins-s1": 250, "desert_ruins-s2": 900,
}


def residence(rows, level):
    """What the level rows say: a dict of the records resident in each level, in the
    order entered, and of the session's own level those live, those with its word, and the first resident."""
    levels, live, on_level, first = {}, 0, 0, None
    for record, _, word, is_live, is_resident in rows:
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
        return None if own >= least else f"{own} resident records, fewer than {least}"
    if own < own_least:
        return f"{own} resident records of level {level}, the session's own, fewer than {own_least}"
    total = sum(levels.values())
    return None if total >= least else f"{total} resident records in all levels, fewer than {least}"


def open_read(golden, records, compared):
    """Why the list's COMPARED of RECORDS is not what the recording GOLDEN asks for, or None: all of them, or those before the read it ends inside."""
    begins = [int(line.split()[1]) for line in read(golden + ".loads").splitlines() if line.split()[-1:] == ["pending"]]
    asks = begins[0] if begins else records
    return None if compared == asks else f"the list compares {compared} records, the recording asks for {asks} of {records}"


def main():
    """Parses the arguments, derives the row, tells it and exits with the verdict's code."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--game", required=True)
    ap.add_argument("--session", required=True)
    ap.add_argument("--level", type=int, required=True)
    ap.add_argument("--dir", required=True)
    ap.add_argument("--card", required=True)
    ap.add_argument("--movie", required=True)
    ap.add_argument("--records", type=int, required=True, help="the recording's")
    ap.add_argument("--compared", type=int, required=True, help="how many of them the run owes")
    ap.add_argument("--min-resident", type=int, default=1000)
    ap.add_argument("--gate-exit", type=int, required=True, help="the gate's exit code")
    ap.add_argument("--golden", required=True)
    ap.add_argument("--tell", help="the folder of the run the row belongs to")
    a = ap.parse_args()
    if a.gate_exit == 64:
        said = [line for line in read(os.path.join(a.dir, "check.out")).splitlines() if line.startswith("[psx-oracle] ")]
        return tell(a, "SKIP", said[0][13:] if said else "the gate did not run")
    log = read(os.path.join(a.dir, "verify.log"))
    judged = judged_log(a.dir)
    why, vac = [x for x in (judged, open_read(a.golden, a.records, a.compared)) if x], []
    with open(a.card, "rb") as f:
        level_byte = card_level(a.game, f.read())
    if level_byte != a.level:
        why.append(f"the card's level byte is {level_byte}, not {a.level}")
    said = re.findall(r"psxtrace: summary: records=(\d+)", log)
    consumed = int(said[-1]) if said else 0
    if consumed != a.compared:
        why.append(f"the run compared {consumed} records, not {a.compared}")
    rows, wrong = level_rows(read(os.path.join(a.dir, "level.rows")), consumed, log)
    why += [wrong] if wrong else []
    across = ACROSS_LEVELS.get(a.session)
    levels, live, on_level, resident_from = residence(rows, a.level)
    short = too_few(levels, a.level, a.min_resident, across)
    why += [short] if short else []
    off = off_centre_rows(a.movie)
    vac += [name for name, count in (("zero resident records", sum(levels.values())), ("zero off-centre stick rows", off)) if not count]
    gate_why, gate_vac = gate_reasons(os.path.join(a.dir, "verdict.json"), a.gate_exit, a.compared < a.records)
    why += gate_why
    vac += gate_vac
    verdict = judge(why, vac)
    print(f"[soak-oracle] row: game={a.game} session={a.session} level={a.level} verdict={verdict} records={consumed}/{a.records} "
          f"resident={levels.get(a.level, 0)} live={live} on_level={on_level} resident_from={'-' if resident_from is None else resident_from} off_centre={off}"
          + (f" levels={','.join(f'{n}:{c}' for n, c in levels.items())}" if across is not None else ""))
    for v in vac:
        print(f"[soak-oracle]   vacuous: {v}")
    for w in why:
        print(f"[soak-oracle]   {w}")
    return tell(a, verdict, "; ".join(vac + why))


def tell(a, verdict, text):
    """Gives the session's verdict to its run and returns the code for it."""
    if a.tell:
        oracle_rows.tell(a.tell, f"{a.game}/{a.session}", "session", verdict, text)
    return {"PASS": 0, "FAIL": 2, "VACUOUS": 3, "SKIP": 64}[verdict]


if __name__ == "__main__":
    sys.exit(main())
