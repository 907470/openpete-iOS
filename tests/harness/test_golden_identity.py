#!/usr/bin/env python3
"""tests/harness/test_golden_identity.py - the oracle gate refuses a golden
that is not what its recipe's reference captured.

Each case runs tests/harness/check_psx_oracle.sh on a small made-up golden
with a stub in place of openpete, spoils one thing, and requires the gate to
exit 64 before the stub runs, naming that thing. The unspoiled golden must
reach the stub. No disc, BIOS, reference build or openpete build is needed.
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/lib"))
import hostenv  # noqa: E402

RECORDS = 40
ARGS = ["--entry-pc", "0x80010000", "--vsync-pc", "0x80010100"]
RECIPE = """REFERENCE={reference}
GOLDEN="{golden}"
FRAMES=40
DISC="{disc}"
MANIFEST="games/spyro-1/manifest/gameplay_state_regions.toml"
ANCHOR_PC={anchor}
CAPTURE_ARGS=({args})
RUN_ARGS=()
"""


def tree_id() -> str:
    """Return the id goldens of the reference this checkout builds carry."""
    return subprocess.run([ROOT / "tools/reference/reference_id.sh"], check=True, capture_output=True, text=True).stdout.strip()


def trace(reference_id: str) -> bytes:
    """Return a trace of RECORDS records of one region that carries an id."""
    name = b"region"
    head = b"PSXTRACE" + struct.pack("<7I", 2, RECORDS, 0x200000, 0x3C, 1, 1 + len(name), 0)
    head += bytes([len(name)]) + name + struct.pack("<Q", 1) + bytes([40]) + reference_id.encode()
    return head + b"".join(b"FRMR" + struct.pack("<4IQQ", i, 0, i, 0x80010200, 5, 5) for i in range(RECORDS))


class GoldenIdentity(unittest.TestCase):
    """The gate against one spoiled golden per case."""

    def setUp(self) -> None:
        """Make a golden, its sidecars, a disc, a BIOS, a recipe and a stub openpete, and write the manifest."""
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.dir = Path(scratch.name)
        self.golden = self.dir / "golden.bin"
        self.disc = self.dir / "disc.cue"
        self.bios = self.dir / "bios.bin"
        self.stub = self.dir / "openpete"
        self.id = tree_id()
        self.golden.write_bytes(trace(self.id))
        self.side("vsync", "psxtrace-vsync 3 build=%s\n" % self.id)
        self.side("gte", "# psxtrace-gte 1 build=%s\n" % self.id)
        (self.dir / "disc.bin").write_bytes(b"data")
        self.disc.write_text('FILE "disc.bin" BINARY\n')
        self.bios.write_bytes(b"bios")
        self.stub.write_text("#!/bin/sh\necho STUB RAN\nexit 9\n")
        self.stub.chmod(0o755)
        subprocess.run([ROOT / "tools/reference/golden_manifest.py", "write", self.golden, "--reference", "ares", "--id", self.id,
                        "--game", "spyro-1", "--records", str(RECORDS), "--anchor-pc", "0x80010200", "--bios", self.bios, "--disc", self.disc, "--", *ARGS],
                       check=True, capture_output=True)

    def side(self, suffix: str, text: str) -> None:
        """Write one sidecar of the golden."""
        Path("%s.%s" % (self.golden, suffix)).write_text(text)

    def gate(self, reference: str = "ares", args: list[str] | None = None, anchor: str = "0x80010200") -> subprocess.CompletedProcess:
        """Run the gate on the golden and return the finished process, stderr in stdout."""
        recipe = self.dir / "recipe.conf"
        recipe.write_text(RECIPE.format(reference=reference, golden=self.golden, disc=self.disc, args=" ".join(args or ARGS), anchor=anchor))
        env = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_ORACLE") and not k.startswith("OPENPETE_PSXTRACE")}
        env.update(OPENPETE_BIN=str(self.stub), OPENPETE_BIOS=str(self.bios))
        env.pop("OPENPETE_DISC", None)
        return subprocess.run([ROOT / "tests/harness/check_psx_oracle.sh", "--recipe", recipe], cwd=ROOT, env=env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def refused(self, reason: str, code: int = 2, **gate) -> None:
        """Require a failure with a reason, before openpete starts; what is only absent is code 64."""
        run = self.gate(**gate)
        self.assertEqual(run.returncode, code, run.stdout)
        self.assertIn(reason, run.stdout)
        self.assertNotIn("STUB RAN", run.stdout)

    def test_whole_golden_runs(self) -> None:
        """The unspoiled golden passes every check and openpete is started."""
        run = self.gate()
        self.assertIn("every file as captured", run.stdout)
        self.assertIn("STUB RAN", run.stdout)

    def test_trace_of_unknown_id(self) -> None:
        """A trace carrying another id is refused."""
        self.golden.write_bytes(trace("0" * 40))
        self.refused("golden.bin (%s)" % ("0" * 40))

    def test_sidecar_of_unknown_id(self) -> None:
        """A sidecar carrying another id is refused."""
        self.side("vsync", "psxtrace-vsync 3 build=%s\n" % ("1" * 40))
        self.refused("golden.bin.vsync (%s)" % ("1" * 40))

    def test_sidecar_of_another_capture(self) -> None:
        """A sidecar of the same reference but another capture is refused by its hash."""
        self.side("vsync", "psxtrace-vsync 3 build=%s\nanother capture\n" % self.id)
        self.refused("golden.bin.vsync: changed since the capture")

    def test_added_and_missing_sidecars(self) -> None:
        """A sidecar the capture did not write, or one it did that is gone, is refused."""
        self.side("srand", "psxtrace-srand 1 build=%s\n" % self.id)
        self.refused("golden.bin.srand: not part of the capture")
        Path("%s.srand" % self.golden).unlink()
        Path("%s.gte" % self.golden).unlink()
        self.refused("golden.bin.gte: missing")

    def test_no_manifest(self) -> None:
        """A golden without its manifest is refused."""
        Path("%s.json" % self.golden).unlink()
        self.refused("has no manifest")

    def test_other_capture_options(self) -> None:
        """A golden captured with other options than the recipe's, or at another anchor, is refused."""
        self.refused("capture_args", args=ARGS + ["--srand-pc", "0x80010300"])
        self.refused("anchor_pc", anchor="0x80010204")

    def test_other_address_lists(self) -> None:
        """A manifest that names an address list the recipe does not call for is refused."""
        manifest = Path("%s.json" % self.golden)
        manifest.write_text(manifest.read_text().replace('"lists": []', '"lists": ["%s"]' % ("0" * 64)))
        self.refused("lists: the golden has")

    def test_stopped_capture_beside_it(self) -> None:
        """What a stopped or a concurrent capture leaves beside the golden does not touch its verdict."""
        (self.dir / ".capture.abc123" / "golden").mkdir(parents=True)
        self.assertIn("STUB RAN", self.gate().stdout)

    def test_other_disc_or_bios(self) -> None:
        """A golden of another disc, or another BIOS, is refused."""
        self.bios.write_bytes(b"another")
        self.refused("bios: the golden has")
        self.bios.write_bytes(b"bios")
        (self.dir / "disc.bin").write_bytes(b"another")
        self.refused("disc: the golden has")

    def test_unknown_reference(self) -> None:
        """A recipe naming a reference the table does not hold is refused."""
        self.refused("names no reference 'nobody'", reference="nobody")

    def test_frozen_reference_is_not_captured(self) -> None:
        """A missing golden of a frozen reference is reported, not captured."""
        self.golden.unlink()
        self.refused("cannot be captured any more", 64, reference="earlier")


if __name__ == "__main__":
    hostenv.sandbox()
    unittest.main()
