#!/usr/bin/env python3
"""Plant each fault of tests/harness/live_present_faults/ into a binary of its own and check that check_live_present_ab.sh or check_vk_validation.sh refuses it.

usage: live_present_faults.py [--check | --list] [--only NAME[,NAME...]]
                              [--build-dir DIR] [--out DIR] [--one-at-a-time]

A fault is a unified diff of one engine source, applied to a copy by
tests/sched/present/apply_mutant.py. Its text before the first `---` line
says what it breaks and holds one `Rows:` line naming each row it is judged
on and the verdict that row must give, a refusal with the cause= word of the
judge's line that proves the fault was seen:

    Rows: spyro-1:wide=FAIL:pixels spyro-1:direct=PASS

A refusal for any other cause is a wrong verdict: a build that exits, shows
another scene or drops a trace says nothing about the comparison of pixels. A
row marked =PASS states what the fault does not reach, so the row beside it
is the one that sees it. A row spelled spyro-1:direct@self=FAIL:pixels runs
the faulty build against itself; every other runs it against --build-dir. A
row spelled spyro-1:validation-LEG=FAIL:ID is that leg of
check_vk_validation.sh, which judges the faulty build alone; ID is a message id
the layer must report as an error.

The source copy is compiled with the command compile_commands.json gives
for the original, and the binary is linked with the build's own link command
with that object in the original's place, so the build directory is read and
never written. An object older than its source would make the binary differ
by more than the fault, so such a build is refused. --check only applies the
patches (no compile, no run) and names each manifest row no fault must be
refused by, the eager rows of UNPROVEN apart; a change to the engine that
breaks a patch fails there and refreshes the patch.

OUT may not lie in a per-user directory of the game (~/.local/share/openpete):
the sandbox refuses a mods directory there. Prints one line per row and a
table, also written to OUT/faults.tsv. Exit 0
when every row gave its verdict, 1 otherwise, 64 when the check skipped
(no xvfb-run, disc or build) or when a row was BUSY and no other was wrong.
--one-at-a-time is passed on to the check.
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys

from live_present_judge import manifest_rows

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FAULTS = os.path.join(ROOT, "tests", "harness", "live_present_faults")
APPLY = os.path.join(ROOT, "tests", "sched", "present", "apply_mutant.py")
CHECK = os.path.join(ROOT, "tests", "harness", "check_live_present_ab.sh")
VALIDATION = os.path.join(ROOT, "tests", "harness", "check_vk_validation.sh")
ROW = re.compile(r"^(spyro-\d):([\w-]+)(@self)?=(PASS|(?:FAIL|VACUOUS):[\w-]+)$")
VERDICT = re.compile(r"^\[live-present\] game=(\S+) row=(\S+) leg=\w+ verdict=(\w+)(?: cause=(\w+))? ?(.*)$", re.M)
# The eager faults are planted on Spyro 1 alone: a run of these takes up to two minutes.
UNPROVEN = {("spyro-2", "eager"), ("spyro-3", "eager")}


class Fault:
    """One patch: its name, target source, description and expected rows."""

    def __init__(self, path):
        """Read a patch and its Rows: line; a malformed one ends the run."""
        self.path = path
        self.name = os.path.basename(path)[:-len(".patch")]
        with open(path, encoding="utf-8") as f:
            text = f.read()
        head, _, diff = text.partition("\n--- ")
        self.target = re.search(r"^\+\+\+ b/(\S+)", diff, re.M).group(1)
        rows = re.search(r"^Rows: (.+)$", head, re.M)
        self.what = " ".join(ln for ln in head.splitlines() if ln and not ln.startswith("Rows: "))
        self.rows = [ROW.match(t) for t in rows.group(1).split()] if rows else []
        if not self.rows or None in self.rows:
            sys.exit(f"live_present_faults: {self.name}: no valid Rows: line")
        self.rows = [m.groups() for m in self.rows]

    def plant(self, out):
        """Write the faulty copy of the target into a directory; return its path."""
        os.makedirs(out, exist_ok=True)
        dst = os.path.join(out, os.path.basename(self.target))
        subprocess.run([sys.executable, APPLY, self.name, os.path.join(ROOT, self.target), self.path, dst],
                       check=True)
        return dst


def compile_entry(build, target):
    """Return (working directory, argument list, object path) of a source's compile command."""
    with open(os.path.join(build, "compile_commands.json"), encoding="utf-8") as f:
        for e in json.load(f):
            if os.path.realpath(e["file"]) == os.path.realpath(os.path.join(ROOT, target)):
                argv = shlex.split(e["command"])
                return e["directory"], argv, argv[argv.index("-o") + 1]
    sys.exit(f"live_present_faults: {target} is not in {build}/compile_commands.json")


def build_fault(fault, build, out):
    """Compile the faulty source and link it into OUT/openpete, beside links to the build's game modules and mod SDK."""
    src = fault.plant(out)
    cwd, argv, obj = compile_entry(build, fault.target)
    new_obj = os.path.join(out, "fault.o")
    argv[argv.index("-o") + 1] = new_obj
    argv[argv.index("-c") + 1] = src
    argv[1:1] = ["-iquote", os.path.dirname(os.path.join(ROOT, fault.target))]
    subprocess.run(["nice", "-n", "10"] + argv, cwd=cwd, check=True)
    link = subprocess.run(["ninja", "-t", "commands", "openpete"], cwd=build, check=True,
                          capture_output=True, text=True).stdout.splitlines()[-1]
    words = [w for w in shlex.split(link) if w not in (":", "&&")]
    words[words.index("-o") + 1] = os.path.join(out, "openpete")
    if obj in words:
        words[words.index(obj)] = new_obj
    else:   # a member of a static library: the object defines its symbols first
        words.insert(next(i for i, w in enumerate(words) if w.endswith(".o")), new_obj)
    subprocess.run(["nice", "-n", "10"] + words, cwd=build, check=True)
    for name in os.listdir(build):
        if name.endswith("-recomp.so") or name == "sdk":
            link_to = os.path.join(out, name)
            if os.path.lexists(link_to):
                os.unlink(link_to)
            os.symlink(os.path.join(build, name), link_to)


def check_fresh(build):
    """End the run when a build's binary is not the one its sources make now."""
    plan = subprocess.run(["ninja", "-n", "openpete"], cwd=build, capture_output=True, text=True)
    stale = [ln for ln in plan.stdout.splitlines() if re.search(r"Building C(XX)? object|Linking", ln)]
    if plan.returncode or stale:
        sys.exit(f"live_present_faults: {build} is not up to date ({len(stale)} step(s) to do); build it first")


def unproven_rows(faults):
    """Return the manifest rows no fault must be refused by, UNPROVEN left out."""
    proven = {(game, row) for f in faults for game, row, _self, want in f.rows if want != "PASS"}
    rows = {(game, r[0]) for game in ("spyro-1", "spyro-2", "spyro-3")
            for r in manifest_rows(os.path.join(ROOT, "games", game, "corpus", "live-present-ab.manifest"))}
    return sorted(rows - proven - UNPROVEN)


def verdict_of(row, status, text):
    """Return ('PASS' or '<verdict>:<cause>', figures) of a row from the check's output and exit status."""
    hits = [m for m in VERDICT.findall(text) if m[1] == row]
    if len(hits) != 1:
        return "NONE", text.strip()[-300:]
    _game, _row, verdict, cause, figures = hits[0]
    if (verdict == "PASS") != (status == 0):
        return f"{verdict}:exit{status}", figures
    return verdict if verdict == "PASS" else f"{verdict}:{cause or 'none'}", figures


def validation_verdict(want, status, text):
    """Return ('PASS' or '<verdict>:<id>', figures) of a leg of check_vk_validation.sh from its output and exit status.

    The id is the wanted one when the layer reported it as an error, else every id it did report.
    """
    line = re.search(r"^\[vk-validation\] .*?(errors=.*)verdict=(\w+)(.*)$", text, re.M)
    if not line:
        return "NONE", text.strip()[-300:]
    counts, verdict, why = line.groups()
    ids = re.search(r"^\[vk-validation\]   error ids: (.*)$", text, re.M)
    seen = re.findall(r"\d+x(\S+)", ids[1]) if ids else []
    figures = f"{counts.strip()}{why} {ids[1] if ids else ''}".strip()
    if (verdict == "PASS") != (status == 0):
        return f"{verdict}:exit{status}", figures
    if verdict == "PASS":
        return verdict, figures
    wanted = want.partition(":")[2]
    return f"{verdict}:{wanted if wanted in seen else ','.join(seen) or 'none'}", figures


def judge(fault, build, out, options=()):
    """Run a fault's rows with the check's options added; return [(game, row, wanted, got, figures)] or None when the check skipped."""
    results = []
    for game, row, on_self, want in fault.rows:
        leg = row.partition("validation-")[2]
        against = [] if on_self else [f"--against={build}"]
        argv = ([VALIDATION, "--game", game, f"--leg={leg}", f"--build-dir={out}"] if leg else
                [CHECK, "--game", game, f"--build-dir={out}", *against,
                 f"--filter={row}", f"--out={os.path.join(out, 'runs', game)}", *options])
        r = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True)
        if r.returncode == 64 and not VERDICT.search(r.stdout):
            print(r.stdout.strip())
            return None
        got, figures = validation_verdict(want, r.returncode, r.stdout) if leg else verdict_of(row, r.returncode, r.stdout)
        results.append((game, row + (on_self or ""), want, got, figures))
        print(f"[fault] {fault.name} {game}:{row}{on_self or ''} want={want} got={got} {figures}", flush=True)
    return results


def main():
    """Parse the arguments, then check, list or judge the faults."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only", default="")
    ap.add_argument("--build-dir", default=os.path.join(ROOT, "build", "linux-release"))
    ap.add_argument("--out", default="")
    ap.add_argument("--one-at-a-time", action="store_true")
    args = ap.parse_args()
    build = os.path.abspath(args.build_dir)
    out = os.path.abspath(args.out or os.path.join(build, "live-present-faults"))
    faults = [Fault(os.path.join(FAULTS, f)) for f in sorted(os.listdir(FAULTS)) if f.endswith(".patch")]
    only = [n for n in args.only.split(",") if n]
    unknown = set(only) - {f.name for f in faults}
    if unknown or not faults:
        sys.exit(f"live_present_faults: no fault named {', '.join(sorted(unknown)) or 'at all'}")
    faults = [f for f in faults if not only or f.name in only]
    if args.list:
        for f in faults:
            print(f"{f.name}: {f.what}")
        return 0
    if args.check:
        bad = 0
        for f in faults:
            try:
                f.plant(os.path.join(out, f.name))
            except subprocess.CalledProcessError:
                bad += 1
        print(f"live_present_faults: {len(faults)} fault(s), {bad} that no longer apply")
        for game, row in unproven_rows(faults):
            bad += 1
            print(f"live_present_faults: no fault must be refused by {game}:{row}")
        return 1 if bad else 0
    if not os.path.exists(os.path.join(build, "openpete")):
        print(f"live_present_faults: SKIP (no build at {build})")
        return 64
    check_fresh(build)
    tsv = os.path.join(out, "faults.tsv")
    os.makedirs(out, exist_ok=True)
    if os.path.exists(tsv):
        os.unlink(tsv)
    table, wrong, busy = [], 0, 0
    for f in faults:
        d = os.path.join(out, f.name)
        build_fault(f, build, d)
        got = judge(f, build, d, ["--one-at-a-time"] if args.one_at_a_time else [])
        os.unlink(os.path.join(d, "openpete"))
        os.unlink(os.path.join(d, "fault.o"))
        if got is None:
            return 64
        for game, row, want, seen, figures in got:
            busy += seen == "BUSY:load"
            wrong += seen not in (want, "BUSY:load")
            table.append("\t".join((f.name, game, row, want, seen, figures)))
    with open(tsv, "w", encoding="utf-8") as fh:
        fh.write("fault\tgame\trow\twanted\tgot\tfigures\n" + "\n".join(table) + "\n")
    print(f"live_present_faults: {len(faults)} fault(s), {len(table)} row verdict(s), {wrong} not as stated, {busy} not judged on a busy machine"
          f" ({tsv})")
    return 1 if wrong else 64 if busy else 0


if __name__ == "__main__":
    sys.exit(main())
