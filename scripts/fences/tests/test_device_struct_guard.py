#!/usr/bin/env python3
"""Tests of device_struct_guard.py: one planted file beside the tree's own header."""
import pathlib
import sys
import unittest

FENCES = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(FENCES))
import device_struct_guard as guard  # noqa: E402

HEADER = (FENCES.parents[1] / guard.NR / "nr_device.h").read_text(encoding="utf-8")


def judge(text, exceptions=None, header=HEADER):
    """Return the refusals of one file x.c beside the header."""
    return guard.refusals({"x.c": text, "nr_device.h": header}, exceptions or {})


class DeviceStruct(unittest.TestCase):
    def test_accepted(self):
        self.assertEqual(judge('#include "nr_device.h"\nint w = s_nr.win_w; /* s_nr.kod */ char *s = "s_nr.kod";'), [])

    def test_refused(self):
        for line in ("x = s_nr.kod;", "#define K s_nr . kod", "g(&s_nr);", "extern nr_device s_nr;", "void g(nr_device *d);"):
            self.assertTrue(judge("\n" + line)[0].startswith("x.c:2: "), line)

    def test_exception(self):
        self.assertEqual(judge("s_nr.kod;", {"x.c": {"kod": "why"}}), [])
        self.assertEqual(len(judge("s_nr.kod;", {"y.c": {"kod": "why"}})), 2)

    def test_group(self):
        for old, new in (("unsigned char shared_full", "int kod2; unsigned char shared_full"), ("bool          headless;", "")):
            self.assertIn(old, HEADER)
            self.assertEqual(len(judge("", header=HEADER.replace(old, new))), 1)


if __name__ == "__main__":
    unittest.main()
