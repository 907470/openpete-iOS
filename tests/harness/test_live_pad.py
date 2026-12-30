#!/usr/bin/env python3
"""tests/harness/test_live_pad.py - tests/harness/live_pad.py over made-up recordings: the right one passes, one with a single wrong byte at a single VBLANK does not, and one that shows nothing is VACUOUS."""
import contextlib
import io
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

    def judged(self, rows, applied=None, checks=5000, mismatches=0):
        """Return (exit code, what was said) of `check` for a recording of ROWS and the counts openpete logs."""
        with tempfile.TemporaryDirectory() as d:
            movie, log = Path(d) / "a.bk2", Path(d) / "a.log"
            text = "LogKey:#Disc Select|Open|#" + "".join(f"P1 {c}|" for c in COLUMNS) + "\n"
            for axes, buttons in rows:
                text += "|    1,..|" + "".join(f"{axes[a]:5}," for a in live_pad.AXES.values()) + "".join("x" if c in buttons else "." for c in COLUMNS[4:]) + "|\n"
            with zipfile.ZipFile(movie, "w") as z:
                z.writestr("Input Log.txt", f"[Input]\n{text}[/Input]\n")
            log.write_text(f"input: pad-stream: {len(live_pad.events()) if applied is None else applied} event(s) applied by vbl 9, 9 mid-VBL\n"
                           f"input-log: slot-0 staging: {checks} check(s), {mismatches} mismatch(es)\n")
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
        """Each of the DualShock's sixteen buttons is pressed alone, each axis reads both ends, and every control is let go between."""
        rows = live_pad.owed()
        self.assertEqual({b for _, buttons in rows for b in buttons}, set(COLUMNS[4:-1]))
        self.assertTrue(all(len(buttons) <= 1 for _, buttons in rows))
        for axis in live_pad.AXES.values():
            values = {axes[axis] for axes, _ in rows}
            self.assertTrue({0, 127, 128, 255} <= values and len(values) >= 28, (axis, sorted(values)))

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
                            (lambda made: [({n: min(v + 47, 255) for n, v in a.items()}, b) for a, b in made], "756 of 756 VBLANKs")):
            code, said = self.judged(self.run_of(change))
            self.assertEqual((code, why in said), (1, True), (why, said))

    def test_nothing_reached_the_game(self):
        """A stream the game read nothing of is red; one that never reached the pad, a recording that ends early and a pad buffer nobody compared are VACUOUS; a buffer that differs is red."""
        self.assertEqual(self.judged([REST] * 2000)[0], 1)
        for how in ({"applied": 0}, {"applied": 7}, {"checks": 0}):
            self.assertEqual(self.judged(self.run_of(), **how)[0], 2, how)
        self.assertEqual(self.judged(self.run_of()[:-40])[0], 2)
        self.assertEqual(self.judged(self.run_of(), mismatches=1)[0], 1)


if __name__ == "__main__":
    unittest.main()
