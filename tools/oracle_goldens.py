#!/usr/bin/env python3
"""Where this checkout's own oracle goldens lie, which they are, and the digest of a disc.

  oracle_goldens.py disc CUE                 print the digest of a disc's tracks
  oracle_goldens.py pin GAME GOLDEN [FILE]   write the golden's line into FILE

What a golden has to be, its manifest says (tools/reference/golden_manifest.py).
Which manifest that is, baselines/oracle/goldens.sha256 says: the goldens are
no part of the repository, their digests are, so another recording under the same
name is seen as a changed line.
"""
import argparse
import fcntl
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


PINS = ROOT / "baselines/oracle/goldens.sha256"
HEAD = """# One line per oracle golden: the SHA-256 of its manifest (<golden>.json), which holds
# that of each of its files. scripts/capture_golden.sh writes the line of what it
# captured; the gate takes no golden whose manifest is another
# (tools/oracle_goldens.py, tools/reference/golden_manifest.py).
"""


def pin_name(game, golden):
    """Return the name a golden's line has: its game and what it was named, wherever it lies."""
    return f"{game}/{Path(golden).name.removeprefix('psxtrace-').removesuffix('.bin')}"


def read_pins(path):
    """Return {name: digest} of the lines of PATH; an absent file holds none."""
    lines = Path(path).read_text().splitlines() if Path(path).exists() else []
    return dict(reversed(line.split("  ", 1)) for line in lines if line and line[0] != "#")


def pinned(game, golden, path):
    """Return why the golden's manifest is not the one PATH holds for its name, or None."""
    name, held = pin_name(game, golden), read_pins(path)
    if name not in held:
        return f"{path} has no line for {name}"
    if held[name] != hashlib.sha256(Path(f"{golden}.json").read_bytes()).hexdigest():
        return f"its manifest is not the one {path} holds for {name}: it is another recording"
    return None


def pin(game, golden, path):
    """Write the line of the golden into PATH, in the place of the one its name had; one writer at a time."""
    with open(path, "a+", encoding="ascii") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        held = read_pins(path)
        held[pin_name(game, golden)] = hashlib.sha256(Path(f"{golden}.json").read_bytes()).hexdigest()
        f.truncate(0)
        f.write(HEAD + "".join(f"{digest}  {name}\n" for name, digest in sorted(held.items())))


def own_set(game, name):
    """Return the path of the golden NAME that this checkout's recorder makes, which lies in a folder of the recorder's id."""
    recorder = subprocess.run([ROOT / "tools/reference/reference_id.sh"], check=True, stdout=subprocess.PIPE, text=True).stdout.strip()
    return ROOT / f"tests/golden/{game}/ares/{recorder[:8]}/{name}"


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


def main():
    """Run the command and return its exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    verbs = ap.add_subparsers(dest="verb", required=True)
    verbs.add_parser("disc").add_argument("cue")
    p = verbs.add_parser("pin")
    p.add_argument("game")
    p.add_argument("golden")
    p.add_argument("file", nargs="?", default=PINS)
    a = ap.parse_args()
    if a.verb == "disc":
        print(disc_digest(a.cue))
    else:
        pin(a.game, a.golden, a.file)
    return 0


if __name__ == "__main__":
    sys.exit(main())
