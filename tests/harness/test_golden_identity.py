#!/usr/bin/env python3
"""tests/harness/test_golden_identity.py - the oracle gate refuses a golden
that is not what its recipe's reference captured.

Each case runs tests/harness/check_psx_oracle.sh on a small made-up golden
with a stub in place of openpete, spoils one thing, and requires the gate to
exit 64 before the stub runs, naming that thing. The unspoiled golden must
reach the stub. No disc, BIOS, reference build or openpete build is needed.
"""
# mem-claim-guard: no-launch (a stub stands in for openpete)
import argparse
import fcntl
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "tools"), str(ROOT / "tools/reference")]
import hostenv  # noqa: E402
import oracle_goldens  # noqa: E402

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


def linked(at: Path) -> Path:
    """Make a checkout at AT that is this one by links, but for a copy of the goldens' digests to write into, and return the digests' path."""
    for path in ROOT.iterdir():
        if path.name != "baselines":
            (at / path.name).symlink_to(path)
    shutil.copytree(ROOT / "baselines/oracle", at / "baselines/oracle")
    return at / "baselines/oracle/goldens.sha256"


def holding(at: Path, game: str, golden: Path) -> Path:
    """Make a checkout in the new folder AT that is this one by links and has GOLDEN's line in its own list of digests, and return it.

    A test that plants a fault in a copy of a golden runs that checkout's gate on it: this one's takes no recording but
    those it holds, and nothing here lets another through."""
    at.mkdir()
    oracle_goldens.pin(game, golden, linked(at))
    return at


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
        self.links = self.dir / "checkout"
        self.links.mkdir()
        self.pins = linked(self.links)
        self.disc = self.dir / "disc.cue"
        self.bios = self.dir / "bios.bin"
        self.stub = self.dir / "openpete"
        self.id = tree_id()
        self.golden.write_bytes(trace(self.id))
        self.side("vsync", "psxtrace-vsync 3 build=%s\n0 0 0 5 6 100 200 1\n# calls=1 records=40 pending=0 dropped=0 query_skipped=0\n" % self.id)
        self.side("gte", "# psxtrace-gte 1 build=%s\n" % self.id + "".join("%d 0 0 0 0 1\n" % n for n in range(RECORDS)))
        (self.dir / "disc.bin").write_bytes(b"data")
        self.disc.write_text('FILE "disc.bin" BINARY\n')
        self.bios.write_bytes(b"bios")
        image = unittest.mock.patch.dict(os.environ, OPENPETE_BIOS_SHA256=hashlib.sha256(b"bios").hexdigest())
        image.start()
        self.addCleanup(image.stop)
        self.stub.write_text("#!/bin/sh\necho STUB RAN\nexit 9\n")
        self.stub.chmod(0o755)
        self.manifest()

    def golden_of(self, game: str) -> None:
        """Make the golden one of another game."""
        self.manifest(game)

    def manifest(self, game: str = "spyro-1", records: int = RECORDS) -> None:
        """Write the golden's manifest over the files it has, claiming RECORDS records."""
        subprocess.run([ROOT / "tools/reference/golden_manifest.py", "write", self.golden, "--reference", "ares", "--id", self.id,
                        "--game", game, "--records", str(records), "--anchor-pc", "0x80010200", "--bios", self.bios, "--disc", self.disc, "--", *ARGS],
                       check=True, capture_output=True)
        self.pin(game)

    def pin(self, game: str = "spyro-1") -> None:
        """Give the golden's manifest, as it is now, the line the gate asks for."""
        subprocess.run([ROOT / "tools/oracle_goldens.py", "pin", game, self.golden, self.pins], check=True)

    def side(self, suffix: str, text: str) -> None:
        """Write one sidecar of the golden."""
        Path("%s.%s" % (self.golden, suffix)).write_text(text)

    def test_unsound_sidecars_are_not_accepted(self) -> None:
        """No manifest is written over a sidecar that is empty, cut, doubled, out of order or at tick 0."""
        rows, end = f"psxtrace-spuq 1 build={self.id}\n0 1 5 setkey 0x1 0x2 100 1 1\n1 2 6 setkey 0x1 0x2 200 1 1\n", "# rows=2 records=40\n"
        good = rows + end
        self.side("spuq", good)
        self.manifest()
        for what, text in (("empty", f"psxtrace-spuq 1 build={self.id}\n# rows=0 records=40\n"), ("cut", good[:-6]), ("other kind", good.replace("spuq", "spureg")),
                           ("tick 0", good.replace(" 100 ", " 0 ")), ("tick back", good.replace(" 200 ", " 99 ")), ("record back", good.replace("1 2 6", "1 0 6")),
                           ("twice", rows + rows.splitlines()[2] + "\n" + end), ("a row lost", good.replace("0 1 5 setkey 0x1 0x2 100 1 1\n", "")),
                           ("last row lost", good.replace("1 2 6 setkey 0x1 0x2 200 1 1\n", "")), ("no count", rows), ("no tick", good.replace(" 100 ", " - ")),
                           ("hash for address", good.replace("0x1", "zz", 1)), ("columns", good.replace(" 0x2 200 1 1", " 0x2")), ("words", good.replace("1 2 6", "1 x 6"))):
            self.side("spuq", text)
            with self.assertRaises(subprocess.CalledProcessError, msg=what):
                self.manifest()

    def test_every_kind_of_sidecar(self) -> None:
        """A sound row of each kind is accepted; without its count, with a word for its first number or a gap in its numbers it is not."""
        import sidecar_check
        rows = {"vsync": ("0 0 0 5 6 100 200 1", "calls"), "loads": ("0 0 5 100 1 7 0x1 0x80 - - - - pending", "reads issued"),
                "srand": ("0 0 5 0x1f", "calls"), "cdsync": ("0 0 5 1 1 1 0x1 100", "calls"),
                "spuxfer": ("0 0 5 0 0 1 0x1 100", "calls"), "vblpos": ("0 0 5 irq 0x1 - 0 0x1 0 1 100", "rows"), "movie": ("0 5 2", "counts"),
                "spuq": ("0 0 5 setkey 0x1 0x2 100 1 1", "rows"), "spureg": ("0 0 5 0 kon 0x1 0x2 - 100", "rows"), "padcmd": ("0 0 5 1 0x42", "commands"),
                "sio0": ("0 0 5 1", "served"), "rcnt2": ("0 0 5 0x1 0x2", "reads"), "card": ("0 0 5 1 1 9", "starts"), "watch": ("0 0 5 0x1 0x2 0x3 1", "writes"),
                "evcb": ("0 5 0x1 0x2", "words"), "mem": ("0 5 00c0ffee00c0ffee", "rows")}
        self.assertEqual({k.split()[0] for k in sidecar_check.FORMS} - set(rows), {"cdirq", "cardwin"})
        for kind, (row, count) in rows.items():
            def verdict(text: str, kind: str = kind) -> str | None:
                """Return what the check says of a sidecar holding TEXT."""
                path = self.dir / f"x.{kind}"
                path.write_text(f"psxtrace-{kind} 1 build=x\n{text}")
                return sidecar_check.problem(path)
            self.assertIsNone(verdict(f"{row}\n# {count}=1\n"), kind)
            for bad in (f"{row}\n", re.sub(r" (100|5) ", " - ", f"{row} ", count=1).strip() + f"\n# {count}=1\n", f"{row}\n# {count}=2\n", f"x{row}\n# {count}=1\n", f"{row} zz zz!\n# {count}=1\n" if kind not in ("spuq", "card") else "",
                        "1" + row[1:] + f"\n# {count}=1\n" if kind not in ("vsync", "cdsync", "spuxfer") else ""):
                self.assertIsNotNone(verdict(bad), (kind, bad))
        for kind, (row, count) in rows.items():
            column = {"vsync": 6, "loads": 3, "cdsync": 7, "spuxfer": 7, "vblpos": 10, "spuq": 6, "spureg": 8}.get(kind)
            self.assertEqual(sidecar_check.FORMS[kind][2], column, kind)
            if column is None:
                continue
            tick = int(row.split()[column])
            for later, sound in ((tick + 1, True), (tick - 1, False)):
                second = row.split()
                second[0], second[column] = "1", str(later)
                path = self.dir / f"x.{kind}"
                path.write_text(f"psxtrace-{kind} 1 build=x\n{row}\n{' '.join(second)}\n# {count}=2\n")
                self.assertEqual(sidecar_check.problem(path) is None, sound, (kind, later))
        for kind, column in sidecar_check.RUNS.items():
            # What core/diag/psxtrace_schedule.c takes, written down a second time.
            most = {"vsync": 1, "cdsync": 65536, "spuxfer": 65536, "sio0": (1 << 26) - 5}[kind]
            for length, sound in ((1, True), (most, True), (0, False), (most + 1, False), (4294968149, False)):
                row = (rows[kind][0].split() + (["1"] if kind == "vsync" else []))[:column] + [str(length)] + rows[kind][0].split()[column + 1:]
                path = self.dir / f"x.{kind}"
                path.write_text(f"psxtrace-{kind} 1 build=x\n{' '.join(row)}\n# {rows[kind][1]}={length}\n")
                self.assertEqual(sidecar_check.problem(path) is None, sound, (kind, length, sidecar_check.problem(path)))
        for kind, row, sound in (
                ("vsync", "0 0 -1 5 6 100 200 1 2", True), ("vsync", "0 0 0 5 6 100 200 1 2", False), ("vsync", "0 0 0 5 6 0 200 1", False),
                ("loads", "0 0 5 100 1 7 0x1 0x80 0 6 200 157 2", True), ("loads", "0 0 5 100 1 7 0x1 0x80 0 6 200 157 pending", False),
                ("loads", "0 0 5 100 1 7 0x1 0x80 - - - - 2", False), ("loads", "0 0 5 100 1 7 0x1 0x80 - 6 - - pending", False),
                ("card", "0 0 5 1 2 9 10", True), ("card", "0 0 5 1 139 9", False), ("card", "0 0 5 1 65537 " + "9 " * 65537, False), ("card", "0 0 5 1", True),
                ("padcmd", "0 0 67108863 1 0x42", True), ("padcmd", "0 0 67108864 1 0x42", False), ("sio0", "0 0 -1 1", False), ("sio0", "0 0 67108863 1", True),
                ("sio0", "0 0 5 3\n1 0 7 1", False), ("sio0", "0 0 5 2\n1 0 7 1", True), ("spuq", "0 0 5 voiceattr 0x1 0x2 100", False), ("spuq", "0 0 5 allkeys 0x1 0x2 100 0", True),
                ("spuq", "0 0 5 spuwrite 0x1 0x2 100 0x8 16 0x1010", True), ("spuq", "0 0 5 spuwrite 0x1 0x2 100 0x8 16 0x1010" + " 3:0x1:0x2:9" * 24, True),
                ("spuq", "0 0 5 spuwrite 0x1 0x2 100 0x8 16 0x1010" + " 3:0x1:0x2:9" * 25, False)):
            path = self.dir / f"x.{kind}"
            count = sum(int(line.split()[sidecar_check.RUNS[kind]]) if len(line.split()) > sidecar_check.RUNS[kind] else 1 for line in row.split("\n")) if kind in sidecar_check.RUNS else 1
            path.write_text(f"psxtrace-{kind} 1 build=x\n{row}\n# {rows[kind][1]}={count}\n")
            self.assertEqual(sidecar_check.problem(path) is None, sound, (kind, row[:60], sidecar_check.problem(path)))
        path = self.dir / "x.mem"
        for hashed in ("", "c0ffee00c0ffee", "00C0FFEE00C0FFEE", "0x00c0ffee00c0ff", "00c0ffee00c0ffee0"):
            path.write_text(f"psxtrace-mem 1 build=x\n0 0 {hashed}\n# rows=1\n")
            self.assertIsNotNone(sidecar_check.problem(path), hashed)
        path = self.dir / "x.cdirq"
        good = "psxtrace-cdirq 1 build=x\nC 0 0 5 0x1 0x2 1\nI 0 0 5 1 1\nR 0 0 5 0x1 1 0x2\nC 1 0 5 0x1 0x2 1\n# commands=2 interrupts=1 reads=1 records=40\n"
        path.write_text(good)
        self.assertIsNone(sidecar_check.problem(path))
        for bad in (good.replace("C 0 0 5 0x1 0x2 1\n", ""), good.replace("I 0", "I 1"), good.replace("reads=1", "reads=2"), good.replace("R 0", "Q 0")):
            path.write_text(bad)
            self.assertIsNotNone(sidecar_check.problem(path), bad)
        path = self.dir / "x.cardwin"
        good = "psxtrace-cardwin 1 build=x\nC 0 0 0 52 63 437 100\nC 1 0 0 57 63 438 200\n# commands=2 records=40\n"
        path.write_text(good)
        self.assertIsNone(sidecar_check.problem(path))
        for bad in (good.replace("C 0 0 0 52 63 437 100\n", ""), good.replace(" 200", " 99"), good.replace("commands=2", "commands=3"), good.replace("C 1", "S 1")):
            path.write_text(bad)
            self.assertIsNotNone(sidecar_check.problem(path), bad)

    def test_positions_by_version(self) -> None:
        """A .vblpos row has the columns of its file's version, its access and its word agree, and the last line counts both kinds."""
        import sidecar_check
        head = "0 0 5 irq 0x1 - 0 0x1 0 1 100"
        for version, rows, last, sound in (
                (1, [head], "", True), (1, [f"{head} - -"], "", False),
                (2, [f"{head} - -"], " read_resolved=0", True), (2, [f"{head} 0x80 1 120"], " read_resolved=1", True), (2, [head], "", False),
                (2, [f"{head} 0x80 1 120 load"], " read_resolved=1", False), (2, [f"{head} 0x80 1 120"], " read_resolved=0", False),
                (3, [f"{head} 0x80 1 120 store"], " read_resolved=0 store_resolved=1", True), (3, [f"{head} 0x80 1 120 load"], " read_resolved=1 store_resolved=0", True),
                (3, [f"{head} - - 120 -"], " read_resolved=0 store_resolved=0", True), (3, [f"{head} 0x80 1 120 store"], " read_resolved=1 store_resolved=0", False),
                (3, [f"{head} 0x80 1 120 store"], " read_resolved=0", False), (3, [f"{head} 0x80 1 120"], " read_resolved=1 store_resolved=0", False),
                (3, [f"{head} - - 120 store"], " read_resolved=0 store_resolved=1", False), (3, [f"{head} 0x80 1 120 -"], " read_resolved=0 store_resolved=0", False),
                (3, [f"{head} 0x80 - 120 load"], " read_resolved=1 store_resolved=0", False), (3, [f"{head} 0x80 1 120 swap"], " read_resolved=0 store_resolved=0", False),
                (4, [f"{head} - - 120 -"], " read_resolved=0 store_resolved=0", False)):
            path = self.dir / "x.vblpos"
            path.write_text(f"psxtrace-vblpos {version} build=x\n" + "\n".join(rows) + f"\n# rows=1{last}\n")
            self.assertEqual(sidecar_check.problem(path) is None, sound, (version, rows, last, sidecar_check.problem(path)))

    def test_every_file_is_owed(self) -> None:
        """No manifest is written where an option's file is not there."""
        import golden_manifest
        import sidecar_check
        self.assertEqual(sidecar_check.missing(self.golden, ARGS), [])
        for option, kind in sidecar_check.RECORDS_NOW.items():
            path = Path(f"{self.golden}.{kind}")
            whole = path.read_bytes() if path.exists() else None
            path.unlink(missing_ok=True)
            self.assertEqual(sidecar_check.missing(self.golden, [option, "1"], sidecar_check.RECORDS_NOW), [str(path)])
            self.assertEqual(sidecar_check.missing(self.golden, [option, "1"]), [str(path)] if option in sidecar_check.RECORDS else [])
            args = ["x", "write", str(self.golden), "--reference", "ares", "--id", self.id, "--game", "spyro-1", "--records", "40", "--anchor-pc", "1",
                    "--bios", str(self.bios), "--disc", str(self.disc), "--", option, str(self.bios)]
            with unittest.mock.patch.object(sys, "argv", args):
                self.assertEqual(golden_manifest.main(), 1, option)
            if whole is not None:
                path.write_bytes(whole)

    def test_held_goldens_have_what_the_gate_asks(self) -> None:
        """No recipe asks its golden, where this machine has it, for a file the reference that recorded it never wrote."""
        import sidecar_check
        asked = 0
        for recipe in sorted(ROOT.glob("games/*/oracle*.conf")):
            said = subprocess.run(["bash", "-c", 'source "$1" && echo "$GOLDEN" && printf "%s\\n" "${CAPTURE_ARGS[@]}"', "x", recipe], cwd=ROOT, check=True,
                                  stdout=subprocess.PIPE, text=True).stdout.splitlines()
            if (ROOT / said[0]).is_file():
                asked += 1
                self.assertEqual(sidecar_check.missing(ROOT / said[0], said[1:]), [], recipe.name)
        print(f"recipes whose golden is here: {asked}")

    def test_the_recorder_takes_every_recipe(self) -> None:
        """Each recipe's options are the recorder's, read as it reads them: a value after each but a flag. The replay reads no option, so it does not notice."""
        source = (ROOT / "tools/reference/ares/host.cpp").read_text()
        flags = set(re.findall(r'name == "(--[\w-]+)"', source.split("flagOption = ", 1)[1].split("return nullptr;", 1)[0]))
        known = set(re.findall(r'name == "(--[\w-]+)"', source))
        self.assertTrue({"--card-export-end", "--no-card"} <= flags and {"--card-import", "--spuq"} <= known - flags)
        recipes = sorted(ROOT.glob("games/*/oracle*.conf"))
        self.assertGreaterEqual(len(recipes), 17)
        for recipe in recipes:
            words = iter(subprocess.run(["bash", "-c", 'source "$1" && printf "%s\\n" "${CAPTURE_ARGS[@]}"', "x", recipe], cwd=ROOT, check=True,
                                        stdout=subprocess.PIPE, text=True).stdout.splitlines())
            for word in words:
                self.assertIn(word, known, f"{recipe.name}: no option of the recorder")
                self.assertTrue(word in flags or not next(words, "--").startswith("--"), f"{recipe.name}: {word} has no value")

    def test_no_manifest_without_its_inputs(self) -> None:
        """No manifest is written that names a card or a movie nobody can read."""
        import golden_manifest
        for option, kind in (("--card-import", None), ("--bk2", "movie")):
            if kind:
                self.side(kind, f"psxtrace-{kind} 1 build={self.id}\n0 0 5\n# counts=1 entries=40 groups=2\n")
            for path, code in ((self.bios, 0), (self.dir / "gone", 1)):
                args = ["x", "write", str(self.golden), "--reference", "ares", "--id", self.id, "--game", "spyro-1", "--records", "40", "--anchor-pc", "1",
                        "--bios", str(self.bios), "--disc", str(self.disc), "--", option, str(path)]
                with unittest.mock.patch.object(sys, "argv", args):
                    self.assertEqual(golden_manifest.main(), code, (option, path))

    def test_what_is_no_part_of_the_capture(self) -> None:
        """No manifest is written, and none holds, over a movie that was not played, a sidecar of another build, a changed file of an odd name, or a recipe that names the recorder's own file."""
        import golden_manifest

        def run(action: str, *more: str, golden: Path | None = None, bios: bool = True) -> int:
            """The exit code of ACTION over GOLDEN with the capture options MORE, with or without the console's image at hand."""
            args = ["x", action, str(golden or self.golden), "--reference", "ares", "--id", self.id, "--game", "spyro-1", "--records", str(RECORDS),
                    "--anchor-pc", "1", *(["--bios", str(self.bios)] if bios else []), "--disc", str(self.disc), "--", *more]
            with unittest.mock.patch.object(sys, "argv", args):
                if action == "write":
                    return golden_manifest.main()
                oracle_goldens.pin("spyro-1", golden or self.golden, self.pins)   # the digest is another test's
                sys.argv[2:2] = ["--pins", str(self.pins)]
                return golden_manifest.main()

        self.assertEqual((run("write"), run("verify")), (0, 0))
        for option in ("--disc", "--bios", "--records", "--disc=x"):
            self.assertEqual((run("write", option, "x"), run("verify", option, "x")), (1, 1), option)
        movie = self.dir / "a.bk2"
        movie.write_bytes(b"movie")
        for entries, groups, code in ((RECORDS, 2, 0), (1, 900, 1), (RECORDS - 1, 900, 1), (RECORDS + 1, 900, 1), (RECORDS + 2, 900, 1), (RECORDS, 1, 1)):
            self.side("movie", f"psxtrace-movie 1 build={self.id}\n0 0 5\n# counts=1 entries={entries} groups={groups}\n")
            self.assertEqual(run("write", "--bk2", str(movie)), code, (entries, groups))
        # The read more is the one after the last record, whose VBLANK is RECORDS - 1: the read before it stands there already. Two are refused there too.
        for more, reads, code in ((1, (RECORDS - 2, RECORDS - 1, RECORDS - 1), 0), (1, (RECORDS - 3, RECORDS - 2, RECORDS - 1), 1),
                                  (2, (RECORDS - 1, RECORDS - 1, RECORDS - 1), 1)):
            rows = "".join(f"{i} {vbl} 1\n" for i, vbl in enumerate(reads))
            self.side("movie", f"psxtrace-movie 1 build={self.id}\n{rows}# counts={len(reads)} entries={RECORDS + more} groups=900\n")
            self.assertEqual(run("write", "--bk2", str(movie)), code, (more, reads))
        Path(f"{self.golden}.movie").unlink()
        whole = Path(f"{self.golden}.vsync").read_text()
        self.side("vsync", whole.replace(self.id, "0" * 40))
        self.assertEqual(run("write"), 1)
        self.side("vsync", whole)
        gte = Path(f"{self.golden}.gte").read_text()
        self.side("gte", gte.replace(self.id, "bad"))
        self.assertEqual(run("write"), 1)
        self.side("gte", gte)
        self.assertEqual(run("write"), 0)
        with unittest.mock.patch.dict(os.environ, OPENPETE_BIOS_SHA256="0" * 64):
            self.assertEqual((run("write"), run("verify"), run("verify", bios=False)), (1, 1, 1))
        self.assertEqual(run("verify", bios=False), 0)
        # A name with the signs of a pattern has the files of that name, and a changed one is seen.
        odd = self.dir / "golden[1].bin"
        for suffix in ("", ".vsync", ".gte"):
            Path(f"{odd}{suffix}").write_bytes(Path(f"{self.golden}{suffix}").read_bytes())
        self.assertEqual((run("write", golden=odd), len(json.loads(Path(f"{odd}.json").read_text())["files"])), (0, 3))
        odd.write_bytes(odd.read_bytes()[:-1] + b"x")
        self.assertEqual(run("verify", golden=odd), 1)
        odd.unlink()
        self.assertEqual(golden_manifest.unlike(odd, argparse.Namespace(capture_args=[], bios=None, id=self.id)), [f"{odd.name}: not there"])
        self.assertEqual(run("write", golden=odd), 1)

    def capture(self, recorder: str, args: str, out: str = "set/g.bin", more: tuple = ()) -> subprocess.CompletedProcess:
        """Run the real capture script in a checkout of links, with a shell script in place of the recorder, and return the finished process.

        OUT is the recipe's golden, in this test's folder or, as tests/golden/..., in the checkout. RECORDER runs with $OUT, the golden's path, and $PASS, the number of the pass; it finds the golden of this test in $WHOLE."""
        tree = self.dir / "tree"
        if not tree.exists():
            (tree / "third_party/reference/build").mkdir(parents=True)
            (tree / "scripts").mkdir()
            for name in ("tools", "games", "packaging"):
                (tree / name).symlink_to(ROOT / name)
            (tree / "tests/golden/spyro-1").mkdir(parents=True)
            for path in (ROOT / "tests").iterdir():
                if path.name != "golden":
                    (tree / "tests" / path.name).symlink_to(path)
            (tree / "baselines").symlink_to(self.links / "baselines")
            for name in ("lib", "bench", "capture_golden.sh"):
                (tree / "scripts" / name).symlink_to(ROOT / "scripts" / name)
        stub = tree / "third_party/reference/build/reference-capture"
        stub.write_text(f"""#!/usr/bin/env bash
[[ $1 == --id ]] && {{ echo {self.id}; exit; }}
while (( $# )); do case "$1" in --out) OUT="$2" ;; --card-import) CARD="$2" ;; --bk2) MOVIE="$2" ;; esac; shift; done
WHOLE={self.golden} HERE={self.dir}
echo x >> "$HERE/passes"; PASS=$(wc -l < "$HERE/passes")
for f in "$WHOLE" "$WHOLE.gte" "$WHOLE.vsync"; do cp "$f" "$OUT${{f#"$WHOLE"}}"; done
{recorder}
""")
        stub.chmod(0o755)
        (self.dir / "passes").unlink(missing_ok=True)
        recipe = self.dir / "capture.conf"
        recipe.write_text(RECIPE.format(reference="ares", golden=out if out.startswith("tests/") else self.dir / out, disc=self.disc, args=args, anchor="0x80010200"))
        env = {k: v for k, v in os.environ.items() if k not in ("OPENPETE_DISC", "BASH_ENV")}
        return subprocess.run([tree / "scripts/capture_golden.sh", "--game", "spyro-1", "--recipe", recipe, *more], env=dict(env, OPENPETE_BIOS=str(self.bios)),
                              text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def test_a_capture_writes_its_line(self) -> None:
        """What is captured where the recipe looks in the checkout has its line, in place of the one before; a capture aside, or for a recipe
        whose golden lies elsewhere, as when a session is recorded again to compare it, leaves the lines alone and says so."""
        pins, own = self.pins, "tests/golden/spyro-1/g.bin"
        pins.write_text("0" * 64 + "  spyro-1/g\n" + "1" * 64 + "  spyro-1/other\n")
        before = pins.read_text()
        for args in ({"out": own, "more": ("--out", str(self.dir / "aside/g.bin"))}, {"out": "elsewhere/g.bin"}):
            run = self.capture("", "--vsync-pc 1", **args)
            self.assertEqual((run.returncode, "the gate refuses it" in run.stdout, pins.read_text()), (0, True, before), run.stdout)
        run = self.capture("", "--vsync-pc 1", own)
        self.assertEqual(run.returncode, 0, run.stdout)
        held = oracle_goldens.read_pins(pins)
        self.assertEqual((held["spyro-1/other"], sorted(held)), ("1" * 64, ["spyro-1/g", "spyro-1/other"]))
        self.assertIsNone(oracle_goldens.pinned("spyro-1", self.dir / "tree" / own, pins))

    def test_capture_takes_its_inputs_first(self) -> None:
        """A capture reads copies of the card and the movie, takes as many as eight passes, and its manifest names the copies' digests."""
        import golden_manifest
        card, movie = self.dir / "a.mcd", self.dir / "a.bk2"
        card.write_bytes(b"card")
        movie.write_bytes(b"movie")
        inputs = f"--vsync-pc 1 --card-import {card} --bk2 {movie}"
        plays = f"""printf 'psxtrace-movie 1 build={self.id}\\n0 0 5\\n# counts=1 entries=40 groups=2\\n' > "$OUT.movie"
echo other > {card}; rm -f {movie}
[[ "$(cat "$CARD")" == card && "$(cat "$MOVIE")" == movie ]] || exit 1
"""
        run = self.capture(plays + "(( PASS == 8 )) || exit 3", inputs)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(json.loads((self.dir / "set/g.bin.json").read_text())["inputs"],
                         {"--card-import": hashlib.sha256(b"card").hexdigest(), "--bk2": hashlib.sha256(b"movie").hexdigest()})
        self.assertNotEqual(golden_manifest.inputs(["--card-import", str(card)])[1]["--card-import"], hashlib.sha256(b"card").hexdigest())
        run = self.capture("", inputs, "gone/g.bin")
        self.assertIn(f"--bk2: {movie} is not there", run.stdout)
        self.assertEqual((run.returncode, (self.dir / "passes").exists()), (64, False))
        card.write_bytes(b"card")
        movie.write_bytes(b"movie")
        run = self.capture(plays + "exit 3", inputs, "never/g.bin")
        self.assertEqual((run.returncode, len((self.dir / "passes").read_text().split()), list((self.dir / "never").iterdir())), (1, 8, []), run.stdout)

    @unittest.skipIf(os.geteuid() == 0, "root writes into a read-only folder")
    def test_a_capture_into_a_read_only_folder(self) -> None:
        """A capture into a folder that cannot be written is refused before the recorder starts, and says what opens the folder."""
        kept = self.dir / "kept"
        kept.mkdir(mode=0o555)
        self.addCleanup(kept.chmod, 0o755)
        run = self.capture("", "--vsync-pc 1", "kept/g.bin")
        self.assertEqual((run.returncode, f"{kept} is read-only" in run.stdout, "chmod u+w" in run.stdout), (64, True, True), run.stdout)
        self.assertEqual((list(kept.iterdir()), (self.dir / "passes").exists()), ([], False))

    def test_a_capture_that_lacks_a_file(self) -> None:
        """A capture whose recorder wrote less than its options owe leaves no golden."""
        run = self.capture("", "--vsync-pc 1 --srand-pc 2")
        self.assertEqual(run.returncode, 1, run.stdout)
        self.assertIn("g.bin.srand: not recorded; the capture is not accepted", run.stdout)
        self.assertEqual(list((self.dir / "set").iterdir()), [])

    def test_one_capture_into_a_folder(self) -> None:
        """A second capture into a folder is refused while the first runs, and not after it."""
        (self.dir / "set").mkdir()
        folder = os.open(self.dir / "set", os.O_RDONLY)
        fcntl.flock(folder, fcntl.LOCK_EX)
        run = self.capture("", "--vsync-pc 1")
        self.assertEqual((run.returncode, (self.dir / "passes").exists()), (64, False), run.stdout)
        self.assertIn("another capture into", run.stdout)
        os.close(folder)
        self.assertEqual(self.capture("", "--vsync-pc 1").returncode, 0)

    def test_card_images_and_sound(self) -> None:
        """A card image of another size and a sound file that is cut or silent are not accepted."""
        def sound(samples: bytes, says: int) -> bytes:
            """Return a WAV of SAMPLES whose header says SAYS bytes."""
            return b"RIFF" + bytes(32) + b"data" + says.to_bytes(4, "little") + samples
        for name, good, bad in (("card1-end.mcd", bytes(131072), (b"", bytes(131071))),
                                ("wav", sound(b"\1\0" * 4, 8), (b"", sound(b"\1\0" * 4, 12), sound(bytes(8), 8)))):
            path = Path(f"{self.golden}.{name}")
            path.write_bytes(good)
            self.manifest()
            for data in bad:
                path.write_bytes(data)
                with self.assertRaises(subprocess.CalledProcessError, msg=(name, len(data))):
                    self.manifest()
            path.unlink()

    def test_own_set(self) -> None:
        """The recipes name the set of this checkout's recorder, by its id, as the tests that read one do."""
        for game in ("spyro-1", "spyro-2", "spyro-3"):
            named = subprocess.run(["bash", "-c", f"source games/{game}/oracle.conf && echo \"$GOLDEN\""], cwd=ROOT, check=True,
                                   stdout=subprocess.PIPE, text=True).stdout.strip()
            self.assertEqual(ROOT / named, oracle_goldens.own_set(game, "psxtrace-demo-20k.bin"))
            self.assertRegex(named, "/ares/[0-9a-f]{8}/")

    def test_a_discs_digest(self) -> None:
        """A disc's digest covers its tracks, also under a cue that names them otherwise."""
        was = oracle_goldens.disc_digest(self.disc)
        (self.dir / "disc.bin").write_bytes(b"other")
        self.assertNotEqual(oracle_goldens.disc_digest(self.disc), was)
        # A cue that names its track by another name: the tracks beside it count.
        self.disc.write_text('FILE "dumped as.bin" BINARY\n')
        was = oracle_goldens.disc_digest(self.disc)
        (self.dir / "disc.bin").write_bytes(b"a third")
        self.assertNotEqual(oracle_goldens.disc_digest(self.disc), was)

    def test_unsound_trace_is_not_accepted(self) -> None:
        """No manifest is written over a trace with a record twice, or .gte rows that are not one per record."""
        whole, gte = self.golden.read_bytes(), Path("%s.gte" % self.golden)
        rows = gte.read_text()
        last = whole[whole.rindex(b"FRMR"):]
        self.golden.write_bytes(whole[:whole.rindex(b"FRMR", 0, len(whole) - len(last))] + last * 2)
        with self.assertRaises(subprocess.CalledProcessError):
            self.manifest()
        self.golden.write_bytes(whole)
        for bad in (rows + rows.splitlines()[-1] + "\n", rows.splitlines()[0] + "\n", rows.replace("\n1 0", "\n2 0")):
            gte.write_text(bad)
            with self.assertRaises(subprocess.CalledProcessError):
                self.manifest()

    def gate(self, reference: str = "ares", args: list[str] | None = None, anchor: str = "0x80010200", path: Path | None = None) -> subprocess.CompletedProcess:
        """Run the gate on the golden, or on the trace at PATH, and return the finished process, stderr in stdout."""
        recipe = self.dir / "recipe.conf"
        recipe.write_text(RECIPE.format(reference=reference, golden=self.golden, disc=self.disc, args=" ".join(args or ARGS), anchor=anchor))
        env = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_ORACLE") and not k.startswith("OPENPETE_PSXTRACE")}
        env.update(OPENPETE_BIN=str(self.stub), OPENPETE_BIOS=str(self.bios), XDG_DATA_HOME=str(self.dir / "data"))
        env.pop("OPENPETE_DISC", None)
        return subprocess.run([self.links / "tests/harness/check_psx_oracle.sh", "--recipe", recipe, *([path] if path else [])], cwd=self.links, env=env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def refused(self, reason: str, code: int = 2, **gate) -> None:
        """Require a failure with a reason, before openpete starts; what is only absent is code 64."""
        run = self.gate(**gate)
        self.assertEqual(run.returncode, code, run.stdout)
        self.assertIn(reason, run.stdout)
        self.assertNotIn("STUB RAN", run.stdout)

    def test_another_recording_under_the_same_name(self) -> None:
        """A recording made the same way, whole and with its own manifest, is refused while the committed digest is the other's, wherever it lies; so is one without a line."""
        pins, line = self.pins, self.pins.read_text()
        self.side("gte", "# psxtrace-gte 1 build=%s\n" % self.id + "".join("%d 0 0 0 0 2\n" % n for n in range(RECORDS)))
        self.manifest()
        self.assertNotEqual(pins.read_text(), line)
        pins.write_text(line)
        self.refused("it is another recording")
        pins.write_text(line.replace("spyro-1/golden", "spyro-2/golden"))
        self.refused("has no line for spyro-1/golden")
        pins.unlink()
        self.refused("has no line for spyro-1/golden")

    def test_each_golden_has_its_line(self) -> None:
        """The committed digests are those of the goldens the recipes and the sessions name, each once, and no other; what this machine has is what they say."""
        import oracle_rows
        named, sets = {}, {game: oracle_goldens.own_set(game, "soak") for game in ("spyro-2", "spyro-3")}
        for kind, name in oracle_rows.listed():
            game, _, row = name.partition("/")
            if kind == "recipe":
                recipe = f"games/{game}/oracle{'' if row == 'demo' else '-' + row}.conf"
                said = subprocess.run(["bash", "-c", 'source "$1" && echo "$GOLDEN"', "x", recipe], cwd=ROOT, check=True, stdout=subprocess.PIPE, text=True).stdout.strip()
                named[oracle_goldens.pin_name(game, said)] = ROOT / said
            elif kind == "session":
                named[name] = sets[game] / row / f"psxtrace-{row}.bin"
        self.assertEqual(sorted(named), sorted(oracle_goldens.read_pins(oracle_goldens.PINS)))
        here = [(name, path) for name, path in named.items() if Path(f"{path}.json").is_file()]
        for name, path in here:
            self.assertIsNone(oracle_goldens.pinned(name.partition("/")[0], path, oracle_goldens.PINS))
        self.assertTrue(oracle_goldens.PINS.read_text().startswith(oracle_goldens.HEAD))
        print(f"goldens here, each as its line says: {len(here)}")

    def test_whole_golden_runs(self) -> None:
        """The unspoiled golden passes every check and openpete is started."""
        run = self.gate()
        self.assertIn("every file as captured", run.stdout)
        self.assertIn("STUB RAN", run.stdout)

    def test_trace_of_unknown_id(self) -> None:
        """A trace carrying another id is refused."""
        self.golden.write_bytes(trace("0" * 40))
        self.refused("golden.bin (%s)" % ("0" * 40))

    def archived(self, reference_id: str = "") -> Path:
        """Put a copy of the golden's files into the archive's folder of an id, the asked-for one without it, and return the folder."""
        folder = self.dir / "data/openpete/golden-archive" / f"ares-{(reference_id or self.id)[:8]}" / "spyro-1"
        folder.mkdir(parents=True)
        for path in self.dir.glob("golden.bin*"):
            (folder / path.name).write_bytes(path.read_bytes())
        return folder

    def test_advice_on_another_id(self) -> None:
        """The refusal names the archive's set and the folder it belongs in, or the capture into a new folder, and never a deletion or the refused path."""
        archive = self.dir / "data/openpete/golden-archive" / f"ares-{self.id[:8]}" / "spyro-1"
        whole = self.golden.read_bytes()
        self.golden.write_bytes(trace("0" * 40))
        run = self.gate().stdout
        self.assertIn(f"no set of ares {self.id[:8]} at {archive}: capture one into a new folder, scripts/capture_golden.sh --game spyro-1", run)
        self.assertIn("--out NEW_FOLDER/golden.bin, and delete none", run)
        self.golden.write_bytes(whole)
        self.archived()
        self.golden.write_bytes(trace("0" * 40))
        run = self.gate().stdout
        self.assertIn(f"this recipe's set lies in {archive}. It belongs in {self.dir.resolve()}: move what is there into a folder of its own first", run)
        self.assertIn("copy over no file and delete none", run)
        self.assertNotIn("capture one", run)

    def test_missing_golden_the_archive_holds(self) -> None:
        """A missing golden is refused with the place of its set when the archive has it."""
        folder = self.archived()
        for path in list(self.dir.glob("golden.bin*")):
            path.unlink()
        self.refused(f"golden.bin missing; this recipe's set lies in {folder}. It belongs in {self.dir.resolve()}: ", code=64)

    def test_archives_that_hold_no_set(self) -> None:
        """An archive of another id, an empty one, one that lacks a file and one of another recipe do not count as the golden's set."""
        folder = self.archived()
        self.archived("0" * 40)
        self.golden.unlink()
        gte = (folder / "golden.bin.gte").read_bytes()
        def not_counted(says: str, **gate) -> None:
            """Require that the gate names the capture that makes the golden and why the archive has none, and starts none."""
            run = self.gate(**gate)
            self.assertEqual(run.returncode, 64, run.stdout)
            self.assertIn(says, run.stdout)
            self.assertNotIn("lies in", run.stdout)
            self.assertIn("scripts/capture_golden.sh --game spyro-1 --recipe", run.stdout)
        self.refused("golden.bin missing; this recipe's set lies in", code=64)
        not_counted(": capture_args: the golden has", args=ARGS + ["--srand-pc", "0x80010300"])
        (folder / "golden.bin.gte").unlink()
        not_counted("golden.bin.gte: missing")
        (folder / "golden.bin.gte").write_bytes(gte)
        (folder / "golden.bin").write_bytes(b"")
        not_counted("golden.bin: changed since the capture")
        for path in list(folder.iterdir()):
            path.unlink()
        not_counted(f"no set of ares {self.id[:8]} at {folder}")

    def test_another_recorders_set_beside_it(self) -> None:
        """Where the folder of this checkout's recorder has no golden and another recorder's folder has, the gate fails; it skips where neither has."""
        base, mine = self.dir, self.dir / "ares" / self.id[:8]
        mine.mkdir(parents=True)
        whole, self.golden = self.golden, mine / "golden.bin"
        self.refused("golden.bin missing", code=64)
        for beside in (base / "ares/00000000/golden.bin", base / "ares/golden.bin"):
            beside.parent.mkdir(exist_ok=True)
            beside.write_bytes(whole.read_bytes())
            self.refused(f"Beside it lies a set of another recorder, which this checkout does not replay: {beside}")
            beside.unlink()
        self.refused("golden.bin missing", code=64)

    def test_changed_recipe_has_advice(self) -> None:
        """A golden the recipe no longer describes is refused with the way to one it does."""
        self.archived()
        run = self.gate(args=ARGS + ["--srand-pc", "0x80010300"])
        self.assertEqual(run.returncode, 2, run.stdout)
        self.assertIn("capture one into a new folder, scripts/capture_golden.sh --game spyro-1", run.stdout)
        self.assertNotIn("lies in", run.stdout)

    def test_capture_replaces_no_sidecar(self) -> None:
        """A capture is refused where the trace is gone and a sidecar of it is not."""
        self.golden.unlink()
        self.gate()
        before = {p.name: p.read_bytes() for p in self.dir.glob("golden.bin*")}
        run = subprocess.run([ROOT / "scripts/capture_golden.sh", "--game", "spyro-1", "--recipe", self.dir / "recipe.conf"], cwd=ROOT,
                             env=dict(os.environ, OPENPETE_BIOS=str(self.bios)), text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("is gone but its sidecars are there, and none is replaced", run.stdout)
        self.assertEqual({p.name: p.read_bytes() for p in self.dir.glob("golden.bin*")}, before)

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
        self.side("srand", "psxtrace-srand 1 build=%s\n0 0 5 0x1f\n# calls=1 records=40\n" % self.id)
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

    def test_a_card_and_a_movie_are_held(self) -> None:
        """The manifest holds the files a card and a movie come from: one that changed or is gone is told from the one captured with."""
        import golden_manifest
        for option, field in (("--card-import", "cards"), ("--bk2", "port1")):
            path = self.dir / "input"
            path.write_bytes(b"one")
            machine, read = golden_manifest.inputs(["--cd-irq", option, str(path)])
            self.assertNotEqual(machine[field], golden_manifest.MACHINE[field])
            self.assertEqual(list(read), [option])
            path.write_bytes(b"two")
            self.assertNotEqual(golden_manifest.inputs([option, str(path)])[1], read)
            path.unlink()
            self.assertIn("not there", golden_manifest.inputs([option, str(path)])[1][option])
        self.assertEqual(golden_manifest.inputs(["--no-card", "--cd-irq"]), (golden_manifest.MACHINE, {}))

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

    def test_a_recipes_golden(self) -> None:
        """A script beside the gate gets the recipe's golden only when the gate would take it: 0 with its path, 64 when it is absent, 2 when it is another's or cut."""
        def asked() -> tuple:
            """Return (exit code, what was printed) of op_recipe_golden for the recipe."""
            recipe = self.dir / "recipe.conf"
            recipe.write_text(RECIPE.format(reference="ares", golden=self.golden, disc=self.disc, args=" ".join(ARGS), anchor="0x80010200"))
            run = subprocess.run(["bash", "-c", 'wrong() { exit 9; }; source scripts/lib/oracle_inputs.sh; op_recipe_golden spyro-1 "$0"', recipe], cwd=self.links,
                                 env={**os.environ, "OPENPETE_BIOS": str(self.bios)}, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, check=False)
            return run.returncode, run.stdout.strip()
        self.assertEqual(asked(), (0, str(self.golden)))
        side = Path(f"{self.golden}.vsync")
        text = side.read_text()
        side.write_text(text[:-1])
        self.assertEqual(asked(), (2, ""))
        side.write_text(text)
        whole = self.golden.read_bytes()
        self.golden.write_bytes(trace("0" * 40))
        self.assertEqual(asked(), (2, ""))
        self.golden.write_bytes(whole)
        self.golden.unlink()
        self.assertEqual(asked(), (64, ""))

    def test_unknown_reference(self) -> None:
        """A recipe that names a reference this checkout does not build, or none, is refused."""
        self.refused("builds no reference 'nobody'", reference="nobody")
        self.refused("builds no reference ''", reference="")


if __name__ == "__main__":
    hostenv.sandbox()
    unittest.main()
