#!/usr/bin/env python3
"""test_soak_row.py - scripts/soak_oracle_row.py reads the lead passes of every
capture log it can meet, and KNOWN stands for PASS alone.

A session's capture.log is written once and read by later versions of the
script, so the reader is held to logs of both ages: a line under each tag a
capture script has used or may use, the line scripts/capture_reference_trace.sh
prints today, and every capture.log of a session on this machine. A log
without such a line is reported as unreadable, not as a run without groups.

Run: python3 tests/harness/test_soak_row.py (exit 0 = every case passes).
"""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import soak_oracle_row  # noqa: E402  (the path is set above)

LINE = "[capture-%s] bk2: /x/rec.bk2 (entries=1599 groups=1649 closed=1599 lead_misses=0 passes=2)\n"


class CaptureLog(unittest.TestCase):
    """The reader against stored and fresh capture logs."""

    def test_any_tag(self) -> None:
        """The passes are read whatever the capture script called itself, from the last line."""
        for tag in ("ref", "a", "earlier"):
            text = soak_oracle_row.capture_passes(LINE.replace("passes=2", "passes=1") % tag + "noise\n" + LINE % tag)
            self.assertIsNotNone(text, tag)
            self.assertIn("passes=2", text)

    def test_other_lines_are_not_read(self) -> None:
        """A log without a bk2 line, or with one that is not the capture script's, has no passes."""
        for text in ("", "[capture-ref] recorded 16 srand calls\n", "bk2: rows=3\n", "[other-tool] bk2: rows=3\n"):
            self.assertIsNone(soak_oracle_row.capture_passes(text), text)

    def test_what_the_capture_script_prints(self) -> None:
        """The bk2 line of today's capture script is one the reader accepts."""
        script = (ROOT / "scripts/capture_reference_trace.sh").read_text()
        printed = re.findall(r'echo "(\[[^]"]+\] bk2: )\$', script)
        self.assertTrue(printed, "scripts/capture_reference_trace.sh prints no bk2 line")
        for head in printed:
            self.assertIsNotNone(soak_oracle_row.capture_passes(head + "passes=1\n"), head)

    def test_stored_logs(self) -> None:
        """Every session's log on this machine that has a bk2 line is readable; a refused capture leaves none."""
        logs = sorted(ROOT.glob("tests/golden/*/soak/*/capture.log"))
        if not logs:
            self.skipTest("no soak session on this machine")
        texts = {str(p): p.read_text(errors="replace") for p in logs}
        with_line = {p: t for p, t in texts.items() if re.search(r"^\[[^\]]+\] bk2: ", t, re.M)}
        self.assertTrue(with_line, "no stored log has a bk2 line under any tag")
        self.assertEqual([p for p, t in with_line.items() if soak_oracle_row.capture_passes(t) is None], [])

    def test_unreadable_log_is_reported(self) -> None:
        """A session whose log has no bk2 line is a FAIL and says so."""
        with tempfile.TemporaryDirectory() as scratch:
            session = Path(scratch)
            (session / "check").mkdir()
            for name in ("check/verify.log", "check/check.out", "capture.log"):
                (session / name).write_text("nothing\n")
            run = subprocess.run([sys.executable, ROOT / "scripts/soak_oracle_row.py", "--game", "spyro-2", "--dir", scratch,
                                  "--level-name", "x", "--level", "1", "--seed", "0", "--frames", "1", "--gate-exit", "0", "--attract", "none"],
                                 cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(run.returncode, 2, run.stdout + run.stderr)
        self.assertIn("no bk2 line", run.stdout)


class All(unittest.TestCase):
    """soak_oracle.sh --all over a made-up list of two sessions."""

    def test_no_code_of_a_session_is_lost(self) -> None:
        """The exit is green only when every session's is 0, whatever way one of them ended."""
        with tempfile.TemporaryDirectory() as scratch:
            tree = Path(scratch)
            for sub in ("tests/harness", "games/spyro-2"):
                (tree / sub).mkdir(parents=True)
            (tree / "scripts").symlink_to(ROOT / "scripts")
            (tree / "games/spyro-2/soak-sessions.txt").write_text("one 0 100\ntwo 0 100\n")
            # The loop calls $0 for each session: here a program that ends as told.
            session = tree / "tests/harness/session"
            for codes, green in (((0, 0), True), ((0, 1), False), ((2, 0), False), ((3, 0), False), ((0, 64), False), ((4, 0), False),
                                 ((0, 5), False), ((75, 0), False), ((0, 127), False), ((137, 0), False)):
                session.write_text(f'#!/bin/sh\ncase "$*" in *"--level one"*) exit {codes[0]} ;; *) exit {codes[1]} ;; esac\n')
                session.chmod(0o755)
                run = subprocess.run(["bash", "-c", f'source "{ROOT}/tests/harness/soak_oracle.sh"', str(session), "check", "--game", "spyro-2", "--all"],
                                     cwd=tree, capture_output=True, text=True)
                self.assertEqual((run.returncode == 0, run.stdout.count("check rc=")), (green, 2), f"{codes}: {run.stdout}{run.stderr}")


class Session(unittest.TestCase):
    """The whole row of a made-up session."""

    def test_the_gates_findings_decide(self) -> None:
        """A session with nothing wrong of its own is what the gate's verdict file says."""
        import argparse
        import json
        import unittest.mock as mock
        log = ("clock: vblpos delivered=5\nspuq charged=5\nspureg charged=5\npsxtrace: summary: records=3\n"
               "psxtrace: verifier end: clean (hard_failed=0\nopenpete-exit: reason=psxtrace-eof\n")
        clean = {"schema": 3, "verdict": "PASS", "exit": 0, "ran": ["records"], "owed": ["records"], "findings": []}
        lost = {**clean, "verdict": "FAIL", "exit": 2, "findings": [{"level": "FAIL", "check": "records", "kind": "", "text": "lost"}]}
        with tempfile.TemporaryDirectory() as scratch:
            session = Path(scratch)
            (session / "check").mkdir()
            for name, text in (("check/verify.log", log), ("check/check.out", log + "[psx-oracle] card image: identical\n"), ("capture.log", LINE % "ref"),
                               ("trace.bin.loads", ""), ("trace.bin.card1.mcd", "card"), ("fixture.mcr", "card"),
                               ("check/level.rows", "".join(f"{n} 0 1 1 1\n" for n in range(3)))):
                (session / name).write_text(text)
            args = argparse.Namespace(game="spyro-2", dir=scratch, level_name="x", level=1, seed="0", frames=3, attract="none", repo=".",
                                      min_resident=1, known=False, gate_exit=0)
            for result, code in ((clean, 0), (lost, 2)):
                (session / "check/verdict.json").write_text(json.dumps(result))
                args.gate_exit = result["exit"]
                with mock.patch.multiple(soak_oracle_row, card_level=lambda *_: 1, pending_cut=lambda _: None, off_centre_rows=lambda _: 1,
                                         new_funcs=lambda *_: 0), mock.patch.object(argparse.ArgumentParser, "parse_args", return_value=args):
                    self.assertEqual(soak_oracle_row.main(), code, result)


class Verdicts(unittest.TestCase):
    """The verdict of a session with and without a list of its own."""

    def test_known_stands_for_pass_alone(self) -> None:
        """KNOWN replaces PASS; no reason against the run is excused by it."""
        judge = soak_oracle_row.judge
        self.assertEqual((judge([], [], False), judge([], [], True)), ("PASS", "KNOWN"))
        for known in (False, True):
            self.assertEqual(judge(["900 resident records"], [], known), "FAIL")
            self.assertEqual(judge(["900 resident records"], ["no command was hashed"], known), "VACUOUS")


if __name__ == "__main__":
    unittest.main()
