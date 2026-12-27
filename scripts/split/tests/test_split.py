#!/usr/bin/env python3
"""Tests of move_code.py and check_move.py on a small tree (fixture/).

The clean move must pass. Each patch under faults/ must fail the checks its
`expect:` line names and no other: `output/` patches edit what the script
wrote, `input/` patches edit the tree or the manifest before the script runs.
`code:windows` names a check under one configuration alone; a bare name, all
of them. The refusals, a branch carried over the move and a second move into
the files of the first follow.
"""
import contextlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import c_text as ct  # noqa: E402
import check_move as cm  # noqa: E402
import move_code as mc  # noqa: E402
import ring_sources as rs  # noqa: E402
import thread_role_rows as rr  # noqa: E402

MANIFEST = "scripts/split/moves/carry.toml"
BIG = "core/renderer/big.c"
NEW = "core/renderer/nr/nr_carry.c"
HEADER = "core/renderer/nr/nr_carry.h"
ID = ("-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "core.hooksPath=/dev/null")
CONFIGS = {"linux": (None, []), "clang": (cm.CLANG, []), "launcher": (None, ["-DHIDE_DEBUG_FLAGS"]),
           "windows": (None, ["-D_WIN32"])}


class Repo:
    """A scratch repository that starts as the fixture."""

    def __init__(self, base):
        self.root = base
        shutil.copytree(os.path.join(HERE, "fixture"), base, dirs_exist_ok=True)
        self.git("init", "-q")
        self.commit("base")

    def git(self, *args, data=None):
        """Run git in the repository and return its output."""
        return mc.git(self.root, *ID, *args, data=data).decode()

    def commit(self, message):
        """Commit the whole tree and return the commit."""
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)
        return self.git("rev-parse", "HEAD").strip()

    def read(self, path):
        """Return a file's text."""
        with open(os.path.join(self.root, path), encoding="utf-8") as f:
            return f.read()

    def edit(self, path, old, new):
        """Replace the one occurrence of old."""
        text = self.read(path)
        assert text.count(old) == 1, (path, old, text.count(old))
        mc.write_file(os.path.join(self.root, path), text.replace(old, new))

    def manifest(self):
        """Return the parsed manifest of the work tree."""
        return mc.load_manifest(self.read(MANIFEST))

    def steps(self, without=()):
        """Return the tests' last steps."""
        return mc.Steps(os.path.join(HERE, "steps.toml"), without)

    def move(self, **kw):
        """Apply the move to the work tree and return it."""
        mv = mc.Move(self.manifest(), mc.Tree(self.root), steps=self.steps(), **kw)
        for p, text in mv.run().items():
            mc.write_file(os.path.join(self.root, p), text)
        return mv

    def configs(self):
        """Return the four configurations of the source file."""
        out = []
        for name, (compiler, flags) in CONFIGS.items():
            db = os.path.join(self.root, ".git", name + ".json")
            with open(db, "w", encoding="utf-8") as f:
                json.dump([{"directory": self.root, "file": os.path.join(self.root, BIG), "arguments":
                            ["cc", *flags, f"-I{self.root}/core/include", "-o", "x.o", "-c", BIG]}], f)
            out.append(cm.read_config(name, db, BIG, compiler))
        return out

    def check(self, before="HEAD~1", after="HEAD"):
        """Run the checker on two revisions and return it."""
        ids = [self.git("rev-parse", r).strip() for r in (before, after)]
        c = cm.Check(self.root, self.manifest(), *ids, self.configs(), self.steps())
        c.run()
        return c


def expectation(patch):
    """Return {check: set of configurations, or None for all} of a fault's `expect:` line."""
    words = re.search(r"^expect: (.*)$", patch, re.M).group(1).split()
    out = defaultdict(set)
    for w in words:
        check, _, config = w.partition(":")
        out[check] |= {config} if config else set(CONFIGS) if check in ("code", "declare", "headers") else set()
    return dict(out)


def fired(check):
    """Return {check: set of configurations} of a checker's faults."""
    out = defaultdict(set)
    for kind, msg in check.faults:
        config = msg.split(":")[0]
        out[kind] |= {config} & set(CONFIGS) if kind in ("code", "declare", "headers") else set()
    return dict(out)


class SplitCase(unittest.TestCase):
    """Base: a scratch directory per test."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix="split.")
        self.addCleanup(self.dir.cleanup)

    def repo(self, name="r"):
        """Return a fresh fixture repository."""
        return Repo(os.path.realpath(os.path.join(self.dir.name, name)))


class CleanMove(SplitCase):
    """The unedited move."""

    def test_passes_and_compiles(self):
        r = self.repo()
        mv = r.move()
        self.assertIn("one step", r.read(NEW))
        r.commit("move")
        c = r.check()
        self.assertEqual([], c.faults)
        self.assertEqual({"baselines/rows.tsv"}, mv.stepped)
        self.assertIn("1 __FILE__, 2 profiler names", "\n".join(c.counts))
        for f in (BIG, NEW, "core/renderer/other.c"):
            subprocess.run(["cc", "-Wall", "-Werror", "-Icore/include", "-fsyntax-only", f], cwd=r.root, check=True)

    def test_hook_ledger_is_listed(self):
        r = self.repo()
        r.move()
        r.edit("baselines/docs/undocumented.tsv", "x", "y")
        r.commit("move")
        c = r.check()
        self.assertEqual([], c.faults)
        self.assertIn("not compared: baselines/docs/undocumented.tsv", c.counts[0])

    def test_text(self):
        r = self.repo()
        mv = r.move()
        big, new, head, other = (r.read(p) for p in (BIG, NEW, HEADER, "core/renderer/other.c"))
        self.assertIn("carry_step (nr_carry.c) does, and carry_lock in core/renderer/big.c", other)
        self.assertIn("nr_carry.c's\n * nr_carry_deep", other)
        self.assertIn("Calls carry_step for the first row.", head)
        self.assertNotIn("Calls carry_step for the first row.", new)
        self.assertIn("const int *rows) OP_REQUIRES(sim);", head)
        self.assertIn("int nr_carry_depth(int n,\n                   const int *rows) OP_REQUIRES(sim)\n", new)
        self.assertIn('printf("[carry_depth] ', new)        # a string keeps the old name
        self.assertNotIn("static int carry_deep(int n);", big + new)
        self.assertEqual(1, new.count("g_nr_carry ="))
        self.assertEqual(0, new.count("carry_scratch_t s_scratch"))
        self.assertIn("core/renderer/nr/nr_carry.c\tg_nr_carry\n", r.read("baselines/rows.tsv"))
        self.assertIn("carry_step\tcore/renderer/big.c\tcore/renderer/nr/nr_carry.c\n", mv.moves_text())
        self.assertIn("carry_deep\tnr_carry_deep\n", mv.renames_text())

    def test_planted_patch_applies_after_the_move(self):
        r = self.repo()
        r.git("apply", "--check", "--unidiff-zero", "tests/mutants/no_step.patch")
        r.move()
        r.git("apply", "--check", "--unidiff-zero", "tests/mutants/no_step.patch")

    def test_split_gives_the_text_back(self):
        text = self.repo().read(BIG)
        self.assertEqual(text, ct.render(ct.chunks(text)))

    def test_attribute_in_an_arm_of_its_own(self):
        """An attribute alone in a conditional arm is read; a declaration cut short there is refused."""
        text = ("#if defined(__ELF__)\n__attribute__((visibility(\"hidden\")))\n#endif\n"
                "extern int s_shared;\n")
        chs = ct.chunks(text)
        self.assertEqual(ct.render(chs), text)
        self.assertEqual([n for c in chs for n in c.names], ["s_shared"])
        for cut in ("__attribute__((unused)) static int", "extern int s_cut", "__attribute__((unused)) (x)"):
            with self.assertRaises(ct.SplitError):
                ct.chunks("#if defined(__ELF__)\n" + cut + "\n#endif\nextern int s_shared;\n")


class Faults(SplitCase):
    """Every patch under faults/."""

    def test_each_fault_fails_its_checks(self):
        seen = set()
        for kind in ("input", "output"):
            d = os.path.join(HERE, "faults", kind)
            for name in sorted(os.listdir(d)):
                with self.subTest(fault=name):
                    with open(os.path.join(d, name), encoding="utf-8") as f:
                        patch = f.read()
                    r = self.repo(name)
                    if kind == "input":
                        r.git("apply", "-", data=patch.encode())
                        r.commit("base with the fault")
                    r.move()
                    if kind == "output":
                        r.git("apply", "-", data=patch.encode())
                    r.commit("move")
                    c = r.check()
                    got, want = fired(c), expectation(patch)
                    seen |= set(got)
                    if "-v" in sys.argv:
                        print(f"\n{kind}/{name[:-6]}: {' '.join(sorted(got))}: {c.faults[-1][1] if c.faults else ''}")
                    self.assertEqual(want, got, c.faults)
        self.assertEqual({"script", "lines", "code", "declare", "headers"}, seen)


class Refusals(SplitCase):
    """What the script does not do."""

    def refused(self, words, path, old, new):
        """Assert that the move of a fixture with one edit is refused in these words."""
        r = self.repo(re.sub(r"\W", "", words))
        r.edit(path, old, new)
        with self.assertRaisesRegex(mc.Refusal, words):
            mc.Move(r.manifest(), mc.Tree(r.root), steps=r.steps()).run()

    def test_refusals(self):
        self.refused("does not define: func carry_gone", MANIFEST, '"carry_step"', '"carry_gone"')
        self.refused("conditional region", BIG, "#else\n/** @brief Return the probe", "#else\nstatic int s_level;\n/** @brief Return the probe")
        self.refused("needs @return", BIG, " * @return The double. */", " */")
        self.refused("needs @param rows", BIG, "@param rows Rows", "@p rows Rows")
        self.refused("type has no name", BIG, "static carry_scratch_t s_scratch = {",
                     "static struct { int depth; float at[3]; } s_scratch = {")
        self.refused("would be lost", BIG, "static int carry_deep(int n);", "/* called last */\nstatic int carry_deep(int n);")
        self.refused("the name is in", "core/renderer/other.c", "int other(", "extern int nr_carry_deep(int);\nint other(")
        self.refused("crosses the edge", "tests/mutants/no_step.patch",
                     "@@ -105,3 +105,3 @@\n     carry_lock();\n-    return",
                     "@@ -100,7 +100,7 @@\n static int carry_deep(int n) { return 2 * n; }\n \n int big_run(int n)\n {\n"
                     "     carry_lock();\n-    return")
        self.refused("does not apply before the move", "tests/mutants/no_step.patch", "     carry_lock();", "     carry_locks();")

    def test_empty_move(self):
        r = self.repo()
        m = {**r.manifest(), "export": []}
        m["file"] = [{"path": NEW, "comment": "/* x */"}]
        with self.assertRaisesRegex(mc.Refusal, "nothing moves"):
            mc.Move(m, mc.Tree(r.root), steps=r.steps()).run()

    def test_thread_role_rows(self):
        d = self.dir.name
        head = "# mutable globals\nfile\tfunction\tname\tkind\tform\tnote\n"
        table = '#define T(ACCESSOR) \\\n    ACCESSOR("c:big.c@F@lock") \\\n    ACCESSOR("c:big.c@F@out")\n'
        for p, text in {
                rr.LISTS[0]: head + "big.c\t-\ts_a\tstatic\t-\t\nbig.c\t-\ts_b\tstatic\t-\twhy\n"
                             "big.c\tlock\tn\tlocal\tonce\tmoved from old.c:lock:n; first\nbig.c\tstay\ts_b\tlocal\t-\t\n",
                rr.LISTS[1]: head, rr.ROLES_H: table, "nr/new.c": "static void lock(void)\n{\n}\nvoid nr_out(void) {}\n"}.items():
            mc.write_file(os.path.join(d, p), text)
        mc.write_file(os.path.join(d, "moves"), "".join(f"{n}\tbig.c\tnr/new.c\n" for n in ("lock", "out", "s_b")))
        mc.write_file(os.path.join(d, "renames"), "out\tnr_out\ns_b\tnr_b\n")

        def run():
            with contextlib.redirect_stdout(io.StringIO()):
                return rr.main(["--before", d, "--after", d, "--moves", f"{d}/moves", "--renames", f"{d}/renames"])

        def read(p):
            with open(os.path.join(d, p), encoding="utf-8") as f:
                return f.read()
        self.assertEqual(0, run())
        self.assertEqual(head + "big.c\t-\ts_a\tstatic\t-\t\nbig.c\tstay\ts_b\tlocal\t-\t\n"
                         "nr/new.c\t-\tnr_b\tstatic\t-\tmoved from big.c:-:s_b; why\n"
                         "nr/new.c\tlock\tn\tlocal\tonce\tmoved from big.c:lock:n; first\n", read(rr.LISTS[0]))
        self.assertEqual(table.replace("c:big.c@F@lock", "c:new.c@F@lock").replace("c:big.c@F@out", "c:@F@nr_out"),
                         read(rr.ROLES_H))
        mc.write_file(os.path.join(d, rr.LISTS[0]), read(rr.LISTS[0]) + "big.c\t-\ts_b\tstatic\t-\t\n")
        self.assertEqual(1, run())

    def test_ring_sources(self):
        names = rs.copied_names('RING_FUNCTIONS = [\n    "take",\n]\n\nRING_DECLS = [r"^#define SLOTS[^\\n]*\\n",\n'
                                '              r"^enum"]\n\n\ndef other(): return [1]\n')
        self.assertTrue({"take", "SLOTS"} <= names)
        self.assertNotIn("other", names)
        text = "# files\nbig.c\n"
        self.assertEqual("# files\nbig.c\nnr/new.c\n", rs.joined(text, [
            ("take", "big.c", "nr/new.c"), ("SLOTS", "big.c", "nr/new.c"), ("lock", "big.c", "nr/o.c")], names))
        self.assertEqual(text, rs.joined(text, [("take", "else.c", "nr/new.c")], names))

    def test_step_that_fails_is_named(self):
        r = self.repo()
        r.edit("baselines/rows.tsv", "core/renderer/big.c\ts_rows", "broken")
        with self.assertRaisesRegex(mc.Refusal, "step rows: exit 1"):
            r.move()
        mv = mc.Move(r.manifest(), mc.Tree(r.root), steps=r.steps(["rows"]))
        mv.run()
        self.assertIn("step rows was SKIPPED", mv.report())


class Branch(SplitCase):
    """A branch that forked before the move."""

    @staticmethod
    def plain_rebase(r, base, onto, tip):
        """Return tip's commits rebased by cherry-pick onto the move's parent, in a work tree of their own."""
        where = r.root + ".plain"
        r.git("worktree", "add", "-q", "--detach", where, onto)
        mc.git(where, *ID, "cherry-pick", f"{base}..{tip}")
        return mc.git(where, "rev-parse", "HEAD").decode().strip()

    def test_conflict_is_the_branch_s_own(self):
        r = self.repo()
        base = r.git("rev-parse", "HEAD").strip()
        r.edit(BIG, "#define BIG_ROWS 8", "#define BIG_ROWS 9")
        r.commit("master goes on")
        r.move()
        move = r.commit("move")
        r.git("checkout", "-q", "--detach", base)
        r.edit(BIG, "#define BIG_ROWS 8", "#define BIG_ROWS 7")
        r.git("config", "user.name", "t")
        r.git("config", "user.email", "t@example.invalid")
        with self.assertRaisesRegex(mc.Refusal, "landed before the move"):
            mc.rebase(r.root, r.manifest(), move, r.commit("branch"), r.steps())

    def test_rebase(self):
        r = self.repo()
        base = r.git("rev-parse", "HEAD").strip()
        r.edit(BIG, "#define BIG_ROWS 8", "#define BIG_ROWS 9")
        parent = r.commit("master goes on")
        r.move()
        move = r.commit("move")
        r.git("checkout", "-q", "--detach", base)
        r.edit(BIG, "return step + r->v", "return 2 * rest + r->v")
        r.commit("one: inside moved code")
        r.edit(BIG, "/** @brief Say where", "/** @brief Return one.\n * @return 1. */\nstatic int carry_one(void) { return 1; }\n\n"
               "/** @brief Say where")
        r.edit(BIG, "carry_deep(1);", "carry_deep(carry_one());")
        r.commit("two: a function the manifest does not name")
        r.edit("core/renderer/other.c", "+ 1", "+ 2")
        tip = r.commit("three: another file")
        r.git("config", "user.name", "t")
        r.git("config", "user.email", "t@example.invalid")
        new, lines = mc.rebase(r.root, r.manifest(), move, tip, r.steps())
        self.assertIn("equals the move applied", lines[-1])
        self.assertIn("carry_one", "\n".join(ln for ln in lines if "stay in" in ln))
        whole = mc.moved_tree(r.root, self.plain_rebase(r, base, parent, tip), r.manifest(), True, r.steps())[0]
        self.assertEqual(whole, r.git("rev-parse", f"{new}^{{tree}}").strip())
        self.assertEqual(["three: another file", "two: a function the manifest does not name",
                          "one: inside moved code", "move"], r.git("log", "--format=%s", "-4", new).split("\n")[:4])
        self.assertIn("2 * rest", r.read(NEW))
        self.assertIn("static int carry_one", r.read(BIG))
        self.assertIn("nr_carry_deep(carry_one())", r.read(BIG))
        self.assertIn("BIG_ROWS 9", r.read(BIG))
        self.assertEqual(move, r.git("rev-parse", f"{new}~3").strip())
        self.assertNotEqual(parent, base)


class SecondMove(SplitCase):
    """A move into files a first one made."""

    def test_extends(self):
        r = self.repo()
        r.move()
        r.commit("move")
        mc.write_file(os.path.join(r.root, MANIFEST), f"""source = "{BIG}"
[[file]]
path = "{HEADER}"
[[file]]
path = "{NEW}"
includes = ['"big.h"', '"prof.h"']
functions = ["big_other"]
macros = ["BIG_BOUND"]
[[export]]
name = "big_other"
as = "nr_big_other"
header = "{HEADER}"
""")
        r.commit("the next manifest")
        r.move()
        r.commit("move again")
        self.assertEqual([], r.check().faults)
        self.assertTrue(r.read(HEADER).endswith("int nr_big_other(void);\n\n#endif /* OPENPETE_NR_CARRY_H */\n"))
        self.assertEqual(1, r.read(NEW).count('#include "prof.h"'))


if __name__ == "__main__":
    for tool in ("cc", "git", "tar"):
        if not shutil.which(tool):
            sys.exit(64)
    if cm.CLANG is None:
        print("SKIP: no clang")
        sys.exit(64)
    unittest.main()
