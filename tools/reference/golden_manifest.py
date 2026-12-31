#!/usr/bin/env python3
"""tools/reference/golden_manifest.py - what an oracle golden was made from.

`write` puts `<golden>.json` beside a capture: the reference and its id, the
recipe's anchor and capture options, the machine's configuration, and the SHA-256 of the
golden, every sidecar, the BIOS, the disc's data files, the address lists
the recorder read and, where the recipe has them, the card image and the movie. `verify` refuses a
golden whose files, reference, options, BIOS or disc are no longer those, so a
sidecar copied from another capture, or a golden older than the code that
would capture it, never reaches a verdict. Nor does another recording made the
same way: --pins names the file that holds the digest of this golden's manifest.

  golden_manifest.py write  GOLDEN --reference NAME --id ID --game G --records N
                            --anchor-pc PC [--list FILE]... --bios FILE --disc CUE
                            -- CAPTURE_ARG...
  golden_manifest.py verify GOLDEN --reference NAME --id ID --game G --records N
                            --anchor-pc PC [--list FILE]... [--bios FILE] --disc CUE
                            --pins FILE -- CAPTURE_ARG...

--list names each file of tools/psxtrace_selfentry.py's output the recorder
was given, in the same order for write and verify.

Exit: 0 written or verified; 1 refused, each reason on stderr.
"""
import argparse
import collections
import hashlib
import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sidecar_check  # noqa: E402

sys.path.insert(1, str(Path(__file__).resolve().parents[1]))
import oracle_goldens  # noqa: E402
import psxtrace_format  # noqa: E402

VERSION = 1
# What host.cpp and ares.patch fix; the reference id covers their source.
MACHINE = {
    "model": "SCPH-1001 (NTSC-U)",
    "boot": "fast boot: the BIOS shell is skipped",
    "power_on_ram": "zero",
    "port1": "DualShock, analog mode at power-on, sticks at 80h, no button",
    "port2": "empty",
    "cards": "none",
}
# The options that name a file the recorder reads, each with what it changes of the machine.
INPUTS = {
    "--card-import": ("cards", "slot 1: the imported image, slot 2: none"),
    "--bk2": ("port1", "DualShock, analog mode at power-on, played by the movie"),
}


# The options scripts/capture_golden.sh gives the recorder itself. The recorder
# takes an option's last value, so a recipe that names one would record from, or
# into, another file than the manifest says.
OWN = ("--bios", "--disc", "--out", "--regions", "--records", "--anchor-pc", "--library-spans", "--self-entries", "--bk2-counts", "--id")
# The one image every golden is recorded on: SCPH-1001, version 2.2. Who records
# on another console names its image's digest in OPENPETE_BIOS_SHA256.
BIOS = "71af94d1e47a68c11e8fdb9f8368040601514a42a5a399cda48c7d3bff1e99d3"

NOT_THERE = "not there"


def sha256(path: Path) -> str:
    """Return a file's SHA-256 in hex."""
    digest = hashlib.sha256()
    with open(path, "rb") as fp:
        while block := fp.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def sidecars(golden: Path) -> list[Path]:
    """Return the golden and its sidecars, the manifest left out."""
    return sorted(p for p in golden.parent.iterdir() if p.name == golden.name or p.name.startswith(golden.name + ".") and p.name != golden.name + ".json")


def cut_off(played: Path, golden: Path) -> bool:
    """Return whether a movie's last read is of the tick the capture's end cut off: the read before it stands at the last record's VBLANK already."""
    reads = [line.split() for line in played.read_text().splitlines() if line[:1].isdigit()]
    with open(golden, "rb") as fp:
        last = collections.deque(psxtrace_format.read_records(fp, psxtrace_format.read_header(fp)), maxlen=1)
    return len(reads) > 1 and len(last) == 1 and int(reads[-2][1]) >= last[0].pad2


def unlike(golden: Path, args: argparse.Namespace) -> list[str]:
    """Return what cannot be part of a capture these arguments describe, one line each.

    Without the golden itself there is nothing to vouch for; a sidecar names the
    build that wrote it; a movie was played when the game read the pad once for
    every record, and once more at most, in the tick the capture's end cuts off;
    it has input for more than its first poll."""
    out = [f"{name}: the recorder's own option, which a recipe may not name" for name in args.capture_args if name.split("=")[0] in OWN]
    if args.bios and sha256(Path(args.bios)) != (want := os.environ.get("OPENPETE_BIOS_SHA256", BIOS)):
        out.append(f"{args.bios}: not the console image the goldens are recorded on, whose SHA-256 is {want}")
    files = sidecars(golden)
    if golden not in files:
        out.append(f"{golden.name}: {NOT_THERE}")
    for path in files:
        with open(path, "rb") as fp:
            line = fp.readline(400).decode("ascii", "replace")
        if line.lstrip("# ").startswith("psxtrace-") and f"build={args.id}" not in line.split():
            out.append(f"{path.name}: written by another build than {args.id}")
    if "--bk2" in args.capture_args:
        played = golden.with_name(golden.name + ".movie")
        said = dict(re.findall(r"(\w+)=(\d+)", played.read_text().splitlines()[-1])) if played.is_file() else {}
        if int(said.get("entries", 0)) - args.records not in (0, 1) or int(said.get("groups", 0)) < 2:
            out.append(f"{played.name}: the game read the pad {said.get('entries', 'no')} times in {args.records} records, "
                       f"from a movie of {said.get('groups', 'no')} group(s): it was not played")
        elif int(said["entries"]) > args.records and golden in files and not cut_off(played, golden):
            out.append(f"{played.name}: the game read the pad once more than there are records, and not after the last one")
    return out


def disc_hash(cue: Path) -> str:
    """Return one SHA-256 over the hashes of the data files a cue sheet names, in order.

    A cue may name its one file by the name it was dumped under: the file
    named like the cue stands in for one that is not there."""
    names = re.findall(r'^\s*FILE\s+"([^"]+)"', cue.read_text(errors="replace"), re.M)
    if not names:
        raise SystemExit(f"[golden-manifest] {cue} names no data file")
    files = [cue.parent / n for n in names]
    if len(files) == 1 and not files[0].is_file():
        files = [cue.with_suffix(".bin")]
    if not all(f.is_file() for f in files):
        raise SystemExit(f"[golden-manifest] a data file {cue} names is not there")
    return hashlib.sha256("".join(sha256(f) for f in files).encode()).hexdigest()


def inputs(capture_args: list[str], taken: dict[str, str] | None = None) -> tuple[dict, dict]:
    """Return the machine the capture options make, and the SHA-256 of each file they name.

    TAKEN names the copy the recorder read in place of an option's file."""
    machine, read = dict(MACHINE), {}
    for option, value in zip(capture_args, capture_args[1:]):
        if option in INPUTS:
            field, what = INPUTS[option]
            machine[field] = what
            path = Path((taken or {}).get(option, value))
            read[option] = sha256(path) if path.is_file() else f"{path}: {NOT_THERE}"
    return machine, read


def describe(args: argparse.Namespace) -> dict:
    """Return the manifest the arguments and the files on disk amount to."""
    golden = Path(args.golden)
    machine, read = inputs(args.capture_args, dict(t.split("=", 1) for t in args.taken))
    return {
        "version": VERSION,
        "reference": args.reference,
        "id": args.id,
        "game": args.game,
        "records": args.records,
        "anchor_pc": args.anchor_pc,
        "lists": [sha256(Path(p)) for p in args.list],
        "capture_args": args.capture_args,
        "machine": machine,
        **({"inputs": read} if read else {}),
        "bios": sha256(Path(args.bios)) if args.bios else None,
        "disc": disc_hash(Path(args.disc)),
        "files": {p.name: sha256(p) for p in sidecars(golden)},
    }


def differences(held: dict, now: dict) -> list[str]:
    """Return one line per field of the held manifest the present state contradicts."""
    out = []
    for key in sorted(held.keys() | now.keys()):
        if key == "files" or (key == "bios" and now.get("bios") is None):
            continue
        if held.get(key) != now.get(key):
            out.append(f"{key}: the golden has {held.get(key)!r}, this checkout {now.get(key)!r}")
    was, are = held.get("files", {}), now["files"]
    out += [f"{name}: missing" for name in sorted(was.keys() - are.keys())]
    out += [f"{name}: not part of the capture" for name in sorted(are.keys() - was.keys())]
    out += [f"{name}: changed since the capture" for name in sorted(was.keys() & are.keys()) if was[name] != are[name]]
    return out


def main() -> int:
    """Run the command line."""
    parser = argparse.ArgumentParser(description="write or verify a golden's manifest")
    parser.add_argument("action", choices=("write", "verify"))
    parser.add_argument("golden")
    for name in ("reference", "id", "game", "disc", "anchor-pc"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--list", action="append", default=[])
    parser.add_argument("--records", type=int, required=True)
    parser.add_argument("--bios")
    parser.add_argument("--pins", help="verify: the digests of the goldens' manifests")
    parser.add_argument("--taken", action="append", default=[], metavar="OPTION=FILE", help="the copy the recorder read in place of the option's file")
    own, capture = sys.argv[1:], []
    if "--" in own:
        cut = own.index("--")
        own, capture = own[:cut], own[cut + 1:]
    args = parser.parse_args(own)
    args.capture_args = capture
    path = Path(args.golden + ".json")
    if args.action == "write":
        if not args.bios:
            parser.error("write needs --bios")
        unsound = unlike(Path(args.golden), args)
        # Only what belongs to the capture is worth a closer look.
        held = {} if unsound else describe(args)
        if not unsound:
            unsound = sidecar_check.problems(args.golden) + [f"{Path(p).name}: not recorded" for p in sidecar_check.missing(args.golden, args.capture_args, sidecar_check.RECORDS_NOW)]
        unsound += [what for what in held.get("inputs", {}).values() if what.endswith(NOT_THERE)]
        for line in unsound:
            print(f"[golden-manifest] {line}; the capture is not accepted", file=sys.stderr)
        if unsound:
            return 1
        path.write_text(json.dumps(held, indent=1) + "\n")
        print(f"[golden-manifest] wrote {path}")
        return 0
    if not args.pins:
        parser.error("verify needs --pins")
    if not path.is_file():
        print(f"[golden-manifest] {args.golden} has no manifest {path.name}; recapture", file=sys.stderr)
        return 1
    held = json.loads(path.read_text())
    found = unlike(Path(args.golden), args) + differences(held, describe(args))
    if held.get("bios") != os.environ.get("OPENPETE_BIOS_SHA256", BIOS):
        found.append(f"bios: recorded on an image of SHA-256 {held.get('bios')}, not on the goldens' console")
    if other := oracle_goldens.pinned(args.game, args.golden, args.pins):
        found.append(other)
    for line in found:
        print(f"[golden-manifest] {args.golden}: {line}", file=sys.stderr)
    if not found:
        print(f"[golden-manifest] {args.golden}: reference {args.reference} {args.id}, every file as captured")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
