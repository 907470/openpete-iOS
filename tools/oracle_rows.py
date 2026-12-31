#!/usr/bin/env python3
"""Close a run of oracle rows: every row owed has every result owed, or the run is no pass.

A script that plays rows opens a run, has each instrument tell its result, and ends
with `exec ... close`. It works out no exit code of its own, so nothing it forgets,
drops or ignores can come out as a pass: a part no one told is a failure.

  oracle_rows.py open ROW:PART,PART...
                        make a fresh folder for the run and print its path
  oracle_rows.py open --listed KIND PART,PART... [--game G] [--part I/N] [--row NAME]
                        the same for the rows of KIND in tests/harness/oracle_owed.txt,
                        whose names follow on lines of their own; a cutscene's parts
                        stand in the list
  oracle_rows.py tell DIR ROW PART VERDICT [TEXT]
                        the result of one part; a part is told once
  oracle_rows.py ran DIR ROW CODE LOG RECIPE
                        the gate of ROW played RECIPE, ended with CODE and printed
                        LOG: tells the part `exit`
  oracle_rows.py close DIR [--table LOGS]
                        print each row and return the run's exit code
  oracle_rows.py check [--ctest BUILD]    the list names what the tree has
  oracle_rows.py write BUILD              write the list anew

A row is named GAME/NAME. The part `gate` is the verdict file of
tests/harness/check_psx_oracle.sh, which it writes to DIR/<game>.<name>.gate.json
(OPENPETE_ORACLE_RESULT), and `exit` holds it to the code the gate ended with and to
the recipe's game and golden; of a run meant to be short it is `gate=TRUNCATED`. Every other part is told. VERDICT is PASS, FAIL, VACUOUS or SKIP. A row that was told SKIP
and nothing else was not run.

Exit of close: 0 every row passed; 2 one failed, or a result is missing; 3 one was
VACUOUS and none failed; 64 one was not run and none was red. Never 0 for a run that
owes nothing. The folder of a run that is red stays, and its path is printed."""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIST = "tests/harness/oracle_owed.txt"
HEAD = """# Every row of the oracle that is owed: the recipes, the recorded play sessions, the
# cutscenes of the sound check, and the ctest rows that play or judge one of them.
# Written by `python3 tools/oracle_rows.py write build/linux-release` and reviewed as a
# change; a row that disappears from the tree and stands here is red
# (test_oracle_rows.py, ctest oracle_rows_listed).
"""
VERDICTS = ("PASS", "FAIL", "VACUOUS", "SKIP")
# The scripts whose ctest rows are listed: the gate, what starts it, and the checks on the same recordings.
STARTS = ("check_psx_oracle.sh", "oracle_call.sh", "check_card_boot.sh", "check_cutscene_audio.sh", "check_own_timing.sh", "check_cd_head.sh",
          "check_loop_trace.sh", "check_vbl_hold.sh", "check_subtick_ram_guard.sh", "test_level_memory.py", "test_load_regions.py",
          "check_rebind.sh", "soak_session.py", "test_interrupt_stack.py")
NAME = re.compile(r"[\w.-]+/[\w.-]+")


class Refused(Exception):
    """An input that is not what it should be."""


def file_of(folder, row, part):
    """Return the path of the result of PART of ROW in the run FOLDER."""
    return Path(folder) / f"{row.replace('/', '.')}.{part}.json"


def open_run(rows):
    """Make the folder of a run that owes ROWS, {row: parts}, and return its path."""
    if not rows:
        raise Refused("a run that owes no row is no run")
    for row, parts in rows.items():
        if not NAME.fullmatch(row) or not parts or not all(re.fullmatch(r"[\w-]+(=TRUNCATED)?", p) for p in parts):
            raise Refused(f"no row with its parts: {row}:{','.join(parts)}")
    folder = tempfile.mkdtemp(prefix="oracle-rows.")
    (Path(folder) / "owed.json").write_text(json.dumps({"rows": rows}))
    return folder


def tell(folder, row, part, verdict, text=""):
    """Write the result of one part of ROW; raise Refused for one the run does not owe, or that was told."""
    owed = json.loads((Path(folder) / "owed.json").read_text())["rows"]
    if verdict not in VERDICTS or row not in owed or part not in [p.partition("=")[0] for p in owed[row]]:
        raise Refused(f"the run owes no {verdict} of {part} of {row}")
    try:
        with open(file_of(folder, row, part), "x", encoding="utf-8") as f:
            json.dump({"verdict": verdict, "findings": [text] if text else []}, f)
    except FileExistsError as e:
        raise Refused(f"{part} of {row} was told before") from e


def say(part, text, ok=False, vacuous=""):
    """Print TEXT with the verdict of PART and tell it to the run ORACLE_RUN for its row ORACLE_ROW: how the instruments inside a shell script end."""
    verdict = "VACUOUS" if vacuous else "PASS" if ok else "FAIL"
    print(f"{text} verdict={verdict}" + (f": {vacuous}" if vacuous else ""))
    tell(os.environ["ORACLE_RUN"], os.environ["ORACLE_ROW"], part, verdict, vacuous or ("" if ok else text))


def sentence(text):
    """Return TEXT when it can stand beside stored numbers as why they changed: one line of plain text of four words or more; raise Refused otherwise."""
    if not text.isascii() or not text.isprintable() or len(re.findall(r"[A-Za-z]{2,}", text)) < 4:
        raise Refused(f"the cause {text!r} is no sentence: say in one line what moved the numbers")
    return text.strip()


def ran(folder, row, code, log, recipe):
    """Tell how the gate of ROW ended: 64 is a row that was not run, for the reason in LOG; any other CODE has to be that of its verdict file, which has to be of the game and the golden of RECIPE."""
    if code == 64:
        why = [line for line in Path(log).read_text(errors="replace").splitlines() if line.startswith("[psx-oracle] ")]
        for part in ("gate", "exit"):
            tell(folder, row, part, "SKIP", why[0][13:] if why and part == "gate" else "")
        return
    golden = subprocess.run(["bash", "-c", 'source "$1" >/dev/null; printf %s "$GOLDEN"', "_", recipe], capture_output=True, text=True, check=False).stdout
    want = [code, row.partition("/")[0], golden]
    try:
        data = json.loads(file_of(folder, row, "gate").read_text())
        said = [data["exit"], data["game"], data["golden"]]
    except (OSError, ValueError, KeyError, TypeError):
        said = ["nothing"]
    tell(folder, row, "exit", "PASS" if said == want else "FAIL", "" if said == want else f"the gate ended with {code} on {want[1]} {golden}, its verdict file says {' '.join(map(str, said))}")


def told(folder, row, part):
    """Return (verdict, text) of PART of ROW: PASS, FAIL, VACUOUS, SKIP, or None when it has no result."""
    part, _, want = part.partition("=")
    want = want or "PASS"
    try:
        said = json.loads(file_of(folder, row, part).read_text())
        verdict, texts = said["verdict"], [f if isinstance(f, str) else f"{f['level']} {f['check']}: {f['text']}" for f in said["findings"]]
    except FileNotFoundError:
        return None, ""
    except (OSError, ValueError, KeyError, TypeError) as e:
        return "FAIL", f"its result cannot be read ({type(e).__name__})"
    text = "; ".join(texts)
    if part == "gate" and verdict != "SKIP":
        # The gate's own file: PASS is green, or the short run's verdict where that is wanted, and only with nothing found.
        whole = said.get("owed") and said.get("owed") == said.get("ran")
        if verdict == want and whole and not texts:
            return "PASS", ""
        return ("VACUOUS" if verdict == "VACUOUS" else "FAIL"), text or f"the gate says {verdict}, {want} is wanted"
    if verdict not in VERDICTS:
        return "FAIL", f"its result is none: {verdict}"
    return verdict, text


def row_verdict(folder, row, parts):
    """Return (verdict, text) of ROW: the worst of its PARTS, each of which it owes."""
    seen = {part: told(folder, row, part) for part in parts}
    said = {part: v for part, v in seen.items() if v[0]}
    if said and all(v[0] == "SKIP" for v in said.values()):
        return "SKIP", "; ".join(t for _, t in said.values() if t)
    gone = [part for part in parts if part not in said]
    for verdict in ("FAIL", "VACUOUS"):
        bad = [f"{part}: {t}" if t else part for part, (v, t) in said.items() if v == verdict]
        if verdict == "FAIL" and gone and not bad and not any(v == "VACUOUS" for v, _ in said.values()):
            bad = [f"no result of: {', '.join(gone)}"]
        if bad:
            return verdict, "; ".join(bad)
    if any(v == "SKIP" for v, _ in said.values()):
        return "FAIL", "a part was not run and others were"
    return "PASS", "; ".join(t for _, t in said.values() if t)


# What the table of recipes shows of each log: column, pattern.
COLUMNS = (("records", r"psxtrace: summary: records=(\d+) "), ("gte", r"gte: records=\d+ mismatches=(\d+) "),
           ("vbl", r"vbl deltas: policy=[a-z]* mismatches=(\d+)"), ("clock", r"clock: vblpos delivered=(\d+) .*spuq charged=(\d+) .*spureg charged=(\d+) "))


def shown(log):
    """Return what the table shows of the text LOG, one word a column."""
    found = [re.findall(pattern, log) for _, pattern in COLUMNS]
    return ["/".join(f[-1]) if f and isinstance(f[-1], tuple) else f[-1] if f else "-" for f in found]


def given(folder, row):
    """Return what the gate says ROW was given beside its recipe, for the table."""
    try:
        said = json.loads(file_of(folder, row, "gate").read_text())["with"]
    except (OSError, ValueError, KeyError, TypeError):
        return ""
    return f" with: {' '.join(said)}" if said else ""


def close(folder, logs=None):
    """Print each row of the run FOLDER and return its exit code."""
    try:
        rows = json.loads((Path(folder) / "owed.json").read_text())["rows"]
    except (OSError, ValueError, KeyError) as e:
        print(f"[rows] FAIL: {folder} is no run ({type(e).__name__})")
        return 2
    count = dict.fromkeys(VERDICTS, 0)
    if logs:
        print(f"{'row':<36} {'verdict':<8} " + " ".join(f"{name:<8}" for name, _ in COLUMNS))
    for row, parts in rows.items():
        verdict, text = row_verdict(folder, row, parts)
        count[verdict] += 1
        if logs:
            path = Path(logs) / f"{row.replace('/', '.')}.log"
            print(f"{row:<36} {verdict:<8} " + " ".join(f"{word:<8}" for word in shown(path.read_text(errors="replace") if path.exists() else "")) + given(folder, row))
        if not logs or verdict != "PASS":
            print(f"[rows] {row} {verdict}" + (f": {text[:400]}" if text else ""))
    print(f"[rows] {len(rows)} owed: " + ", ".join(f"{n} {v}" for v, n in count.items()))
    code = 2 if count["FAIL"] or not rows else 3 if count["VACUOUS"] else 64 if count["SKIP"] else 0
    if code in (0, 64):
        shutil.rmtree(folder)
    else:
        print(f"[rows] what each part said: {folder}")
    return code


def in_tree(*kinds):
    """Return the rows of KINDS the tree has, all by default, [(kind, name)], in the list's order."""
    out = []
    if not kinds or "recipe" in kinds:
        out += [("recipe", f"{path.parent.name}/{path.stem[len('oracle-'):] or 'demo'}") for path in sorted(ROOT.glob("games/*/oracle*.conf"))]
    if not kinds or "session" in kinds:
        sys.path.insert(0, str(ROOT / "scripts"))
        import soak_session
        out += [("session", f"{game}/{name}") for game in soak_session.GAMES if (ROOT / f"games/{game}/bk2/soak/sessions.txt").exists()
                for name in soak_session.sessions(game)]
    if kinds and "cutscene" not in kinds:
        return out
    text = (ROOT / "tests/harness/check_cutscene_audio.sh").read_text()
    out += [("cutscene", f"{game}/{name}:{'recording,ring' if recipe.endswith('.conf') else 'ring'}")
            for game, name, recipe in re.findall(r'^(?:    |PITCH_ROWS=\()"(spyro-\d) (\S+) [^"]*?(\S+)"\)?$', text, re.M)]
    return out


def in_ctest(build):
    """Return the ctest rows of BUILD that play or judge a row, [("ctest", name and command)]."""
    said = json.loads(subprocess.run(["ctest", "--show-only=json-v1"], cwd=build, check=True, capture_output=True, text=True).stdout)
    out = []
    for test in said["tests"]:
        words = test.get("command", [])
        if any(word.endswith("/" + start) for word in words for start in STARTS):
            plain = [re.sub(r"\S*/openpete$", "PROGRAM", re.sub(rf"--build-dir=\S+|{re.escape(str(ROOT))}/", "", word.replace(str(Path(build).resolve()), "BUILD"))) for word in words]
            held = {p["name"]: p["value"] for p in test.get("properties", [])}
            given = [name for name in held.get("ENVIRONMENT", []) if not name.startswith("OPENPETE_BIN=")]
            # Whether ctest runs the row where its label is asked for, and what it takes for a pass.
            counts = [f"labels={';'.join(held.get('LABELS', []))}", *(f"{p}={held[p]}" for p in ("SKIP_RETURN_CODE", "DISABLED", "WILL_FAIL") if held.get(p))]
            plain[0] = re.sub(r"^\S*/(python3|cmake)[\d.]*$", r"\1", plain[0])
            out.append(("ctest", f"{test['name']} {' '.join(w for w in [*given, *plain] if w)} | {' '.join(counts)}"))
    return sorted(out)


def listed(root=ROOT):
    """Return the rows of the committed list, [(kind, name)]; raise Refused on a line that is none, or stands twice."""
    out = []
    for line in (Path(root) / LIST).read_text(encoding="ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        kind, _, name = line.partition(" ")
        if kind not in ("recipe", "session", "cutscene", "ctest") or not name or (kind, name) in out:
            raise Refused(f"{LIST}: {line!r} is no row, or stands there twice")
        out.append((kind, name))
    return out


def differs(have, want):
    """Return one line per row that is in one of two lists alone."""
    return [f"listed and gone: {' '.join(r)}" for r in want if r not in have] + [f"not listed: {' '.join(r)}" for r in have if r not in want]


def owed(kind, game="", part="1/1", row=""):
    """Return the names of the listed rows of KIND, of GAME alone, every N-th from the I-th on, and of those the ones called ROW; raise Refused when the tree has others or none is left."""
    rows = [r for r in listed() if r[0] == kind]
    found = differs(in_tree(kind), rows)
    if found:
        raise Refused("; ".join(found[:6]))
    m = re.fullmatch(r"([1-9]\d*)/([1-9]\d*)", part)
    names = [name for _, name in rows if not game or name.startswith(game + "/")]
    names = names[int(m[1]) - 1::int(m[2])] if m and int(m[1]) <= int(m[2]) else []
    names = [name for name in names if not row or name.partition(":")[0].partition("/")[2] == row]
    if not names:
        raise Refused(f"no {kind} {row or 'at all'} of {game or 'any game'} in part {part}")
    return names


def open_listed(kind, parts, *more):
    """Open a run of the listed rows of KIND that MORE leaves, each owing PARTS or what the list says, and return the folder and the rows' names."""
    asked = dict(zip(more[::2], more[1::2]))
    if len(more) % 2 or len(asked) * 2 != len(more) or not set(asked) <= {"--game", "--part", "--row"}:
        raise Refused(f"open --listed: {' '.join(more)}")
    names = owed(kind, asked.get("--game", ""), asked.get("--part", "1/1"), asked.get("--row", ""))
    rows = {name.partition(":")[0]: (name.partition(":")[2] or parts).split(",") for name in names}
    return [open_run(rows), *rows]


def main(argv):
    """Do what the arguments ask and return the exit code."""
    verb, *rest = argv or [""]
    try:
        if verb == "open" and rest[:1] == ["--listed"] and len(rest) >= 3:
            print("\n".join(open_listed(*rest[1:])))
        elif verb == "open":
            rows = {r.partition(":")[0]: r.partition(":")[2].split(",") for r in rest}
            if len(rows) != len(rest):
                raise Refused("a row stands twice")
            print(open_run(rows))
        elif verb == "tell" and len(rest) in (4, 5):
            tell(*rest)
        elif verb == "ran" and len(rest) == 5:
            ran(rest[0], rest[1], int(rest[2]), *rest[3:])
        elif verb == "close" and (len(rest) == 1 or len(rest) == 3 and rest[1] == "--table"):
            return close(rest[0], rest[2] if len(rest) == 3 else None)
        elif verb == "check" and rest[:1] in ([], ["--ctest"]):
            here = in_ctest(rest[1]) if rest else in_tree()
            found = differs(here, [r for r in listed() if (r[0] == "ctest") == bool(rest)])
            print("\n".join(found) or f"{len(here)} rows, as listed")
            return 2 if found else 0
        elif verb == "write" and len(rest) == 1:
            rows = in_tree() + in_ctest(rest[0])
            (ROOT / LIST).write_text(HEAD + "".join(f"{kind} {name}\n" for kind, name in rows), encoding="ascii")
            print(f"{len(rows)} rows")
        else:
            print(__doc__, file=sys.stderr)
            return 2
    except (Refused, OSError, ValueError, IndexError, subprocess.CalledProcessError) as e:
        print(f"[rows] FAIL: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    os.umask(0o022)
    sys.exit(main(sys.argv[1:]))
