#!/usr/bin/env python3
"""tests/harness/test_interrupt_stack.py - every callback openpete runs for an
interrupt starts on the stack the game's own library sets up for it.

The expected address is read from the game's executable: libapi's
ResetCallback calls setjmp on its jump buffer and then stores the interrupt
handler's sp in it (`addiu a0, s0, 0x38; jal setjmp` ... `lui s0; addiu s0;
addiu a0, s0, -4; addiu v0, s0, IMM`). Each game then runs headless for a few
thousand VBLs of its attract demo with OPENPETE_CB_DEBUG=1, which logs sp as a
callback is entered. A callback that starts anywhere else would write its frame
into whatever the interrupted code keeps in sp, which the games' drawing code
uses as a data pointer.

Usage: test_interrupt_stack.py [GAME...]   (OPENPETE_BIN: the program)
Exit: 0 every callback as expected; 1 one was not, or none ran; 2 a game nobody
knows; 64 no program or no disc.
"""
import collections
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/lib"))
import hostenv  # noqa: E402

VBLS = 2500
ENTER = re.compile(r"DBG callback (0x[0-9A-F]{8}) enter .*sp=(0x[0-9A-F]{8})")


def interrupt_sp(exe):
    """Return the sp ResetCallback stores for the interrupt handler, read from the instructions of the PSX executable EXE."""
    data = exe.read_bytes()
    base = struct.unpack_from("<I", data, 0x18)[0]
    words = struct.unpack_from("<%dI" % ((len(data) - 0x800) // 4), data, 0x800)
    found = set()
    for i in range(len(words) - 12):
        # jal setjmp with a0 = s0 + 0x38 in the delay slot, then the reload of s0.
        if words[i] >> 26 != 3 or words[i + 1] != 0x26040038:
            continue
        for j in range(i + 2, i + 10):
            lui, low, buf, top = words[j:j + 4]
            if lui >> 16 == 0x3C10 and low >> 16 == 0x2610 and buf == 0x2604FFFC and top >> 16 == 0x2602:
                signed = ((low & 0xFFFF) ^ 0x8000) - 0x8000
                found.add(((lui & 0xFFFF) << 16) + signed + (top & 0xFFFF))
    if len(found) != 1:
        raise SystemExit(f"test_interrupt_stack: {exe}: {len(found)} places set up an interrupt stack (base {base:#x})")
    return found.pop()


def main():
    """Run the games named on the command line, all three without one."""
    hostenv.sandbox()
    binary = ROOT / os.environ.get("OPENPETE_BIN", "build/linux-release/openpete")
    failed, games = 0, ("spyro-1", "spyro-2", "spyro-3")
    unknown = set(sys.argv[1:]) - set(games)
    if unknown:
        print(f"test_interrupt_stack: unknown argument {', '.join(sorted(unknown))}", file=sys.stderr)
        return 2
    for game in sys.argv[1:] or games:
        build = ROOT / f"games/{game}/{game}/build"
        discs = sorted(build.glob("SC*.cue"))
        if not binary.is_file() or not discs or not (build / "PSX.EXE").is_file():
            print(f"test_interrupt_stack: SKIP: {game}: no program, disc or executable", file=sys.stderr)
            return 64
        want = interrupt_sp(build / "PSX.EXE")
        cmd = [binary, "--headless", "--no-config", "--mods", "", "--mute", "1", "--vibration", "0", "--input-lock", "1",
               "--disc", discs[0], "--disc-cache", "0", "--frame-limit", str(VBLS)]
        with hostenv.mem_claim(cmd):
            run = subprocess.run(cmd, env=dict(os.environ, OPENPETE_CB_DEBUG="1"), text=True, errors="replace",
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        seen = collections.Counter(int(sp, 16) for _, sp in ENTER.findall(run.stdout))
        good = run.returncode == 0 and set(seen) == {want} and seen[want] > VBLS // 2
        failed += not good
        print(f"test_interrupt_stack: {game}: exit {run.returncode}, {sum(seen.values())} callbacks, expected sp {want:#010x}: "
              + ("ok" if good else "WRONG: " + ", ".join(f"{sp:#010x} {n} times" for sp, n in seen.most_common(4))))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
