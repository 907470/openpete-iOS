#!/usr/bin/env python3
"""Tests of extract_ring.py over ring sources written here: the ring may be divided over several files.

Planted faults, each refused: a listed function in no source, a function left
in one file and copied to another, a function defined twice in one file, a
declaration missing or in two files.
"""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import extract_ring as er  # noqa: E402

DECLS = ["enum { SS_FREE, SS_PRESENTED };\n", "#define NR_RESIZE_IMMEDIATE_GRACE_NS 1\n",
         "#define NR_RESIZE_SETTLE_NS 2\n", "typedef struct {\n    int pending_w;\n} nr_resize;\n"]
PT = ("enum { LAT_WINDOW = 4 };\n" + "".join("static struct { int v; } %s;\n" % n for n in er.PT_STATE))


def definition(name):
    """Return a definition of a function, its name in the body."""
    return "static int %s(int a)\n{\n    return a; /* %s */\n}\n" % (name, name)


class ExtractRing(unittest.TestCase):
    """Each case writes the sources, runs the script and reads its two outputs."""

    def setUp(self):
        """Make the directory the case writes in."""
        tmp = tempfile.TemporaryDirectory(prefix="extract-ring-")
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name

    def run_on(self, *texts):
        """Run the script over ring sources with these texts. -> (exit status, stderr, ring text)."""
        paths = []
        for i, text in enumerate(texts):
            paths.append(self.put("src%d.c" % i, text))
        ring = os.path.join(self.dir, "ring.c")
        r = subprocess.run([sys.executable, os.path.join(HERE, "extract_ring.py")] + paths
                           + [self.put("pt.c", PT), ring, os.path.join(self.dir, "st.h")],
                           capture_output=True, text=True)
        text = ""
        if os.path.exists(ring):
            with open(ring, encoding="utf-8") as f:
                text = f.read()
        return r.returncode, r.stderr, text

    def put(self, name, text):
        """Write a file. -> its path."""
        path = os.path.join(self.dir, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path

    def test_one_file(self):
        """Every function in one file is copied in the listed order."""
        rc, err, ring = self.run_on("".join(DECLS + [definition(n) for n in er.RING_FUNCTIONS]))
        self.assertEqual(rc, 0, err)
        at = [ring.index("/* %s */" % n) for n in er.RING_FUNCTIONS]
        self.assertEqual(at, sorted(at))

    def test_divided_over_two_files(self):
        """A function is taken from the file that holds it, and its #line names that file and line."""
        a, b = er.RING_FUNCTIONS[:5], er.RING_FUNCTIONS[5:]
        rc, err, ring = self.run_on("".join(definition(n) for n in a) + DECLS[0],
                                    "".join(DECLS[1:]) + "".join(definition(n) for n in b))
        self.assertEqual(rc, 0, err)
        self.assertIn('#line 1 "%s/src0.c"\nstatic int %s' % (self.dir, a[0]), ring)
        self.assertIn('#line 6 "%s/src1.c"\nstatic int %s' % (self.dir, b[0]), ring)

    def test_missing_function(self):
        """A listed function no source defines is refused by name."""
        rc, err, _ = self.run_on("".join(DECLS), "".join(definition(n) for n in er.RING_FUNCTIONS[1:]))
        self.assertEqual(rc, 1)
        self.assertIn("%s not defined in any of" % er.RING_FUNCTIONS[0], err)

    def test_function_in_two_files(self):
        """A function copied to a second file and left in the first is refused, naming both."""
        rc, err, _ = self.run_on("".join(DECLS + [definition(n) for n in er.RING_FUNCTIONS]),
                                 definition(er.RING_FUNCTIONS[3]))
        self.assertEqual(rc, 1)
        self.assertIn("%s defined in" % er.RING_FUNCTIONS[3], err)
        self.assertIn("src0.c and", err)

    def test_function_twice_in_one_file(self):
        """Two definitions in one file are refused."""
        rc, err, _ = self.run_on("".join(DECLS + [definition(n) for n in er.RING_FUNCTIONS])
                                 + definition(er.RING_FUNCTIONS[0]))
        self.assertEqual(rc, 1)
        self.assertIn("defined 2 times", err)

    def test_declarations(self):
        """A declaration in no file, or in two, is refused."""
        funcs = "".join(definition(n) for n in er.RING_FUNCTIONS)
        for texts, n in ((("".join(DECLS[1:]) + funcs,), 0), (("".join(DECLS) + funcs, DECLS[0]), 2)):
            rc, err, _ = self.run_on(*texts)
            self.assertEqual(rc, 1)
            self.assertIn("matched %d times" % n, err)


if __name__ == "__main__":
    unittest.main()
