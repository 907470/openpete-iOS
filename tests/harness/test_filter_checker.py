#!/usr/bin/env python3
"""test_filter_checker.py - tools/gen_filter_checker.py: what makes another
checker of texture filters, and what does not.

Each case edits a copy of core/ and of a small stand-in for glslang. A rule
of the checker, the header that a filter is compiled against, a limit, a file
that the checker newly includes and a source of glslang make another hash; a
file that the checker does not reach makes none. The depfile names every file
that is in the hash, since the build runs the script again for those alone.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(REPO, "tools", "gen_filter_checker.py")


class Checker(unittest.TestCase):
    """The hash over a copy of the sources."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)
        self.root, self.glslang = os.path.join(self.dir, "a tree"), os.path.join(self.dir, "glslang")
        for d in ("mods", "include", "host"):
            shutil.copytree(os.path.join(REPO, "core", d), os.path.join(self.root, "core", d),
                            ignore=shutil.ignore_patterns("sdk"))
        for d in ("glslang", "SPIRV"):
            os.makedirs(os.path.join(self.glslang, d))
            self.write(os.path.join(self.glslang, d, "a.cpp"), "int a;\n")
        self.first = self.hash()

    def write(self, path, text):
        """Write a file."""
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)

    def hash(self, *more):
        """The tool's hash."""
        return subprocess.run([sys.executable, TOOL, "--root", self.root, "--glslang", self.glslang, *more],
                              capture_output=True, text=True, check=True).stdout.strip()

    def edit(self, rel, old, new):
        """Replace a text that has to be there."""
        path = os.path.join(self.root, "core", rel)
        with open(path, encoding="utf-8") as f:
            text = f.read()
        self.assertIn(old, text, rel)
        self.write(path, text.replace(old, new, 1))

    def test_same(self):
        """The same sources in the repository, by another path, have the same hash."""
        self.assertRegex(self.first, r"^[0-9a-f]{64}$")
        self.assertEqual(self.first, subprocess.run([sys.executable, TOOL, "--glslang", self.glslang],
                                                    capture_output=True, text=True, check=True).stdout.strip())

    def test_changes(self):
        """Each change makes a hash that none before it had."""
        seen = {self.first}
        for rel, old, new in (
                ("mods/mod_filter_text.c", "\"fwidth\"", "\"fwidthX\""),
                ("mods/mod_filter_source.c", "struct OpTexel { uint key; bool on; ", "struct OpTexel { uint key; bool on; bool more; "),
                ("mods/mod_spv_filter.h", "RUN_MAX", "RUN_MAX /* */"),
                ("mods/mod_filter_edit.c", ".length()-1", ".length()-2"),
                ("mods/mod_glsl.c", "GLSLANG_TARGET_SPV_1_0", "GLSLANG_TARGET_SPV_1_3"),
                ("mods/mod_filter_result.c", "#define HEX 64", "#define HEX 65")):
            self.edit(rel, old, new)
            now = self.hash()
            self.assertNotIn(now, seen, rel)
            seen.add(now)
        self.write(os.path.join(self.glslang, "SPIRV", "a.cpp"), "int b;\n")
        self.assertNotIn(self.hash(), seen, "glslang")

    def test_new_part(self):
        """A file joins the hash with its first include, and the .c beside a header with it."""
        self.write(os.path.join(self.root, "core/mods/mod_filter_new.c"), "int x;\n")
        self.assertEqual(self.hash(), self.first)
        self.write(os.path.join(self.root, "core/mods/mod_filter_new.h"), "int f(void);\n")
        self.edit("mods/mod_filter_edit.c", "#include", "#include \"mod_filter_new.h\"\n#include")
        joined = self.hash()
        self.write(os.path.join(self.root, "core/mods/mod_filter_new.c"), "int y;\n")
        self.assertNotIn(self.hash(), (joined, self.first))

    def test_elsewhere(self):
        """A file that the checker does not reach changes nothing."""
        self.edit("mods/mod_loader.c", "#include", "/* a remark */\n#include")
        self.assertEqual(self.hash(), self.first)

    def test_files(self):
        """The C file holds the hash, and the depfile names every source in it."""
        out = os.path.join(self.dir, "out.c")
        self.hash("--out", out, "--depfile", out + ".d")
        with open(out, encoding="utf-8") as f:
            self.assertIn(f'return "{self.first}";', f.read())
        with open(out + ".d", encoding="utf-8") as f:
            deps = f.read().replace("\\ ", " ")
        for rel in ("mods/mod_filter_source.c", "mods/mod_spv_filter.c", "mods/mod_filter_words.h", "host/sha256.c"):
            self.assertIn(os.path.join(self.root, "core", rel), deps)
        self.assertIn(os.path.join(self.glslang, "glslang", "a.cpp"), deps)
        self.assertNotIn("mod_loader.c", deps)


if __name__ == "__main__":
    unittest.main()
