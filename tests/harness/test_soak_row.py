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
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import soak_oracle_row  # noqa: E402  (the path is set above)
import soak_session  # noqa: E402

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


class Sessions(unittest.TestCase):
    """The committed inputs of the recorded sessions: games/<game>/bk2/soak/."""

    HEADER = ["MovieVersion BizHawk v2.0", "Author openpete", "emuVersion openpete-bk2-record", "Platform PSX", "Core Octoshock", "rerecordCount 0",
              "OpenpeteFeedKey consume"]

    def test_every_row_has_its_movie(self) -> None:
        """Each row names a movie and each movie a row; what a row says of the card and of the end can be read."""
        for game in soak_session.GAMES:
            rows = soak_session.sessions(game)
            self.assertTrue(rows, game)
            self.assertEqual(sorted(rows), sorted(p.stem for p in (ROOT / f"games/{game}/bk2/soak").glob("*.bk2")), game)
            for row in rows.values():
                self.assertRegex(" ".join((row.seed, row.foreign, row.moved, row.ends)), r"^\d+ (-|[1-9]\d?(,before)?) (-|\d+) (-|\d+)$", row.name)
                self.assertTrue(row.name.startswith(f"{row.level}-s{row.seed}"), row.name)
                self.assertTrue(1000 < soak_session.ends(row) < row.records or row.ends == "-", row.name)

    def test_a_movie_holds_input_alone(self) -> None:
        """A movie is the header our recorder writes, numbers and pad rows: no path, no name, nothing of a disc."""
        for movie in ROOT.glob("games/*/bk2/soak/*.bk2"):
            with zipfile.ZipFile(movie) as z:
                self.assertEqual((sorted(z.namelist()), z.comment), (["Header.txt", "Input Groups.txt", "Input Log.txt"], b""), movie)
                text = {name: z.read(name).decode("ascii") for name in z.namelist()}
            header = [line for line in text["Header.txt"].splitlines() if line not in ("", "LoadDelay 66")]
            self.assertEqual(header, self.HEADER, movie)
            self.assertRegex(text["Input Groups.txt"], r"\A(\d+\n)+\Z", movie)
            first, key, *rows, last = text["Input Log.txt"].splitlines()
            self.assertEqual((first, key.startswith("LogKey:#Disc Select|"), last), ("[Input]", True, "[/Input]"), movie)
            self.assertEqual([r for r in rows if not re.fullmatch(r"\|( *\d+,)+[.A-Za-z]+\|( *\d+,)+[.A-Za-z]+\|", r)], [], movie)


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
        """A session with nothing wrong of its own is what the gate's verdict file says; another log, other level rows (which leave nothing counted) and a stop elsewhere are not passed."""
        import argparse
        import contextlib
        import io
        import unittest.mock as mock
        rows = "".join(f"{n} 0 1 1 1\n" for n in range(3))
        log = ("clock: vblpos delivered=5\nspuq charged=5\nspureg charged=5\npsxtrace: summary: records=3\n"
               f"soak-level-rows: wrote 3 rows, digest {soak_oracle_row.fnv(rows.encode())}\n"
               "psxtrace: verifier end: clean (hard_failed=0\nopenpete-exit: reason=psxtrace-eof\n")
        clean = {"schema": 4, "verdict": "PASS", "exit": 0, "ran": ["records"], "owed": ["records"], "findings": []}
        lost = {**clean, "verdict": "FAIL", "exit": 2, "findings": [{"level": "FAIL", "check": "records", "kind": "", "text": "lost"}]}
        with tempfile.TemporaryDirectory() as scratch:
            session = Path(scratch)
            (session / "check").mkdir()
            for name, text in (("check/verify.log", log), ("check/check.out", log + "[psx-oracle] card image: identical\n"), ("capture.log", LINE % "ref"),
                               ("trace.bin.loads", ""), ("trace.bin.card1.mcd", "card"), ("fixture.mcr", "card"),
                               ("check/level.rows", rows)):
                (session / name).write_text(text)
            args = argparse.Namespace(game="spyro-2", dir=scratch, level_name="x", level=1, seed="0", frames=3, attract="none", repo=".",
                                      min_resident=1, known=False, gate_exit=0)
            stop = log.replace("clean (hard_failed=0", "failed (hard_failed=1").replace("reason=psxtrace-eof", "reason=psxtrace-divergence")
            for result, text, level, code in ((clean, log, rows, 0), (lost, log, rows, 2), (clean, None, rows, 2), (clean, log, rows.replace("0 0 1", "0 0 2"), 3),
                                              (clean, stop + "hard fail: memory at frame=2 region=0 (x)\n", rows, 2), (clean, stop + "hard fail: memory at frame=7 region=0 (x)\n", rows, 2)):
                (session / "check/verify.log").write_text(text or log)
                (session / "check/level.rows").write_text(level)
                (session / "check/verdict.json").write_text(json.dumps({**result, "log": hashlib.sha256((text or "another").encode()).hexdigest()}))
                args.gate_exit = result["exit"]
                with mock.patch.multiple(soak_oracle_row, card_level=lambda *_: 1, pending_cut=lambda _: None, off_centre_rows=lambda _: 1,
                                         new_funcs=lambda *_: 0), mock.patch.object(argparse.ArgumentParser, "parse_args", return_value=args):
                    with contextlib.redirect_stdout(io.StringIO()) as printed:
                        self.assertEqual(soak_oracle_row.main(), code, result)
                self.assertEqual("level.rows is not the file the run wrote" in printed.getvalue(), level != rows, printed.getvalue())
                self.assertEqual("judged" in printed.getvalue(), text is None, printed.getvalue())


class AcrossLevels(unittest.TestCase):
    """The minimum of resident records, in the session's level and over every level it passes through."""

    ROWS = [(n, 0, word, 1, resident) for n, (word, resident) in enumerate([(0, 0)] * 5 + [(65, 1)] * 600 + [(50, 0)] * 9 + [(50, 1)] * 500)]

    def test_counts(self) -> None:
        """Each level's records are counted by themselves, none from the end on, and none that is not resident."""
        self.assertEqual(soak_oracle_row.residence(self.ROWS, 9999, 65), ({65: 600, 50: 500}, 600, 600, 5))
        self.assertEqual(soak_oracle_row.residence(self.ROWS, 615, 50), ({65: 600, 50: 1}, 1, 10, 614))

    def test_minimum(self) -> None:
        """Every level counts only for a session of the list, which must have been in its own as long as the list says."""
        few = soak_oracle_row.too_few
        self.assertIsNone(few({65: 600, 50: 500}, 65, 1000, 600))
        self.assertIn("600 resident records of level 65, the session's own, fewer than 601", few({65: 600, 50: 500}, 65, 1000, 601) or "")
        self.assertIn("600 resident records below the cut", few({65: 600, 50: 500}, 65, 1000, None) or "")
        self.assertIn("999 resident records in all levels", few({65: 600, 50: 399}, 65, 1000, 600) or "")
        self.assertIn("the session's own", few({50: 5000}, 65, 1000, 250) or "")
        self.assertIsNone(few({65: 1000}, 65, 1000, None))

    def test_the_list_is_these_six(self) -> None:
        """A seventh session, or another seed of one of the six, has to change this test."""
        self.assertEqual(sorted(soak_oracle_row.ACROSS_LEVELS), [
            ("spyro-2", "dragon_shores", 3), ("spyro-2", "metro_speedway", 1), ("spyro-2", "ocean_speedway", 0),
            ("spyro-3", "bamboo_terrace", 2), ("spyro-3", "desert_ruins", 1), ("spyro-3", "desert_ruins", 2)])
        self.assertGreaterEqual(min(soak_oracle_row.ACROSS_LEVELS.values()), 250)


class Verdicts(unittest.TestCase):
    """The verdict of a session with and without a list of its own."""

    def test_known_stands_for_pass_alone(self) -> None:
        """KNOWN replaces PASS; no reason against the run is excused by it."""
        judge = soak_oracle_row.judge
        self.assertEqual((judge([], [], False), judge([], [], True)), ("PASS", "KNOWN"))
        for known in (False, True):
            self.assertEqual(judge(["900 resident records"], [], known), "FAIL")
            self.assertEqual(judge(["900 resident records"], ["no command was hashed"], known), "VACUOUS")

    def test_level_rows_are_whole(self) -> None:
        """One row for each consumed record, in order: a doubled, missing, swapped, negative, broken or further one is wrong."""
        def of(text, consumed=4, said=None):
            """Return the rows of TEXT in a log that says it wrote SAID, or that very text."""
            said = text if said is None else said
            return soak_oracle_row.level_rows(text, consumed, f"soak-level-rows: wrote {sum(x[:1] != '#' for x in said.splitlines())} rows, digest {soak_oracle_row.fnv(said.encode())}\n")
        lines = [f"{n} 0 1 1 1" for n in range(4)]
        whole = "# head\n" + "\n".join(lines) + "\n"
        self.assertEqual(of(whole), ([[n, 0, 1, 1, 1] for n in range(4)], None))
        self.assertIsNotNone(of(whole, said=whole.replace("3 0 1 1 1", "3 0 1 1 0"))[1])
        self.assertIsNotNone(soak_oracle_row.level_rows(whole, 4, "")[1])
        for bad in (lines[:3], lines + ["4 0 1 1 1"], [lines[0]] * 4, [lines[1], lines[0], *lines[2:]], ["-1 0 1 1 1", *lines[1:]], [*lines[:3], "3 0 1 1"], [],
                    [*lines[:3], "3 -1 1 1 1"], [*lines[:3], "3 0 1 -9 1"], [*lines[:3], "3 0 1 1 2"], ["0 7 1 1 1", *lines[1:]]):
            self.assertIsNotNone(of("\n".join(bad))[1], bad)

    def test_the_log_is_the_judged_one(self) -> None:
        """The log beside the verdict is the one it was given on; another, none, or a verdict that names none is wrong."""
        with tempfile.TemporaryDirectory() as scratch:
            check = Path(scratch)
            self.assertIsNotNone(soak_oracle_row.judged_log(scratch))
            (check / "verify.log").write_bytes(b"a \xff log\n")
            for digest, right in ((hashlib.sha256(b"a \xff log\n").hexdigest(), True), ("0" * 64, False), (None, False)):
                (check / "verdict.json").write_text(json.dumps({"log": digest} if digest else {}))
                self.assertEqual(soak_oracle_row.judged_log(scratch) is None, right, digest)


if __name__ == "__main__":
    unittest.main()
