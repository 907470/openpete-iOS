#!/usr/bin/env python3
"""tests/harness/test_level_memory.py - the rows that compare a level's memory
by hash go red on a spoiled hash and on a changed byte of every piece of it.

Short runs (--truncate) of games/<game>/oracle.conf through the
real gate and the real program:

  sound    the golden as it is: exit 4, past the record the faults are at
  hash     a copy of the golden with one digit of one record's `.mem` hash
           changed and its manifest renewed, in a checkout of links whose own
           list of digests names it: exit 2 at that record
  piece    the first byte of each piece the sidecar names, which no region of
           the manifest holds, overwritten in openpete's RAM at that record
           (OPENPETE_PSXTRACE_POKE): exit 2 at that record

A comparison that always says equal, or a hash that leaves a piece out, fails
here; the gate's stored numbers alone would not show it.

Usage: test_level_memory.py [GAME...] (OPENPETE_BIN and OPENPETE_BIOS as the gate's)
Exit: 0 every case as it must; 1 one was not; 64 a golden or openpete is missing, and no case ran.
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "tools")]
import hostenv  # noqa: E402
import oracle_goldens  # noqa: E402
import test_golden_identity as identity  # noqa: E402

NAME = "psxtrace-demo-20k.bin"
RECORD = 100
VBLS = 1500


def spoiled(golden, scratch):
    """Write a copy of GOLDEN into SCRATCH whose hash of RECORD has another last digit, and return it."""
    copy = scratch / NAME
    for side in golden.parent.glob(NAME + "*"):
        if side.suffix not in (".mem", ".json"):
            (scratch / side.name).symlink_to(side)
    text = Path(f"{golden}.mem").read_text()
    changed, n = re.subn(rf"^({RECORD} {RECORD} [0-9a-f]{{15}})([0-9a-f])$", lambda m: m[1] + ("1" if m[2] == "0" else "0"), text, flags=re.M)
    if n != 1:
        raise SystemExit(f"test_level_memory: {golden}.mem has {n} rows of record {RECORD}")
    Path(f"{copy}.mem").write_text(changed)
    manifest = json.loads(Path(f"{golden}.json").read_text())
    manifest["files"][NAME + ".mem"] = hashlib.sha256(changed.encode()).hexdigest()
    Path(f"{copy}.json").write_text(json.dumps(manifest))
    return copy


def gate(game, golden, binary, poke=None, tree=ROOT):
    """Run the gate of the checkout TREE on the first VBLs of GOLDEN, with one byte of RAM overwritten for POKE; return its exit code and output."""
    env = dict(os.environ, OPENPETE_BIN=binary)
    if poke:
        env.update(OPENPETE_PSXTRACE_POKE=poke, OPENPETE_ORACLE_ALLOW_KNOBS="control: a changed byte")
    run = subprocess.run([tree / "tests/harness/check_psx_oracle.sh", "--game", game, "--recipe", f"games/{game}/oracle.conf",
                          "--truncate", str(VBLS), golden], cwd=tree, env=env, text=True, errors="replace", stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return run.returncode, run.stdout


def judged(game, case, code, printed, good):
    """Print a case's result, with the gate's last lines when it is not GOOD; return 1 then, else 0."""
    print(f"test_level_memory: {game}: {case}: exit {code}: {'ok' if good else 'WRONG'}", flush=True)
    if not good:
        print("\n".join("    " + line[:200] for line in printed.splitlines()[-8:]))
    return int(not good)


def main():
    """Run every case of the games named on the command line, of all three without one."""
    hostenv.sandbox()
    binary = os.environ.get("OPENPETE_BIN", "build/linux-release/openpete")
    failed = 0
    red = re.compile(rf"FAIL verifier: .*: memory at frame={RECORD} ")
    goldens = {game: oracle_goldens.own_set(game, NAME) for game in sys.argv[1:] or ("spyro-1", "spyro-2", "spyro-3")}
    # Before the first case: a skip never stands for a case that ran.
    for need in [ROOT / binary, *(Path(f"{golden}{side}") for golden in goldens.values() for side in ("", ".mem"))]:
        if not need.is_file():
            print(f"test_level_memory: SKIP: no {need}", file=sys.stderr)
            return 64
    for game, golden in goldens.items():
        code, printed = gate(game, golden, binary)
        compared = re.search(r"level memory: (\d+) records compared, 0 differ", printed)
        failed += judged(game, "the golden as it is", code, printed, code == 4 and compared is not None and int(compared[1]) > RECORD)
        with tempfile.TemporaryDirectory() as scratch:
            copy = spoiled(golden, Path(scratch))
            code, printed = gate(game, copy, binary, tree=identity.holding(Path(scratch) / "checkout", game, copy))
        failed += judged(game, f"another hash at record {RECORD}", code, printed, code == 2 and red.search(printed) is not None)
        with open(f"{golden}.mem", encoding="ascii") as sidecar:
            pieces = re.findall(r" (0x[0-9A-F]{8}):0x[0-9A-F]{8}", sidecar.readline())
        failed += judged(game, f"{len(pieces)} pieces named", 0, "", len(pieces) > 1)
        for low in pieces:
            code, printed = gate(game, golden, binary, f"{low}:0xA5:{RECORD}")
            failed += judged(game, f"a changed byte at {low}", code, printed, code == 2 and red.search(printed) is not None)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
