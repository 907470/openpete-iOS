#!/usr/bin/env python3
"""Record the shader interfaces a release shipped, so that prebuilt mod shaders made for it keep loading.

  shader_release.py TAG [--sdk DIR] [--printer BIN]

Run once a release is tagged, on the branch that goes on, and commit what it
writes:

  core/mods/sdk/shader_releases/TAG.txt   the sidecar hash of each interface
      and every declaration of the contract files a pipeline is built from;
      tests/unit/mod_shader_ihash_test.c holds the later contract files to it
  core/mods/mod_shader_released.h         a row per interface, which the
      loader reads

DIR is the staged SDK of the release's build (default
build/linux-release/sdk). Its shaders must be the files of TAG byte for byte,
or nothing is written. BIN is mod_shader_ihash_test of a build of this tree,
which hashes and lists them. A release whose interfaces equal those of a
recorded one needs no record; the tool says so and writes nothing.
Exit: 0 written or not needed, 1 refused, 2 usage.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
RECORDS = "core/mods/sdk/shader_releases"
TABLE = "core/mods/mod_shader_released.h"
IFACES = {"post-process": "OPENPETE_MOD_IFACE_POSTFX", "material": "OPENPETE_MOD_IFACE_MATERIAL",
          "decal": "OPENPETE_MOD_IFACE_DECAL"}


def git(*args):
    """Return a git command's stdout bytes in the repository; exit 1 when it fails."""
    run = subprocess.run(["git", "-C", str(REPO), *args], capture_output=True, check=False)
    if run.returncode:
        sys.exit(f"shader_release: git {' '.join(args)}: {run.stderr.decode().strip()}")
    return run.stdout


def tag_shaders(tag):
    """Return {file name: bytes} of the SDK shaders the build at a tag stages."""
    cmake = git("show", f"{tag}:cmake/openpete_mod_sdk.cmake").decode()
    block = re.search(r"set\(OPENPETE_MOD_SDK_SHADERS(.*?)\)", cmake, re.S)
    if not block:
        sys.exit(f"shader_release: {tag} has no OPENPETE_MOD_SDK_SHADERS in cmake/openpete_mod_sdk.cmake")
    paths = re.findall(r"\$\{CMAKE_SOURCE_DIR\}/(\S+\.glsl)", block[1])
    return {Path(p).name: git("show", f"{tag}:{p}") for p in paths}


def differing(tag, sdk):
    """Return a line per shader that a tag and a staged SDK do not share byte for byte."""
    want = tag_shaders(tag)
    have = {p.name: p.read_bytes() for p in (sdk / "shaders").glob("*.glsl")}
    if not want:
        return [f"{tag} stages no shader"]
    return [f"{n}: " + ("not staged" if n not in have else f"not in {tag}" if n not in want else "another content")
            for n in sorted(want.keys() | have.keys()) if want.get(n) != have.get(n)]


def sidecars(record):
    """Return {interface: hash} of a record's text."""
    return dict(re.findall(r"^sidecar (\S+) ([0-9a-f]{64})$", record, re.M))


def main():
    """Check the staged SDK against the tag and write the record and the rows."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tag")
    ap.add_argument("--sdk", type=Path, default=REPO / "build/linux-release/sdk")
    ap.add_argument("--printer", type=Path, default=REPO / "build/linux-release/tests/unit/mod_shader_ihash_test")
    args = ap.parse_args()
    bad = differing(args.tag, args.sdk)
    if bad:
        print(f"shader_release: REFUSED: {args.sdk}/shaders is not what {args.tag} ships:", *bad, sep="\n  ", file=sys.stderr)
        return 1
    run = subprocess.run([str(args.printer), "--record", str(args.sdk)], capture_output=True, text=True, check=False)
    hashes = sidecars(run.stdout)
    if run.returncode or set(hashes) != set(IFACES):
        print(f"shader_release: REFUSED: {args.printer} --record failed: {run.stderr.strip()}", file=sys.stderr)
        return 1
    records = REPO / RECORDS
    for old in sorted(records.glob("*.txt")):
        if sidecars(old.read_text()) == hashes:
            print(f"shader_release: {args.tag} has the interfaces of {old.stem}; nothing to record")
            return 0
    out, table = records / f"{args.tag}.txt", REPO / TABLE
    text = table.read_text()
    if out.exists() or f'{{ "{args.tag}",' in text:
        print(f"shader_release: REFUSED: {args.tag} is recorded with other hashes", file=sys.stderr)
        return 1
    rows = "".join(f'    {{ "{args.tag}", {IFACES[i]},\n      "{hashes[i]}",\n      "{hashes[i]}" }},\n' for i in IFACES)
    head, mark, tail = text.rpartition("};\n")
    if not mark:
        print(f"shader_release: REFUSED: no table in {TABLE}", file=sys.stderr)
        return 1
    out.write_text(f"# The shader interfaces of {args.tag} (tools/shader_release.py).\n{run.stdout}")
    table.write_text(head + rows + mark + tail)
    print(f"shader_release: wrote {out.relative_to(REPO)} and {len(IFACES)} rows of {TABLE}; run mod_shader_ihash, commit both")
    return 0


if __name__ == "__main__":
    sys.exit(main())
