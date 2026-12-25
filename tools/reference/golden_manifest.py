#!/usr/bin/env python3
"""tools/reference/golden_manifest.py - what an oracle golden was made from.

`write` puts `<golden>.json` beside a capture: the reference and its id, the
recipe's anchor and capture options, the machine's configuration, and the SHA-256 of the
golden, every sidecar, the BIOS, the disc's data files and the address lists
the recorder read. `verify` refuses a
golden whose files, reference, options, BIOS or disc are no longer those, so a
sidecar copied from another capture, or a golden older than the code that
would capture it, never reaches a verdict.

  golden_manifest.py write  GOLDEN --reference NAME --id ID --game G --records N
                            --anchor-pc PC [--list FILE]... --bios FILE --disc CUE
                            -- CAPTURE_ARG...
  golden_manifest.py verify GOLDEN --reference NAME --id ID --game G --records N
                            --anchor-pc PC [--list FILE]... [--bios FILE] --disc CUE
                            -- CAPTURE_ARG...

--list names each file of tools/psxtrace_selfentry.py's output the recorder
was given, in the same order for write and verify.

Exit: 0 written or verified; 1 refused, each reason on stderr.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sidecar_check  # noqa: E402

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


def sha256(path: Path) -> str:
    """Return a file's SHA-256 in hex."""
    digest = hashlib.sha256()
    with open(path, "rb") as fp:
        while block := fp.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def sidecars(golden: Path) -> list[Path]:
    """Return the golden and its sidecars, the manifest left out."""
    own = golden.with_name(golden.name + ".json")
    return sorted(p for p in golden.parent.glob(golden.name + "*") if p != own)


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


def describe(args: argparse.Namespace) -> dict:
    """Return the manifest the arguments and the files on disk amount to."""
    golden = Path(args.golden)
    return {
        "version": VERSION,
        "reference": args.reference,
        "id": args.id,
        "game": args.game,
        "records": args.records,
        "anchor_pc": args.anchor_pc,
        "lists": [sha256(Path(p)) for p in args.list],
        "capture_args": args.capture_args,
        "machine": MACHINE,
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
        unsound = sidecar_check.problems(args.golden)
        for line in unsound:
            print(f"[golden-manifest] {line}; the capture is not accepted", file=sys.stderr)
        if unsound:
            return 1
        path.write_text(json.dumps(describe(args), indent=1) + "\n")
        print(f"[golden-manifest] wrote {path}")
        return 0
    if not path.is_file():
        print(f"[golden-manifest] {args.golden} has no manifest {path.name}; recapture", file=sys.stderr)
        return 1
    found = differences(json.loads(path.read_text()), describe(args))
    for line in found:
        print(f"[golden-manifest] {args.golden}: {line}", file=sys.stderr)
    if not found:
        print(f"[golden-manifest] {args.golden}: reference {args.reference} {args.id}, every file as captured")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
