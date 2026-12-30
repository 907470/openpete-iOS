#!/usr/bin/env python3
"""test_soak_row.py - the recorded play sessions: their committed inputs, and
scripts/soak_oracle_row.py, which judges a session's run.

Run: python3 tests/harness/test_soak_row.py (exit 0 = every case passes).
"""
import contextlib
import hashlib
import io
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import soak_oracle_row  # noqa: E402  (the path is set above)
import soak_session  # noqa: E402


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
    """soak_oracle.sh check --all over a made-up list of sessions."""

    def calls(self, names, codes, *more):
        """Return (exit code, the sessions called) of a list of NAMES whose checks end with CODES."""
        with tempfile.TemporaryDirectory() as scratch:
            tree = Path(scratch)
            for sub in ("tests/harness", "games/spyro-2/bk2/soak", "scripts"):
                (tree / sub).mkdir(parents=True)
            for sub in ("lib", "bench"):
                (tree / "scripts" / sub).symlink_to(ROOT / "scripts" / sub)
            shutil.copy(ROOT / "scripts/soak_session.py", tree / "scripts")
            (tree / "games/spyro-2/bk2/soak/sessions.txt").write_text("# head\n" + "".join(f"{n} {n} 0 9 - - -\n" for n in names))
            # The loop calls $0 for each session: here a program that ends as told.
            session = tree / "tests/harness/session"
            session.write_text("#!/bin/sh\ncase \"$*\" in " + " ".join(f'*"--session {n}"*) exit {c} ;;' for n, c in zip(names, codes)) + " esac\n")
            session.chmod(0o755)
            run = subprocess.run(["bash", "-c", f'source "{ROOT}/tests/harness/soak_oracle.sh"', str(session), "check", "--game", "spyro-2", "--all", *more],
                                 cwd=tree, capture_output=True, text=True)
            return run.returncode, re.findall(r"spyro-2 (\w+): check rc=", run.stdout)

    def test_no_code_of_a_session_is_lost(self) -> None:
        """The exit is green only when every session's is 0, whatever way one of them ended."""
        for codes in ((0, 0), (0, 1), (2, 0), (3, 0), (0, 64), (4, 0), (0, 5), (75, 0), (0, 127), (137, 0)):
            code, called = self.calls(("one", "two"), codes)
            self.assertEqual((code == 0, called), (codes == (0, 0), ["one", "two"]), codes)

    def test_the_parts_are_the_list(self) -> None:
        """--part I/N takes every N-th session from the I-th on: together each session once."""
        names = ("a", "b", "c", "d", "e")
        self.assertEqual([self.calls(names, (0,) * 5, "--part", f"{n}/3")[1] for n in (1, 2, 3)], [["a", "d"], ["b", "e"], ["c"]])

    def test_an_empty_list_is_no_pass(self) -> None:
        """A list without a session is red."""
        self.assertNotEqual(self.calls((), ())[0], 0)


class Session(unittest.TestCase):
    """The whole row of a made-up session."""

    ROWS = "".join(f"{n} 0 1 1 1\n" for n in range(3))
    PASS = {"schema": 4, "verdict": "PASS", "exit": 0, "ran": ["records"], "owed": ["records"], "findings": []}

    def judged(self, result, rows=ROWS, records=3, compared=3, log=None, level=1):
        """Return (exit code, printed row) of a run of three records whose gate said RESULT, with ROWS in its file; LOG stands in for the log that was judged."""
        text = (f"soak-level-rows: wrote 3 rows, digest {soak_oracle_row.fnv(self.ROWS.encode())}\n" "psxtrace: summary: records=3\n")
        with tempfile.TemporaryDirectory() as scratch:
            for name, said in (("verify.log", text), ("level.rows", rows), ("card.mcd", "card"),
                               ("verdict.json", json.dumps({**result, "log": hashlib.sha256((log or text).encode()).hexdigest()}))):
                (Path(scratch) / name).write_text(said)
            argv = ["x", "--game", "spyro-2", "--session", "x-s0", "--level", "1", "--dir", scratch, "--card", f"{scratch}/card.mcd", "--movie", "none",
                    "--records", str(records), "--compared", str(compared), "--min-resident", "3", "--gate-exit", str(result["exit"])]
            with unittest.mock.patch.multiple(soak_oracle_row, card_level=lambda *_: level, off_centre_rows=lambda _: 1), \
                    unittest.mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(io.StringIO()) as printed:
                return soak_oracle_row.main(), printed.getvalue()

    def test_the_gates_findings_decide(self) -> None:
        """A session with nothing wrong of its own is what the gate's verdict file says."""
        lost = {**self.PASS, "verdict": "FAIL", "exit": 2, "findings": [{"level": "FAIL", "check": "records", "kind": "", "text": "lost"}]}
        self.assertEqual(self.judged(self.PASS)[0], 0)
        code, printed = self.judged(lost)
        self.assertEqual((code, "gate: lost" in printed), (2, True), printed)

    def test_the_files_are_the_runs(self) -> None:
        """Another log, other level rows, and another level on the card are red."""
        for more, said in (({"log": "another"}, "is not the log the gate judged"), ({"rows": self.ROWS.replace("0 0 1", "0 0 2")}, "level.rows is not the file the run wrote"),
                           ({"level": 7}, "the card's level byte is 7, not 1")):
            code, printed = self.judged(self.PASS, **more)
            self.assertEqual((code in (2, 3), said in printed), (True, True), printed)

    def test_where_a_comparison_ends(self) -> None:
        """A session that ends before its recording owes TRUNCATED and exactly its records; a whole one owes PASS."""
        cut = {**self.PASS, "verdict": "TRUNCATED", "exit": 4}
        self.assertEqual(self.judged(cut, records=5)[0], 0)
        for result, records, compared, said in ((cut, 3, 3, "PASS is owed"), (self.PASS, 5, 3, "TRUNCATED is owed"), (cut, 9, 4, "compared 3 records, not 4"),
                                                (cut, 9, 2, "compared 3 records, not 2"), (self.PASS, 4, 4, "compared 3 records, not 4")):
            code, printed = self.judged(result, records=records, compared=compared)
            self.assertEqual((code, said in printed), (2, True), printed)


class AcrossLevels(unittest.TestCase):
    """The minimum of resident records, in the session's level and over every level it passes through."""

    ROWS = [(n, 0, word, 1, resident) for n, (word, resident) in enumerate([(0, 0)] * 5 + [(65, 1)] * 600 + [(50, 0)] * 9 + [(50, 1)] * 500)]

    def test_counts(self) -> None:
        """Each level's records are counted by themselves, and none that is not resident."""
        self.assertEqual(soak_oracle_row.residence(self.ROWS, 65), ({65: 600, 50: 500}, 600, 600, 5))
        self.assertEqual(soak_oracle_row.residence(self.ROWS[:615], 50), ({65: 600, 50: 1}, 1, 10, 614))

    def test_minimum(self) -> None:
        """Every level counts only for a session of the list, which must have been in its own as long as the list says."""
        few = soak_oracle_row.too_few
        self.assertIsNone(few({65: 600, 50: 500}, 65, 1000, 600))
        self.assertIn("600 resident records of level 65, the session's own, fewer than 601", few({65: 600, 50: 500}, 65, 1000, 601) or "")
        self.assertIn("600 resident records, fewer than 1000", few({65: 600, 50: 500}, 65, 1000, None) or "")
        self.assertIn("999 resident records in all levels", few({65: 600, 50: 399}, 65, 1000, 600) or "")
        self.assertIn("the session's own", few({50: 5000}, 65, 1000, 250) or "")
        self.assertIsNone(few({65: 1000}, 65, 1000, None))

    def test_the_list_is_these_seven(self) -> None:
        """Another session has to change this test; each stands in a list, and none is excused from its own level."""
        self.assertEqual(sorted(soak_oracle_row.ACROSS_LEVELS), ["bamboo_terrace-s2", "desert_ruins-s1", "desert_ruins-s2", "dragon_shores-s3", "metro_speedway-s1",
                                                                 "ocean_speedway-s0", "ocean_speedway-s12-longer"])
        self.assertLessEqual(soak_oracle_row.ACROSS_LEVELS.keys(), {name for game in soak_session.GAMES for name in soak_session.sessions(game)})
        self.assertGreaterEqual(min(soak_oracle_row.ACROSS_LEVELS.values()), 250)


class Verdicts(unittest.TestCase):
    """What a session's row reads of its run."""

    def test_vacuous_goes_first(self) -> None:
        """A run that engaged nothing is VACUOUS whatever else is wrong with it."""
        judge = soak_oracle_row.judge
        self.assertEqual((judge([], []), judge(["few"], []), judge(["few"], ["none"])), ("PASS", "FAIL", "VACUOUS"))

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
