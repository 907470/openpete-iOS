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

A mutant is noticed when an assertion of a test fails, and fails again with
its case run alone, since a loaded machine fails one too. A test that is
killed, does not start or ends in an exception has compared nothing: the next
test is asked. A mutant with no other end is counted apart as ERROR ONLY: it
breaks the program or a test instead of weakening a check, and is to be planted
so that the program runs and is only wrong.

Exit 0 when every mutant is noticed by an assertion, else 2; 2 also for a WORD
that no mutant's name holds. No game runs."""
import argparse
import collections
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
GATE = "tests/harness/check_psx_oracle.sh"
REPLAY = "tools/oracle_replay.py"
INPUTS = "scripts/lib/oracle_inputs.sh"
PLAIN = "scripts/lib/oracle_plain.sh"
SOUND = "tools/reference/sidecar_check.py"
MANIFEST = "tools/reference/golden_manifest.py"
CAPTURE = "scripts/capture_golden.sh"
RUNNER = "tools/run_to_its_end.py"
TESTS = ("test_oracle_verdict.py", "test_golden_identity.py", "test_soak_row.py", "test_own_timing.py", "test_oracle_rows.py", "test_live_pad.py", "test_oracle_callers.py")
ROWS, SOAK, SOAK_ROW = "tools/oracle_rows.py", "tests/harness/soak_oracle.sh", "scripts/soak_oracle_row.py"
CARDS, SCENES = "tests/harness/check_card_boot.sh", "tests/harness/check_cutscene_audio.sh"
TIMING, TIMES, ALL = "scripts/check_own_timing.sh", "tools/own_timing.py", "scripts/check_psx_oracle_all.sh"
HEAD, HOLD, LOOP = "tests/harness/check_cd_head.sh", "tests/harness/check_vbl_hold.sh", "tests/harness/check_loop_trace.sh"
PACKAGE = "scripts/check_dist_first_boot.sh"
PAD, LEGS = "tests/harness/live_pad.py", "tests/harness/check_rebind.sh"

# (name, file, text, replacement)
BY_HAND = [
    ("nothing compared passes", JUDGE, "if run.compared <= 0:", "if run.compared < 0:"),
    ("left-out records pass", JUDGE, "or run.left_out != [0, 0]", ""),
    ("one compared passes", JUDGE, "elif run.compared != run.records or", "elif"),
    ("too many records pass", JUDGE, "if run.records > want:", "if False:"),
    ("an early end passes", JUDGE, 'if run.records != want and (run.reason == "psxtrace-eof" or not run.want["truncate"]):', "if False:"),
    ("a short run may miss its reach", JUDGE, 'if run.want["truncate"] and run.records != run.want["reach"]:', 'if run.want["truncate"] and run.records < run.want["reach"] - 2:'),
    ("exit code 134 passes", JUDGE, "    if code != 0:", "    if code in (1, 2):"),
    ("another end passes", JUDGE, "if run.reason not in allowed:", "if not run.reason:"),
    ("another golden passes", JUDGE, "== want else [fail(f\"the run opened {path}", "!= () else [fail(f\"the run opened {path}"),
    ("a dead run counts as stopped", JUDGE, "stopped = code == 2 and", "stopped ="),
    ("differing level memory is no divergence", JUDGE, "outside-load-window|memory|", "outside-load-window|"),
    ("any failure is a divergence", JUDGE, '"divergence" if DIVERGENCE.match(reason) else ""', '"divergence"'),
    ("hashed nothing on the reference", JUDGE, "if rows == 0 or ops == 0 or ref_ops == 0:", "if rows == 0 or ops == 0:"),
    ("a skipped interval passes", JUDGE, "    if skipped:\n", "    if skipped > 1:\n"),
    ("mismatches without rows pass", JUDGE, 'if mismatches != len(re.findall(r"psxtrace: gte row: ", run.log)):', "if False:"),
    ("an unarmed list passes", JUDGE, 'run.fields(row, "armed", "new") != [1, 0]', 'run.fields(row, "new") != [0]'),
    ("a list of another golden passes", JUDGE, 'if listed["measured"]["golden"] != tolerated.golden_digest(run.want["golden"]) or', "if"),
    ("an unexplained cause passes", JUDGE, "if tolerated.unexplained(listed):", "if False:"),
    ("strict lets a tolerated region differ", JUDGE, "nothing = {cls: {} for cls in tolerated.CLASSES}", 'nothing = {cls: dict.fromkeys(seen[cls] if cls == "regions" else []) for cls in tolerated.CLASSES}'),
    ("the exit may come before the verifier's end", JUDGE, '"psxtrace: verifier end: ", "] exit: reason=")]', '"psxtrace: verifier end: ")]'),
    ("any list of a Windows run passes", JUDGE, "if named != list_name(path) or", 'if ("\\\\" not in run.log and named != list_name(path)) or'),
    ("a Windows exe owes no terrain cache", GATE, "if (( WIN_EXE )); then _cache=", "if false; then _cache="),
    ("a Windows exe owes the cache it was denied", GATE, '"$(flag_value --terrain-cache "${OPENPETE_TERRAIN_CACHE:-1}")"', "1"),
    ("a variable lost on the way to Windows passes", GATE, "if (( ${#_lost[@]} )); then", "if false; then"),
    ("a silent cmd.exe passes", GATE, 'if [[ -z "$_seen" ]]; then', "if false; then"),
    ("a silent cmd.exe is asked once", GATE, "for _try in 1 2 3; do", "for _try in 1; do"),
    ("a second try is not named", GATE, '(( _try == 1 )) || WITH+=', "true || WITH+="),
    ("the table drops the recipes beside the demo", ALL, '(( ! WIN_SMOKE )) || owes=', 'owes='),
    ("the caller's flags do not reach the demo", "scripts/check_psx_oracle_all.sh", '[[ "$row" != demo ]] ||', '[[ "$row" == demo ]] ||'),
    ("differing level memory passes", JUDGE, 'if row != f"{run.records} records compared, 0 differ":', 'if not row:'),
    ("uncompared level memory passes", JUDGE, 'if row != f"{run.records} records compared, 0 differ":', 'if "compared, 0 differ" not in row:'),
    ("a limit past the end excuses the numbers", JUDGE, "> 0 and not run.complete and not run.want", "> 0 and not run.want"),
    ("srand's own argument is not stored", REPLAY, '("srand arguments replaced", SEED.findall(log))', '("srand arguments replaced", [])'),
    ("a memory row needs no hash", SOUND, '"mem": ("ddh", 0,', '"mem": ("ddh", 1,'),
    ("a VBLANK row's clock may step back", SOUND, '"vblpos": ("dddwxXdXDDdXDDW", 4, 10,', '"vblpos": ("dddwxXdXDDdXDDW", 4, None,'),
    ("a red table drops its logs", "scripts/check_psx_oracle_all.sh", "            0|64) rm -rf", "            *) rm -rf"),
    ("a short smoke is red", ALL, "owes=(gate=TRUNCATED,exit ", "owes=(gate,exit "),
    ("empty lines take the square of their number", REPLAY, 'LINE = re.compile(r"((?:psxtrace', 'LINE = re.compile(r"\\s*((?:psxtrace'),
    ("a long line takes the square of its length", JUDGE, '[line for line in run.log.split("\\n") if "antipiracy: FAIL" in line]', 're.findall(r".*antipiracy: FAIL.*", run.log)'),
    ("clock sum not checked", JUDGE, "if delivered + covered + late + skipped + pending != positions or registers > all_registers:", "if False:"),
    ("the replay needs no row", JUDGE, "    if not stored:\n        return [fail(", "    if not stored:\n        return [] and [fail("),
    ("a full run is held as a short one", JUDGE, "    short = asked_short(run)", "    short = True"),
    ("a missing GTE line passes", JUDGE, 'gte=run.want["gte"])\n    run.note(f"replay', 'gte=False)\n    run.note(f"replay'),
    ("a replay line twice passes", REPLAY, "        if key in out:", "        if False:"),
    ("a stored line twice passes", REPLAY, "or (m[1], m[2]) in block", ""),
    ("a stored block twice passes", REPLAY, " and line[1:-1] not in out:", ":"),
    ("a new replay line passes", REPLAY, "dict.fromkeys([*stored, *seen])", "stored"),
    ("a missing replay line passes", REPLAY, "dict.fromkeys([*stored, *seen])", "[k for k in stored if k in seen]"),
    ("loaded numbers of a short run pass", REPLAY, 'if not short or key[0] == "loaded" else', "if not short else"),
    ("end lines of a short run are not owed", REPLAY, "(want is None) == (got is None)", "True"),
    ("only a line's first number is compared", REPLAY, 'out[key] = " ".join(NUMBER.findall(text))', 'out[key] = " ".join(NUMBER.findall(text)[:1])'),
    ("disc reads are only counted", REPLAY, 'f"{len(lines)} {hashlib', 'f"{len(lines)}" or f"{len(lines)} {hashlib'),
    ("another module passes", JUDGE, 'not read or run.want["module_ran"] != run.want["module"]', "not read"),
    ("a digest no one read passes", JUDGE, "attached != 1 or not read or", "attached != 1 or"),
    ("a part without a result passes", ROWS, 'and gone and not bad and', 'and False and gone and not bad and'),
    ("a run that owes nothing passes", ROWS, 'code = 2 if count["FAIL"] or not rows else', 'code = 2 if count["FAIL"] else'),
    ("a run that owes nothing is opened", ROWS, "    if not rows:\n        raise Refused(\"a run", "    if False:\n        raise Refused(\"a run"),
    ("a VACUOUS row passes", ROWS, '3 if count["VACUOUS"] else 64', "64"),
    ("a row that was not run passes", ROWS, '64 if count["SKIP"] else 0', "0"),
    ("a failed row passes", ROWS, 'code = 2 if count["FAIL"] or not rows else', 'code = 2 if not rows else'),
    ("a part is told twice", ROWS, 'part), "x", encoding', 'part), "w", encoding'),
    ("the gate's code is not held to its file", ROWS, '"PASS" if said == want else "FAIL"', '"PASS"'),
    ("the gate's file may be of another game", ROWS, 'said = [data["exit"], data["game"],', 'said = [data["exit"], want[1],'),
    ("the gate's file may be of another golden", ROWS, 'data["game"], data["golden"]]', 'data["game"], golden]'),
    ("a run opened from the list drops a row", ROWS, "return [open_run(rows), *rows]", "rows.popitem()\n    return [open_run(rows), *rows]"),
    ("a run opened from the list takes any option", ROWS, ' or not set(asked) <= {"--game", "--part", "--row"}', ""),
    ("a ctest row's label is not in its line", ROWS, "f\"labels={';'.join(held.get('LABELS', []))}\", ", ""),
    ("a disabled ctest row is not seen", ROWS, '"SKIP_RETURN_CODE", "DISABLED", "WILL_FAIL")', '"SKIP_RETURN_CODE", "WILL_FAIL")'),
    ("a ctest row that is to fail is not seen", ROWS, '"DISABLED", "WILL_FAIL")', '"DISABLED")'),
    ("what ctest skips a row on is not seen", ROWS, 'in ("SKIP_RETURN_CODE", "DISABLED"', 'in ("DISABLED"'),
    ("the table hides what a row was given", ROWS, "+ given(folder, row))", ")"),
    ("the table is played with another program", ALL, '[[ -z "${OPENPETE_BIN:-}" ]] ||', "true ||"),
    ("the drive's head ends green", HEAD, 'python3 tools/oracle_rows.py close "$ORACLE_RUN"', 'python3 tools/oracle_rows.py close "$ORACLE_RUN" || true'),
    ("a replay of the drive's head that was not run passes", HEAD, "        64) tell SKIP", "        64) tell PASS"),
    ("the drive's head used wrongly is skipped", HEAD, 'unknown argument $a" >&2; exit 2', 'unknown argument $a" >&2; exit 64'),
    ("the held VBLANK ends green", HOLD, 'python3 tools/oracle_rows.py close "$RUN"', 'python3 tools/oracle_rows.py close "$RUN" || true'),
    ("a held VBLANK without a log is skipped", HOLD, 'verdict hold-on FAIL "no $leg log', 'verdict hold-on SKIP "no $leg log'),
    ("a row of the held VBLANK nobody knows is skipped", HOLD, 'no row $only" >&2; exit 2', 'no row $only" >&2; exit 64'),
    ("the loop traces end green", LOOP, 'python3 tools/oracle_rows.py close "$RUN"', 'python3 tools/oracle_rows.py close "$RUN" || true'),
    ("a loop trace without its line passes", LOOP, 'tell FAIL "no baseline row', 'tell PASS "no baseline row'),
    ("a loop trace that differs passes", LOOP, 'tell FAIL "$rc $recs', 'tell PASS "$rc $recs'),
    ("the loop traces without their list are skipped", LOOP, 'which the repository holds" >&2; exit 2', 'which the repository holds" >&2; exit 64'),
    ("own timing without its stored file is skipped", TIMING, '|| wrong "no $STORED', '|| exit 64 "no $STORED'),
    ("a run may begin after its first row", TIMES, "!= list(range(1, len(rows) + 1))", "!= list(range(int(rows[0][0]), int(rows[0][0]) + len(rows)))"),
    ("a card row without its movie is skipped", CARDS, 'say FAIL "row=save" "no $MOVIE', 'say SKIP "row=save" "no $MOVIE'),
    ("a cutscene without its movie is skipped", SCENES, 'tell ring FAIL "no $bk2p', 'tell ring SKIP "no $bk2p'),
    ("a short run's card is compared", JUDGE, "    if asked_short(run):\n        run.note(\"card", "    if False:\n        run.note(\"card"),
    ("a full run's card is not compared", JUDGE, "    if asked_short(run):\n        run.note(\"card", "    if True:\n        run.note(\"card"),
    ("an option of the gate given twice passes", GATE, '[[ -z "$_twice" ]] ||', "true ||"),
    ("a golden by hand is judged by another's card", GATE, '"$TRACE" == "$GOLDEN" ||', "true ||"),
    ("the package's module is whichever ran", PLAIN, '[[ -z "$_module" ]] || MODULE="$(sha256sum < "$_module" | cut -c1-64)"', 'MODULE="$MODULE_RAN"'),
    ("the package's module need not be named", PLAIN, '[[ "$MODULE" != - ]] || wrong "no module lies', 'MODULE="$MODULE_RAN"; true || wrong "no module lies'),
    ("a package that was not run outweighs one that failed", PACKAGE, "64) (( worst )) || worst=64 ;;", "64) worst=64 ;;"),
    ("a pad the game reset passes", PAD, "if any(map(int, staged.groups()[1:])):", "if int(staged[2]) or int(staged[4]):"),
    ("a pad held back passes", PAD, "if any(map(int, staged.groups()[1:])):", "if int(staged[2]) or int(staged[3]):"),
    ("the pad's buffer is compared to the stream's middle", PAD, "int(staged[1]) < start + len(want)", "int(staged[1]) < len(want)"),
    ("a stick skips a byte", PAD, "for first, last, _ in runs()), 32767]", "for first, last, byte in runs() if byte != 77), 32767]"),
    ("a list of legs set apart by a tab plays none", LEGS, 'LEGS=" ${LEGS[*]} "', 'LEGS=" ${REBIND_LEGS:-$ALL_LEGS} "'),
    ("no leg at all passes", LEGS, '(( judged )) ||', "true ||"),
    ("the gate's file may leave a check out", ROWS, 'whole = said.get("owed") and said.get("owed") == said.get("ran")', "whole = True"),
    ("the gate's findings are not looked at", ROWS, "if verdict == want and whole and not texts:", "if verdict == want and whole:"),
    ("a short run passes for a whole one", ROWS, "if verdict == want and whole", 'if verdict in (want, "TRUNCATED") and whole'),
    ("a row not run beside others that were passes", ROWS, 'return "FAIL", "a part was not run and others were"', 'return "PASS", ""'),
    ("a row that is gone is not missed", ROWS, "    if found:\n        raise Refused", "    if False:\n        raise Refused"),
    ("a new row is not missed", ROWS, ' + [f"not listed: {\' \'.join(r)}" for r in have if r not in want]', ""),
    ("an empty part passes", ROWS, "    if not names:\n        raise", "    if False:\n        raise"),
    ("the recipes' run ends green", ALL, 'python3 tools/oracle_rows.py close "$RUN" --table "$LOGDIR"\n', 'python3 tools/oracle_rows.py close "$RUN" --table "$LOGDIR" || true\n'),
    ("the recipes' run drops the gate's code", ALL, '"$g/$row" "$rc" "$log"', '"$g/$row" 0 "$log"'),
    ("the recipes' run owes no exit code", ALL, "owes=(gate,exit);", "owes=(gate);"),
    ("the sessions' run ends green", SOAK, 'python3 tools/oracle_rows.py close "$RUN"', 'python3 tools/oracle_rows.py close "$RUN" || true'),
    ("a session's gate code is dropped", SOAK_ROW, "gate_reasons(os.path.join(a.dir, \"verdict.json\"), a.gate_exit,", 'gate_reasons(os.path.join(a.dir, "verdict.json"), json.loads(read(os.path.join(a.dir, "verdict.json")))["exit"],'),
    ("a session may be shortened at will", SOAK_ROW, "return None if compared == asks else", "return None if True else"),
    ("a session that was not run passes", SOAK_ROW, 'return tell(a, "SKIP",', 'return tell(a, "PASS",'),
    ("the card rows' run ends green", CARDS, 'python3 tools/oracle_rows.py close "$ORACLE_RUN"', 'python3 tools/oracle_rows.py close "$ORACLE_RUN" || true'),
    ("a card row owes no commands", CARDS, "save-ref|load-ref) ROWS[i]=\"$SAVE_REF_GAME/${ROWS[$i]}\"; owes+=(\"${ROWS[$i]}:gate,exit,commands,card\")",
     "save-ref|load-ref) ROWS[i]=\"$SAVE_REF_GAME/${ROWS[$i]}\"; owes+=(\"${ROWS[$i]}:gate,exit,card\")"),
    ("the card commands are the same whatever they are", CARDS, "oracle_rows.say('commands', head, own == ref,", "oracle_rows.say('commands', head, True,"),
    ("a card row drops the gate's code", CARDS, '"$ORACLE_ROW" "$RC" "$OUT/$ROW.out" "$RECIPE"', '"$ORACLE_ROW" 0 "$OUT/$ROW.out" "$RECIPE"'),
    ("the cutscenes' run ends green", SCENES, 'python3 tools/oracle_rows.py close "$ORACLE_RUN"', 'python3 tools/oracle_rows.py close "$ORACLE_RUN" || true'),
    ("a cutscene is played on a foreign recording", SCENES, '*) tell recording FAIL "$why"; continue ;;', '*) tell recording PASS "$why" ;;'),
    ("a cutscene without its recording is played by itself", SCENES, '64) tell recording SKIP "$why"; continue ;;', '64) tell recording PASS "$why" ;;'),
    ("a cutscene's recording is not held to its manifest", INPUTS, '    op_golden_accepted "$1" "$GOLDEN" >&2 ||', "    true ||"),
    ("own timing ends green", TIMING, '    python3 tools/oracle_rows.py close "$ORACLE_RUN"\n    exit\n', '    python3 tools/oracle_rows.py close "$ORACLE_RUN" || true\n    exit 0\n'),
    ("own timing against a program ends green", TIMING, 'PY\npython3 tools/oracle_rows.py close "$ORACLE_RUN"', 'PY\npython3 tools/oracle_rows.py close "$ORACLE_RUN" || true'),
    ("own timing drops the program's code", TIMING, 'echo "$rc" > "$OUT/$name.code"', 'echo 0 > "$OUT/$name.code"'),
    ("own timing clears a folder that holds the reference", TIMING, '    [[ -z "$(ls -A "$OUT")" ]] ||', "    true ||"),
    ("own timing opens the machine's sound device", TIMING, "export ALSOFT_DRIVERS=wave ALSOFT_CONF", "export ALSOFT_CONF"),
    ("a Windows program opens the sound device", TIMING, "        export ALSOFT_DRIVERS=null\n", ""),
    ("own timing plays without sound", TIMING, "    local mute=0\n", "    local mute=1\n"),
    ("own timing's sound may reach no device", TIMES, 'None if "no sound" in given else', "None if True else"),
    ("own timing's red run leaves nothing", TIMING, "if (( rc == 2 )); then", "if false; then"),
    ("own timing holds no build", TIMING, 'op_build_read_lock "$OWN_PROGRAM" own-timing || exit 75', "true"),
    ("own timing takes any variable", TIMING, "op_oracle_environment\n", "", ),
    ("own timing takes an allowed knob", TIMING, "(( ! ${#ALLOWED[@]} )) ||", "true ||"),
    ("own timing does not ask how the program ended", TIMES, 'if code != 0 or not re.search(r"^openpete-exit: reason=frame-limit .*\\bcode=0$", text, re.M):', "if code != 0:"),
    ("own timing takes a run with errors", TIMES, 'return None if said == ["0"] else', "return None if True else"),
    ("digests are stored of a run that is red for more", TIMES, "    if found:\n        raise", "    if False:\n        raise"),
    ("digests are stored of a run given a flag", TIMES, "    if given:\n", "    if False:\n"),
    ("digests are stored of another run", TIMES, "    if not same:\n", "    if False:\n"),
    ("digests are stored for another game", TIMES, "if Path(name).resolve() != Path(path).resolve():", "if False:"),
    ("digests are stored of a frozen run", TIMES, "len({row[2] for row in block}) == 1", "False"),
    ("digests are stored of a run cut short", TIMES, "if int(rows[-1][1]) < least:", "if False:"),
    ("digests are stored without a cause", TIMES, 'oracle_rows.sentence(argv[3]) if verb == "write" else ""', 'argv[-1]'),
    ("own timing does not say what it was given", TIMING, '"$DEMO_VBLS" "${WITH[@]}"', '"$DEMO_VBLS"'),
    ("own timing names the module and plays another", TIMING, 'flags+=(--recomp-module "$module")', ":"),
    ("a Windows program gets a Linux path for its module", TIMING, '        [[ -z "$module" ]] || module="$(wslpath -w "$module")"\n', ""),
    ("own timing used wrongly is skipped", TIMING, '| sed \'$d\' >&2; exit 2;', '| sed \'$d\' >&2; exit 64;'),
    ("another recording under the same name is accepted", "tools/reference/golden_manifest.py", "        found.append(other)\n", "        pass\n"),
    ("a golden without a line is accepted", "tools/oracle_goldens.py", '        return f"{path} has no line for {name}"\n', "        return None\n"),
    ("a line may be another golden's", "tools/oracle_goldens.py", "if held[name] != hashlib", "if False and held[name] != hashlib"),
    ("a capture leaves no line", CAPTURE, '    python3 tools/oracle_goldens.py pin "$GAME" "$OUT" baselines/oracle/goldens.sha256\n', ""),
    ("a capture elsewhere takes the line", CAPTURE, 'if [[ "$OUT" == "$GOLDEN" && "$OUT" == tests/golden/* ]]; then', "if true; then"),
    ("a session recorded again takes the line", CAPTURE, '"$OUT" == "$GOLDEN" && "$OUT" == tests/golden/*', '"$OUT" == "$GOLDEN"'),
    ("numbers are stored without a verdict", REPLAY, "            held(log, path, row, sys.argv[5])\n", ""),
    ("numbers are stored from another log", REPLAY, 'if said["log"] != hashlib.sha256(Path(log).read_bytes()).hexdigest():', "if False:"),
    ("numbers are stored for another row", REPLAY, "if judged != row or Path(name).resolve() != Path(path).resolve():", "if False:"),
    ("numbers are stored with a check left out", REPLAY, "    if not whole:\n", "    if False:\n"),
    ("numbers are stored beside another finding", REPLAY, "    if others:\n", "    if False:\n"),
    ("numbers are stored of a run given a flag", REPLAY, "    if added:\n", "    if False:\n"),
    ("numbers are stored of a part of the records", REPLAY, "if records[0] < 1 or not", "if False and not"),
    ("numbers are stored without a cause", REPLAY, "causes[row] = oracle_rows.sentence(sys.argv[6])", "causes[row] = sys.argv[6]"),
    ("the cause is not kept", REPLAY, "        write_file(path, rows, causes)\n", "        write_file(path, rows)\n"),
    ("a card row nobody knows is skipped", CARDS, 'unknown row ${ROWS[$i]}" >&2; exit 2', 'unknown row ${ROWS[$i]}" >&2; exit 64'),
    ("a session check used wrongly is skipped", SOAK, '--level NAME" >&2; exit 2;', '--level NAME" >&2; exit 64;'),
    ("a cutscene argument nobody knows is skipped", SCENES, 'unknown argument $a" >&2; exit 2', 'unknown argument $a" >&2; exit 64'),
    ("a card row without the reference's card passes", JUDGE, '        return [fail("card image: the recipe plays on a card and names none', '        return []\n        return [fail("card image: the recipe plays on a card and names none'),
    ("a short run may read with RT clear", JUDGE, "    if run.complete and cleared < least or reads > most:", "    if run.complete and (cleared < least or reads > most):"),
    ("a short run may end before its limit", JUDGE, 'if run.reason == "frame-limit" and run.want["truncate"] and key', "if False and key"),
    ("complaints are not counted", JUDGE, "    elif said[0] != shown:\n", "    elif False:\n"),
    ("more complaints than said pass", JUDGE, "    elif said[0] != shown:\n", "    elif int(said[0][0]) > int(shown[0]) or int(said[0][1]) > int(shown[1]):\n"),
    ("errors and warnings are one sum", JUDGE, "    elif said[0] != shown:\n", "    elif sum(map(int, said[0])) != sum(map(int, shown)):\n"),
    ("a run need not count its complaints", JUDGE, "    if len(said) != 1:\n        out.append(fail(f\"the run says", "    if len(said) > 1:\n        out.append(fail(f\"the run says"),
    ("a late loop is excused in every row", JUDGE, "    if run.want[\"windowed\"]:\n        late", "    if True:\n        late"),
    ("any number of late loops passes", JUDGE, "    if len(late) <= LATE_LOOPS and ", "    if "),
    ("a loop may come late by any time", JUDGE, " and max(late, default=0) <= LATE_MS:", ":"),
    ("want of cores excuses a late loop", JUDGE, '        return []\n    beyond = ', '        return []\n    if share is not None and share >= WAITED:\n        return []\n    beyond = '),
    ("a late loop never fails", JUDGE, '"too-few-cores") if share is not None and share >= WAITED else fail(beyond)]', '"too-few-cores")]'),
    ("the first late loop decides", JUDGE, "and max(late, default=0) <= LATE_MS", "and (late or [0])[0] <= LATE_MS"),
    ("nobody notes how late the loop came", JUDGE, '    run.note(f"windowed: {text}")\n', ""),
    ("the figure is taken from any line", JUDGE, "over \\d+ s\\n\\Z", "over \\d+ s\\n"),
    ("a run nobody measured lacked cores", JUDGE, "if said and float(said[1]) else None", "if said and float(said[1]) else 9.0"),
    ("few scenes are always the machine's", JUDGE, '"too-few-cores" if share is not None and share >= WAITED else', '"too-few-cores" if True else'),
    ("one scene between ticks is enough", JUDGE, "    elif intermediate < SUBTICK_SHARE * run.records:", "    elif intermediate < 2:"),
    ("everybody's threads are the run's", RUNNER, "split()[3] == self.session:", "split()[3]:"),
    ("only a process's first thread is seen", RUNNER, 'for thread in os.listdir(f"{self.PROC}/{pid}/task"))', 'for thread in [pid])'),
    ("the launcher looks once", RUNNER, "not self.done.wait(self.LOOK):", "not self.done.wait(self.LOOK) and not self.seen:"),
    ("a thread that has gone hides the others", RUNNER, "            except (OSError, ValueError):   # it has just ended, or the system does not say\n                continue", "            except (OSError, ValueError):\n                break"),
    ("what a thread ran counts as waited", RUNNER, "for n in (0, 1))", "for n in (0, 0))"),
    ("any slip is a late loop", JUDGE, "LATE_LOOP.fullmatch(x[1])]", "'sim slip' in x[1]]"),
    ("nobody asks for the late loops' totals", JUDGE, "    if said == [here] or not said and not periods:", "    if True:"),
    ("late lines without totals pass", JUDGE, "or not said and not periods:", "or not said:"),
    ("the totals' periods are not compared", JUDGE, "    if said == [here] or", "    if [n for n, _ in said] == [here[0]] or"),
    ("the totals' number is not compared", JUDGE, "    if said == [here] or", "    if [n for _, n in said] == [here[1]] or"),
    ("the totals may come twice", JUDGE, "    if said == [here] or", "    if said and said[-1] == here or"),
    ("a late loop may be an error", JUDGE, 'if x[0] == "warn" and LATE_LOOP', "if LATE_LOOP"),
    ("a mod's raw address is excused in every row", JUDGE, "    if run.want[\"mods\"]:\n", "    if True:\n"),
    ("any text that begins as advice is excused", JUDGE, "form.fullmatch(text)", "form.match(text)"),
    ("advice about a mod may be an error", JUDGE, 'if level == "warn" and (m := form', "if (m := form"),
    ("every warning about mods is advice", JUDGE, "        if about:\n", "        if about or text.startswith(('mods: ', 'mod:')):\n            about = about or ('is there', '-')\n"),
    ("the gate forgets that mods were given", GATE, "MODS_OFF=() MODS_GIVEN=1", "MODS_OFF=()"),
    ("every run was given mods", GATE, 'MODS_OFF=(--mods "") MODS_GIVEN=0', 'MODS_OFF=(--mods "") MODS_GIVEN=1'),
    ("the findings are not shown", "scripts/lib/oracle_call.sh", '$2 == "FAIL" || ', ""),
    ("only errors are complaints", JUDGE, 'startswith(("err", "warn"))]', 'startswith("err")]'),
    ("a complaint outside the log passes", JUDGE, "and OUTSIDE.search(text)]", "and False]"),
    ("a complaint that says FAILED passes", JUDGE, "    allowed, seen = stop_lines(run), {}\n", "    allowed, seen = stop_lines(run), {}\n    lines = [x for x in lines if 'FAILED' not in x[1]]\n"),
    ("a stop's line may come twice", JUDGE, "            allowed.remove(stop)\n", "            pass\n"),
    ("a stop is excused in any run", JUDGE, '    if run.reason != "psxtrace-divergence":\n        return []\n    reasons', "    reasons"),
    ("the first of two failures is the stop", JUDGE, "    if len(reasons) != 1:\n", "    if not reasons:\n"),
    ("a log may be cut at its end", JUDGE, "if not end or int(end[1]) != said[0]:", "if end and int(end[1]) != said[0]:"),
    ("the code a run says is not read", JUDGE, "if run.reason and said[1] != code:", "if False:"),
    ("a clean end may name a failure", JUDGE, 'if "psxtrace:   hard fail: " in run.log else []', "if False else []"),
    ("one held VBLANK alone is judged", JUDGE, "if int(held) else []", "if int(held) == 1 else []"),
    ("the last conversion is not judged", JUDGE, "if any(map(int, bad))", "if any(map(int, bad[:3]))"),
    ("a settled region is bounded only", LISTS, '    if int(b["last"]) <= records - 2:\n        return got == want\n', ""),
    ("the order of completions is not stored", REPLAY, "(name, form.findall(log)) for name, form in PLACED", "(name, sorted(form.findall(log))) for name, form in PLACED"),
    ("the record of a completion is not stored", REPLAY, "(name, form.findall(log)) for name, form in PLACED", '(name, [re.sub(r"hit=\\d+", "", x) for x in form.findall(log)]) for name, form in PLACED'),
    ("a row marked as not listed passes", JUDGE, '        out.append(fail("ratchet: a row is marked as not listed"))\n', "        pass\n"),
    ("the order of calls and completions is not stored", REPLAY, "(?:thunks: CdRead sectors=|cd: schedule: |cd: read complete )", "(?:cd: read complete )"),
    ("the policy is not stored", REPLAY, '("ended", "vbl deltas policy", POLICY)', '("ended", "vbl deltas policy", OPENED)'),
    ("only the last conversions are judged", JUDGE, "if any(map(int, bad))", "if any(map(int, bad[2:]))"),
    ("a stop need not be said", JUDGE, "    if len(found) != 1 or run.log.count", "    if not found:\n        return []\n    if len(found) != 1 or run.log.count"),
    ("a stop may be anywhere", JUDGE, "if int(record) != run.records or int(frame) + 1 != run.records or", "if"),
    ("a stop's reason need not agree", JUDGE, 'run.log) != [f"{reason} at frame', 'run.log)[:0] != [][:0] and [f"{reason} at frame'),
    ("the schedule's failure need not be said", JUDGE, "    if schedule and run.log.count", "    if False and run.log.count"),
    ("the text of a stop is not stored", REPLAY, '= "; ".join(stops)\n', '= "stopped"\n'),
    ("a region may reach past the end", JUDGE, "< max(run.records, 0)", "< 1 << 30"),
    ("music starts are not summed", JUDGE, '("music starts", streams, ', '("music starts", len(re.findall(r"music: stream start: ", run.log)), '),
    ("a staging mismatch passes", JUDGE, "check\\(s\\), 0 mismatch", "check\\(s\\), \\d+ mismatch"),
    ("a hang at the exit passes", JUDGE, "    out += [fail(text) for text in re.findall(r\"^\\[psx-oracle\\] stopped: (.*)\", run.log, re.M)]\n", ""),
    ("a hang is not made once more", "tests/harness/check_psx_oracle.sh", "for _try in 1 2; do\nop_own_run", "for _try in 2; do\nop_own_run"),
    ("the second try is judged by the first one's expectation", GATE, 'rm -f "${RESULT:?}" "${VERDICT_DIR:?}/expect.json"', 'rm -f "${RESULT:?}"'),
    ("a first run that hung is not judged", "tests/harness/check_psx_oracle.sh", "case $? in 0|4|5) ;; *) echo", "case 0 in 0|4|5) ;; *) echo"),
    ("a movie that was not played is accepted", "tools/reference/golden_manifest.py", 'if int(said.get("entries", 0)) - args.records not in (0, 1) or', "if False and"),
    ("a movie read twice too often is accepted", "tools/reference/golden_manifest.py", "not in (0, 1)", "not in (0, 1, 2)"),
    ("a movie read once more anywhere is accepted", "tools/reference/golden_manifest.py", " and not cut_off(played, golden)", " and False"),
    ("a sidecar of another build is accepted", "tools/reference/golden_manifest.py", 'if line.lstrip("# ").startswith("psxtrace-") and', "if False and"),
    ("a golden that is not there has a manifest", "tools/reference/golden_manifest.py", "if golden not in files:", "if False:"),
    ("a recipe may name the recorder's own files", "tools/reference/golden_manifest.py", 'if name.split("=")[0] in OWN]', "if False]"),
    ("any console image is accepted", "tools/reference/golden_manifest.py", "if args.bios and sha256", "if False and sha256"),
    ("a golden of another console passes without the image", "tools/reference/golden_manifest.py", 'if held.get("bios") !=', 'if False and held.get("bios") !='),
    ("a second try is not told", "tests/harness/check_psx_oracle.sh", 'WITH+=("a second try, the first hung at its exit")\n', ""),
    ("a second exit passes", JUDGE, "if len(ends) != 2 or ends[0] != ends[1]:", "if ends[-1] != ends[-2]:"),
    ("the end may come first", JUDGE, "    if marks != sorted(marks):\n", "    if False:\n"),
    ("three failed parts pass", JUDGE, r"(?<!\b0 )failed", r"(?<!\d )failed"),
    ("text before a line of the log is not read", JUDGE, "line[:m.start()] if", '"" if'),
    ("any depth is the one asked for", JUDGE, "leading presentation by {run.want['runahead']}", "leading presentation by \\d+"),
    ("a short run owes its streams", REPLAY, "        if short and got is None and key in LATE:\n", "        if False:\n"),
    ("level rows of another run pass", "scripts/soak_oracle_row.py", "    if said != [(str(len(lines)), fnv(text.encode()))]:\n", "    if not said:\n"),
    ("level rows are not asked for", "scripts/soak_oracle_row.py", "    why += [wrong] if wrong else []\n", ""),
    ("the judged log is not asked for", "scripts/soak_oracle_row.py", "for x in (judged, open_read(", "for x in (None, open_read("),
    ("a wait may stand for two", SOUND, "0xFFFFFFFF if kind != \"vsync\" or row[2] == \"-1\" else 1", "0xFFFFFFFF"),
    ("a VBLANK past the loader's set passes", SOUND, "        return VBL_MAX - int(row[2])\n", "        return 0xFFFFFFFF\n"),
    ("a row the loader does not read whole passes", SOUND, "        if unread(row, last):\n", "        if False:\n"),
    ("level rows need not be whole", "scripts/soak_oracle_row.py", "== list(range(consumed))", "!= None"),
    ("the judged log need not be this one", "scripts/soak_oracle_row.py", '["log"] == digest else', '["log"] else'),
    ("one conversion of four is judged", JUDGE, "if any(map(int, bad))", "if int(bad[0])"),
    ("placed lines are not stored", REPLAY, "*((name, form.findall(log)) for name, form in PLACED), ", ""),
    ("fewer returns owed than the recording holds pass", JUDGE, 'if returned < answered - run.want["boot_waits"]:', "if False:"),
    ("an answer in flight at the golden's end passes", JUDGE, 'if flying > 1 or run.reason == "psxtrace-eof" or', "if flying > 1 or"),
    ("two answers in flight pass", JUDGE, "if flying > 1 or run.reason", "if run.reason"),
    ("an answer in flight that is not missing passes", JUDGE, " or sorted((returned - returns, queried - queries)) != [0, 1]", ""),
    ("level memory is owed by what the run says", JUDGE, 'lambda want, complete: want["memory"], check_level_memory', 'lambda want, complete: False, check_level_memory'),
    ("level memory is not asked of the recording", GATE, '[[ -f "$TRACE.mem" ]] && _memory=1', "true"),
    ("fewer GTE commands hashed than recorded pass", JUDGE, "if not mismatches and ops != ref_ops:", "if False:"),
    ("a run that checked no pad passes", JUDGE, 'if re.match(r"slot-0 staging: 0 check", row):', "if False:"),
    ("own waits of a short run are not judged", JUDGE, '("own-vsync", lambda want, complete: want["schedule"], ', '("own-vsync", lambda want, complete: want["schedule"] and complete, '),
    ("a longer wait of its own passes", JUDGE, "if longer or off else []", "if off else []"),
    ("a counter of its own that slips passes", JUDGE, "if longer or off else []", "if longer else []"),
    ("an SPU clock that is off by one sample more passes", JUDGE, "SPU_ROOM = -1", "SPU_ROOM = -2"),
    ("an SPU clock without the room rounding takes is refused", JUDGE, "SPU_ROOM = -1", "SPU_ROOM = 0"),
    ("the waits answered need not be the schedule's", JUDGE, "    if not consumed or answered != int(consumed[1]):\n", "    if False:\n"),
    ("an SPU clock never compared is no empty run", JUDGE, "    if not compared:\n        return [vacuous(\"schedule: openpete's own SPU", "    if False:\n        return [vacuous(\"schedule: openpete's own SPU"),
    ("an SPU clock not looked at in each wait passes", JUDGE, "if not vsync or compared + none != int(vsync[4]):", "if not vsync:"),
    ("own values need not be compared", JUDGE, "        elif compared != owed:\n", "        elif False:\n"),
    ("own values that nothing is owed pass", JUDGE, "        if not owed:\n", "        if False:\n"),
    ("own returns are not looked at", JUDGE, '("wait returns", returns, returned), ', ""),
    ("own queries are not looked at", JUDGE, ', ("queries", queries, queried))', ")"),
    ("a cut line of its own passes", JUDGE, "m = OWN_VSYNC.fullmatch(row)", "m = re.match(OWN_VSYNC.pattern.split(' the first')[0], row)"),
    ("cut rows pass", JUDGE, "        if sums != seen:\n", "        if sums < seen:\n"),
    ("a run of none passes", SOUND, "if not 1 <= length <=", "if not 0 <= length <="),
    ("a run of any length passes", SOUND, "<= longest(kind, row):", "<= 1 << 40:"),
    ("two modules pass", JUDGE, "attached != 1 or", "attached < 1 or"),
    ("an unasked schedule passes", JUDGE, '    "scan-watch": r"', '    "scan-watch-off": r"'),
    ("only the first added word is named", JUDGE, 'one_line(" ".join(result["with"]))', 'one_line(result["with"][0])'),
    ("calls not made pass", LISTS, '("calls_not_made", calls))', '("calls_not_made", 0))'),
    ("clock left over passes", JUDGE, "if pending or skipped or calls + unmade != all_calls:", "if False:"),
    ("clock engagement by one count", JUDGE, "if min(delivered, calls, registers) <= 0:", "if delivered <= 0:"),
    ("schedule left over passes", JUDGE, "if m[i] != m[i + 1]]", "if False]"),
    ("a hardware read without its row passes", JUDGE, "if not counts or any(int(n) for n in counts.groups()[1:]):", "if not counts:"),
    ("a watch hit passes", JUDGE, 'if run.fields(row, "hits") != [0]:', "if not row:"),
    ("music without a lower bound", JUDGE, "if run.complete and cleared < least or reads > most:", "if reads > most:"),
    ("music without bounds", JUDGE, "if least < 0 or most < 0:", "if False:"),
    ("constant region passes", JUDGE, "    if constant - set(declared):", "    if False:"),
    ("a stale constant region passes", JUDGE, "    if set(declared) - constant:", "    if False:"),
    ("guard judged by its lines alone", JUDGE, "if lines or hits > 0:", "if lines:"),
    ("re-extract judged by one count", JUDGE, "if min(counts) <= 0 else []\n\n\ndef check_once", "if counts[0] <= 0 else []\n\n\ndef check_once"),
    ("no intermediate scene passes", JUDGE, "if reextracts <= 0 or intermediate <= 0:", "if reextracts <= 0:"),
    ("a lost scene passes", JUDGE, "if lost or staged else []", "if staged else []"),
    ("no floor of owed checks", JUDGE, "if len(owed) < 12 or ran != owed:", "if ran != owed:"),
    ("a check that raises is left out", JUDGE, "if len(owed) < 12 or ran != owed:", "if len(owed) < 12:"),
    ("an escape reads PASS", JUDGE, 'clean = ALTERED if want["allowed"] else', "clean ="),
    ("a short run reads PASS", JUDGE, "PASS if run.complete else TRUNCATED", "PASS"),
    ("VACUOUS outranks FAIL", JUDGE, "verdict = FAIL if FAIL in levels else VACUOUS if levels else clean", "verdict = VACUOUS if VACUOUS in levels else FAIL if levels else clean"),
    ("an unknown field passes", JUDGE, "    if names - set(FIELDS):", "    if False:"),
    ("a missing field passes", JUDGE, "    if set(FIELDS) - names:", "    for name in set(FIELDS) - names:\n        data[name] = FIELDS[name][0]()\n    if False:"),
    ("a row more passes", LISTS, 'out += [f"{cls}: in the run and not listed: {row}" for row in left]', "pass"),
    ("a row less passes", LISTS, 'out.append(f"{cls}: listed and not in the run: {row}")', "pass"),
    ("a region of a short run is not owed", LISTS, "        if records is not None and cls == \"counts\":", '        if records is not None and cls in ("counts", "regions"):'),
    ("calls of a stopped run pass", LISTS, 'if r.startswith("calls_not_made ")] if stopped else []', 'if False] if stopped else []'),
    ("a stopped run hides every region", LISTS, ' and int(FORM[cls].fullmatch(r)["rec"]) == records - 1)]', ")]"),
    ("a stopped run is taken for a short one", JUDGE, '"stopped": run.want["truncate"] == 0}', '"stopped": False}'),
    ("a short run is taken for a stopped one", JUDGE, '"stopped": run.want["truncate"] == 0}', '"stopped": True}'),
    ("counts not compared", LISTS, "        if records is not None and cls == \"counts\":", '        if cls == "counts":'),
    ("regions and counts need no cause", LISTS, "    used = {cause for cls in CLASSES for cause in listed[cls].values()}\n    return sorted(", "    used = {cause for cls in CLASSES[:3] for cause in listed[cls].values()}\n    return sorted("),
    ("one place twice in a list passes", LISTS, "        if len({key(cls, row) for row in out[cls]}) != len(out[cls]):\n            raise Malformed(f\"{path}", "        if False:\n            raise Malformed(f\"{path}"),
    ("a short run owes nothing", LISTS, "if records is None or settled(cls, r, records)]", "if records is None]"),
    ("unnamed causes pass", LISTS, "if c == UNNAMED or not", "if not"),
    ("unknown causes may rise", LISTS, "if count > limits.get(name, 0) and not more:", "if False:"),
    ("an unsound capture is accepted", "tools/reference/golden_manifest.py", "        if unsound:", "        if False:"),
    ("a tick of 0 is accepted", SOUND, "or when < tick:", "or when < min(tick, 0):"),
    ("a gap in the numbers is accepted", SOUND, "        if gapless and number != len(seen):", "        if False:"),
    ("a lost last row is accepted", SOUND, "    if not said or int(said[1]) not in (calls, calls + skipped):", "    if not said:"),
    ("a file without its count is accepted", SOUND, "    if not said or int(said[1]) not in", "    if said and int(said[1]) not in"),
    ("a malformed row is accepted", SOUND, "        if not form.fullmatch(text):", "        text = (form.match(text) or [text])[0]\n        if not form.fullmatch(text):"),
    ("a short hash is accepted", SOUND, '"h": r"[0-9a-f]{16}"', '"h": r"[0-9a-f]+"'),
    ("a tick of - is accepted", SOUND, '"d": r"-?\\d+", "x"', '"d": r"-?\\d+|-", "x"'),
    ("a changed golden is accepted", "tools/reference/golden_manifest.py", "if was[name] != are[name]]", "if False]"),
    ("the limit in the environment passes", INPUTS, "            OPENPETE_FRAME_LIMIT) wrong", "            OPENPETE_FRAME_LIMIT) true"),
    ("knobs pass", INPUTS, "            OPENPETE_PSXTRACE_*|OPENPETE_GTE_*|", "            OPENPETE_PSXTRACE_HEAL_WINDOW|"),
    ("a configuration passes", INPUTS, "|OPENPETE_CONFIG|", "|"),
    ("another boot timing passes", INPUTS, "|OPENPETE_SCHED_BOOT_OWN|", "|"),
    ("an escape is not told", INPUTS, '                ALLOWED+=("$k=${!k}: $reason") ;;', "                ;;"),
    ("an added variable is not named", INPUTS, '            *) WITH+=("$k=${!k}") ;;', '            *) [[ "$k" != OPENPETE_BIOS_SHA256 ]] || WITH+=("$k=${!k}") ;;'),
    ("an added flag is not named", INPUTS, '        WITH+=("$a")\n', ""),
    ("the log's level passes", INPUTS, "            OPENPETE_LOG|OPENPETE_LOG_FILE|", "            OPENPETE_LOG_FILE|"),
    ("a log level flag passes", INPUTS, "|--log-level|", "|"),
    ("another module's flag passes", INPUTS, "            --recomp-module|", "            "),
    ("another disc's flag passes", INPUTS, "|--disc|--game|", "|--game|"),
    ("a line break in a variable passes", INPUTS, '        [[ "${!k:-}" != *[[:cntrl:]]* ]] ||', "        true ||"),
    ("an output may be an input", INPUTS, '"${!k}" -ef "$input" ]]', '"${!k}" == "$input" ]]'),
    ("the outputs are not looked at", GATE, 'op_oracle_outputs "$TRACE"', 'true "$TRACE"'),
    ("the result may be any file", GATE, "|| wrong \"OPENPETE_ORACLE_RESULT=$OPENPETE_ORACLE_RESULT exists", "|| true \"OPENPETE_ORACLE_RESULT=$OPENPETE_ORACLE_RESULT exists"),
    ("an old result survives", GATE, '    rm -f "${OPENPETE_ORACLE_RESULT:?}"\n', ""),
    ("the module that ran is not looked at", INPUTS, '    MODULE_RAN="$(sha256sum < "$ran" | cut -c1-64)"\n', '    MODULE_RAN="$(sha256sum < "$(dirname "$1")/$(basename "$ran")" | cut -c1-64)"\n'),
    ("the pad stays connected", GATE, "--mute 1 --input-lock 1", "--mute 1"),
    ("a configuration file is read", GATE, "    --no-config \\\n", ""),
    ("mods run", GATE, 'MODS_OFF=(--mods "")', "MODS_OFF=()"),
    ("the disc's cache is used", GATE, " --disc-cache 0", ""),
    ("the GTE row is not switched on", GATE, "export OPENPETE_GTE_HASH=1", "true"),
    ("the clock is not replayed", GATE, "    export OPENPETE_PSXTRACE_CLOCK_REPLAY=1", "    true"),
    ("the scan's watch is not armed", GATE, "    export OPENPETE_S3_SCAN_WATCH=1", "    true"),
    ("the renderer is not fed", GATE, "export OPENPETE_HEADLESS_NATIVE=1", "true"),
    ("the present thread may write", GATE, "export OPENPETE_PRESENT_RAM_ASSERT=1", "true"),
    ("a short run has no offset", GATE, '    [[ "$VBL_OFFSET" =~ ^[0-9]+$ ]] ||', "    true ||"),
    ("the package's golden is not checked", PLAIN, 'op_golden_accepted "$_game" "$_golden" ||', "true ||"),
    ("the package's knobs pass", PLAIN, "op_oracle_environment\n", ""),
    ("the package's differences are not compared", PLAIN, 'tolerated="$_tolerated"', "tolerated=-"),
    ("the package owes no GTE row", PLAIN, "gte=1 tolerated", "gte=0 tolerated"),
    ("the package owes no store watch", PLAIN, "scan_watch=$_watch", "scan_watch=0"),
    ("the package is started without its list", PLAIN, "OPENPETE_GTE_HASH=1 \"OPENPETE_PSXTRACE_RATCHET=$_tolerated\"", "OPENPETE_GTE_HASH=1"),
    ("the package is started without the GTE hash", PLAIN, "OPENPETE_GTE_HASH=1 \"", "\""),
    ("the package is started without the clock", PLAIN, "    (( ! _clock )) || echo OPENPETE_PSXTRACE_CLOCK_REPLAY=1\n", ""),
    ("the package is started without the watch", PLAIN, "    (( ! _watch )) || echo OPENPETE_S3_SCAN_WATCH=1\n", ""),
    ("a row's list is not looked for", INPUTS, 'if [[ -f "$list" ]]; then printf', "if false; then printf"),
    ("the package's exit code is dropped", PLAIN, 'exit_code="$_code"', "exit_code=0"),
    ("the package's exe is held to a Linux path", PLAIN, 'opened="$(op_program_path "$_program" "$_golden")"', 'opened="$_golden"'),
    ("the end of a Windows line stays in the module's path", INPUTS, " | tr -d '\\r' | sed", " | sed"),
    ("the package owes no clock replay", PLAIN, '[[ "$REFERENCE_CLOCK" != 1 ]] ||', 'true ||'),
    ("the package owes filled sectors", PLAIN, "sector_filled=-", "sector_filled=walked"),
    ("the first session alone is played", SOAK, 'check "${one#*/}" "$RUN" < /dev/null; done', 'check "${one#*/}" "$RUN" < /dev/null; break; done'),
    ("octal limits pass", GATE, "^(0|[1-9][0-9]{0,8})$", "^[0-9]+$"),
    ("control characters pass", GATE, '    [[ "$_a" != *[[:cntrl:]]* ]] ||', "    true ||"),
    ("a short golden passes", GATE, 'if [[ "$TRACE_RECORDS" != "$RECORDS" ]]; then', "if false; then"),
    ("a golden without its GTE sidecar passes", GATE, 'if [[ ! -f "$TRACE.gte" ]]; then', "if false; then"),
    ("an archived set counts unread", GATE, '2>&1)" && return 0\n', '2>&1)" || true; return 0\n'),
    ("a connected pad reaches the run on its own timing", "scripts/check_own_timing.sh", "--input-lock 1 --vibration", "--vibration"),
    ("a connected pad reaches the package's run", "scripts/check_dist_first_boot.sh", "--headless --input-lock 1 ", "--headless "),
    ("the scratch card is as read-only as its fixture", GATE, '    chmod u+w "$CARD_DIR/card1.mcr"', '    true'),
    ("runahead is held to the plain row's numbers", GATE, '[[ "$_runahead" == 0 ]] || _replay+=', '[[ "$_runahead" == 0 ]] || true || _replay+='),
    ("a copy's numbers go by its folder", GATE, 'replay.txt}:$REFERENCE/$(basename "$TRACE" .bin)', 'replay.txt}:$(basename "$(dirname "$TRACE")")/$(basename "$TRACE" .bin)'),
    ("a recipe may name any reference", "scripts/lib/reference.sh", '[[ "$1" == ares ]] ||', 'true ||'),
    ("a capture replaces sidecars", CAPTURE, '[[ -z "$(compgen -G "$OUT.*")" ]] ||', "true ||"),
    ("a capture does not say that the folder is read-only", CAPTURE, '[[ -w "$(dirname "$OUT")" ]] ||', "true ||"),
    ("a capture mixes with another", CAPTURE, 'flock -n 7 ||', "true ||"),
    ("a capture reads the files themselves", CAPTURE, '    RUN_WITH[i + 1]="$COPY"\n', ""),
    ("the manifest reads the files themselves", CAPTURE, '"${TAKEN[@]}" ', ""),
    ("a movie gets four passes", CAPTURE, "for pass in 1 2 3 4 5 6 7 8; do", "for pass in 1 2 3 4; do"),
    ("a capture that lacks a file is accepted", MANIFEST, "sidecar_check.missing(args.golden, args.capture_args, sidecar_check.RECORDS_NOW)]", "[]]"),
    ("a capture whose card or movie is gone is accepted", MANIFEST, "if what.endswith(NOT_THERE)]", "if False]"),
    ("a recording without a sidecar is run", GATE, 'if [[ -n "$_missing" ]]; then', "if false; then"),
    ("another recorder's set is a skip", GATE, "(( ! ${#_others[@]} )) || wrong", "true || wrong"),
    ("a position's version is not held", SOUND, "if len(row) not in VBLPOS_FIELDS.get(version, ()) or", "if False or"),
    ("a position's access is not held", SOUND, 'or access is not None and (access not in accesses or named[0] != (access != "-"))', ""),
    ("the count of positions at a word is not held", SOUND, "if (said or accesses[access]) and (not said or int(said[1]) != accesses[access]):", "if False:"),
    ("an unaccepted golden passes", GATE, 'op_golden_accepted "$GAME" "$TRACE" \\\n    ||', 'op_golden_accepted "$GAME" "$TRACE" || true \\\n    ||'),
    ("a changed golden passes the manifest", INPUTS, '-- "${CAPTURE_ARGS[@]}" || rc=1', '-- "${CAPTURE_ARGS[@]}" || rc=0'),
    ("absent is always a skip", GATE, 'if [[ "${OPENPETE_ORACLE_REQUIRE:-0}" != 0 ]]; then', "if false; then"),
    ("wrong is a skip", GATE, '    echo "[psx-oracle] verdict: FAIL (not run)" >&2\n    exit 2', '    echo "[psx-oracle] verdict: FAIL (not run)" >&2\n    exit 64'),
    ("no list is armed", GATE, 'export OPENPETE_PSXTRACE_RATCHET="$TOLERATED"', "export OPENPETE_PSXTRACE_RATCHET="),
    ("load windows without the clock pass", GATE, 'elif [[ "$LOAD_WINDOWS" != 0 ]]; then', "elif false; then"),
    ("the clock brings load windows", GATE, 'if [[ "$LOAD_WINDOWS" != 0 ]]; then export', 'if [[ "$REFERENCE_CLOCK" != 0 ]]; then export'),
    ("load windows are not switched on", GATE, "then export OPENPETE_PSXTRACE_LOAD_WINDOWS=1; fi", "then :; fi"),
    ("the exit code is not passed on", GATE, 'exit_code="$1"', "exit_code=0"),
    ("a dead judge passes", GATE, '*) verdict=2 ;; esac', '*) verdict=0 ;; esac'),
    ("the log is the caller's", GATE, 'LOG="$VERDICT_DIR/run.log"', 'LOG="${OPENPETE_ORACLE_LOG:-$VERDICT_DIR/run.log}"'),
    ("a full run passes as a short one", "scripts/lib/oracle_call.sh", "    0) echo", "    0) exit 0; echo"),
    ("a short row passes in the table", ALL, "owes=(gate,exit);", "owes=(gate=TRUNCATED,exit);"),
    ("the table inherits a mode", "scripts/check_psx_oracle_all.sh", "    exit 2\ndone\n", "done\n"),
    ("soak drops the gate's findings", "scripts/soak_oracle_row.py", "    why += gate_why\n", ""),
    ("a session may end early", "scripts/soak_oracle_row.py", "    if consumed != a.compared:\n", "    if False:\n"),
    ("a short session is a pass", "scripts/soak_oracle_row.py", '("TRUNCATED", 4) if short else ("PASS", 0)', '(result["verdict"], code) if code in (0, 4) else ("PASS", 0)'),
    ("a short run's own row is read as any short run's", JUDGE, "not run.complete and not run.want[\"replay\"].endswith(f\" {run.want['truncate']}\")", "not run.complete"),
    ("a missing row of its own is replaced", JUDGE, "replay.read_file(path).get(row), replay.read_log(run.log)", "replay.read_file(path).get(row) or replay.read_file(path).get(row.rsplit(' ', 1)[0]), replay.read_log(run.log)"),
    ("a mod's divergence is any failure", "tools/modtest.py", 'return "" if code == 2 and "divergence" in found', 'return "" if code == 2'),
    ("a signal at the launcher's start is not held back", RUNNER, "signal.pthread_sigmask(signal.SIG_BLOCK, SIGNALS)", "signal.pthread_sigmask(signal.SIG_BLOCK, ())"),
    ("the launcher does not stay for the group", RUNNER, "        while self.stopped and self.send(0)", "        while False and self.send(0)"),
    ("a signal ignored from the start is taken over", RUNNER, "            if signal.getsignal(number) != signal.SIG_IGN:\n", "            if True:\n"),
    ("the loss of the output stops nobody", RUNNER, "                    group.stop(signal.SIGTERM)\n                if not armed", "                    pass\n                if not armed"),
    ("a stopped run has the program's own code", RUNNER, "            code = group.stopped\n", ""),
    ("a stop is marked after it is sent", RUNNER, "        first = not self.stopped\n", "        first = not self.stopped\n        self.send(number)\n"),
    ("the launcher's stop is made once more", RUNNER, "[psx-oracle] ended from outside: signal", "[psx-oracle] stopped: ended from outside: signal"),
    ("a full log leaves the program", RUNNER, "            group.stop(signal.SIGTERM)\n            group.ended()\n            raise", "            raise"),
    ("a missing output leaves the program", RUNNER, "        except BaseException:", "        except OSError:"),
    ("the launcher waits for whoever holds it", RUNNER, "        self.give_up()\n", ""),
    ("an output lost at the last line spoils the code", RUNNER, "lost = not show(why()) or lost", "show(why())"),
    ("the package check goes on", "scripts/check_dist_first_boot.sh", '"$oracle_rc" "$WORK/oracle.log" "$module" \\\n    ||', '"$oracle_rc" "$WORK/oracle.log" "$module" || true \\\n    ||'),
]


def by_code():
    """Return the mutants the code itself names: each check off, each part of the expectation forgotten."""
    out = []
    for name, _, function in oracle_verdict.CHECKS:
        out.append((f"check {name} off", JUDGE, f"def {function.__name__}(run):\n", f"def {function.__name__}(run):\n    return []\n\n\ndef _off(run):\n"))
    text = (ROOT / GATE).read_text()
    call = text[text.index('oracle_verdict.py expect'):text.index("no expectation was written")]
    for field, (kind, _) in oracle_verdict.FIELDS.items():
        asked = re.search(rf'(?<=\s){field}=("\$\((?:[^)"]|"[^"]*")*\)"|"[^"]*"|\S+)', call)
        if kind is bool:
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=0"))
        elif field in ("runahead", "reach", "truncate"):
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=0"))
        elif field in ("card_left", "card_reference", "tolerated", "sector_filled", "replay"):
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=-"))
        elif field == "allowed":
            out.append((f"gate forgets {field}", GATE, asked[0], f"{field}=[]"))
        elif field == "with":       # the console image stays: every verdict of the tests names it, and they take it out
            out.append((f"gate forgets {field}", GATE, asked[0], asked[0].replace("| json_lines", "| grep '^OPENPETE_BIOS_SHA256=' | json_lines")))
    return out


def copy_tree(where):
    """Copy the tracked and new files the tests read to WHERE."""
    names = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "--", "scripts", "tests", "tools", "games", "baselines", "packaging", "CMakeLists.txt", "core/mods"],
                           cwd=ROOT, check=True, capture_output=True, text=True).stdout.splitlines()
    for name in names:
        source = ROOT / name
        if source.is_file() and source.stat().st_size < 4 << 20:
            (where / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, where / name)
    subprocess.run("git init -q . && git add -A . && git -c user.name=x -c user.email=x@x commit -qm x", shell=True, cwd=where, check=True)


def ending(test, tree):
    """Run a test in TREE; return "" when it passes, "failed" when an assertion fails, alone too, else how it ended."""
    def go(*words):
        """Return (exit code, last line, the cases an assertion failed in)."""
        r = subprocess.run(["nice", "-n", "10", "python3", f"tests/harness/{test}", *words], cwd=tree, capture_output=True, text=True, errors="replace", check=False)
        cases = re.findall(r"^FAIL: (\w+) \(__main__\.(\w+)", r.stderr, re.M) if r.returncode == 1 else []
        return r.returncode, (r.stderr.strip().splitlines() or [""])[-1][:100], list(dict.fromkeys(f"{name}.{case}" for case, name in cases))

    how = ""
    for more in (["-f"], []):       # what ends the first run may stand before the assertion that fails: the second goes on past it
        code, last, cases = go(*more)
        if any(go(case)[2] for case in cases):
            return "failed"
        if code == 0:
            return how
        how = f"exit {code}: {last}"
    return how


def run(mutant, base):
    """Return (name, what noticed it): a test's name, `nobody` with the ends that show nothing, or why the mutant could not be made."""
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
        ends = []
        for test in TESTS:
            how = ending(test, tree)
            if how == "failed":
                return name, test
            ends += [f"{test} {how}"] if how else []
    return name, "nobody" + (f" ({'; '.join(ends)})" if ends else "")


def outcome(by):
    """Return which of three ways a mutant ended, from what run() says noticed it: an assertion, an error alone, nothing."""
    return "noticed" if by.startswith("test_") else "ERROR ONLY" if by.startswith("nobody (") else "UNNOTICED"


def main():
    """Run the mutants and return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-j", type=int, default=2, metavar="N", help="mutants at once (default 2)")
    ap.add_argument("words", nargs="*")
    a = ap.parse_args()
    known = by_code() + BY_HAND
    strange = [w for w in a.words if not any(w in m[0] for m in known)]
    if strange:
        print(f"oracle_mutants: no mutant is called {', '.join(strange)}", file=sys.stderr)
        return 2
    mutants = [m for m in known if not a.words or any(w in m[0] for w in a.words)]
    ends = collections.Counter()
    with tempfile.TemporaryDirectory(prefix="oracle-mutants-") as d:
        base = Path(d) / "base"
        base.mkdir()
        copy_tree(base)
        for test in TESTS:
            if subprocess.run(["python3", f"tests/harness/{test}"], cwd=base, capture_output=True, check=False).returncode:
                print(f"oracle_mutants: {test} fails on the unchanged copy", file=sys.stderr)
                return 2
        with concurrent.futures.ThreadPoolExecutor(a.j) as pool:
            for name, by in pool.map(lambda m: run(m, base), mutants):
                ends[outcome(by)] += 1
                print(f"{outcome(by):10} {name}: {by}", flush=True)
    print(f"oracle_mutants: of {len(mutants)}, {ends['noticed']} noticed by an assertion, {ends['ERROR ONLY']} ended in an error alone, {ends['UNNOTICED']} noticed by nothing")
    return 2 if ends["noticed"] != len(mutants) else 0


if __name__ == "__main__":
    sys.exit(main())
