#!/usr/bin/env python3
"""tests/harness/test_load_regions.py - the state a level load fills is compared
inside the load: one flipped bit of any of its regions fails the row.

Each case copies the golden of games/spyro-1/oracle.conf, flips
one bit of one region's hash at a record inside the demo's first level load,
renews the hash in the manifest, runs tests/harness/check_psx_oracle.sh on the
copy, in a checkout of links whose own list of digests names it, and requires
exit 2 at that record and region. The regions are the ones a load changes while
its sectors arrive; the manifest flags most of them cd_load_transient, and a
rule that excused them inside a load would pass here.

Usage: test_load_regions.py [REGION...] (OPENPETE_BIN and OPENPETE_BIOS as the gate's)
Exit: 0 every case failed as it must; 1 one did not, a refused copy
included; 64 no golden or no openpete, or the gate refuses the golden itself.
"""
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "tools")]
import hostenv  # noqa: E402
import oracle_goldens  # noqa: E402
import test_golden_identity as identity  # noqa: E402

RECIPE = "games/spyro-1/oracle.conf"
GOLDEN = oracle_goldens.own_set("spyro-1", "psxtrace-demo-20k.bin")
REGIONS = ("g_CDMaxReadTime", "g_CDReadTime", "g_CdMusic_head", "g_CdMusic_tail", "g_CdState", "g_DynMobys_pool",
           "g_Environment_g_Buffers", "g_LevelMobys_pool", "g_LoadStage", "g_NewCyclorama", "g_Sparx_moby", "g_Spu",
           "g_TitlescreenState", "level_tables", "libcd_CdLastCom")
RECORD = 1600   # the read issued at 1557 ends at 1654
FIXED = 28  # a record's bytes before its hashes


def layout(data: bytes) -> tuple[list[str], int]:
    """Return a golden's region names and the offset of its first record."""
    regions, names = struct.unpack_from("<2I", data, 24)
    at, out = 36, []
    end = at + names
    while at < end:
        size = data[at]
        out.append(data[at + 1:at + 1 + size].decode())
        at += 1 + size
    if len(out) != regions:
        raise SystemExit("test_load_regions: %s names %d of %d regions" % (GOLDEN, len(out), regions))
    return out, data.index(b"FRMR", end)


def spoiled(scratch: Path, region: str, record: int) -> Path:
    """Write a copy of the golden with one bit of a region's hash flipped, and return it."""
    data = bytearray(GOLDEN.read_bytes())
    names, first = layout(data)
    at = first + record * (FIXED + 8 * len(names))
    if data[at:at + 4] != b"FRMR" or struct.unpack_from("<I", data, at + 4)[0] != record:
        raise SystemExit("test_load_regions: record %d is not where it should be" % record)
    data[at + FIXED + 8 * names.index(region)] ^= 1
    copy = scratch / GOLDEN.name
    copy.write_bytes(data)
    for side in GOLDEN.parent.glob(GOLDEN.name + ".*"):
        if side.name != GOLDEN.name + ".json":
            (scratch / side.name).symlink_to(side)
    manifest = json.loads(Path(str(GOLDEN) + ".json").read_text())
    manifest["files"][GOLDEN.name] = hashlib.sha256(data).hexdigest()
    Path(str(copy) + ".json").write_text(json.dumps(manifest))
    return copy


def gate(golden: Path, binary: str, tree: Path = ROOT) -> subprocess.CompletedProcess:
    """Run the gate of the checkout TREE on a golden with a program as openpete and return the finished process, stderr in stdout."""
    return subprocess.run([tree / "tests/harness/check_psx_oracle.sh", "--game", "spyro-1", "--recipe", RECIPE, golden], cwd=tree,
                          env=dict(os.environ, OPENPETE_BIN=binary), text=True, errors="replace", stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)


def main() -> int:
    """Run every case."""
    hostenv.sandbox()
    binary = os.environ.get("OPENPETE_BIN", "build/linux-release/openpete")
    for need in (GOLDEN, ROOT / binary):
        if not need.is_file():
            print("test_load_regions: SKIP: no %s" % need, file=sys.stderr)
            return 64
    # The golden itself with a program that only fails: 64 here is a missing
    # or refused input, so 64 on a spoiled copy below is the test's own fault.
    whole = gate(GOLDEN, "/bin/false")
    if whole.returncode == 64:
        print("\n".join(whole.stdout.splitlines()[-5:]) + "\ntest_load_regions: SKIP: the gate refuses the golden", file=sys.stderr)
        return 64
    failed = 0
    for region in sys.argv[1:] or REGIONS:
        with tempfile.TemporaryDirectory() as scratch:
            copy = spoiled(Path(scratch), region, RECORD)
            run = gate(copy, binary, identity.holding(Path(scratch) / "checkout", "spyro-1", copy))
        line = re.search(r"DIVERGED \((\S+)\) at frame=(\d+) region=\d+ \((\w+)\)", run.stdout)
        found = line.groups() if line else None
        good = run.returncode == 2 and found is not None and found[1:] == (str(RECORD), region)
        print("test_load_regions: %s: bit flipped at record %d: exit %d, %s: %s"
              % (region, RECORD, run.returncode, found, "ok" if good else "WRONG"), flush=True)
        failed += not good
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
