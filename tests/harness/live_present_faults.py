#!/usr/bin/env python3
"""Plant each fault of tests/harness/live_present_faults/ into a binary of its own and check that check_live_present_ab.sh refuses it.

usage: live_present_faults.py [--check | --list] [--only NAME[,NAME...]]
                              [--build-dir DIR] [--out DIR]

A fault is a unified diff of one engine source, applied to a copy by
tests/sched/present/apply_mutant.py. Its text before the first `---` line
says what it breaks and holds one `Rows:` line naming each row it is judged
on and the verdict that row must give:

    Rows: spyro-1:wide=FAIL spyro-1:direct=PASS

A row marked =PASS states what the fault does not reach, so the row beside
it is the one that sees it. A run that ended with an error is reported as
EXITED, whatever its row wanted: a build that does not run proves nothing
about the comparison. A row spelled spyro-1:direct@self=FAIL runs the
faulty build against itself; every other runs it against --build-dir.

The source copy is compiled with the command compile_commands.json gives
for the original, and the binary is linked with the build's own link command
with that object in the original's place, so the build directory is read and
never written. --check only applies the patches (no compile, no run); a
change to the engine that breaks one fails there and refreshes the patch.

OUT may not lie in a per-user directory of the game (~/.local/share/openpete):
the sandbox refuses a mods directory there. Prints one line per row and a
table, also written to OUT/faults.tsv. Exit 0
when every row gave its verdict, 1 otherwise, 64 when the check skipped
(no xvfb-run, disc or build).
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FAULTS = os.path.join(ROOT, "tests", "harness", "live_present_faults")
APPLY = os.path.join(ROOT, "tests", "sched", "present", "apply_mutant.py")
CHECK = os.path.join(ROOT, "tests", "harness", "check_live_present_ab.sh")
ROW = re.compile(r"^(spyro-\d):([\w-]+)(@self)?=(PASS|FAIL|VACUOUS)$")
VERDICT = re.compile(r"^\[live-present\] game=(\S+) row=(\S+) .*?verdict=(\w+) ?(.*)$", re.M)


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


def judge(fault, build, out):
    """Run a fault's rows; return [(game, row, wanted, got, figures)] or None when the check skipped."""
    results = []
    for game, row, on_self, want in fault.rows:
        against = out if on_self else build
        r = subprocess.run([CHECK, "--game", game, f"--build-dir={out}", f"--against={against}",
                            f"--filter={row}", f"--out={os.path.join(out, 'runs', game)}"],
                           cwd=ROOT, capture_output=True, text=True)
        if r.returncode == 64:
            print(r.stdout.strip())
            return None
        hits = [m for m in VERDICT.findall(r.stdout) if m[1] == row]
        got, figures = (hits[-1][2], hits[-1][3]) if hits else ("NONE", r.stdout.strip()[-300:])
        if re.search(r"the run exited \d+", figures):
            got = "EXITED"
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
        return 1 if bad else 0
    if not os.path.exists(os.path.join(build, "openpete")):
        print(f"live_present_faults: SKIP (no build at {build})")
        return 64
    table, wrong = [], 0
    for f in faults:
        d = os.path.join(out, f.name)
        build_fault(f, build, d)
        got = judge(f, build, d)
        os.unlink(os.path.join(d, "openpete"))
        os.unlink(os.path.join(d, "fault.o"))
        if got is None:
            return 64
        for game, row, want, seen, figures in got:
            wrong += want != seen
            table.append("\t".join((f.name, game, row, want, seen, figures)))
    with open(os.path.join(out, "faults.tsv"), "w", encoding="utf-8") as fh:
        fh.write("fault\tgame\trow\twanted\tgot\tfigures\n" + "\n".join(table) + "\n")
    print(f"live_present_faults: {len(faults)} fault(s), {len(table)} row verdict(s), {wrong} not as stated"
          f" ({out}/faults.tsv)")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
