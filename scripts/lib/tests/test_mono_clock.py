#!/usr/bin/env python3
"""Tests for durations and orders the shell harnesses take while the wall
clock steps back (scripts/lib/mono_clock.sh, scripts/presentation-game.sh).

Each case runs bash with a `date` and an EPOCHREALTIME that lose 100 s between
two readings. ClockTest: op_mono_since is the slept time. RowCostTest: a leg's
line in row-cost.tsv holds the slept time. CoreTest: a crashed leg keeps the
core written during it, also when that file's time lies before the leg's
start, and leaves a core that was there before. HarnessTest: the harnesses
that decide on an elapsed time read no wall clock for it.

Run: python3 scripts/lib/tests/test_mono_clock.py
"""
import os
import re
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
STEPPING = r"""
WALL=1000000
unset EPOCHREALTIME; EPOCHREALTIME=$WALL
date() { cat "$STEP_DIR/wall"; }
step_back() { WALL=$((WALL - 100)); EPOCHREALTIME=$WALL; echo "$WALL" >"$STEP_DIR/wall"; }
echo "$WALL" >"$STEP_DIR/wall"
"""


def bash(script, cwd=ROOT):
    """Run a script under the stepping clock; its stdout."""
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, STEP_DIR=d, OPENPETE_SANDBOX_PARENT=d, REPO=ROOT)
        p = subprocess.run(["bash", "-c", "set -u\n" + STEPPING + script], cwd=cwd, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=60)
    if p.returncode:
        raise AssertionError("rc %d: %s%s" % (p.returncode, p.stdout, p.stderr))
    return p.stdout


class ClockTest(unittest.TestCase):
    def test_since(self):
        out = bash('source scripts/lib/mono_clock.sh; t="$(op_mono_now)"; step_back; sleep 0.3; '
                   'op_mono_since "$t"')
        self.assertTrue(0.25 <= float(out) < 20, out)


class RowCostTest(unittest.TestCase):
    def test_leg_seconds(self):
        with tempfile.TemporaryDirectory() as d:
            bash('source scripts/presentation-game.sh; t="$(op_mono_now)"; step_back; sleep 0.3; '
                 'pg_row_cost "%s" bk2 rowa original-canon "$t"' % d)
            with open(os.path.join(d, "row-cost.tsv")) as fh:
                row = fh.read().rstrip("\n").split("\t")
        self.assertEqual(row[:3], ["bk2", "rowa", "original-canon"])
        self.assertTrue(0.2 <= float(row[3]) < 20, row)


class CoreTest(unittest.TestCase):
    def test_core_of_the_leg(self):
        with tempfile.TemporaryDirectory() as d:
            bash('cd "$REPO"; source scripts/presentation-game.sh; cd "%s"; mkdir out\n'
                 'echo old >core.1; echo other >"core 2"\n'
                 'pg_crash_init out; leg="$(pg_leg_begin)"; echo x >"$leg/leg.log"\n'
                 'echo new >core.3; touch -d "1 hour ago" core.3\n'
                 'pg_keep_crash_leg "$leg" lega 134 true >/dev/null\n'
                 'cp "$PG_CRASH_DIR/lega/core.3" kept; rm -r -- "${leg:?}"' % d)
            left = sorted(f for f in os.listdir(d) if f.startswith("core"))
            with open(os.path.join(d, "kept")) as fh:
                self.assertEqual(fh.read(), "new\n")
        self.assertEqual(left, ["core 2", "core.1"])


class HarnessTest(unittest.TestCase):
    WALL = re.compile(r"\$\(date \+%s|EPOCHREALTIME|EPOCHSECONDS|\bSECONDS\b")

    def test_no_wall_clock(self):
        for rel in ("tests/harness/check_sigterm_exit.sh", "tests/harness/presentation-corpus.sh",
                    "tests/harness/freecam-corpus.sh"):
            with open(os.path.join(ROOT, rel)) as fh:
                code = "\n".join(ln for ln in fh if not ln.lstrip().startswith("#"))
            self.assertIsNone(self.WALL.search(code), rel)


if __name__ == "__main__":
    unittest.main()
