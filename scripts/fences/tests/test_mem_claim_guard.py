#!/usr/bin/env python3
"""Tests for the memory-claim fence (mem_claim_guard.py).

RefuseTest: a launch without a claim is named in each form the harnesses
write one: the binary by path or in a variable, flags in an array of several
lines or passed through "$@", behind env, timeout, a sandbox root taken in a
command substitution, inside a substitution, a condition or a case arm, and
beside a launch that does claim. PassTest: each form of claim, and what is no
launch here (a Windows exe, a listing, the reference emulator, a script or a
function handed the flags, a path query). PythonTest: the same for Python
files. EscapeTest: the markers. TreeTest: the checkout is clean, and each
claim the checkout's shell launchers take is missed when it is removed.

Run: python3 scripts/fences/tests/test_mem_claim_guard.py

The fixtures are source text handed to the fence; nothing here launches a
game (rumble-guard: no-launch, input-lock-guard: no-launch,
wslenv-guard: no-launch, sandbox-guard: no-launch).
"""
import os
import re
import sys
import unittest

FENCES = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, FENCES)

import mem_claim_guard as guard  # noqa: E402
import rumble_guard  # noqa: E402

ARGS = '--headless --no-config --disc "$DISC"'
BARE = f'"$PG_BIN" {ARGS}\n'


def shell(text):
    """The launches a shell file with this text is refused for."""
    return guard.offends("run.sh", text)


def python(text):
    """The same for a Python file."""
    return guard.offends("run.py", text)


class RefuseTest(unittest.TestCase):
    def test_forms(self):
        for text in (
                f"build/linux-release/openpete {ARGS}\n",
                BARE,
                f'EXE=$1\n"$EXE" {ARGS} >"$log" 2>&1 &\n',
                f'timeout -k 10 "$LIMIT" "$PG_BIN" \\\n    {ARGS} >"$log" 2>&1\n',
                f'env -u OPENPETE_MODS "OPENPETE_CARD_DIR=$d/cards" "${{ENV[@]}}" "$PG_BIN" {ARGS}\n',
                f'OPENPETE_SANDBOX="$(op_sandbox_run_root)" timeout 60 "$PG_BIN" {ARGS}\n',
                f'if ! "$PG_BIN" {ARGS}; then exit 1; fi\n',
                f'out="$("$PG_BIN" {ARGS} 2>&1)"\n',
                f'mapfile -t L < <("$PG_BIN" {ARGS} 2>&1 |\n    sort)\n',
                f'case "$x" in\n    a) "$PG_BIN" {ARGS} ;;\nesac\n',
                'args=(--headless --no-config\n      --disc "$DISC")\n"$PG_BIN" "${args[@]}"\n',
                'cmd=(env "${pre[@]}" "$BIN" --headless\n     --disc "$DISC")\n"${cmd[@]}" >"$log"\n',
                'leg() {\n    "$PG_BIN" "$@" >"$log"\n}\nleg --headless\n',
                f'python3 tools/run_to_its_end.py "$LOG" "$LIMIT" \\\n    "$PG_BIN" {ARGS}\n',
                '"$PG_BIN" --ingest "$CUE" --frame-limit 1\n',
                '"$PG_BIN" --bug-report-replay "$ZIP"\n'):
            self.assertEqual(len(shell(text)), 1, text)

    def test_beside_a_claimed_one(self):
        self.assertEqual(shell("op_mem_run " + BARE + '"$PG_BIN" --ingest "$CUE"\n'), ['"$PG_BIN" --ingest "$CUE"'])

    def test_after_the_release(self):
        self.assertEqual(len(shell("op_mem_claim 1024\n" + BARE + "op_mem_release\n" + BARE)), 1)

    def test_a_comment_does_not_claim(self):
        self.assertTrue(shell("# op_mem_run\n" + BARE))

    def test_exe_the_caller_may_replace(self):
        self.assertTrue(shell(f'EXE="${{X:-build/windows-mingw/openpete.exe}}"\n"$EXE" {ARGS}\n'))
        self.assertTrue(shell('EXE=""\ncase "$1" in\n    --exe) EXE="$2";;\nesac\n'
                              f'[ -n "$EXE" ] || EXE="$(win_tree_exe build g)"\n"$EXE" {ARGS}\n'))


class PassTest(unittest.TestCase):
    def test_claims(self):
        for text in ("op_mem_run " + BARE, "op_own_run timeout 60 " + BARE, "( op_mem_run env A=1 " + BARE.strip() + " )\n",
                     f'pg_capture "$log" {ARGS}\n', "scripts/lib/mem_claim.sh " + BARE,
                     'CLAIM="$(cd "$(dirname "$0")/.." && pwd)/scripts/lib/mem_claim.sh"\n"$CLAIM" env A=1 ' + BARE,
                     'op_mem_claim "$(cj_leg_mib g original)" "a game" || exit $?\n' + BARE + "op_mem_release\n",
                     "level() {\n    " + BARE + '}\nfor l in $L; do cj_run level "$l"; done\n'):
            self.assertEqual(shell(text), [], text)

    def test_no_launch_here(self):
        for text in (f"build/windows-mingw/openpete.exe {ARGS}\n",
                     f'W="$(win_tree_exe build g)"\nenv "${{A[@]}}" timeout 9 "$W" {ARGS}\n',
                     '"$PG_BIN" --headless --no-config --skip-to-level 2>&1 | sort\n',
                     f'"$PG_BIN" {ARGS} --skip-to-level soak_list --frame-limit 1\n',
                     '"$BIN" --bios "$BIOS" --disc "$DISC"\n',
                     f'python3 "$tool" --binary "$PG_BIN" {ARGS}\n', f'tests/harness/leg.sh {ARGS}\n',
                     f'TOOL="$ROOT/tool.py"\n"$TOOL" {ARGS}\n', f'run_leg "$PG_BIN" {ARGS}\n',
                     '[[ "$1" == --headless ]] && shift\n', 'echo "$PG_BIN --headless"\n',
                     f'args=({ARGS})\n', '[ -x "$PG_BIN" ] || exit 64\n'):
            self.assertEqual(shell(text), [], text)


class PythonTest(unittest.TestCase):
    LAUNCH = ('import subprocess\ncmd = [exe, "--headless", "--no-config", "--disc", disc]\n'
              '{0}subprocess.run(cmd)\n')

    def test_bare(self):
        self.assertTrue(python(self.LAUNCH.format("")))
        self.assertTrue(python('import subprocess\nsubprocess.run(["build/linux-release/openpete", "--ingest", d])\n'))

    def test_claimed(self):
        self.assertFalse(python(self.LAUNCH.format("with hostenv.mem_claim(cmd):\n    ")))
        self.assertFalse(python('import subprocess\nsubprocess.run(["nm", x])\n'
                                'cl.run_session([exe, "--headless", "--no-config"], e, f, 60)\n'))

    def test_the_helper_itself(self):
        self.assertTrue(python("def run_session(cmd):\n    pass\n" + self.LAUNCH.format("")))

    def test_no_launch(self):
        self.assertFalse(python('import subprocess\nsubprocess.run([emulator, "--disc", cue])\n'))
        self.assertFalse(python('FLAGS = ("--headless", "--disc", "--no-config")\n'))


class EscapeTest(unittest.TestCase):
    def test_markers(self):
        for marker in ("mem-claim-guard: intentional the legs run on another machine", "mem-claim-guard: no-launch",
                       "sandbox-guard: no-launch", "xvfb-guard: windows-only"):
            self.assertFalse(shell(f"# {marker}\n" + BARE), marker)

    def test_marker_without_reason(self):
        self.assertTrue(shell("# mem-claim-guard: intentional\n" + BARE))


class TreeTest(unittest.TestCase):
    # Not tried: ident-audit.sh, whose leg runs under cj_run, and
    # check_filter_switch.sh, whose leg runs under an op_mem_claim of its own:
    # both claim as well. Nor a claim in front of `bash -c`, whose string the
    # fence does not read.
    BLIND = {"ident-audit.sh", "check_filter_switch.sh"}
    CLAIM = re.compile(r"\b(?:op_own_run|op_mem_run) +(?!bash -c)")

    def test_checkout_clean(self):
        self.assertEqual(guard.scan(guard.OPENPETE), [])

    def test_each_claim_is_missed(self):
        tried, unseen = 0, []
        for top in ("scripts", "tests/harness", "tools"):
            for dirpath, dirnames, names in os.walk(os.path.join(guard.OPENPETE, top)):
                dirnames[:] = [d for d in dirnames if d not in rumble_guard.SKIP_DIRS]
                for name in sorted(names):
                    if not name.endswith(".sh") or name in self.BLIND | {"mem_claim.sh", "own_children.sh"}:
                        continue
                    with open(os.path.join(dirpath, name), encoding="utf-8", errors="replace") as f:
                        text = f.read()
                    if guard.EXEMPT.search(text):
                        continue
                    for m in self.CLAIM.finditer(text):
                        if "#" in text[text.rfind("\n", 0, m.start()) + 1:m.start()]:
                            continue
                        tried += 1
                        if not guard.offends(name, text[:m.start()] + text[m.end():]):
                            unseen.append(f"{name}: {text[m.start():m.end() + 60]!r}")
        self.assertGreater(tried, 80)
        self.assertEqual(unseen, [])


if __name__ == "__main__":
    unittest.main()
