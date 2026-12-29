#!/usr/bin/env python3
"""The digests of the oracle goldens no script can capture again.

baselines/oracle/earlier-goldens.sha256 holds one line per golden: a digest over every
file of it, and its name (<game>/<golden>, <game>/soak/<session>). The gate
refuses a golden whose files are not exactly those, so a row added to a
sidecar, doubled, zeroed or dropped is seen before openpete starts. A golden
of the reference this checkout builds carries a manifest instead
(tools/reference/golden_manifest.py).

  oracle_goldens.py check GAME TRACE [LABEL=FILE...]   exit 0 when it is the pinned golden
  oracle_goldens.py pin GAME TRACE [LABEL=FILE...]     add the golden, or say what changed
  oracle_goldens.py name GAME TRACE                    print the golden's name
  oracle_goldens.py disc CUE                           print the digest of a disc's tracks

LABEL=FILE names a file the row reads that does not lie beside the trace: the
card it boots with, the movie, the recipe. Logs and lock files are left out.
"""
import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/reference"))
import sidecar_check  # noqa: E402

PINS = ROOT / "baselines/oracle/earlier-goldens.sha256"
LEFT_OUT = (".log", ".lock", ".json")


def own_set(game, name):
    """Return the path of the golden NAME that this checkout's recorder makes, which lies in a folder of the recorder's id."""
    recorder = subprocess.run([ROOT / "tools/reference/reference_id.sh"], check=True, stdout=subprocess.PIPE, text=True).stdout.strip()
    return ROOT / f"tests/golden/{game}/ares/{recorder[:8]}/{name}"


def name_of(game, trace):
    """Return the golden's name: a soak session's is its folder's, one of a reference's folder carries the reference, not the recorder's id."""
    trace = Path(trace)
    folder = trace.parent.parent if re.fullmatch("[0-9a-f]{8}", trace.parent.name) else trace.parent
    if trace.name != "trace.bin" and folder.parent.name == game:
        return f"{game}/{folder.name}/{trace.name.rsplit('.', 1)[0]}"
    return f"{game}/soak/{trace.parent.name}" if trace.name == "trace.bin" else f"{game}/{trace.name.rsplit('.', 1)[0]}"


def digest(trace, extra=()):
    """Return one SHA-256 over the names and contents of every file of the golden at TRACE and the EXTRA (label, path) pairs."""
    trace = Path(trace)
    if trace.name == "trace.bin":
        # A session's folder is the golden's own: its recipe, card, movies and their flags too.
        files = [(p.name, p) for p in trace.parent.iterdir() if p.is_file() and not p.name.endswith(LEFT_OUT)]
    else:
        files = [(p.name[len(trace.name):] or "trace", p) for p in trace.parent.iterdir()
                 if p.name.startswith(trace.name) and p.name[len(trace.name):len(trace.name) + 1] in ("", ".")
                 and p.is_file() and not p.name.endswith(LEFT_OUT)]
    whole = hashlib.sha256()
    for label, path in sorted(files) + sorted((f"={label}", Path(path)) for label, path in extra):
        whole.update(f"{label} {hashlib.sha256(path.read_bytes()).hexdigest()}\n".encode())
    return whole.hexdigest()


def disc_digest(cue):
    """Return one SHA-256 over the tracks of the disc CUE describes: the files it names, else the ones beside it.

    A cue may name its track by the name it was dumped under."""
    cue = Path(cue)
    named = [cue.parent / n for n in re.findall(r'^\s*FILE\s+"([^"]+)"', cue.read_text(errors="replace"), re.M)] if cue.suffix == ".cue" else [cue]
    tracks = [p for p in named if p.is_file()]
    if len(tracks) != len(named) or not named:
        tracks = sorted(cue.parent.glob("*.bin"))
    if not tracks:
        raise SystemExit(f"[golden] {cue}: no track of the disc is there")
    whole = hashlib.sha256()
    for track in tracks:
        with open(track, "rb") as f:
            whole.update(hash_file(f))
    return whole.hexdigest()


def hash_file(f):
    """Return the SHA-256 of an open file, read in blocks."""
    h = hashlib.sha256()
    for block in iter(lambda: f.read(1 << 20), b""):
        h.update(block)
    return h.digest()


def read_pins():
    """Return {name: digest}."""
    lines = PINS.read_text().splitlines() if PINS.exists() else []
    return dict(reversed(line.split("  ", 1)) for line in lines if line and not line.startswith("#"))


def main():
    """Run the command and return its exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("verb", choices=("check", "pin", "disc", "name"))
    ap.add_argument("game", help="the game, or the cue of `disc`")
    ap.add_argument("trace", nargs="?")
    ap.add_argument("extra", nargs="*")
    a = ap.parse_args()
    if a.verb == "disc":
        print(disc_digest(a.game))
        return 0
    if a.verb == "name":
        print(name_of(a.game, a.trace))
        return 0
    name, pins = name_of(a.game, a.trace), read_pins()
    found = digest(a.trace, [x.split("=", 1) for x in a.extra])
    if a.verb == "check":
        if pins.get(name) != found:
            print(f"[golden] {a.trace}: {'its files are not the pinned ones' if name in pins else 'no digest is pinned'} for {name}", file=sys.stderr)
            return 2
        print(f"[golden] {name}: every file as pinned ({found[:12]})")
        return 0
    if name in pins and pins[name] != found:
        print(f"[golden] {name} is pinned with other files; its line is not replaced", file=sys.stderr)
        return 2
    unsound = sidecar_check.problems(a.trace)
    if unsound:
        print("\n".join(f"[golden] {name}: {line}" for line in unsound), file=sys.stderr)
        return 2
    pins[name] = found
    PINS.write_text("# One digest per golden of the reference no script runs any more; tools/oracle_goldens.py.\n"
                    + "".join(f"{d}  {n}\n" for n, d in sorted(pins.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
