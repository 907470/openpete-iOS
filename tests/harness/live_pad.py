#!/usr/bin/env python3
"""tests/harness/live_pad.py - a pad stream that uses every control, and what the game has to read of it.

  live_pad.py stream OUT       write the stream (OPENPETE_PAD_STREAM) and print the VBLANK it ends at
  live_pad.py check BK2 LOG    hold a run's recording (--bk2-record) and log to it

The stream presses each button and trigger alone, then moves each stick axis alone over its whole range, then both
sticks at once, with every control let go in between. What is owed for each VBLANK is worked out here from two tables
that openpete does not read: the DualShock's button of each control, and tests/unit/data/stick-response/console.runs,
the measured byte of every axis value. A row of the recording is a VBLANK, and each is compared. The stream counts
VBLANKs from the machine's start and the recording from the game's, so the first press says where the stream begins in
it: a pad that comes late by the same time throughout is not seen here, but by the legs of check_rebind.sh that press
at a record.

The recording holds the bytes openpete staged for the game. That the game's own pad buffer held the same is counted
by openpete at each VBLANK ("slot-0 staging") and owed here.

Exit: 0 PASS, 1 FAIL, 2 VACUOUS."""
import re
import sys
import zipfile
from pathlib import Path

TABLE = Path(__file__).resolve().parents[1] / "unit/data/stick-response/console.runs"
FIRST, HOLD, GAP = 1500, 4, 4                         # the first event's VBLANK, and how long a control is held and let go
BUTTONS = {"a": "Cross", "b": "Circle", "x": "Square", "y": "Triangle", "leftshoulder": "L1", "rightshoulder": "R1", "leftstick": "L3", "rightstick": "R3",
           "dpup": "Up", "dpdown": "Down", "dpleft": "Left", "dpright": "Right", "back": "Select", "start": "Start"}
TRIGGERS = {"lefttrigger": "L2", "righttrigger": "R2"}
AXES = {"leftx": "LStick X", "lefty": "LStick Y", "rightx": "RStick X", "righty": "RStick Y"}
SWEEP = [*range(-32768, 32768, 2048), 32767, 97, -194]


def measured():
    """Return {axis value: byte} of the measured table, which has to hold every value."""
    out = {}
    for line in TABLE.read_text().splitlines():
        if line and line[0] != "#":
            first, last, byte = map(int, line.split())
            out.update(dict.fromkeys(range(first, last + 1), byte))
    if len(out) != 65536:
        raise SystemExit(f"[live-pad] {TABLE} holds {len(out)} of 65536 axis values")
    return out


def steps():
    """Return the states of the stream in order, each ({control: value}, the VBLANKs it lasts); a control it does not name is at rest."""
    out = []
    for control in (*BUTTONS, *TRIGGERS, "start"):    # the second Start leaves the menu the first one opened
        out += [({control: 32767 if control in TRIGGERS else 1}, HOLD), ({}, GAP)]
    for axis in AXES:
        out += [*(({axis: value}, HOLD) for value in SWEEP), ({}, GAP)]
    out += [*((dict(zip(AXES, (v, -v - 1, -v - 1, v))), HOLD) for v in SWEEP[::4]), ({}, GAP)]
    return out


def events():
    """Return the stream's events, [(VBLANK, control, value)]: the game reads each at that VBLANK for the first time."""
    out, now, held = [(FIRST, axis, 0) for axis in AXES], FIRST + GAP, {}
    for state, lasts in steps():
        out += [(now, control, state.get(control, 0)) for control in sorted({*held, *state}) if state.get(control, 0) != held.get(control, 0)]
        now, held = now + lasts, state
    return out


def owed():
    """Return what the game reads from the stream's first VBLANK on, one (axes, pressed buttons) a VBLANK."""
    byte = measured()
    return [({AXES[a]: byte[state.get(a, 0)] for a in AXES}, {(BUTTONS | TRIGGERS)[c] for c in state if c not in AXES})
            for state, lasts in [({}, GAP), *steps()] for _ in range(lasts)]


def read(movie):
    """Return the recording's rows as owed() has them."""
    lines = zipfile.ZipFile(movie).read("Input Log.txt").decode("ascii").splitlines()
    names = [n.removeprefix("P1 ") for n in next(line for line in lines if line.startswith("LogKey:")).split("#")[2].split("|") if n]
    out = []
    for line in lines:
        if line.startswith("|"):
            *axes, pressed = line.split("|")[2].split(",")
            out.append(({n: int(v) for n, v in zip(names, axes)}, {n for n, c in zip(names[len(axes):], pressed) if c != "."}))
    return out


def judged(rows, log):
    """Return (faults, reasons the run shows nothing) of a run that recorded ROWS and printed LOG."""
    want, faults = owed(), []
    applied = re.search(r"pad-stream: (\d+) event\(s\) applied", log)
    if not applied or int(applied[1]) != len(events()):
        return [], [f"{applied[1] if applied else 'none'} of the stream's {len(events())} events reached the pad"]
    start = next((i for i, (_, buttons) in enumerate(rows) if buttons), None)
    if start is None:
        return ["no button of the stream reached the game"], []
    got = rows[max(start - GAP, 0):max(start - GAP, 0) + len(want)]
    if len(got) < len(want):
        return [], [f"the recording holds {len(got)} of the {len(want)} VBLANKs owed from the first press on"]
    wrong = [i for i, (a, b) in enumerate(zip(want, got)) if a != b]
    if wrong:
        (axes, buttons), (own_axes, own) = want[wrong[0]], got[wrong[0]]
        said = [f"{n} {own_axes.get(n)} for {v}" for n, v in axes.items() if own_axes.get(n) != v]
        said += [f"{n} not pressed" for n in sorted(buttons - own)] + [f"{n} pressed" for n in sorted(own - buttons)]
        faults.append(f"{len(wrong)} of {len(want)} VBLANKs read other bytes, first {wrong[0]} into the stream: {', '.join(said)}")
    staged = re.search(r"slot-0 staging: (\d+) check\(s\), (\d+) mismatch", log)
    if not staged or int(staged[1]) < len(want):
        return faults, ["the game's own pad buffer was not compared at each VBLANK"]
    if int(staged[2]):
        faults.append(f"the game's own pad buffer held other bytes at {staged[2]} VBLANKs")
    return faults, []


def main(argv):
    """Do what the arguments ask and return the exit code."""
    if len(argv) == 2 and argv[0] == "stream":
        # An event reaches the game at the first VBLANK after its time.
        Path(argv[1]).write_text("".join(f"{vbl - 0.5} {control} {value}\n" for vbl, control, value in events()))
        print(FIRST + len(owed()))
        return 0
    if len(argv) != 3 or argv[0] != "check":
        print(__doc__, file=sys.stderr)
        return 1
    faults, nothing = judged(read(argv[1]), Path(argv[2]).read_text(errors="replace"))
    if faults or nothing:
        print("; ".join(faults or nothing))
        return 1 if faults else 2
    print(f"{len(owed())} VBLANKs, {len(events())} events: each button, trigger and stick value read as owed")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
