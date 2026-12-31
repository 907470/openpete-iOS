#!/usr/bin/env python3
"""Tests of clock_guard.py on trees written here.

Planted faults, each refused: a wall-clock read in native_render.c and in a
producer the games share, an address bound that leaves a mod's memory out, a
guarded file that is gone. The marker and a comment
pass.

(rumble-guard: no-launch, wslenv-guard: no-launch)
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import clock_guard as cg  # noqa: E402

READ = "double a(void) { return (double)op_now(); }\n"
MARKED = "double a(void) { return (double)op_now(); }   /* clock-guard: wall: a span for the log */\n"


class ClockGuard(unittest.TestCase):
    """Every guarded file stands in the tree, clean; each case adds to it."""

    def setUp(self):
        """Write one clean file per guarded glob."""
        tmp = tempfile.TemporaryDirectory(prefix="clock-guard-")
        self.addCleanup(tmp.cleanup)
        self.root = tmp.name
        for pat in cg.GUARDED:
            self.put(pat.replace("*", "x"), "int x;\n")

    def put(self, rel, text):
        """Write a file of the tree."""
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)

    def run_guard(self):
        """@return (exit status, what it printed)"""
        err = io.StringIO()
        with mock.patch.object(sys, "argv", ["clock_guard.py", self.root]), contextlib.redirect_stderr(err):
            return cg.main(), err.getvalue()

    def refused(self, code, words):
        """Assert the exit status and the words of the report."""
        rc, err = self.run_guard()
        self.assertEqual(rc, code, err)
        self.assertIn(words, err)

    def test_clean(self):
        """The guarded files pass, a marked and a commented read included."""
        self.put("games/common/renderer/x.c", MARKED + "/* op_now() */\n")
        self.assertEqual(self.run_guard(), (0, ""))

    def test_read_in_the_renderer(self):
        """A read is refused at its line."""
        self.put("core/renderer/native_render.c", "int a;\n" + READ)
        self.refused(66, "core/renderer/native_render.c:2")

    def test_read_in_a_common_producer(self):
        """The producers the games share are guarded as each game's own are."""
        self.put("games/common/renderer/x.c", READ)
        self.refused(66, "games/common/renderer/x.c:1")

    def test_address_bound(self):
        """The end of the RAM mirrors is no bound of a guest pointer, in either form."""
        self.put("games/common/renderer/x.c", "/* 0x80800000 */\nint f(unsigned a) { return a < 0x80800000u; }\n")
        self.refused(66, "games/common/renderer/x.c:2")
        self.put("games/common/renderer/x.c", "int f(unsigned a) { return (a & 0x7FFFFFFFu) < 0x00800000u; }\n")
        self.refused(66, "games/common/renderer/x.c:1")

    def test_guarded_file_gone(self):
        """A listed file that is gone is refused."""
        os.unlink(os.path.join(self.root, "core/renderer/native_render.c"))
        self.refused(67, "core/renderer/native_render.c")


if __name__ == "__main__":
    unittest.main()
