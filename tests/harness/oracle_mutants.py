#!/usr/bin/env python3
"""oracle_mutants.py - weakens the oracle gate in one place at a time and
requires its tests to notice.

  oracle_mutants.py [-j N] [WORD...]   run the mutants whose name holds a WORD

Each mutant is one change to a copy of the tree, on which
test_oracle_verdict.py, test_oracle_callers.py, test_golden_identity.py and
test_soak_row.py run. Two families come from the code itself: every check of
oracle_verdict.CHECKS switched off, and every part the gate asks for in its
expectation forgotten, so a new check or a new part has its mutant without a
line here. The rest are weakenings by hand; a mutant whose text is no longer
in the file fails the run, so the list follows the code.

Exit 0 when every mutant is noticed, 2 when one is not. No game runs."""
import argparse
import concurrent.futures
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import oracle_verdict  # noqa: E402

JUDGE = "tools/oracle_verdict.py"
LISTS = "tools/oracle_tolerated.py"
PINS = "tools/oracle_goldens.py"
GATE = "tests/harness/check_psx_oracle.sh"
TESTS = ("test_oracle_verdict.py", "test_golden_identity.py", "test_soak_row.py", "test_oracle_callers.py")

# (name, file, text, replacement)
BY_HAND = [
    ("nothing compared passes", JUDGE, "if run.compared <= 0:", "if run.compared < 0:"),
    ("left-out records pass", JUDGE, "or run.left_out != [0, 0]", ""),
    ("one compared passes", JUDGE, "elif run.compared != run.records or", "elif"),
    ("too many records pass", JUDGE, "if run.records > want:", "if False:"),
    ("an early end passes", JUDGE, 'if run.records != want and (run.reason == "psxtrace-eof" or not run.want["truncate"]):', "if False:"),
    ("no least reach", JUDGE, 'if run.want["truncate"] and run.records < run.want["reach"]:', "if False:"),
    ("exit code 134 passes", JUDGE, "    if code != 0:", "    if code in (1, 2):"),
    ("another end passes", JUDGE, "if run.reason not in allowed:", "if not run.reason:"),
    ("another golden passes", JUDGE, "== want else [fail(f\"the run opened {path}", "!= () else [fail(f\"the run opened {path}"),
    ("a dead run counts as stopped", JUDGE, "stopped = code == 2 and", "stopped ="),
    ("any failure is a divergence", JUDGE, '"divergence" if DIVERGENCE.match(reason) else ""', '"divergence"'),
    ("hashed nothing on the reference", JUDGE, "if rows == 0 or ops == 0 or ref_ops == 0:", "if rows == 0 or ops == 0:"),
    ("a skipped interval passes", JUDGE, "    if skipped:\n", "    if skipped > 1:\n"),
    ("mismatches without rows pass", JUDGE, 'if mismatches != len(re.findall(r"psxtrace: gte row: ", run.log)):', "if False:"),
    ("an unarmed list passes", JUDGE, 'run.fields(row, "armed", "new") != [1, 0]', 'run.fields(row, "new") != [0]'),
    ("a list of another golden passes", JUDGE, 'if listed["measured"]["golden"] != tolerated.golden_digest(run.want["golden"]) or', "if"),
    ("an unexplained cause passes", JUDGE, "if tolerated.unexplained(listed):", "if False:"),
    ("windows need no list", JUDGE, 'if run.want["tolerated"] == "strict" and "psxtrace: region row: " in run.log:', "if False:"),
    ("clock sum not checked", JUDGE, "if delivered + covered + late + skipped + pending != positions or registers > all_registers:", "if False:"),
    ("clock numbers not compared", JUDGE, "if stored != (covered, late, unmatched):", "if stored is None:"),
    ("clock numbers need no row", JUDGE, "if stored != (covered, late, unmatched):", "if stored and stored != (covered, late, unmatched):"),
    ("calls not made pass", LISTS, "(accesses - charged, calls))", "(accesses - charged, 0))"),
    ("clock left over passes", JUDGE, "if pending or skipped or calls + unmade != all_calls:", "if False:"),
    ("clock engagement by one count", JUDGE, "if min(delivered, calls, registers) <= 0:", "if delivered <= 0:"),
    ("schedule left over passes", JUDGE, "if m[i] != m[i + 1]]", "if False]"),
    ("a hardware read without its row passes", JUDGE, "if not counts or any(int(n) for n in counts.groups()[1:]):", "if not counts:"),
    ("a watch hit passes", JUDGE, 'if run.fields(row, "hits") != [0]:', "if not row:"),
    ("music without a lower bound", JUDGE, "if cleared < least or reads > most:", "if reads > most:"),
    ("music without bounds", JUDGE, "if least < 0 or most < 0:", "if False:"),
    ("constant region passes", JUDGE, "    if constant - set(declared):", "    if False:"),
    ("a stale constant region passes", JUDGE, "    if set(declared) - constant:", "    if False:"),
    ("guard judged by its lines alone", JUDGE, "if lines or hits > 0:", "if lines:"),
    ("re-extract judged by one count", JUDGE, "if min(counts) <= 0 else []\n\n\n# What openpete", "if counts[0] <= 0 else []\n\n\n# What openpete"),
    ("no intermediate scene passes", JUDGE, "if reextracts <= 0 or intermediate <= 0:", "if reextracts <= 0:"),
    ("a lost scene passes", JUDGE, "if lost or staged else []", "if staged else []"),
    ("no floor of owed checks", JUDGE, "if len(owed) < 8 or ran != owed:", "if ran != owed:"),
    ("a check that raises is left out", JUDGE, "if len(owed) < 8 or ran != owed:", "if len(owed) < 8:"),
    ("an escape reads PASS", JUDGE, 'clean = ALTERED if want["allowed"] else', "clean ="),
    ("a short run reads PASS", JUDGE, "PASS if run.complete else TRUNCATED", "PASS"),
    ("VACUOUS outranks FAIL", JUDGE, "verdict = FAIL if FAIL in levels else VACUOUS if levels else clean", "verdict = VACUOUS if VACUOUS in levels else FAIL if levels else clean"),
    ("an unknown field passes", JUDGE, "    if names - set(FIELDS):", "    if False:"),
    ("a missing field passes", JUDGE, "    if set(FIELDS) - names:", "    if False:"),
    ("a row more passes", LISTS, 'out += [f"{cls}: in the run and not listed: {row}" for row in left]', "pass"),
    ("a row less passes", LISTS, 'out.append(f"{cls}: listed and not in the run: {row}")', "pass"),
    ("regions not compared", LISTS, "        if want != got:", "        if False:"),
    ("accesses not made pass", LISTS, 'if records is None and listed["counts"] != seen["counts"]:', "if False:"),
    ("a short run owes nothing", LISTS, "if records is None or settled(cls, r, records)]", "if records is None]"),
    ("unnamed causes pass", LISTS, "if c == UNNAMED or not", "if not"),
    ("unknown causes may rise", LISTS, "if count > limits.get(name, 0) and not more:", "if False:"),
    ("golden pins not compared", PINS, "        if pins.get(name) != found:", "        if name not in pins:"),
    ("golden without a pin passes", PINS, "        if pins.get(name) != found:", "        if name in pins and pins[name] != found:"),
    ("an unsound capture is accepted", "tools/reference/golden_manifest.py", "        if unsound:", "        if False:"),
    ("a tick of 0 is accepted", "tools/reference/sidecar_check.py", "or when < tick:", "or when < min(tick, 0):"),
    ("a doubled row is accepted", "tools/reference/sidecar_check.py", " or number in seen", ""),
    ("an empty sidecar is accepted", "tools/reference/sidecar_check.py", 'return None if seen or not needed else "holds no row"', "return None"),
    ("a changed golden is accepted", "tools/reference/golden_manifest.py", "if was[name] != are[name]]", "if False]"),
    ("the limit in the environment passes", GATE, '[[ -z "${OPENPETE_FRAME_LIMIT:-}" ]]', "true"),
    ("knobs pass", GATE, "for _k in $(compgen -e | grep -E '^OPENPETE_(PSXTRACE|GTE)_' || true); do", "for _k in OPENPETE_PSXTRACE_HEAL_WINDOW; do"),
    ("an escape is not told", GATE, '            ALLOWED+=("$_k=${!_k}: $OPENPETE_ORACLE_ALLOW_KNOBS")\n', ""),
    ("the log's level passes", GATE, "for _k in OPENPETE_LOG OPENPETE_LOG_FILE OPENPETE_HEADLESS_REEXTRACT; do", "for _k in OPENPETE_LOG_FILE; do"),
    ("forwarded flags pass", GATE, "        --psxtrace*|--frame-limit|--frame-limit=*|--disc|--disc=*)", "        --psxtrace-verify)"),
    ("octal limits pass", GATE, "^(0|[1-9][0-9]{0,8})$", "^[0-9]+$"),
    ("control characters pass", GATE, '    [[ "$_a" != *[[:cntrl:]]* ]] ||', "    true ||"),
    ("a short golden passes", GATE, 'if [[ "$TRACE_RECORDS" != "$RECORDS" ]]; then', "if false; then"),
    ("a golden without its GTE sidecar passes", GATE, 'if [[ ! -f "$TRACE.gte" ]]; then', "if false; then"),
    ("missing sidecars pass", GATE, "if (( ${#_missing[@]} )); then", "if false; then"),
    ("frozen goldens are not checked", GATE, 'if [[ "$REF_CAPTURE" == never ]]; then', "if false; then"),
    ("absent is always a skip", GATE, 'if [[ "${OPENPETE_ORACLE_REQUIRE:-0}" != 0 ]]; then', "if false; then"),
    ("wrong is a skip", GATE, '    echo "[psx-oracle] verdict: FAIL (not run)" >&2\n    exit 2', '    echo "[psx-oracle] verdict: FAIL (not run)" >&2\n    exit 64'),
    ("no list is armed", GATE, 'export OPENPETE_PSXTRACE_RATCHET="$TOLERATED"', "export OPENPETE_PSXTRACE_RATCHET="),
    ("load windows are not switched on", GATE, "then export OPENPETE_PSXTRACE_LOAD_WINDOWS=1; fi", "then :; fi"),
    ("the exit code is not passed on", GATE, 'exit_code="$rc"', "exit_code=0"),
    ("a dead judge passes", GATE, '*) verdict=2 ;; esac', '*) verdict=0 ;; esac'),
    ("the log is the caller's", GATE, 'LOG="$VERDICT_DIR/run.log"', 'LOG="${OPENPETE_ORACLE_LOG:-$VERDICT_DIR/run.log}"'),
    ("an old result survives", GATE, '[[ -z "${OPENPETE_ORACLE_RESULT:-}" ]] || rm -f', "true || rm -f"),
    ("a full run passes as a short one", "scripts/lib/oracle_call.sh", "    0) echo", "    0) exit 0; echo"),
    ("a short row passes in the table", "scripts/check_psx_oracle_all.sh", '[[ $rc != "$green" && $rc != 64 ]] && worst=2', '[[ $rc != "$green" && $rc != 64 && $rc != 4 ]] && worst=2'),
    ("the table inherits a mode", "scripts/check_psx_oracle_all.sh", "    exit 2\ndone\n", "done\n"),
    ("soak drops the gate's findings", "scripts/soak_oracle_row.py", "    why += gate_why\n", ""),
    ("soak lets a dead run stop", "scripts/soak_oracle_row.py", 'STOPPED = {"stopped", "divergence"}', 'STOPPED = {"stopped", "divergence", ""}'),
    ("a mod's divergence is any failure", "tools/modtest.py", 'return "" if code == 2 and "divergence" in found', 'return "" if code == 2'),
    ("the package check goes on", "scripts/check_dist_first_boot.sh", '"$oracle_rc" "$WORK/oracle.log" \\\n    ||', '"$oracle_rc" "$WORK/oracle.log" || true \\\n    ||'),
]


def by_code():
    """Return the mutants the code itself names: each check off, each part of the expectation forgotten."""
    out = []
    for name, _, function in oracle_verdict.CHECKS:
        out.append((f"check {name} off", JUDGE, f"def {function.__name__}(run):\n", f"def {function.__name__}(run):\n    return []\n\n\ndef _off(run):\n"))
    text = (ROOT / GATE).read_text()
    call = text[text.index('oracle_verdict.py expect'):text.index("no expectation was written")]
    for field, (kind, _) in oracle_verdict.FIELDS.items():
        asked = re.search(rf'(?<=\s){field}=("\$\([^)]*\)"|"[^"]*"|\S+)', call)
        if kind is bool:
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=0"))
        elif field in ("runahead", "reach"):
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=0"))
        elif field in ("card_left", "card_reference", "tolerated", "sector_filled", "clock_counts"):
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=-"))
    return out


def copy_tree(where):
    """Copy the tracked and new files the tests read to WHERE."""
    names = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "--", "scripts", "tests", "tools", "games", "baselines", "packaging", "CMakeLists.txt"],
                           cwd=ROOT, check=True, capture_output=True, text=True).stdout.splitlines()
    for name in names:
        source = ROOT / name
        if source.is_file() and source.stat().st_size < 4 << 20:
            (where / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, where / name)
    subprocess.run("git init -q . && git add -A . && git -c user.name=x -c user.email=x@x commit -qm x", shell=True, cwd=where, check=True)


def run(mutant, base):
    """Return (name, what noticed it): a test's name, `nobody`, or why the mutant could not be made."""
    name, file, old, new = mutant
    with tempfile.TemporaryDirectory(prefix="oracle-mutant-") as d:
        tree = Path(d) / "t"
        shutil.copytree(base, tree, symlinks=True)
        path = tree / file
        text = path.read_text()
        if text.count(old) != 1:
            return name, f"text found {text.count(old)} times"
        path.write_text(text.replace(old, new))
        check = ["python3", "-m", "py_compile", file] if file.endswith(".py") else ["bash", "-n", file]
        if subprocess.run(check, cwd=tree, capture_output=True, check=False).returncode:
            return name, "it is no program any more"
        for test in TESTS:
            if subprocess.run(["nice", "-n", "10", "python3", f"tests/harness/{test}", "-f"], cwd=tree, capture_output=True, check=False).returncode:
                return name, test
    return name, "nobody"


def main():
    """Run the mutants and return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-j", type=int, default=2, metavar="N", help="mutants at once (default 2)")
    ap.add_argument("words", nargs="*")
    a = ap.parse_args()
    mutants = [m for m in by_code() + BY_HAND if not a.words or any(w in m[0] for w in a.words)]
    bad = 0
    with tempfile.TemporaryDirectory(prefix="oracle-mutants-") as d:
        base = Path(d) / "base"
        base.mkdir()
        copy_tree(base)
        for test in TESTS:
            if subprocess.run(["python3", f"tests/harness/{test}"], cwd=base, capture_output=True, check=False).returncode:
                print(f"oracle_mutants: {test} fails on the unchanged copy", file=sys.stderr)
                return 2
        with concurrent.futures.ThreadPoolExecutor(a.j) as pool:
            for name, noticed in pool.map(lambda m: run(m, base), mutants):
                good = noticed.startswith("test_")
                bad += not good
                print(f"{'noticed  ' if good else 'UNNOTICED'} {name}: {noticed}", flush=True)
    print(f"oracle_mutants: {len(mutants) - bad} of {len(mutants)} noticed")
    return 2 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
