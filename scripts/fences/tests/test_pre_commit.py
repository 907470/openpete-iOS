#!/usr/bin/env python3
"""Tests for the pre-commit dispatcher (githooks/pre-commit) and what the ratchets it runs side by side share.

DispatchTest arms a scratch repository with the tracked hook and stand-in fences that log their start and end: every
fence runs whatever another says, the reports print in the hook's order, any refusal aborts the commit, the
golden fence runs alone, the ratchets overlap on a machine with the cores and never under two cores, the shared
steps run alone before and after them, a fence past the limit is killed and refuses, and so is every fence of a hook
that a signal ends, SIGKILL included. BaselineTest commits, in every form git has, through the real hook, ratchet_run.py and
ratchet_lib with stand-in ratchets that each hand over a baseline, one of them lost or edited in the tree. RealTest
commits through the real hook, preparation and ratchets in a project of one source and one generated header: the
header is built, a new warning refuses, and so does a preparation whose dependency lists are empty. BuildTest runs the real cmake and build lock on a
project of one generated header, whose build runs a fence's check: the hook's build beside it, and a build
directory held past the limit.

Run: python3 scripts/fences/tests/test_pre_commit.py
"""
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest

FENCES = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(FENCES))
HOOK = os.path.join(ROOT, "githooks", "pre-commit")
STUB = """import os, sys, time
name = " ".join([os.path.basename(__file__)] + [a for a in sys.argv[1:] if a != "hook"]).replace(" ", ":")
if name in os.environ.get("STUB_HANG", "").split():
    import subprocess
    p = subprocess.Popen(["sleep", "60"])
    open(os.environ["STUB_LOG"] + ".pid", "w").write(str(p.pid))
    p.wait()
log = lambda what: open(os.environ["STUB_LOG"], "a").write("%s %s\\n" % (what, name))
log("start")
if name.endswith("_ratchet.py"):
    assert os.environ["OPENPETE_FENCE_NO_BUILD"] == "1" and os.path.isdir(os.environ["OPENPETE_RATCHET_RUN"])
print("out " + name, flush=True)
time.sleep(float(os.environ.get("STUB_S", "0.2")) * (2 if name == "complexity_ratchet.py" else 1))
sys.stderr.write("err " + name + "\\n")
log("end")
sys.exit(66 if name in os.environ.get("STUB_REFUSE", "").split() else 0)
"""
CORES = os.sched_getaffinity(0)


def fences_of_the_hook():
    """The fence scripts the hook names, in its order."""
    with open(HOOK) as fh:
        return re.findall(r'"([\w-]+\.py) hook"', fh.read())


def ratchets_of_the_hook():
    """The fence scripts of the hook's RATCHETS list, which read the compile database side by side."""
    with open(HOOK) as fh:
        listed = re.search(r"^RATCHETS = \[(.*?)^\]", fh.read(), re.M | re.S).group(1)
    return re.findall(r'"([\w-]+\.py) hook"', listed)


def alive(pid):
    """Whether a process runs (a zombie does not)."""
    try:
        with open("/proc/%d/stat" % pid) as fh:
            return fh.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


class DispatchTest(unittest.TestCase):
    def setUp(self):
        self.repo = tempfile.mkdtemp(prefix="pre-commit-test-")
        self.addCleanup(shutil.rmtree, self.repo)
        self.fences = fences_of_the_hook()
        self.ratchets = ratchets_of_the_hook()
        os.makedirs(os.path.join(self.repo, "githooks"))
        os.makedirs(os.path.join(self.repo, "scripts", "fences"))
        shutil.copy2(HOOK, os.path.join(self.repo, "githooks"))
        self.order = [n for n in self.fences if n not in self.ratchets] + ["ratchet_run.py:prepare"] + self.ratchets + ["ratchet_run.py:stage"]
        for name in self.fences + ["ratchet_run.py"]:
            with open(os.path.join(self.repo, "scripts", "fences", name), "w") as fh:
                fh.write(STUB)
        self.log = os.path.join(self.repo, "stub.log")
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.env.update(STUB_LOG=self.log, GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1")
        for args in (("init", "-q"), ("config", "user.name", "t"), ("config", "user.email", "t@example.invalid"),
                     ("config", "core.hooksPath", "githooks")):
            subprocess.run(["git", "-C", self.repo, *args], check=True, env=self.env)

    def commit(self, path="a.c", cores=None, **env):
        """Commit one new file through the hook. -> (exit code, output, the events of the log)."""
        with open(os.path.join(self.repo, path), "w") as fh:
            fh.write("x\n")
        subprocess.run(["git", "-C", self.repo, "add", path], check=True, env=self.env)
        r = subprocess.run(["git", "-C", self.repo, "commit", "-q", "-m", "x"], env=dict(self.env, **env),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           preexec_fn=(lambda: os.sched_setaffinity(0, cores)) if cores else None)
        with open(self.log) as fh:
            return r.returncode, r.stdout, [ln.split() for ln in fh.read().splitlines()]

    def most_at_once(self, events, names):
        """The most of the named fences between their start and end at one time."""
        now = most = 0
        for what, name in events:
            if name in names:
                now += 1 if what == "start" else -1
                most = max(most, now)
        return most

    def test_the_hook_names_every_fence(self):
        self.assertGreaterEqual(len(self.fences), 13)
        self.assertEqual(self.fences[-len(self.ratchets):], self.ratchets)
        for name in self.fences:
            self.assertTrue(os.path.isfile(os.path.join(FENCES, name)), name)

    def test_reports_in_order_and_the_commit_passes(self):
        rc, out, _ = self.commit()
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.split("\n")[:-1], [s + n for n in self.order for s in ("out ", "err ")])

    def test_each_refusal_aborts_and_every_fence_still_reports(self):
        for name in self.order:
            with self.subTest(name):
                rc, out, _ = self.commit(STUB_REFUSE=name, STUB_S="0.01")
                self.assertEqual(rc, 1)
                self.assertEqual(out.count("err "), len(self.order))

    def test_the_golden_fence_runs_alone(self):
        _, _, events = self.commit()
        self.assertEqual(events[:2], [["start", self.fences[0]], ["end", self.fences[0]]])

    def test_the_shared_steps_run_alone_around_the_ratchets(self):
        _, _, events = self.commit()
        names = [n for _, n in events]
        prepare, stage = names.index("ratchet_run.py:prepare"), names.index("ratchet_run.py:stage")
        self.assertEqual((names[prepare + 1], names[stage + 1:]), ("ratchet_run.py:prepare", ["ratchet_run.py:stage"]))
        self.assertEqual({n for w, n in events[:prepare] if w == "end"}, set(self.fences) - set(self.ratchets))
        self.assertEqual({n for w, n in events[prepare + 2:stage] if w == "end"}, set(self.ratchets))

    @unittest.skipIf(len(CORES) < 16, "fewer than 16 cores")
    def test_the_ratchets_overlap(self):
        self.assertEqual(self.most_at_once(self.commit()[2], self.ratchets), 5)

    def test_two_cores_run_one_ratchet_at_a_time(self):
        self.assertEqual(self.most_at_once(self.commit(cores=set(sorted(CORES)[:2]))[2], self.ratchets), 1)

    def test_a_fence_past_the_limit_is_killed_and_refuses(self):
        rc, out, _ = self.commit(STUB_HANG="doc_ratchet.py", OPENPETE_PRE_COMMIT_LIMIT_S="3")
        self.assertEqual(rc, 1)
        self.assertIn("pre-commit: REFUSED: doc_ratchet.py had not ended after 3 s", out)
        self.assertEqual(out.count("err "), len(self.order) - 1)
        with open(self.log + ".pid") as fh:
            self.assertFalse(alive(int(fh.read())))

    def test_a_signal_ends_the_fences_with_the_hook(self):
        for s, rc in ((signal.SIGTERM, 128 + 15), (signal.SIGKILL, -9)):
            with self.subTest(s.name):
                self.end_the_hook(s, rc)

    def end_the_hook(self, s, rc):
        p = subprocess.Popen([os.path.join(self.repo, "githooks", "pre-commit")], cwd=self.repo,
                             env=dict(self.env, STUB_HANG="tidy_ratchet.py"), stderr=subprocess.DEVNULL)
        until = time.monotonic() + 30
        while not os.path.exists(self.log + ".pid") and time.monotonic() < until:
            time.sleep(0.05)
        time.sleep(0.2)
        p.send_signal(s)
        self.assertEqual(p.wait(30), rc)
        with open(self.log + ".pid") as fh:
            pid = int(fh.read())
        os.unlink(self.log + ".pid")
        until = time.monotonic() + 5
        while alive(pid) and time.monotonic() < until:
            time.sleep(0.05)
        self.assertFalse(alive(pid))


# What ratchet_run.py reads of the real ratchets has a stand-in: nothing staged here needs a database.
RATCHET = """import os, re, sys, ratchet_lib as lib
FENCE, CMAKE_FILE, TSV_DIR = lib.Fence("", "", "", (), "NO_DB"), re.compile("^CMakeLists"), "baselines/none"
FENCE_FILES, FENCE_SCRIPTS, in_scope, candidate_headers = (), (), lambda p: False, lambda root, paths: []
name = os.path.basename(__file__)[:-3]
def hook(root, mode, argv):
    lib.write_staged(root, "baselines/%s.tsv" % name, "%s %s" % (name, open("a.md").read()))
    left = os.path.join(os.environ[lib.RUN_ENV], "baselines")
    if name == os.environ.get("LOSE"):
        os.unlink(os.path.join(left, name + ".tsv"))
    if os.environ.get("LOCK") and name == "tidy_ratchet":
        os.chmod(left, 0)
    return 1 if name in os.environ.get("REFUSE", "") else 0
if __name__ == "__main__":
    sys.exit(lib.run(lib.Fence(name, name + ".py", "", (), "NO_DB"), hook, ""))
"""


class BaselineTest(unittest.TestCase):
    def setUp(self):
        self.repo = tempfile.mkdtemp(prefix="pre-commit-baselines-")
        self.addCleanup(shutil.rmtree, self.repo)
        fences = os.path.join(self.repo, "scripts", "fences")
        for d in (os.path.join(self.repo, "githooks"), os.path.join(self.repo, "baselines"), fences):
            os.makedirs(d)
        shutil.copy2(HOOK, os.path.join(self.repo, "githooks"))
        names = fences_of_the_hook()
        self.ratchets = [n[:-3] for n in ratchets_of_the_hook() if not n.endswith("_guard.py")]   # those with a baseline
        for name in names:
            with open(os.path.join(fences, name), "w") as fh:
                fh.write(RATCHET if name[:-3] in self.ratchets else "")
        for name in ("ratchet_lib.py", "ratchet_run.py"):
            shutil.copy2(os.path.join(FENCES, name), fences)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.env.update(GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1")
        self.write("base")
        for name in self.ratchets:
            with open(os.path.join(self.repo, "baselines", name + ".tsv"), "w") as fh:
                fh.write("base")
        for args in (("init", "-q"), ("config", "user.name", "t"), ("config", "user.email", "t@example.invalid"),
                     ("add", "-A"), ("commit", "-q", "-m", "base"), ("config", "core.hooksPath", "githooks")):
            self.git(*args)

    def write(self, text):
        with open(os.path.join(self.repo, "a.md"), "w") as fh:
            fh.write(text)

    def git(self, *args, check=True, **env):
        return subprocess.run(["git", "-C", self.repo, *args], check=check, env=dict(self.env, **env),
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def committed(self, text):
        for name in self.ratchets:
            self.assertEqual(self.git("show", "HEAD:baselines/%s.tsv" % name).stdout, "%s %s" % (name, text))

    def test_every_form_of_commit_carries_every_baseline(self):
        forms = {"plain": ("commit", "-q", "-m", "x"), "all": ("commit", "-a", "-q", "-m", "x"),
                 "amend": ("commit", "--amend", "-q", "-m", "x"), "index": ("commit", "-q", "-m", "x")}
        for form, args in forms.items():
            with self.subTest(form):
                self.write(form)
                env = {}
                if form == "index":
                    env["GIT_INDEX_FILE"] = os.path.join(self.repo, ".git", "alt")
                    shutil.copy2(os.path.join(self.repo, ".git", "index"), env["GIT_INDEX_FILE"])
                if form != "all":
                    self.git("add", "a.md", **env)
                self.git(*args, **env)
                self.committed(form)

    def test_a_failed_add_leaves_the_tree_and_the_retry_stages(self):
        self.write("one")
        self.git("add", "a.md")
        lock = os.path.join(self.repo, ".git", "index.lock")
        hook = os.path.join(self.repo, "githooks", "pre-commit")
        open(lock, "w").close()
        p = subprocess.run([hook], cwd=self.repo, env=self.env, stderr=subprocess.PIPE, text=True)
        self.assertEqual(p.returncode, 1)
        self.assertIn("ratchet-run: REFUSED: git add", p.stderr)
        os.remove(lock)
        self.assertEqual(self.git("status", "--porcelain", "-uno").stdout, "M  a.md\n")
        self.git("commit", "-q", "-m", "x")
        self.committed("one")

    def test_a_baseline_the_working_copy_already_holds_is_still_staged(self):
        self.write("two")
        self.git("add", "a.md")
        for name in self.ratchets:
            with open(os.path.join(self.repo, "baselines", name + ".tsv"), "w") as fh:
                fh.write("%s two" % name)
        self.git("commit", "-q", "-m", "x")
        self.committed("two")

    def test_a_baseline_edited_in_the_tree_refuses_and_nothing_is_written(self):
        self.write("four")
        self.git("add", "a.md")
        edited = os.path.join(self.repo, "baselines", "tidy_ratchet.tsv")
        with open(edited, "a") as fh:
            fh.write(" mine")
        p = self.git("commit", "-q", "-m", "x", check=False)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertRegex(p.stdout, "ratchet-run: REFUSED: this commit changes baselines/tidy_ratchet.tsv, whose")
        with open(edited) as fh:
            self.assertEqual(fh.read(), "base mine")
        self.assertEqual(self.git("status", "--porcelain", "-uno").stdout, "M  a.md\n M baselines/tidy_ratchet.tsv\n")

    def test_a_baseline_that_is_not_there_or_not_readable_refuses(self):
        self.write("five")
        self.git("add", "a.md")
        # One core: the ratchets end one after the other, so the last one finds the others' baselines written.
        for env, name in (({"LOSE": "doc_ratchet"}, "doc_ratchet"), ({"LOCK": "1"}, r"\w+")):
            with self.subTest(env):
                p = subprocess.run(["taskset", "-c", str(min(CORES)), "git", "-C", self.repo, "commit", "-q", "-m", "x"],
                                   env=dict(self.env, **env), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                self.assertEqual(p.returncode, 1, p.stdout)
                self.assertRegex(p.stdout, r"REFUSED: the ratchets' baselines/%s.tsv cannot be read back" % name)
                self.assertEqual(self.git("status", "--porcelain", "-uno").stdout, "M  a.md\n")

    def test_a_refusal_aborts_and_the_others_baselines_are_staged(self):
        self.write("three")
        self.git("add", "a.md")
        self.assertEqual(self.git("commit", "-q", "-m", "x", check=False, REFUSE="doc_ratchet").returncode, 1)
        self.assertEqual(len(self.git("diff", "--cached", "--name-only").stdout.split()), 6)


REAL_CMAKELISTS = """cmake_minimum_required(VERSION 3.20)
project(t C)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/x.gen.h
                   COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/x.in ${CMAKE_BINARY_DIR}/x.gen.h VERBATIM)
add_custom_target(openpete_generated_headers DEPENDS ${CMAKE_BINARY_DIR}/x.gen.h)
add_library(a OBJECT core/a.c)
target_include_directories(a PRIVATE ${CMAKE_BINARY_DIR})
"""
REAL_PRESETS = """{"version": 3, "configurePresets": [{"name": "linux-release", "generator": "Ninja",
  "binaryDir": "${sourceDir}/build/linux-release", "cacheVariables": {"CMAKE_EXPORT_COMPILE_COMMANDS": "ON"}}]}
"""
SOURCE = """#include "x.gen.h"
/** @brief The value. @param a input. @return a and X. */
int value(int a) {
%s    if (a > X) { if (a > 1) { if (a > 2) { if (a > 3) { if (a > 4) { if (a > 5) { if (a > 6) { a = 0; } } } } } } }
    return a + X;
}
"""
# A preparation that reads no dependency.
EMPTY_PREPARE = """import runpy, sys
sys.path.insert(0, %r)
import ratchet_lib as lib
save = lib.save_deps
lib.save_deps = lambda path, deps: save(path, {k: ([], "") for k in deps})
runpy.run_path(%r, run_name="__main__")
"""


@unittest.skipUnless(all(map(shutil.which, ("cmake", "ninja", "gcc", "clang-tidy-14", "clang-19"))), "a tool is absent")
class RealTest(unittest.TestCase):
    def setUp(self):
        self.repo = tempfile.mkdtemp(prefix="pre-commit-real-")
        self.addCleanup(shutil.rmtree, self.repo)
        self.fences = os.path.join(self.repo, "scripts", "fences")
        os.makedirs(self.fences)
        for name in os.listdir(FENCES):         # links: the ratchets' checks of their own tree stay out of this one
            os.symlink(os.path.join(FENCES, name), os.path.join(self.fences, name))
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("GIT_", "OPENPETE_"))}
        self.env.update(GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1")
        for name, text in (("CMakeLists.txt", REAL_CMAKELISTS), ("CMakePresets.json", REAL_PRESETS), ("x.in", "#define X 1\n"),
                           ("cmake/toolchains/mingw-w64.cmake", "set(CMAKE_C_COMPILER absent-mingw-gcc)\n"),
                           (".gitignore", "build/\nscripts/\n"), ("core/a.c", SOURCE % ""), ("README.md", "a\n"),
                           ("docs/sample.c", "int x;\n")):
            self.write(name, text)
        shutil.copy2(os.path.join(ROOT, ".clang-tidy"), self.repo)
        os.makedirs(os.path.join(self.repo, "githooks"))
        shutil.copy2(HOOK, os.path.join(self.repo, "githooks"))
        for args in (("init", "-q"), ("config", "user.name", "t"), ("config", "user.email", "t@example.invalid"),
                     ("add", "."), ("commit", "-q", "-m", "init")):
            self.git(*args)
        for fence in ("warning", "tidy", "complexity", "doc"):     # the first one configures
            p = subprocess.run([sys.executable, os.path.join(FENCES, fence + "_ratchet.py"), "baseline"], cwd=self.repo,
                               env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            self.assertEqual(p.returncode, 0, p.stdout)
        self.git("add", "baselines")
        self.git("commit", "-q", "-m", "baselines")
        self.git("config", "core.hooksPath", "githooks")
        self.build = os.path.join(self.repo, "build", "linux-release")

    def write(self, name, text):
        path = os.path.join(self.repo, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write(text)

    def git(self, *args, check=True, **env):
        p = subprocess.run(["git", "-C", self.repo, *args], env=dict(self.env, **env), stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True)
        if check:
            self.assertEqual(p.returncode, 0, p.stdout)
        return p

    def commit(self, name, text, **env):
        self.write(name, text)
        self.git("add", name)
        p = self.git("commit", "-q", "-m", "x", check=False, **env)
        return p.returncode, p.stdout

    def test_preparation_builds_the_header_and_the_ratchets_decide_on_it(self):
        os.unlink(os.path.join(self.build, "x.gen.h"))
        rc, out = self.commit("core/a.c", SOURCE % "    a += X;\n")
        self.assertEqual(rc, 0, out)
        self.assertRegex(out, r"ratchet-run: linux-release: 1 entries.*built openpete_generated_headers")
        self.assertRegex(out, r"warning-ratchet: linux-release: .*1 altered entries")
        rc, out = self.commit("core/a.c", SOURCE % "    int unused;\n")
        self.assertEqual(rc, 1, out)
        self.assertIn("warning-ratchet: REFUSED  rises", out)

    def test_an_empty_preparation_refuses_naming_the_source(self):
        os.unlink(os.path.join(self.fences, "ratchet_run.py"))
        self.write("scripts/fences/ratchet_run.py", EMPTY_PREPARE % (FENCES, os.path.join(FENCES, "ratchet_run.py")))
        rc, out = self.commit("core/a.c", SOURCE % "    int unused;\n")
        self.assertEqual(rc, 1, out)
        for name in ("warning", "tidy"):
            self.assertRegex(out, name + r"-ratchet: REFUSED: NOT-READ: .*: core/a\.c\.")

    def test_a_commit_no_ratchet_measures_needs_no_database(self):
        shutil.rmtree(self.build)
        tsv = "baselines/complexity/cognitive.tsv"
        with open(os.path.join(self.repo, tsv)) as fh:
            tightened = re.sub("(?m)^# head: .*", "# head: " + self.git("rev-parse", "HEAD").stdout.strip(),
                               fh.read().replace("written-by: baseline", "written-by: tighten"))
        for name, text in ((tsv, tightened), ("README.md", "b\n"), ("docs/sample.c", "int y;\n")):
            with self.subTest(name):
                rc, out = self.commit(name, text, OPENPETE_FENCE_NO_BUILD="1")
                self.assertEqual(rc, 0, out)
        self.assertFalse(os.path.exists(self.build))


CMAKELISTS = """cmake_minimum_required(VERSION 3.20)
project(t NONE)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/x.gen.h COMMAND sleep 2
                   COMMAND touch ${CMAKE_BINARY_DIR}/x.gen.h VERBATIM)
add_custom_target(openpete_generated_headers DEPENDS ${CMAKE_BINARY_DIR}/x.gen.h)
add_custom_target(check ALL COMMAND python3 ${CMAKE_SOURCE_DIR}/fence.py check VERBATIM)
add_dependencies(check openpete_generated_headers)
include(${CMAKE_SOURCE_DIR}/cmake/openpete_build_lock.cmake)
cmake_language(DEFER CALL openpete_build_lock_all)
"""
FENCE = """import os, sys
root = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(root, "scripts", "fences"))
import ratchet_lib as lib
b = os.path.join(root, "build", "linux-release")
h = os.path.join(b, "x.gen.h")
print(lib.ensure_inputs(lib.Fence("t", "t.py", "", (), "NO_DB"), "linux-release", os.path.join(b, "compile_commands.json"),
                        lambda: ([] if os.path.exists(h) else [h], []), build=sys.argv[1] != "check")[0][0])
"""


@unittest.skipUnless(shutil.which("cmake") and shutil.which("ninja"), "no cmake or ninja")
class BuildTest(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pre-commit-build-")
        self.addCleanup(shutil.rmtree, self.root)
        for d in ("cmake", os.path.join("scripts", "lib"), os.path.join("scripts", "fences")):
            shutil.copytree(os.path.join(ROOT, d), os.path.join(self.root, d),
                            ignore=shutil.ignore_patterns("tests", "__pycache__"))
        for name, text in (("CMakeLists.txt", CMAKELISTS), ("fence.py", FENCE)):
            with open(os.path.join(self.root, name), "w") as fh:
                fh.write(text)
        self.build = os.path.join(self.root, "build", "linux-release")
        subprocess.run(["cmake", "-S", self.root, "-B", self.build, "-G", "Ninja"], check=True, stdout=subprocess.DEVNULL)

    def start(self, *args, **env):
        return subprocess.Popen(args, env=dict(os.environ, **env), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True)

    def test_a_hook_that_builds_beside_a_running_build_ends(self):
        build = self.start("cmake", "--build", self.build)
        time.sleep(1)
        hook = self.start("python3", os.path.join(self.root, "fence.py"), "hook")
        for p in (hook, build):
            out = p.communicate(timeout=60)[0]
            self.assertEqual(p.returncode, 0, out)

    def test_a_held_build_directory_refuses_at_the_limit_and_names_the_holder(self):
        gate = self.start("python3", "-c", "import sys, time; sys.path.insert(0, %r); import build_lock; "
                          "build_lock.read(%r); print('held', flush=True); time.sleep(60)"
                          % (os.path.join(self.root, "scripts", "lib"), self.build))
        self.addCleanup(gate.communicate)
        self.addCleanup(gate.kill)
        self.assertEqual(gate.stdout.readline(), "held\n")
        hook = self.start("python3", os.path.join(self.root, "fence.py"), "hook", OPENPETE_BUILD_LOCK_WAIT_S="2")
        out = hook.communicate(timeout=60)[0]
        self.assertNotEqual(hook.returncode, 0)
        self.assertRegex(out, r"build-lock: REFUSED: build waited 2 s for .*linux-release, still held by\s+pid %d" % gate.pid)


if __name__ == "__main__":
    unittest.main()
