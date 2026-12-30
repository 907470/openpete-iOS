#!/usr/bin/env python3
"""oracle_program_mutants.py - puts faults into the program and requires a real
run of the gate to turn red.

  oracle_program_mutants.py [--build DIR] [WORD...]   the mutants whose name holds a WORD

oracle_mutants.py weakens the gate's scripts and runs no game, so a call the
program no longer makes stays unseen there. Each mutant here is one change to a
source file: the file is compiled as the build compiled it, linked with the
build's other objects to a program beside the built one, and
check_psx_oracle.sh runs that program over the row the mutant names. The build's
own program runs over each row first and has to come out clean, so a red
run is the mutant's. Nothing in the tree or among the build's objects changes,
and no build runs meanwhile (scripts/lib/build_lock.py). A mutant's program
that a killed run left behind goes at the next start.

Exit 0 when every mutant is noticed by the checks it names and by no other, 2
when one is not, 64 when the build or its commands are missing or no mutant's
row has its golden (a row without skips its own mutants, by name), 75
when a build holds its directory for too long."""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/lib"))
import build_lock  # noqa: E402
import hostenv  # noqa: E402

THUNKS = "games/common/psyq/psyq_thunks.cpp"
WAIT = "        openpete_sched_wait_own(wait);   /* before a callback below can wait itself */\n"
QUERY, RETURN = "    openpete_sched_counter_own(1, sc, own);\n", "        if (answered) openpete_sched_counter_own(0, sc, own);\n"
EARLY, ONCE = "        if (openpete_sched_current_record() < 100u)\n", "        static int s_left = 0;\n        if (openpete_sched_current_record() != 2000u || s_left++)\n"
DISPATCH, HASHES, OWN = "core/psx/dispatch.c", "core/runtime/state_hash.c", "scripts/check_own_timing.sh"
COUNTED, HASHED = "    if (!pure) { s_loop_counted_only++; return; }\n", "    const uint64_t total = gameplay_hash_compute_ex(per);\n"
STORE, MARK = "word_gate(1, addr); rg_stores()->write_%s(addr, value);", "    s_cd_at_anchor = 1;\n    sched_charge_late(cpu);\n"
PORT = "    if (s_gate_depth || s_port_code) return;\n"
PERIOD, HANDED = "    const uint64_t acc = s_spu_clk_frac + (uint64_t)wait * 527722650u;\n", "    return (int)(acc / 715909u);\n"
GUEST = "run_as(0, s_recomp_module->dispatch, cpu, addr)"
# The rows: the gate's arguments, and its exit code for a program without a fault.
DEMO = (("--game", "spyro-1", "--truncate", "8000"), 4)
SAVE, LOAD = ((("--game", "spyro-3", "--recipe", f"games/spyro-3/oracle-card-{name}.conf"), 0) for name in ("save", "load"))
RANDOM = (("--game", "spyro-2", "--recipe", "games/spyro-2/oracle-autumn-plains-random.conf", "--truncate", "2100"), 4)
PLAYED = (RANDOM[0][:4], 0)
# The demo on openpete's own timing against its stored digests.
OWN2, OWN3 = (((OWN, game), 0) for game in ("spyro-2", "spyro-3"))
AT = "the block of the row the fault acts at"
# What a run that stops at a difference shows beside it.
STOPS = ["complaints", "exit", "records", "replay", "verifier"]
# name, row, file, the texts changed and what each becomes, the checks that have to notice.
MUTANTS = (
    # On the recorded clock the SPU clock's check counts its waits against the wait returns compared, so it goes red with them.
    ("no comparison of openpete's own VSync", DEMO, THUNKS, {WAIT: "", QUERY: "", RETURN: ""}, ["own-spu-clock", "own-vsync"]),
    ("no comparison at a wait's return", DEMO, THUNKS, {RETURN: ""}, ["own-spu-clock", "own-vsync"]),
    ("no comparison of the counter from record 100 on", DEMO, THUNKS, {QUERY: EARLY + QUERY, RETURN: EARLY + RETURN}, ["own-spu-clock", "own-vsync"]),
    ("one query never compared though the run goes on", DEMO, THUNKS, {QUERY: ONCE + QUERY}, ["own-vsync"]),
    # One share of the period in 10,000 is some 270 samples over that recording.
    *((f"the SPU's own period is {name}", PLAYED, THUNKS, {PERIOD: PERIOD.replace("527722650", str(period))}, ["own-spu-clock"])
      for name, period in (("1.5 % short", 519806810), ("0.1 % short", 527194927), ("0.01 % short", 527669878), ("0.01 % long", 527775422))),
    ("play hands the SPU 735 samples a VBLANK", PLAYED, THUNKS, {HANDED: "    return 735;\n"}, ["own-spu-clock"]),
    ("the SPU gets no samples at one VBLANK", PLAYED, THUNKS, {HANDED: "    static int s_n = 0;\n    return ++s_n == 3000 ? 0 : (int)(acc / 715909u);\n"}, ["own-spu-clock"]),
    ("a guest body an arm calls counts as the port's", RANDOM, DISPATCH, {GUEST: GUEST.replace("run_as(0", "run_as(1")}, sorted([*STOPS, "tolerated"])),
    ("the port calls guest bodies past the mark", RANDOM, DISPATCH, {"s_recomp_handed.dispatch = guest_body;": "s_recomp_handed.dispatch = m->dispatch;"},
     sorted([*STOPS, "tolerated"])),
    ("a VBLANK due at a store is delivered after it", SAVE, DISPATCH,
     {STORE % size: f"rg_stores()->write_{size}(addr, value); word_gate(1, addr);" for size in ("word", "half", "byte")}, STOPS),
    ("the renderer's own loads are counted", RANDOM, DISPATCH, {PORT: "    if (s_gate_depth) return;\n"}, sorted([*STOPS, "tolerated"])),
    ("a VBLANK charged at the anchor belongs to the record before", LOAD, THUNKS, {MARK: "".join(MARK.splitlines(True)[::-1])}, sorted([*STOPS, "level-memory"])),
    ("one VBLANK of play comes inside a tick's work", OWN3, THUNKS,
     {COUNTED: "    if (!pure && s_loop_counted_only++ != 100u) return;\n    if (!pure) std::fprintf(stderr, \"planted at row %u\\n\", openpete_frame + 1u);\n"}, [AT]),
    ("one byte of one region is another for one tick", OWN2, HASHES,
     {HASHED: "    uint8_t* at = openpete_psx_get_ram() + (openpete_state_regions[0].start & 0x1FFFFFu);\n"
              "    if (frame == 20000u) { *at ^= 1u; fprintf(stderr, \"planted at row %u\\n\", frame); }\n"
              + HASHED + "    if (frame == 20000u) *at ^= 1u;\n"}, [AT, "g_LevelIndex alone"]),
)


def run(command, **more):
    """Run COMMAND and return the finished process, its output as text."""
    return subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False, **more)


def clear_left(build):
    """Remove from BUILD the programs of runs that are no more."""
    for left in build.glob("openpete-mutant-*"):
        if not Path("/proc", left.name.rpartition("-")[2]).exists():
            left.unlink(missing_ok=True)


def compile_command(build, source, copy, output):
    """Return the command that compiles COPY as BUILD compiled SOURCE, into OUTPUT, and the object it stands in for."""
    entry = next(e for e in json.loads((build / "compile_commands.json").read_text()) if Path(e["file"]) == ROOT / source)
    words = shlex.split(entry["command"])
    held = words[words.index("-o") + 1]
    words[words.index("-o") + 1] = str(output)
    words = [str(copy) if w == entry["file"] else w for w in words]
    return [*words, f"-I{(ROOT / source).parent}"], held


def link_command(build, held, instead, program):
    """Return the build's link command with the object INSTEAD of HELD and PROGRAM as its output.

    An object the build puts into a library is named before the libraries, so that nothing asks for the library's."""
    said = run(["ninja", "-C", str(build), "-t", "commands", "-s", "openpete"], cwd=ROOT).stdout
    for part in said.split("&&"):
        words = shlex.split(part) if " -o openpete " in part else []
        if words:
            words[words.index("-o") + 1] = str(program)
            return [str(instead) if w == held else w for w in words] if held in words else [words[0], str(instead), *words[1:]]
    raise LookupError("the build does not say how it links openpete")


def judged(program, row):
    """Return (exit code, the checks that failed) of the gate's run of PROGRAM over ROW.

    Of a row of the own-timing check, in their place: whether the first block that differs is the one that holds the
    row at which the fault said it acts, and the region that differs when it is one alone."""
    if row[0][0] == OWN:
        with tempfile.TemporaryDirectory(prefix="oracle-own-") as kept:
            said = run([OWN, str(program), "stored", row[0][1]], cwd=ROOT, env=dict(os.environ, OPENPETE_OWN_TIMING_KEEP=kept))
            log = Path(kept, "program.log")
            acts = re.findall(r"^planted at row (\d+)$", log.read_text(errors="replace") if log.exists() else "", re.M)
        block, one = re.search(r"from rows (\d+) (\d+) on", said.stdout), re.search(r"\b1 regions differ: ([^\s;]+)$", said.stdout, re.M)
        if not block and not acts:
            return said.returncode, []
        there = block and len(acts) == 1 and int(block[1]) <= int(acts[0]) <= int(block[2])
        return said.returncode, [AT if there else f"{block[0] if block else 'no block'}, planted at {acts}", *([f"{one[1]} alone"] if one else [])]
    said = run(["tests/harness/check_psx_oracle.sh", *row[0]], cwd=ROOT, env=dict(os.environ, OPENPETE_BIN=str(program)))
    return said.returncode, sorted(set(re.findall(r"^\[psx-oracle\] (?:FAIL|VACUOUS) ([\w-]+):", said.stdout, re.M)))


def tried(build, mutant, work):
    """Build MUTANT, run it and return what came of it, '' when the checks it names alone noticed."""
    _, row, source, lines, notice = mutant
    text = (ROOT / source).read_text()
    if any(text.count(line) != 1 for line in lines):
        return "a text it changes is not there once"
    for line, instead in lines.items():
        text = text.replace(line, instead)
    copy, output = work / Path(source).name, work / "mutant.o"
    copy.write_text(text)
    command, held = compile_command(build, source, copy, output)
    program = build / f"openpete-mutant-{os.getpid()}"
    try:
        for step in (command, link_command(build, held, output, program)):
            done = run(["nice", "-n", "10", *step], cwd=build)
            if done.returncode:
                return "it does not build:\n" + done.stdout[-2000:]
        code, checks = judged(program, row)
    finally:
        program.unlink(missing_ok=True)
    return "" if (code, checks) == (2, notice) else f"exit {code}, noticed by {checks or 'nobody'}"


def main():
    """Run the mutants and return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", type=Path, default=ROOT / "build/linux-release")
    ap.add_argument("words", nargs="*")
    a = ap.parse_args()
    build = a.build.resolve()
    hostenv.sandbox()
    if not (build / "openpete").is_file() or not (build / "compile_commands.json").is_file():
        print(f"oracle_program_mutants: no built program with its compile commands in {build}", file=sys.stderr)
        return 64
    if not build_lock.read(build / "openpete", "oracle_program_mutants"):
        return 75
    clear_left(build)
    mutants = [m for m in MUTANTS if not a.words or any(w in m[0] for w in a.words)]
    for row in dict.fromkeys(m[1] for m in mutants):
        code, checks = judged(build / "openpete", row)
        if code == 64:
            left = [m[0] for m in mutants if m[1] == row]
            print(f"oracle_program_mutants: SKIP {', '.join(left)}: the golden or the disc of {' '.join(row[0])} is missing", file=sys.stderr)
            mutants = [m for m in mutants if m[1] != row]
            continue
        if (code, checks) != (row[1], []):
            print(f"oracle_program_mutants: the build's own program over {' '.join(row[0])}: exit {code}, {checks}", file=sys.stderr)
            return 2
    if not mutants:
        return 64
    bad = 0
    for mutant in mutants:
        with tempfile.TemporaryDirectory(prefix="oracle-program-") as d:
            what = tried(build, mutant, Path(d))
        bad += bool(what)
        print(f"{'UNNOTICED' if what else 'noticed  '} {mutant[0]}{': ' + what if what else ''}", flush=True)
    return 2 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
