#!/usr/bin/env python3
"""Test of tests/harness/check_live_present_ab.sh and of the scorer live_present_faults.py, on stand-in builds (live_present_fake.py): no game runs.

usage: test_live_present_ab.py
The check runs in a scratch checkout: links to the harness and scripts/, a
manifest and mods of its own, and two builds that differ in one comment. Exit
0 when every case ends as stated, 1 otherwise.
"""
import contextlib
import fcntl
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile

import live_present_faults as faults
import live_present_judge as judge

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
LAUNCH = "--window 48x32 --skip-to-level artisans"
STAND_IN = """#!/usr/bin/env python3
# {name}: reads "OPENPETE_HOLD"
import sys
sys.path.insert(0, {here!r})
import live_present_fake
live_present_fake.play()
"""
DIRECT = f"direct | inline | 100 | 4 | 300 | arm=direct shows=scene | {LAUNCH}"
MODS = f"mods | inline | 100 | 4 | 300 | arm=direct shows=scene differs=direct | {LAUNCH} --mods m1"
EAGER = f"eager | eager | - | - | 300 | staged | {LAUNCH}"


class Bench:
    """The scratch checkout and the last run of the check in it."""

    def __init__(self, root):
        """Lay out the checkout: harness, scripts, disc, mod and two builds."""
        self.root = root
        harness = os.path.join(root, "tests", "harness")
        os.makedirs(harness)
        for name in os.listdir(HERE):
            if name.startswith(("live_present_", "check_live_present")) and not name.endswith("_faults"):
                os.symlink(os.path.join(HERE, name), os.path.join(harness, name))
        os.symlink(os.path.join(ROOT, "scripts"), os.path.join(root, "scripts"))
        self.corpus = os.path.join(root, "games", "spyro-1", "corpus")
        os.makedirs(self.corpus)
        self.add_mod()
        for name in ("a", "b"):
            d = os.path.join(root, "build", name)
            os.makedirs(d)
            path = os.path.join(d, "openpete")
            with open(path, "w", encoding="utf-8") as f:
                f.write(STAND_IN.format(name=name, here=HERE))
            os.chmod(path, 0o755)
            for file in (os.path.join(d, "spyro1-recomp.so"), os.path.join(root, "disc.cue")):
                with open(file, "w", encoding="utf-8") as f:
                    f.write("x")
        self.status, self.text = None, ""

    def add_mod(self):
        """Put the mod m1 in the checkout."""
        os.makedirs(os.path.join(self.root, "mods", "m1"))

    def run(self, rows, *args, spoils=None, env=None, end="\n"):
        """Write the manifest and the spoils and run the check on build b."""
        with open(os.path.join(self.corpus, "live-present-ab.manifest"), "w", encoding="utf-8") as f:
            f.write("# rows\n" + "\n".join(rows) + end)
        with open(os.path.join(self.root, "build", "spoils.json"), "w", encoding="utf-8") as f:
            json.dump(spoils or {}, f)
        full = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_") or k.startswith("OPENPETE_TIMING")}
        full.update(OPENPETE_HARNESS_REAL_DISPLAY="1", DISPLAY=":none", OPENPETE_DISC=os.path.join(self.root, "disc.cue"),
                    OPENPETE_SANDBOX_PARENT=os.path.join(self.root, "sandbox"))
        full.update(env or {})
        args = list(args) if "OPENPETE_BIN" in (env or {}) else ["--build-dir=build/b", *args]
        r = subprocess.run([os.path.join(self.root, "tests", "harness", "check_live_present_ab.sh"), *args],
                           env=full, capture_output=True, text=True, stdin=subprocess.DEVNULL)
        self.status, self.text = r.returncode, r.stdout
        return self

    def line(self, row):
        """Return the verdict line of a row, or ''."""
        return next((ln for ln in self.text.splitlines() if f" row={row} " in ln), "")


def row_cases(b):
    """Yield (name, held) for the runs that judge rows."""
    two = "--against=build/a"
    b.run([DIRECT, MODS, EAGER], two)
    yield "two builds pass", b.status == 0 and "rows=3 failed=0" in b.text
    yield "the line counts the pictures and names both builds", " verdict=PASS pictures=4 " in b.line("mods") and \
        ".." in b.line("mods").partition(" pair=")[2]
    yield "an eager line says it saw no picture", " pictures=0 (counts only) " in b.line("eager") and \
        "1 eager row(s) compare counts and no picture" in b.text
    shutil.rmtree(os.path.join(b.root, "mods", "m1"))
    b.run([DIRECT, MODS], two)
    yield "a setup that fails is no pass on the last run's files", b.status == 1 and "cause=setup" in b.line("mods")
    yield "the files of the failed row are gone", not os.path.exists(os.path.join(b.root, "build/b/live-present/spyro-1/mods/a/rc"))
    b.add_mod()
    b.run([DIRECT, MODS], two, "--filter=mods")
    yield "a filter runs the row a differs= token names", b.status == 0 and "reference=direct" in b.text and \
        "differs=unchecked" not in b.text and "differs=" in b.line("mods") and not b.line("direct")
    b.run([DIRECT, MODS], two, "--filter=mods", spoils={"direct/a": "crashed"})
    yield "a reference that crashed", b.status == 1 and "cause=exited" in b.line("mods")
    b.run([DIRECT])
    yield "a build against itself says so", b.status == 0 and " pair=self:" in b.line("direct") and "no second build" in b.text
    b.run([DIRECT, EAGER], two, end="")
    yield "a last row without a newline runs", "rows=2 " in b.text and b.line("eager") != ""
    b.run([DIRECT, EAGER], two, spoils={"direct/b": "one pixel", "eager/b": "crashed"})
    yield "one pixel and a crash fail", b.status == 1 and "FAIL cause=pixels" in b.line("direct") and \
        "FAIL cause=exited" in b.line("eager") and "failed=2" in b.text
    b.run([DIRECT], two, spoils={"direct/b": "images of the other leg"})
    yield "a leg that shows the other's images", b.status == 1 and "cause=record" in b.line("direct")
    b.run([DIRECT], two, spoils={"direct/b": "replaces itself"})
    yield "a build replaced under its run", b.status == 1 and "replaced during the run" in b.line("direct")


    b.run([DIRECT], two, "--one-at-a-time", spoils={"direct/b": "one pixel"})
    row = os.path.join(b.root, "build/b/live-present/spyro-1/direct")
    first = min(os.stat(os.path.join(row, "b", f)).st_mtime_ns for f in os.listdir(os.path.join(row, "b")))
    yield "legs in turn: B starts after A, the verdict stands", "FAIL cause=pixels" in b.line("direct") and \
        os.stat(os.path.join(row, "a", "leg")).st_mtime_ns <= first
    b.run([DIRECT, EAGER], two, spoils={"eager/b": "few eager"})
    line = b.line("eager")
    others = int(line.partition("others=")[2].partition("%")[0] or -1)
    want = ("BUSY cause=load", 64) if others >= judge.BUSY_OTHERS else ("VACUOUS cause=ring", 1)
    yield "too few eager presents are no pass, and no failure on a busy machine", 0 <= others <= 100 and \
        want[0] in line and b.status == want[1]


def refused(b, name, text, rows, *args, **kw):
    """Run the check and return (name, whether it refused before any row ran, with the text)."""
    b.run(rows, *args, **kw)
    return name, b.status == 1 and text in b.text and "verdict=" not in b.text


def argument_cases(b):
    """Yield (name, held) for the runs refused before a row runs."""
    two = "--against=build/a"
    yield refused(b, "a misspelt option", "'--agianst=build/a'", [DIRECT], "--agianst=build/a")
    yield refused(b, "an option without its value", "'--against='", [DIRECT], "--against=")
    yield refused(b, "a value apart from its option", "'--against'", [DIRECT], "--against", "build/a")
    yield refused(b, "a misspelt leg option", "'--leg=egaer'", [DIRECT], "--leg=egaer")
    yield refused(b, "a second build without a binary", "no binary at", [DIRECT], "--against=build/none")
    yield refused(b, "one build under two names", "are one build", [DIRECT], "--against=build/b")
    yield refused(b, "a chosen row that is not there", "names no row: mdos", [DIRECT, MODS], two, "--filter=direct,mdos")
    yield refused(b, "a wrong manifest", "unknown token 'wdie'", [DIRECT.replace("shows=scene", "shows=scene wdie")], two)
    yield refused(b, "a misspelt kind", "neither inline nor eager", [EAGER.replace("| eager", "| egaer")], two)
    yield refused(b, "a variable no build reads", "OPENPETE_HOLDS is read by no code", [DIRECT + " OPENPETE_HOLDS=0"], two)
    yield refused(b, "a knob in the environment", "OPENPETE_HOLD is set", [DIRECT], two, env={"OPENPETE_HOLD": "0"})
    yield refused(b, "two names for the build under test", "both name the build", [DIRECT], "--build-dir=build/b",
                  env={"OPENPETE_BIN": "build/a/openpete"})
    with open(os.path.join(b.root, "build/b/live-present/spyro-1/.lock"), "w", encoding="utf-8") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        yield refused(b, "a second run into one directory", "another run writes to", [DIRECT], two)


def fault_file(root, rows):
    """Write a fault patch with a Rows: line; return its path."""
    path = os.path.join(root, "f.patch")
    with open(path, "w", encoding="utf-8") as f:
        f.write(f"What it breaks.\nRows: {rows}\n\n--- a/x.c\n+++ b/x.c\n@@ -1 +1 @@\n-a\n+b\n")
    return path


def leg_cases(root):
    """Yield (name, held) for the scorer on a leg of check_vk_validation.sh, with a stub in its place."""
    stub = faults.VALIDATION = os.path.join(root, "leg.sh")
    head = "[vk-validation] game=spyro-1 leg=live level=l vbl=1 layer=on msgs=9 errors=9 stale=0"

    def scored(want, status, verdict, ids=""):
        with open(stub, "w", encoding="utf-8") as f:
            f.write(f"#!/bin/sh\necho '{head} verdict={verdict}'\necho '[vk-validation]   error ids: {ids}'\nexit {status}\n")
        os.chmod(stub, os.stat(stub).st_mode | stat.S_IXUSR)
        with contextlib.redirect_stdout(io.StringIO()):
            seen = faults.judge(faults.Fault(fault_file(root, f"spyro-1:validation-live={want}")), "/build", "/out")
        return seen and [wanted == got for _g, _r, wanted, got, _f in seen]

    yield "the message a fault names proves it", scored("FAIL:SYNC-A", 1, "FAIL", "7xVUID-b-1 2xSYNC-A") == [True]
    yield "another message does not", scored("FAIL:SYNC-A", 1, "FAIL", "7xVUID-b-1") == [False]
    yield "a leg that did not engage does not", scored("FAIL:SYNC-A", 3, "VACUOUS: no present") == [False]
    yield "a failed leg with exit 0 does not", scored("FAIL:SYNC-A", 0, "FAIL", "2xSYNC-A") == [False]
    yield "a green leg is a pass", scored("PASS", 0, "PASS") == [True]
    yield "a skipped leg judges nothing", scored("PASS", 64, "SKIP: no layer") is None


def scorer_cases(root):
    """Yield (name, held) for the scorer, with a stub in the check's place."""
    stub, args = os.path.join(root, "stub.sh"), os.path.join(root, "args")
    faults.CHECK = stub

    def scored(rows, status, verdict):
        with open(stub, "w", encoding="utf-8") as f:
            f.write(f"#!/bin/sh\necho \"$@\" >'{args}'\necho '[live-present] game=spyro-1 row=wide leg=inline {verdict}'\nexit {status}\n")
        os.chmod(stub, os.stat(stub).st_mode | stat.S_IXUSR)
        with contextlib.redirect_stdout(io.StringIO()):
            return [want == got for _g, _r, want, got, _f in faults.judge(faults.Fault(fault_file(root, rows)), "/build", "/out")]

    pixels = "verdict=FAIL cause=pixels reason=4 of 4 images differ"
    yield "a difference in pixels proves a pixel fault", scored("spyro-1:wide=FAIL:pixels", 1, pixels) == [True]
    yield "another scene does not", scored("spyro-1:wide=FAIL:pixels", 1, "verdict=FAIL cause=scenes reason=x") == [False]
    yield "a crash does not", scored("spyro-1:wide=FAIL:pixels", 1, "verdict=FAIL cause=exited reason=the run exited 139") == [False]
    yield "a refusal without a cause does not", scored("spyro-1:wide=FAIL:pixels", 1, "verdict=FAIL reason=4 images differ") == [False]
    yield "a verdict its exit status contradicts does not", scored("spyro-1:wide=FAIL:pixels", 0, pixels) == [False]
    yield "another vacuous row does not", scored("spyro-1:wide=VACUOUS:arm", 1, "verdict=VACUOUS cause=setup reason=x") == [False]
    yield "a busy machine proves nothing", scored("spyro-1:wide=FAIL:pixels", 64, "verdict=BUSY cause=load reason=x") == [False]
    yield "a pass is a pass", scored("spyro-1:wide=PASS", 0, "verdict=PASS pictures=4") == [True]
    with open(args, encoding="utf-8") as f:
        yield "a fault runs against the build", "--against=/build" in f.read()
    scored("spyro-1:wide@self=PASS", 0, "verdict=PASS pictures=4")
    with open(args, encoding="utf-8") as f:
        yield "@self runs without a second build", "--against" not in f.read()
    for rows in ("spyro-1:wide=FAIL", "spyro-1:wide=VACUOUS", "spyro-1:wide=PASS:pixels"):
        try:
            faults.Fault(fault_file(root, rows))
            yield f"{rows} is no Rows: line", False
        except SystemExit:
            yield f"{rows} is no Rows: line", True
    yield from leg_cases(root)
    yield "a row without a fault is named", ("spyro-1", "direct") in faults.unproven_rows([])


def main():
    """Run every case; return the exit status."""
    bad = total = 0
    with tempfile.TemporaryDirectory() as root:
        bench = Bench(os.path.join(root, "checkout"))
        for group in (row_cases(bench), argument_cases(bench), scorer_cases(root)):
            for name, held in group:
                total += 1
                if not held:
                    bad += 1
                    print(f"FAIL {name}" + ("" if group.__name__ == "scorer_cases" else f": exit {bench.status}\n{bench.text}"))
    print(f"test_live_present_ab: {total} cases, {bad} wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
