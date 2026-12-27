#!/usr/bin/env python3
"""Tests of compare_objects.py: small commits, compiled and compared.

HONEST moves must be equal. Each FAULTS row must differ, and its first fault must be of the kind it names. A row's
code stands in core/s.c, the file code leaves, and core/d.c, the file it goes to; a file named on one side alone comes
or goes with the commit. The exit codes of what is not compiled follow. Exit 64 = no clang.
"""
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import compare_objects as co  # noqa: E402
import move_code as mc  # noqa: E402

MINGW = shutil.which("x86_64-w64-mingw32-gcc-posix") or shutil.which("x86_64-w64-mingw32-gcc")
ID = ("-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "core.hooksPath=/dev/null")
COUNTER = "static inline int next(void){ static int n; return ++n; }"
NEXT = '#include "next.h"\n'
START = "extern int v; __attribute__((constructor)) static void c%d(void){ v = %d; } "

HONEST = {
    "an exported function, its static and its string": (
        {"s.c": 'static int n; static int f(int a){ static int k; k += a; n += k; return "odd\\teven"[n & 7]; }\n'
                "int g(void){ return f(2) + n; }"},
        {"s.c": "extern int n; int f_of(int a); int g(void){ return f_of(2) + n; }",
         "d.c": 'int n; int f_of(int a){ static int k; k += a; n += k; return "odd\\teven"[n & 7]; }'},
        {"f": "f_of", "n": "n"}),
    "two tentative definitions made one": (
        {"s.c": "static int v; static int v; int f(void){ return v; }"},
        {"s.c": "extern int v; int f(void){ return v; }", "d.c": "int v;"}, {"v": "v"}),
    "a macro of an old header that nobody names": (
        {"s.c": "int f(void){ return 3; }", "a.h": "#define N 3 /* a */\n/* M */\n#define M(X) X(\"s.c\")"},
        {"s.c": "", "d.c": "int f(void){ return 3; }", "a.h": "#define N 3\n/* M */\n#define M(X) X(\"d.c\")"}, {}),
    "a local that shadows a static of either file": (
        {"s.c": "static int u = 1; int k(void){ return u; } int f(void){ int u = 7; return u; }",
         "d.c": "static int u = 2; int h(void){ return u; }"},
        {"s.c": "static int u = 1; int k(void){ return u; }",
         "d.c": "static int u = 2; int h(void){ return u; } int f(void){ int u = 7; return u; }"}, {}),
}

FAULTS = {
    "a constant with another value in the new file": ("code", {
        "s.c": "#define N 3\nint f(void){ return N; }", "d.c": "#define N 7\nint d;"}, {
        "s.c": "#define N 3\n", "d.c": "#define N 7\nint d; int f(void){ return N; }"}, {}),
    "a static of the same name in the new file": ("state", {
        "s.c": "static int n; int f(void){ return ++n; } int g(void){ return ++n; }",
        "d.c": "static int n; int h(void){ return ++n; }"}, {
        "s.c": "static int n; int f(void){ return ++n; }",
        "d.c": "static int n; int h(void){ return ++n; } int g(void){ return ++n; }"}, {}),
    "a header's function whose static stands twice": ("state", {
        "next.h": COUNTER, "s.c": NEXT + "int a(void){ return next(); } int b(void){ return next(); }"}, {
        "next.h": COUNTER, "s.c": NEXT + "int a(void){ return next(); }",
        "d.c": NEXT + "int b(void){ return next(); }"}, {}),
    "a declaration with another assembler name": ("bind", {
        "s.c": 'extern int a __asm__("one"); int f(void){ return a; }'}, {
        "s.c": "", "d.c": 'extern int a __asm__("two"); int f(void){ return a; }'}, {}),
    "a declaration of another type": ("code", {
        "s.c": "int depth(int); int f(void){ return depth(2); }"}, {
        "s.c": "", "d.c": "double depth(int); int f(void){ return depth(2); }"}, {}),
    "a constructor that lost its attribute": ("lists", {
        "s.c": "int v; static void f(void) __attribute__((constructor)); static void f(void){ v = 5; }"}, {
        "s.c": "int v;", "d.c": "extern int v; void f(void){ v = 5; }"}, {"f": "f"}),
    "two constructors in the linker's order": ("lists", {
        "s.c": START % (1, 3) + START % (2, 7)}, {"s.c": START % (1, 3), "d.c": START % (2, 7)}, {}),
    "an alignment lost": ("symbol", {
        "s.c": "static _Alignas(64) int n[4]; int *f(void){ return n; }"}, {
        "s.c": "", "d.c": "static int n[4]; int *f(void){ return n; }"}, {}),
    "a static left behind": ("symbol", {
        "s.c": "static int n = 4; int f(void){ return n; }"}, {
        "s.c": "static int n = 4;", "d.c": "static int n = 4; int f(void){ return n; }"}, {}),
    "a string of another file rewritten": ("bytes", {
        "s.c": "int f(void){ return 0; }", "o.c": 'const char *g(void){ return "s.c"; }'}, {
        "s.c": "", "d.c": "int f(void){ return 0; }", "o.c": 'const char *g(void){ return "d.c"; }'}, {}),
    "a line number in moved code": ("code", {
        "s.c": "int f(void){ return __LINE__; }"}, {"s.c": "", "d.c": "\n\nint f(void){ return __LINE__; }"}, {}),
}


class CompareObjects(unittest.TestCase):
    """Each test makes a scratch repository of two commits and judges it."""

    def judge(self, before, after, exports=None, configs=co.CONFIGS[:2], unbuilt=()):
        """Return (exit code, output) for a commit; every core/*.c but the unbuilt has its database entry."""
        with tempfile.TemporaryDirectory(prefix="compare-objects-test.") as tmp:
            root = os.path.realpath(tmp)
            mc.git(root, "init", "-q")
            for side in (before, after):
                for f in {*before, *after}:
                    path = os.path.join(root, "core", f)
                    if f in side:
                        mc.write_file(path, side[f] + "\n")
                    elif os.path.exists(path):
                        os.unlink(path)
                mc.git(root, "add", "-A", "core")
                mc.git(root, *ID, "commit", "-q", "-m", "side")
            for preset, compiler in (("linux-release", "cc"), ("windows-mingw", MINGW or "")):
                mc.write_file(os.path.join(root, "build", preset, "compile_commands.json"), json.dumps([
                    {"directory": root, "file": f"{root}/core/{f}", "output": f"{f}.o", "arguments":
                     [compiler, "-std=gnu11", "-O2", f"-I{root}/core", "-o", "x.o", "-c", f"{root}/core/{f}"]}
                    for f in sorted({*before, *after}) if f.endswith(".c") and f not in unbuilt]))
            manifest = {"source": "core/s.c", "export": [{"name": k, "as": v} for k, v in (exports or {}).items()]}
            with contextlib.redirect_stdout(io.StringIO()) as out:
                code = co.judge(root, manifest, "HEAD~1", "HEAD", configs)
            return code, out.getvalue()

    def test_honest_moves_are_equal(self):
        for name, (before, after, exports) in HONEST.items():
            with self.subTest(name):
                code, out = self.judge(before, after, exports)
                self.assertEqual(0, code, out)

    def test_faults_differ(self):
        for name, (kind, before, after, exports) in FAULTS.items():
            with self.subTest(name):
                code, out = self.judge(before, after, exports)
                self.assertEqual(1, code, out)
                self.assertRegex(out, rf"(?m)^    {kind} ")

    @unittest.skipUnless(MINGW, "no mingw compiler")
    def test_a_fault_of_windows_alone(self):
        before = {"s.c": "long long depth(int); long long f(void){ return depth(2); }"}
        after = {"s.c": "", "d.c": "long depth(int); long long f(void){ return depth(2); }"}
        self.assertEqual(0, self.judge(before, after)[0])
        self.assertEqual(1, self.judge(before, after, configs=[("windows-mingw", None)])[0])

    def test_what_is_not_compiled_is_no_pass(self):
        f = "int f(void){ return N; }"
        whole = {"s.c": "#define N 3\n" + f}, {"s.c": "", "d.c": "#define N 3\n" + f}
        rows = {
            "a preset that is not configured": (*whole, {"configs": co.CONFIGS[:3]}),
            "a file no preset builds": ({**whole[0], "o.c": "int o;"}, {**whole[1], "o.c": "int p;"},
                                        {"unbuilt": ["o.c"]}),
            "a file that does not compile": (whole[0], {"s.c": "", "d.c": f}, {}),
            "no source file": ({"s.c": "int s;", "a.h": "/* a */"}, {"s.c": "int s;", "a.h": "/* b */"}, {}),
            "a macro of an old header that a file outside the commit names": (
                {**whole[0], "o.c": "int o[M];", "a.h": "#define M 3"},
                {**whole[1], "o.c": "int o[M];", "a.h": "#define M 4"}, {}),
            "an old header whose code changed": ({**whole[0], "a.h": "int a;"}, {**whole[1], "a.h": "int b;"}, {}),
        }
        for name, (before, after, kw) in rows.items():
            with self.subTest(name):
                code, out = self.judge(before, after, **kw)
                self.assertEqual(3, code, out)
                self.assertIn("not compiled: ", out)

    def test_a_new_file_without_an_entry_takes_the_flags_of_the_source(self):
        code, out = self.judge({"s.c": "int f(void){ return 3; }"}, {"s.c": "", "d.c": "int f(void){ return 3; }"},
                               unbuilt=["d.c"])
        self.assertEqual(0, code, out)
        self.assertIn("core/d.c has no entry in the database and takes the flags of core/s.c", out)


if __name__ == "__main__":
    if co.CLANG is None:
        print("compare_objects tests: SKIP, no clang")
        sys.exit(64)
    unittest.main()
