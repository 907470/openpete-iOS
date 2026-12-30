#!/usr/bin/env python3
"""own_timing.py - what a game's attract demo does on openpete's own timing, stored as digests and compared with a run.

  own_timing.py show CSV FILE     what a run does otherwise than FILE says
  own_timing.py write CSV FILE    store the run, reviewed as a change like any other
  own_timing.py judge CSV FILE LOG CODE
                                  scripts/check_own_timing.sh: `show` for a run that
                                  printed LOG and ended with CODE, told to the run of
                                  tools/oracle_rows.py that the environment names

CSV is what --gameplay-hash-log wrote: a row for each wait for the VBLANK, with
its number, the VBLANK count and a hash of every region of the oracle's manifest.
FILE is games/<game>/manifest/own-timing.txt:

  rows 1001 2000 vblank 1573 9f...   the rows of a block, the VBLANK count of
                                     its last one, the digest of the block
  region g_Spyro 31...               the digest of one region over the whole run

In play openpete delivers a VBLANK where the game waits for one. The oracle's rows
deliver it where the reference had it, inside a tick's work too, so none of them
plays the way a player's run does. This file holds that way to what it did before,
and says from which block on and in which regions a run differs. It does not say which of the two is right:
a difference is a change to be explained, and then stored.

Exit: 0 the same or written, 1 different, 2 a file that cannot be read or is no
whole run."""
import csv
import hashlib
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oracle_rows  # noqa: E402  (the path is set above)

BLOCK = 1000
HEAD = """# What the attract demo does on openpete's own timing: a digest of every thousand
# waits for the VBLANK and one of each region. Written by
# `python3 tools/own_timing.py write CSV FILE` and reviewed as a change; no digest
# is edited by hand. scripts/check_own_timing.sh plays the demo and compares.
"""


class Unreadable(Exception):
    """A file that is not what it should be."""


def digest(parts):
    """Return the first 16 hex digits of a SHA-256 over the strings PARTS."""
    h = hashlib.sha256()
    for part in parts:
        h.update(part.encode() + b"\n")
    return h.hexdigest()[:16]


def read_run(path):
    """Return the lines a run at PATH is stored as, {name: value}, or raise Unreadable."""
    with open(path, encoding="ascii", newline="") as f:
        head, *rows = list(csv.reader(f)) or [[]]
    if head[:3] != ["frame", "vbl", "fnv1a64"] or len(head) < 4 or not rows:
        raise Unreadable(f"{path}: no log of the regions' hashes")
    if any(len(row) != len(head) for row in rows) or [int(r[0]) for r in rows] != list(range(int(rows[0][0]), int(rows[0][0]) + len(rows))):
        raise Unreadable(f"{path}: a row is cut, missing or twice there")
    out = {}
    for i in range(0, len(rows), BLOCK):
        block = rows[i:i + BLOCK]
        out[f"rows {block[0][0]} {block[-1][0]}"] = f"vblank {block[-1][1]} {digest(','.join(row) for row in block)}"
    for n, name in enumerate(head[3:], 3):
        out[f"region {name}"] = digest(row[n] for row in rows)
    return out


def read_file(path):
    """Return the stored lines of PATH, or raise Unreadable."""
    out = {}
    for line in Path(path).read_text(encoding="ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        word = line.split(" ")
        size = {"rows": 3, "region": 2}.get(word[0])
        name = " ".join(word[:size]) if size else ""
        if not name or len(word) != {"rows": 6, "region": 3}[word[0]] or name in out:
            raise Unreadable(f"{path}: {line!r} is no line of it, or twice there")
        out[name] = " ".join(word[size:])
    if not out:
        raise Unreadable(f"{path} holds nothing")
    return out


def differences(stored, run):
    """Return what RUN does otherwise than STORED: where it begins, and in which regions."""
    if stored == run:
        return []
    names = list(dict.fromkeys([*stored, *run]))
    other = [n for n in names if stored.get(n) != run.get(n)]
    blocks, regions = [n for n in other if n.startswith("rows ")], [n.split()[1] for n in other if n.startswith("region ")]
    out = []
    if blocks:
        total = sum(n.startswith("rows ") for n in names)
        first = blocks[0]
        out.append(f"{len(blocks)} of {total} blocks differ, from {first} on: stored {stored.get(first, 'nothing')}, in the run {run.get(first, 'nothing')}")
    out.append(f"{len(regions)} regions differ: {' '.join(regions[:12]) or 'none, so the VBLANK counts alone'}{' ...' if len(regions) > 12 else ''}")
    return out


def ended(log, code):
    """Return why a run that printed LOG and ended with CODE did not end well, or None: at the limit it was given, by itself, with no error."""
    text = Path(log).read_text(errors="replace") if Path(log).exists() else ""
    if code != 0 or not re.search(r"^openpete-exit: reason=frame-limit .*\bcode=0$", text, re.M):
        return f"the program ended with code {code}, and not by itself at the demo's end"
    said = re.findall(r"log: said (\d+) error\(s\)", text)
    return None if said == ["0"] else f"the program says it wrote {' and '.join(said) or 'nothing about its'} error(s)"


def judge(csv_path, path, log, code):
    """Tell whether the run is a whole one that does what the file at PATH stores."""
    try:
        why = ended(log, code)
        found = [why] if why else differences(read_file(path), read_run(csv_path))
    except (OSError, ValueError, Unreadable) as e:
        found = [str(e)]
    oracle_rows.say("demo", "[own-timing] " + ("; ".join(found) or "the run does what is stored"), not found)


def main(argv):
    """Do what the arguments ask and return the exit code."""
    if argv[:1] == ["judge"] and len(argv) == 5:
        judge(argv[1], argv[2], argv[3], int(argv[4]))
        return 0
    if len(argv) != 3 or argv[0] not in ("show", "write"):
        print(__doc__, file=sys.stderr)
        return 2
    verb, log, path = argv
    try:
        run = read_run(log)
        stored = read_file(path) if verb == "show" or Path(path).exists() else {}
    except (OSError, ValueError, Unreadable) as e:
        print(f"own_timing: {e}", file=sys.stderr)
        return 2
    found = differences(stored, run)
    print("\n".join(found) or "the run does what is stored")
    if verb == "write":
        Path(path).write_text(HEAD + "".join(f"{name} {value}\n" for name, value in run.items()), encoding="ascii")
        return 0
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
