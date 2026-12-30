#!/usr/bin/env python3
"""tests/harness/test_own_timing.py - tools/own_timing.py over made-up runs: what it stores, and that a red run says where it begins and in which regions."""
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import own_timing  # noqa: E402

ROWS = 2500
ENDED = "audio: feed: pushed=9 held=0 overflow=0 consumed=8 periods=1\nlog: said 0 error(s) and 1 warning(s)\nopenpete-exit: reason=frame-limit frames=2500 key=2508 key_kind=vbl ms=1 code=0\n"


class Digests(unittest.TestCase):
    """A run of 2,500 rows over two regions."""

    def setUp(self):
        """Write the run and store it."""
        held = tempfile.TemporaryDirectory()
        self.addCleanup(held.cleanup)
        self.dir = Path(held.name)
        self.log, self.file = self.dir / "program.csv", self.dir / "own-timing.txt"
        self.rows = [[str(i), str(i + 7), f"{i:x}", f"{i * 3:x}", f"{i * 5:x}"] for i in range(1, ROWS + 1)]
        self.head = ["frame", "vbl", "fnv1a64", "g_Spyro", "g_Pad"]
        self.lay()
        self.file.write_text("".join(f"{name} {value}\n" for name, value in own_timing.read_run(self.log).items()))

    def lay(self):
        """Write the rows as a run."""
        self.log.write_text("".join(",".join(row) + "\n" for row in [self.head, *self.rows]))

    def call(self, *args):
        """Run the command and return the exit code and what was said."""
        said = io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
            code = own_timing.main([str(a) for a in args])
        return code, said.getvalue()

    def asked(self, verb):
        """Write the rows as a run, judge it for `write`, ask for VERB, and return the exit code and what was said."""
        self.lay()
        if verb == "show":
            return self.call("show", self.log, self.file)
        self.judged()
        return self.call("write", self.dir, self.file, "the title waits one VBLANK longer")

    def judged(self, *given, code="0", log=ENDED, least=ROWS):
        """Judge the run that lies there, which owes VBLANK LEAST, was GIVEN more, printed LOG and ended with CODE; return the verdict of its row."""
        (self.dir / "program.code").write_text(code)
        (self.dir / "program.log").write_text(log)
        run = own_timing.oracle_rows.open_run({"spyro-2/own-timing": ["demo"]})
        self.addCleanup(shutil.rmtree, run, True)
        os.environ.update(ORACLE_RUN=str(run), ORACLE_ROW="spyro-2/own-timing")
        self.assertEqual(self.call("judge", self.dir, self.file, least, *given)[0], 0)
        return own_timing.oracle_rows.told(run, "spyro-2/own-timing", "demo")

    def test_the_same_run(self):
        """The stored run passes, and writing it again changes nothing."""
        before = self.file.read_text()
        self.assertEqual(self.asked("show"), (0, "the run does what is stored\n"))
        self.assertEqual((self.asked("write")[0], self.file.read_text()), (0, before))

    def test_a_difference_says_where(self):
        """One hash of one row names its block and its region; a VBLANK count alone names no region."""
        self.rows[1500][4] = "0"
        code, said = self.asked("show")
        self.assertEqual((code, "1 of 3 blocks differ, from rows 1001 2000 on" in said, "1 regions differ: g_Pad\n" in said), (1, True, True), said)
        self.rows[1500][4], self.rows[2100][1] = f"{1501 * 5:x}", "9"
        code, said = self.asked("show")
        self.assertEqual((code, "from rows 2001 2500 on" in said, "0 regions differ: none" in said), (1, True, True), said)

    def test_another_length_or_table(self):
        """A run that ends early or late, and one without a region, are red."""
        whole = list(self.rows)
        for rows in (whole[:-1], whole[:1000], [*whole, [str(ROWS + 1), "9", "0", "0", "0"]]):
            self.rows = rows
            self.assertEqual(self.asked("show")[0], 1, len(rows))
        self.rows, self.head = [row[:4] for row in whole], self.head[:4]
        self.assertEqual(self.asked("show")[0], 1)
        self.assertIn("g_Pad", self.asked("show")[1])

    def test_no_whole_run(self):
        """A log with a row cut, missing or twice there is refused and stored by no `write`; so is a file with a broken line."""
        whole, before = list(self.rows), self.file.read_text()
        for rows in ([], whole[-1:], whole[1:], whole[:700] + whole[701:], whole[:700] + whole[699:], [*whole[:-1], whole[-1][:3]]):
            self.rows = rows
            self.assertEqual((self.asked("show")[0], self.asked("write")[0], self.file.read_text()), (2, 2, before))
        self.rows = whole
        for text in ("", before + "region g_Pad 0\n", before + "rows 1 2\n", before + "more\n"):
            self.file.write_text(text)
            self.assertEqual(self.asked("show")[0], 2, text[-20:])

    def test_what_may_be_stored(self):
        """`write` takes a whole run whose sole fault are the stored digests, as it was judged, with a sentence; it refuses any other for its reason and stores nothing."""
        cause, before = "the title waits one VBLANK longer", self.file.read_text()
        whole = [list(row) for row in self.rows]
        self.rows[1500][4] = "0"
        moved = [list(row) for row in self.rows]
        still = [[*row[:2], *(moved[999][2:] if 1000 <= n < 2000 else row[2:])] for n, row in enumerate(moved)]
        def refused(why, rows=moved, **k):
            """Judge ROWS and ask to store them: refused for WHY, and nothing stored."""
            self.rows = rows
            self.lay()
            verdict, said = self.judged(*k.pop("given", ()), **k), self.call("write", self.dir, self.file, cause)
            self.assertEqual((verdict[0], said[0], why in said[1], self.file.read_text()), ("FAIL", 2, True, before), (why, said))
        refused("ended with code 3", code="3")
        refused("wrote 1 error(s)", log=ENDED.replace("0 error", "1 error"))
        refused("not by itself", log=ENDED.replace("frame-limit", "fault"))
        refused("before the demo's last", least=ROWS + 100)
        refused("before the demo's last", rows=moved[:1700], least=ROWS)
        refused("stands still from row 1001 to 2000", rows=still)
        refused("it was given: --no-lod", given=("--no-lod",))
        self.rows = moved
        self.lay()
        self.assertEqual(self.judged()[0], "FAIL")
        good = (self.dir / "verdict.json").read_text()
        for name, text, why in (("verdict.json", "{}", "no verdict of a run"), ("verdict.json", good.replace("own-timing.txt", "another.txt"), "judged by"),
                                ("program.csv", self.log.read_text().replace("2500,", "2500,1", 1), "not the verdict of the run"), ("program.log", ENDED + "x", "not the verdict of the run")):
            kept = (self.dir / name).read_text()
            (self.dir / name).write_text(text)
            code, said = self.call("write", self.dir, self.file, cause)
            self.assertEqual((code, why in said, self.file.read_text()), (2, True, before), (name, said))
            (self.dir / name).write_text(kept)
        for no in ("", "because", "one line and\nanother line of it"):
            code, said = self.call("write", self.dir, self.file, no)
            self.assertEqual((code, "is no sentence" in said, self.file.read_text()), (2, True, before), said)
        self.assertEqual(self.call("write", self.dir, self.file, cause)[0], 0)
        self.assertIn(f"\ncause: {cause}\n", self.file.read_text())
        self.assertEqual(self.judged()[0], "PASS")
        self.rows = whole
        self.lay()
        self.assertEqual(self.judged()[0], "FAIL")
        self.assertEqual(json.loads((self.dir / "verdict.json").read_text())["found"], [])

    def test_the_stored_files(self):
        """Each game's file reaches the last VBLANK of the demo that its recipe names and holds a digest for each region of its manifest."""
        for game in ("spyro-1", "spyro-2", "spyro-3"):
            stored = own_timing.read_file(ROOT / f"games/{game}/manifest/own-timing.txt")
            recipe = (ROOT / f"games/{game}/oracle.conf").read_text()
            last = int(next(line for line in recipe.splitlines() if line.startswith("DEMO_VBLS=")).split("=")[1])
            blocks = [n.split() for n in stored if n.startswith("rows ")]
            self.assertEqual([int(b[1]) for b in blocks], [1, *(int(b[2]) + 1 for b in blocks[:-1])], game)
            self.assertGreaterEqual(int(stored[" ".join(blocks[-1])].split()[1]), last, game)
            self.assertEqual(sum(n.startswith("region ") for n in stored), (ROOT / f"games/{game}/manifest/gameplay_state_regions.toml").read_text().count("[[region"), game)


if __name__ == "__main__":
    unittest.main()
