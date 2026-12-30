#!/usr/bin/env python3
"""Where this checkout's own oracle goldens lie, and the digest of a disc.

  oracle_goldens.py disc CUE     print the digest of a disc's tracks

What a golden has to be, its manifest says (tools/reference/golden_manifest.py).
"""
import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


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
    ap.add_argument("verb", choices=("disc",))
    ap.add_argument("cue")
    print(disc_digest(ap.parse_args().cue))
    return 0


if __name__ == "__main__":
    sys.exit(main())
