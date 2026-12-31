#!/usr/bin/env python3
"""Tests for the path conversion fence (fs_path_guard.py).

Each case is one source in a scratch repository with a compile database.
Refused: a narrow pointer, buffer or std::string made a path explicitly, as
an implicit argument, by operator/ or by assignment, and a literal outside
ASCII. Passed: ASCII literals, op_fs_path, path copies and wide strings. A
tree with no path call exits 64. Without libclang the run exits 64.

Run: python3 scripts/fences/tests/test_fs_path_guard.py
(rumble-guard: no-launch, wslenv-guard: no-launch)
"""
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

FENCES = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, FENCES)

import fs_path_guard as g  # noqa: E402

HEAD = ("#include <filesystem>\n#include <string>\nnamespace fs = std::filesystem;\n"
        "fs::path op_fs_path(const std::string&);\nbool there(const fs::path& p);\n")
BAD = {
    "pointer": "fs::path f(const char* s) { return fs::path(s); }\n",
    "buffer": "fs::path f() { char b[64] = {}; return fs::path(b); }\n",
    "string": "fs::path f(const std::string& s) { fs::path p(s); return p; }\n",
    "implicit": "bool f(const std::string& s) { return there(s); }\n",
    "join": "fs::path f(const fs::path& d, const std::string& s) { return d / (s + \".bin\"); }\n",
    "append": "void f(fs::path& d, const char* s) { d /= s; }\n",
    "assign": "void f(fs::path& d, const std::string& s) { d = s; }\n",
    "literal": "fs::path f() { return fs::path(\"Vid\\xC3\\xA9o\"); }\n",
}
GOOD = {
    "literal": "fs::path f(const fs::path& d) { return d / \"disc.bin\"; }\n",
    "helper": "bool f(const char* s) { return there(op_fs_path(s)); }\n",
    "copy": "fs::path f(const fs::path& d) { fs::path p(d); return p.parent_path(); }\n",
    "wide": "fs::path f(const std::wstring& w) { return fs::path(w); }\n",
}


def run(body):
    """@brief Run the check over one planted source; return its exit code and output."""
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    with tempfile.TemporaryDirectory() as root:
        src = os.path.join(root, "core", "launcher", "a.cpp")
        os.makedirs(os.path.dirname(src))
        with open(src, "w") as f:
            f.write(HEAD + body)
        subprocess.run(["git", "init", "-q", root], check=True, env=env)
        db = os.path.join(root, "db.json")
        with open(db, "w") as f:
            json.dump([{"directory": root, "file": src, "command": "c++ -std=gnu++20 -c %s -o a.o" % src}], f)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = g.check(root, db)
        return rc, out.getvalue()


class FsPathGuard(unittest.TestCase):
    def test_refused(self):
        for name, body in BAD.items():
            with self.subTest(name):
                rc, out = run(body)
                self.assertEqual(rc, 66, out)
                self.assertIn("core/launcher/a.cpp:6:", out)

    def test_passed(self):
        for name, body in GOOD.items():
            with self.subTest(name):
                self.assertEqual(run(body)[0], 0)

    def test_vacuous(self):
        self.assertEqual(run("int f() { return 0; }\n")[0], 64)


if __name__ == "__main__":
    try:
        g.lib.libclang()
    except g.lib.Refusal as e:
        if not sys.argv[1:]:  # unittest refuses an option it does not know
            print("SKIP: %s" % e)
            sys.exit(64)
    unittest.main()
