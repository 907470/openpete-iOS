#!/usr/bin/env python3
"""tests/harness/test_live_pad.py - tests/harness/live_pad.py over made-up recordings: the right one passes, one with a single wrong byte at a single VBLANK does not, and one that shows nothing is VACUOUS."""
import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import live_pad  # noqa: E402

COLUMNS = [*live_pad.AXES.values(), "Up", "Down", "Left", "Right", "Select", "Start", "Square", "Triangle", "Circle", "Cross", "L1", "R1", "L2", "R2", "L3", "R3", "MODE"]
REST = (dict.fromkeys(live_pad.AXES.values(), 127), set())


class LivePad(unittest.TestCase):
    """A run whose recording begins 100 VBLANKs before the stream and ends 20 after it."""

    def judged(self, rows, applied=None, checks=5000, mismatches=0, reset=0, held=0):
        """Return (exit code, what was said) of `check` for a recording of ROWS and the counts openpete logs."""
        with tempfile.TemporaryDirectory() as d:
            movie, log = Path(d) / "a.bk2", Path(d) / "a.log"
            text = "LogKey:#Disc Select|Open|#" + "".join(f"P1 {c}|" for c in COLUMNS) + "\n"
            for axes, buttons in rows:
                text += "|    1,..|" + "".join(f"{axes[a]:5}," for a in live_pad.AXES.values()) + "".join("x" if c in buttons else "." for c in COLUMNS[4:]) + "|\n"
            with zipfile.ZipFile(movie, "w") as z:
                z.writestr("Input Log.txt", f"[Input]\n{text}[/Input]\n")
            log.write_text(f"input: pad-stream: {len(live_pad.events()) if applied is None else applied} event(s) applied by vbl 9, 9 mid-VBL\n"
                           f"input-log: slot-0 staging: {checks} check(s), {mismatches} mismatch(es), {reset} buffer(s) the game reset, {held} held\n")
            with contextlib.redirect_stdout(io.StringIO()) as said:
                return live_pad.main(["check", str(movie), str(log)]), said.getvalue()

    def run_of(self, change=None):
        """Return the right recording, after CHANGE(the stream's rows)."""
        rows = [({**axes}, {*buttons}) for axes, buttons in live_pad.owed()]
        return [REST] * 100 + ((change(rows) if change else None) or rows) + [REST] * 20

    def test_the_right_bytes(self):
        """The bytes owed pass, wherever in the recording the stream begins."""
        self.assertEqual(self.judged(self.run_of())[0], 0)
        self.assertEqual(self.judged(self.run_of()[60:])[0], 0)

    def test_the_stream_uses_everything(self):
        """Each of the DualShock's sixteen buttons is pressed alone, each axis reads every byte there is, and every control is let go between."""
        rows = live_pad.owed()
        self.assertEqual({b for _, buttons in rows for b in buttons}, set(COLUMNS[4:-1]))
        self.assertTrue(all(len(buttons) <= 1 for _, buttons in rows))
        for axis in live_pad.AXES.values():
            values = {axes[axis] for axes, _ in rows}
            self.assertEqual(values, set(range(256)), axis)

    def test_one_wrong_byte(self):
        """One byte of one VBLANK, one press late, early, lost, on another button or beside another, and one axis for another are each red."""
        rows = live_pad.owed()
        press = next(i for i, (_, b) in enumerate(rows) if b == {"Circle"})
        off = next(i for i, (a, _) in enumerate(rows) if a["RStick Y"] == 255)
        def other(at, **k):
            """Return a change of the row AT: `axis` one more or less, or `buttons` in place of its own."""
            def change(made):
                """Change the row."""
                axes, buttons = made[at]
                if "axis" in k:
                    axes[k["axis"]] += -1 if axes[k["axis"]] else 1
                made[at] = (axes, k.get("buttons", buttons))
            return change
        for change, why in ((other(off, axis="RStick Y"), "RStick Y 254 for 255"), (other(5, axis="LStick X"), "LStick X 126 for 127"), (other(press, buttons=set()), "Circle not pressed"),
                            (other(press + 1, buttons={"Cross"}), "Circle not pressed, Cross pressed"), (other(press, buttons={"Circle", "L3"}), "L3 pressed"),
                            (other(press - 1, buttons={"Circle"}), "Circle pressed"), (other(press + live_pad.HOLD, buttons={"Circle"}), "Circle pressed"),
                            (lambda made: [({**a, "LStick X": a["LStick Y"], "LStick Y": a["LStick X"]}, b) for a, b in made], "LStick X 127 for 0"),
                            (lambda made: [({n: min(v + 47, 255) for n, v in a.items()}, b) for a, b in made], f"{len(rows)} of {len(rows)} VBLANKs")):
            code, said = self.judged(self.run_of(change))
            self.assertEqual((code, why in said), (1, True), (why, said))

    def test_nothing_reached_the_game(self):
        """A stream the game read nothing of is red; one that never reached the pad, a recording that ends early and a pad buffer nobody compared are VACUOUS; a buffer that differs is red."""
        self.assertEqual(self.judged([REST] * 2000)[0], 1)
        for how in ({"applied": 0}, {"applied": 7}, {"checks": 0}, {"checks": len(live_pad.owed()) + 99}):
            self.assertEqual(self.judged(self.run_of(), **how)[0], 2, how)
        self.assertEqual(self.judged(self.run_of()[:-40])[0], 2)
        for how in ("mismatches", "reset", "held"):
            self.assertEqual(self.judged(self.run_of(), **{how: 1})[0], 1, how)

    def test_a_list_of_legs(self):
        """check_rebind.sh plays each leg its list names, however they are set apart; one that names none it has, or that comes to none, is red."""
        script = Path(__file__).with_name("check_rebind.sh")
        lib = "pg_only() { return 0; }\npg_resolve() { PG_BIN=/bin/true PG_DISC=/dev/null PG_BK2_DIR=/none; }\nop_own_run() { return 0; }\n"
        with tempfile.TemporaryDirectory() as d:
            tree = Path(d)
            (tree / "tests/harness").mkdir(parents=True)
            (tree / "scripts/lib").mkdir(parents=True)
            (tree / "scripts/lib/game.sh").write_text(lib)
            (tree / "tests/harness/live_pad.py").write_text("")
            (tree / "tests/harness/check_rebind.sh").write_text(script.read_text().replace("[[ -f \"$PG_DISC\" ]]", "[[ -e \"$PG_DISC\" ]]"))
            for legs, ran in (("pad\tcancel", ["pad", "cancel"]), (" cancel\n", ["cancel"]), ("nothing", []), (" \t ", [])):
                run = subprocess.run(["bash", tree / "tests/harness/check_rebind.sh"], env={**os.environ, "REBIND_LEGS": legs, "REBIND_OUT": d}, text=True, capture_output=True)
                self.assertEqual((run.returncode != 0, [leg for leg in ("pad", "cancel", "capture") if f"[rebind] {leg}" in run.stdout]), (True, ran), (legs, run.stdout, run.stderr[-300:]))
                if "pad" in ran:   # no menu of the port may take the pad from the game, however slow the machine
                    self.assertIn('[keys.host]\nmenu = "Escape"\ndevui = "M"', (tree / "pad.toml").read_text())


if __name__ == "__main__":
    unittest.main()
