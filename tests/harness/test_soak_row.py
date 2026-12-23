#!/usr/bin/env python3
"""test_soak_row.py - scripts/soak_oracle_row.py reads the lead passes of every
capture log it can meet, and excuses a listed session its one event alone.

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


KNOWN = (846, 8095, 8093)
STOP = ["hard divergence at record 846 region <total>", "GTE hash mismatch from record 846"]
EVENT = "psxtrace: gte event: record %d ops ref=%d op=%d hash NOT IN RATCHET\npsxtrace: gte: records=9 mismatches=1 events=1\n"


class KnownSessions(unittest.TestCase):
    """The verdict of a session games/<game>/soak-known.txt lists."""

    def verdict(self, why: list[str], event: tuple = KNOWN, known: tuple | None = KNOWN, vac: list[str] | None = None) -> str:
        """Return judge()'s verdict on a run with one event in its log."""
        return soak_oracle_row.judge(why, vac or [], known, EVENT % event if event else "")[0]

    def test_listed_event_is_known(self) -> None:
        """A listed session that stops at its event, and only there, is KNOWN."""
        self.assertEqual(self.verdict(STOP), "KNOWN")

    def test_anything_else_fails(self) -> None:
        """Another record, other counts, a further reason, a pass and an unlisted session are not excused."""
        elsewhere = [s.replace("846", "900") for s in STOP]
        self.assertEqual(self.verdict(elsewhere, (900, 8095, 8093)), "FAIL")
        self.assertEqual(self.verdict(STOP, (846, 8095, 8094)), "FAIL")
        self.assertEqual(self.verdict(STOP + ["card image: 3 bytes differ"]), "FAIL")
        self.assertEqual(self.verdict(["hard divergence at record 846 region g_Spyro"]), "FAIL")
        self.assertEqual(self.verdict([], ()), "FAIL")
        self.assertEqual(self.verdict(STOP, known=None), "FAIL")
        self.assertEqual(self.verdict(STOP, vac=["resident records"]), "VACUOUS")
        self.assertEqual(self.verdict([], (), None), "PASS")

    def test_later_error_is_not_known(self) -> None:
        """A second mismatch after the listed event, met by a run that kept going, is a FAIL."""
        log = EVENT % KNOWN + "psxtrace: gte event: record 1100 ops ref=5 op=5 hash\npsxtrace: gte: records=9 mismatches=2 events=2\n"
        self.assertEqual(soak_oracle_row.judge(STOP, [], KNOWN, log)[0], "FAIL")

    def test_lists(self) -> None:
        """Every row of both lists parses, names a session once, and is found by its level and seed."""
        for game in ("spyro-2", "spyro-3"):
            path = ROOT / "games" / game / "soak-known.txt"
            rows = [line.split() for line in path.read_text().splitlines() if line and not line.startswith("#")]
            self.assertTrue(rows, path)
            self.assertEqual(len({(r[0], r[1]) for r in rows}), len(rows), path)
            for r in rows:
                self.assertEqual(soak_oracle_row.known_event(path, r[0], r[1]), tuple(int(x) for x in r[2:]), r)


if __name__ == "__main__":
    unittest.main()
