#!/usr/bin/env python3
"""test_wrong_calls.py BUILD_DIR - a harness that is called wrongly does not read as skipped.

A ctest row with SKIP_RETURN_CODE 64 reads Skipped when its script ends with 64. That code is for an input that is
missing here: a binary, a disc, a tool. A script that ends with it over an argument it does not know turns a misspelt
or renamed option in CMakeLists.txt into a skip nobody looks at. A wrong call ends with 2.

A script that passes over an argument it does not know is worse: the row runs, green, without what it was to test.

The rows are ctest's own. Each script among them is called with `--no-such` and, where it takes --game, with
`--game no-such`. Red are 0 and 64. The calls run in a copy of the scripts without a build and without a disc, so a
script that passes over the argument starts no game: it finds nothing to run and says SKIP with 64. A script therefore
has to know its arguments before it looks for what it needs.

  exit 0 all right, 1 a script is wrong, 2 usage"""
import collections
import concurrent.futures
import json
import os
import re
import shutil
import site
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
COPIED = ("scripts", "tools", "tests/harness", "tests/unit/*.sh", "games/*.toml", "games/*/corpus", "games/*/*.conf")
SKIP = 64
# Scripts that still end with 64 over a wrong call. One that no longer does is red too, so that its line goes.
KNOWN = {"tests/harness/check_filter_switch.sh"}

# pg_only (scripts/presentation-game.sh): the list a script gives, its arguments, and whether they pass.
LISTS = (("--game: --game= --all", [], True), ("--game: --game= --all", ["--all", "--game", "x", "--game=x"], True), ("--game:", ["--game", "--all"], True),
         ("--game:", ["--game"], False), ("--game:", ["--game=x"], False), ("--game=", ["--game", "x"], False), ("--game=", ["--game"], False),
         ("--all", ["--all=1"], False), ("--all", ["--al"], False), ("--all", ["--all", "x"], False), ("--all", [""], False), ("", ["--all"], False), ("", [], True),
         ("--all WORD", ["x", "--all", "y z"], True), ("--all WORD", ["-x"], False), ("--all WORD", ["--no-such"], False), ("--all", ["WORD"], False), ("--all", ["--help"], False))


def scripts(build):
    """Return the scripts of the rows that read Skipped on SKIP, by their path in the checkout, each with the names of its rows."""
    said = json.loads(subprocess.run(["ctest", "--show-only=json-v1"], cwd=build, check=True, capture_output=True, text=True).stdout)
    found = collections.defaultdict(list)
    for row in said["tests"]:
        skips = any(p["name"] == "SKIP_RETURN_CODE" and p["value"] == SKIP for p in row.get("properties", []))
        path = next((Path(word) for word in row.get("command", []) if word.endswith((".sh", ".py")) and ROOT in Path(word).parents), None)
        if skips and path:
            found[str(path.relative_to(ROOT))].append(row["name"])
    return found


def bare(at):
    """Copy the scripts and the lists they read to the folder AT, no build and no disc among them."""
    leave = shutil.ignore_patterns("__pycache__", "node_modules")
    for pattern in COPIED:
        for path in ROOT.glob(pattern):
            to = at / path.relative_to(ROOT)
            to.parent.mkdir(parents=True, exist_ok=True)
            if path.is_dir():
                shutil.copytree(path, to, ignore=leave, symlinks=True)
            else:
                shutil.copy2(path, to)


def wrong(code):
    """Return what is wrong with the end of a wrong call, or None."""
    if code == 0:
        return "ends with 0"
    if code == SKIP:
        return "reads as skipped"
    if code in (126, 127):
        return "was not started"
    return None


def call(at, script, args):
    """Call SCRIPT of the copy AT with ARGS and return its exit code and what it printed."""
    env = {"PATH": os.environ["PATH"], "HOME": str(at / "home"), "TMPDIR": str(at / "tmp"), "LANG": "C.UTF-8", "PYTHONUSERBASE": site.getuserbase()}
    run = subprocess.run([sys.executable if script.endswith(".py") else "bash", script, *args], cwd=at, env=env, stdin=subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=300)
    return run.returncode, run.stdout


def main():
    """Call every script of ctest's rows wrongly and return the exit code."""
    if len(sys.argv) != 2 or not Path(sys.argv[1], "CTestTestfile.cmake").is_file():
        print(__doc__, file=sys.stderr)
        return 2
    bad = 0
    for known, args, passes in LISTS:
        run = subprocess.run(["bash", "-c", 'source scripts/presentation-game.sh && pg_only "$@"', "pg_only", known, *args], cwd=ROOT, capture_output=True, text=True)
        if (run.returncode == 0) != passes:
            bad += 1
            print(f"pg_only '{known}' {args}: exit {run.returncode}, {run.stderr.strip()[:160]}")
    rows = scripts(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix="wrong-calls.") as scratch, concurrent.futures.ThreadPoolExecutor(8) as pool:
        at = Path(scratch)
        bare(at)
        (at / "home").mkdir()
        (at / "tmp").mkdir()
        calls = [(script, args) for script in sorted(rows) for args in (["--no-such"], ["--game", "no-such"])
                 if args[0] == "--no-such" or re.search(r"pg_parse_game|--game\b", (ROOT / script).read_text(errors="replace"))]
        ends = list(pool.map(lambda c: call(at, *c), calls))
    known = set()
    for (script, args), (code, printed) in zip(calls, ends):
        why = wrong(code)
        if why and script in KNOWN:
            known.add(script)
        elif why:
            bad += 1
            last = (printed.strip().splitlines() or [""])[-1]
            print(f"{script} {' '.join(args)}: exit {code}, {why}: {last[:160]} (rows: {', '.join(rows[script][:3])})")
    for script in sorted(set(KNOWN) - known):
        bad += 1
        print(f"{script}: ends rightly over a wrong call; take its line out of KNOWN")
    print(f"wrong-calls: {len(calls)} calls of {len(rows)} scripts, {bad} wrong, {len(known)} known")
    if not calls:
        print("wrong-calls: no row skips on 64: nothing was asked")
    return 1 if bad or not calls else 0


if __name__ == "__main__":
    sys.exit(main())
