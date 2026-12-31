#!/usr/bin/env python3
"""tests/harness/test_getlocp_check.py - tools/getlocp_check.py over made-up streams: which heads pass, and that no answer is left out."""
import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import getlocp_check  # noqa: E402

START, ANSWERS = 90000, 60


def head(leaves, vbl):
    """Where a head stands at VBL that left START at LEAVES."""
    return START + max(0, int(getlocp_check.RATE * (vbl - leaves)))


def judged(reference, own, fault=lambda i, lba: lba, spoken=ANSWERS, asked=0, seek=0):
    """Return the exit code and the verdict line over one stream whose heads leave at REFERENCE and OWN.

    FAULT changes openpete's position at an answer, SPOKEN is how many answers its log holds, ASKED how many VBLANKs later it asks,
    SEEK how many LBA a VBLANK the reference's head comes nearer to START before it reads there."""
    msf = lambda lba: " ".join(f"{n // 10}{n % 10}" for n in ((lba + 150) // 4500, (lba + 150) // 75 % 60, (lba + 150) % 75))
    rows = [f"C 0 0 0 0x1 0x02 3 {msf(START)}", "C 1 0 0 0x1 0x1B 0"]
    log = []
    for i in range(ANSWERS):
        lba = head(reference, i) - max(0, reference - i) * seek
        rows += [f"C {i + 2} {i} {i} 0x1 0x11 0", f"I {i} {i} {i} 3 8 01 01 00 00 00 {msf(lba)}"]
        if i < spoken:
            log.append(f"[getlocp-ab] vbl={i + asked} anchor={START}@7 model={fault(i, head(own, i + asked))} ref={lba} diff=+0")
    with tempfile.TemporaryDirectory() as d:
        cdirq, said = Path(d) / "cdirq", Path(d) / "log"
        cdirq.write_text("\n".join(rows) + "\n")
        said.write_text("\n".join(log) + "\n")
        out = io.StringIO()
        with mock.patch.object(sys, "argv", ["x", str(cdirq), str(said), "--records", str(ANSWERS), "--min-runs", "1"]), contextlib.redirect_stdout(out):
            code = getlocp_check.main()
    return code, out.getvalue().splitlines()[-1]


class Heads(unittest.TestCase):
    """A stream asked for its position at every VBLANK."""

    SEEKS = ((20, 10), (15, 15), (10, 20))

    def test_the_seek_may_take_another_time(self):
        """A head that arrives sooner, with or after the reference passes, asked at the same VBLANKs or later, and every answer is compared."""
        for reference, own in self.SEEKS:
            for asked in (0, 17):
                code, line = judged(reference, own, asked=asked)
                self.assertEqual((code, f"answers={ANSWERS} of={ANSWERS}" in line), (0, True), (reference, own, asked, line))

    def test_faults(self):
        """A head that stays, falls back, stands once, leaves late or runs at another rate is red, whichever arrives first."""
        faults = {
            "stays at the start": lambda i, lba: START, "falls back after 30": lambda i, lba: lba if i < 30 else START,
            "stands once": lambda i, lba: START if i == 40 else lba, "leaves late": lambda i, lba: START if i < 25 else lba,
            "runs slower": lambda i, lba: START + (lba - START) * 9 // 10,
        }
        for name, fault in faults.items():
            for reference, own in self.SEEKS:
                code, line = judged(reference, own, fault)
                self.assertEqual((code, "verdict=FAIL" in line), (2, True), (name, reference, own, line))

    def test_a_reference_that_answers_on_its_way(self):
        """Positions the reference gives during its seek, far before START, are no distance of the run; a head that then stays or runs off is still red."""
        for reference, own in self.SEEKS:
            self.assertEqual(judged(reference, own, seek=2500)[0], 0, (reference, own))
            for fault in (lambda i, lba: START, lambda i, lba: lba + 9 * (i > 40), lambda i, lba: START + (lba - START) * 9 // 10):
                self.assertEqual(judged(reference, own, fault, seek=2500)[0], 2, (reference, own))

    def test_an_answer_that_is_not_there(self):
        """A log that stops one answer early is red."""
        code, line = judged(10, 20, spoken=ANSWERS - 1)
        self.assertEqual((code, "not_replayed=1" in line), (2, True), line)


if __name__ == "__main__":
    unittest.main()
