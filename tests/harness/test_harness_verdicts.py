#!/usr/bin/env python3
"""test_harness_verdicts.py - an end that shows nothing is no verdict.

oracle_mutants.py on made-up tests, test_level_memory.py with a stand-in for
the gate, and check_vk_validation.sh with a stand-in for openpete and for the
validation layer. No game runs."""
# mem-claim-guard: no-launch, rumble-guard: no-launch, xvfb-guard: no-launch (a stub stands in for openpete)
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "tests/harness")]
import hostenv  # noqa: E402
import oracle_mutants  # noqa: E402
import test_level_memory as level_memory  # noqa: E402

TEST = """import os, signal, subprocess, sys, time, unittest
sys.path.insert(0, "tools")
class T(unittest.TestCase):
    def test_a(self):
        weak = "= 2" in open("tools/x.py").read()
        {body}
unittest.main()
"""
# What a test does on the weakened copy -> whether that notices the mutant.
ENDS = {
    "self.assertFalse(weak)": True,
    "self.assertFalse(weak and sys.argv[1:] != ['T.test_a'])": False,     # not alone
    "pass": False,
    "weak and os.kill(os.getpid(), signal.SIGKILL)": False,
    "weak and subprocess.run(['sleep', '5'], timeout=0.1)": False,
    "weak and sys.exit(1)": False,
    "weak and os._exit(1)": False,
    "weak and {}[1]": False,
}
# A healthy run of the cache leg, without its end.
RUN = """[rhi/vk] validation layer enabled
[rhi/vk] pipeline libraries: 4 parts
tercache: bakes=7
bound-words: presents=1 models_filter=1
"""


class Mutants(unittest.TestCase):
    """oracle_mutants.run on a tree of one weakened file and small tests."""

    def noticed(self, *bodies):
        """Return what noticed the mutant, given one test a body."""
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            (base / "tools").mkdir()
            (base / "tests/harness").mkdir(parents=True)
            (base / "tools/x.py").write_text("x = 1\n")
            names = [f"test_{n}.py" for n in range(len(bodies))]
            for name, body in zip(names, bodies):
                (base / "tests/harness" / name).write_text(TEST.replace("{body}", body))
            with unittest.mock.patch.object(oracle_mutants, "TESTS", names):
                return oracle_mutants.run(("weak", "tools/x.py", "= 1", "= 2"), base)[1]

    def test_only_an_assertion_notices(self):
        """A test that is killed, times out, exits or raises notices nothing, and the next test is asked."""
        for body, wanted in ENDS.items():
            with self.subTest(body=body):
                self.assertEqual(self.noticed(body).startswith("test_"), wanted)
        self.assertEqual(self.noticed("weak and {}[1]", "self.assertFalse(weak)"), "test_1.py")
        self.assertRegex(self.noticed("weak and {}[1]"), r"nobody \(test_0.py exit 1: FAILED \(errors=1\)\)")

    def test_three_outcomes(self):
        """A mutant noticed by an assertion, one that only crashes a test and one that nothing notices are counted apart."""
        ends = [oracle_mutants.outcome(self.noticed(body)) for body in ("self.assertFalse(weak)", "weak and {}[1]", "pass")]
        self.assertEqual(ends, ["noticed", "ERROR ONLY", "UNNOTICED"])

    def test_an_unknown_name_is_refused(self):
        """A word no mutant carries ends the run before a test, also beside one that is known."""
        for words in (["no such mutant"], [oracle_mutants.BY_HAND[0][0], "no such mutant"]):
            said = io.StringIO()
            with unittest.mock.patch.object(sys, "argv", ["oracle_mutants.py", *words]), contextlib.redirect_stderr(said), \
                    unittest.mock.patch.object(oracle_mutants, "copy_tree", side_effect=AssertionError("a run began")):
                self.assertEqual(oracle_mutants.main(), 2)
            self.assertIn("no mutant is called no such mutant", said.getvalue())

    def test_an_exception_before_the_assertion(self):
        """The assertion of a later case of the same test still notices."""
        self.assertEqual(self.noticed("weak and {}[1]\n    def test_b(self):\n        self.assertNotIn('= 2', open('tools/x.py').read())"), "test_0.py")


class LevelMemory(unittest.TestCase):
    """test_level_memory.main with a gate that finds every case wrong."""

    def test_a_missing_golden_hides_no_case(self):
        """With the second game's golden missing the row skips before a case ran; with both there it is red."""
        with tempfile.TemporaryDirectory() as d:
            root, calls = Path(d), []
            (root / "openpete").touch()
            first, second = (root / f"tests/golden/{game}/ares" / level_memory.NAME for game in ("spyro-1", "spyro-2"))

            def gate(*args, **_where):
                """Stand in for a gate that is green on whatever it is given."""
                calls.append(args)
                return 0, ""

            def row():
                """Return the row's exit code."""
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    return level_memory.main()

            for golden, there in ((first, True), (second, False)):
                golden.parent.mkdir(parents=True)
                if there:
                    self.golden(golden)
            with unittest.mock.patch.multiple(level_memory, ROOT=root, gate=gate), unittest.mock.patch.object(hostenv, "sandbox"), \
                 unittest.mock.patch.object(level_memory.oracle_goldens, "own_set", lambda game, name: root / f"tests/golden/{game}/ares" / name), \
                 unittest.mock.patch.dict(os.environ, OPENPETE_BIN="openpete"), unittest.mock.patch.object(sys, "argv", ["x", "spyro-1", "spyro-2"]):
                self.assertEqual((row(), calls), (64, []))
                self.golden(second)
                self.assertEqual(row(), 1)
                self.assertTrue(calls)

    @staticmethod
    def golden(path):
        """Write a golden with the two files the row reads."""
        path.touch()
        Path(f"{path}.mem").write_text(f"# 0x80010000:0x80020000 0x80030000:0x80040000\n{level_memory.RECORD} {level_memory.RECORD} {'0' * 16}\n")
        Path(f"{path}.json").write_text(json.dumps({"files": {}}))


class Validation(unittest.TestCase):
    """check_vk_validation.sh on a stand-in that writes a run's log and picture."""

    def check(self, leg, code, log=RUN):
        """Run a leg whose openpete writes LOG and ends with CODE; return the exit code and the output."""
        with tempfile.TemporaryDirectory() as d:
            here = Path(d)
            (here / "layer").mkdir()
            (here / "layer/lib.so").write_text("VK_EXT_graphics_pipeline_library")
            (here / "layer/v.json").write_text(json.dumps({"layer": {"name": "VK_LAYER_KHRONOS_validation", "api_version": "1.4", "library_path": "./lib.so"}}))
            (here / "log").write_text(log)
            (here / "disc.cue").touch()
            stub = here / "openpete"
            stub.write_text(f'''#!/usr/bin/env bash
cat "{here}/log"
while [ $# -gt 1 ]; do
    case "$1" in --screenshot-on-frame) n=$2;; --screenshot-output) out=$2;; esac
    shift
done
[ {leg} = bringup ] || touch "$(sed "s/{{n}}/$n-vk/" <<<"$out")"
exit {code}
''')
            stub.chmod(0o755)
            env = dict(os.environ, OPENPETE_BIN=str(stub), OPENPETE_DISC=str(here / "disc.cue"), VK_LAYER_PATH=str(here / "layer"))
            run = subprocess.run([ROOT / "tests/harness/check_vk_validation.sh", "--game", "spyro-1", f"--leg={leg}", f"--build-dir={here}"],
                                 cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
            return run.returncode, run.stdout

    def test_a_run_that_was_cut_off(self):
        """A healthy log passes with the end its leg has, and with no other."""
        failed = RUN.replace("tercache", "RHI setup failed; continuing without native renderer\ntercache")
        for leg, log, good in (("cache", RUN, 0), ("boot", RUN, 0), ("bringup", failed, 3)):
            for code in (0, 1, 3, 124, 137):
                with self.subTest(leg=leg, code=code):
                    got, said = self.check(leg, code, log)
                    self.assertEqual((got, "verdict=PASS" in said), (0, True) if code == good else (1, False), said)

    def test_what_pg_capture_refuses(self):
        """Bound words uploaded without a filter on model faces are a refusal of pg_capture, whatever the run's code."""
        got, said = self.check("cache", 0, RUN.replace("models_filter=1", "models_filter=0"))
        self.assertEqual((got, "verdict=FAIL" in said), (1, True), said)


if __name__ == "__main__":
    hostenv.sandbox()
    unittest.main()
