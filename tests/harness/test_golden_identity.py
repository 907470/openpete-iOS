#!/usr/bin/env python3
"""tests/harness/test_golden_identity.py - the oracle gate refuses a golden
that is not what its recipe's reference captured.

Each case runs tests/harness/check_psx_oracle.sh on a small made-up golden
with a stub in place of openpete, spoils one thing, and requires the gate to
exit 64 before the stub runs, naming that thing. The unspoiled golden must
reach the stub. No disc, BIOS, reference build or openpete build is needed.
"""
# mem-claim-guard: no-launch (a stub stands in for openpete)
import os
import re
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
        self.side("vsync", "psxtrace-vsync 3 build=%s\n0 0 0 5 6 100 200 1\n# calls=1 records=40 pending=0 dropped=0 query_skipped=0\n" % self.id)
        self.side("gte", "# psxtrace-gte 1 build=%s\n" % self.id + "".join("%d 0 0 0 0 1\n" % n for n in range(RECORDS)))
        (self.dir / "disc.bin").write_bytes(b"data")
        self.disc.write_text('FILE "disc.bin" BINARY\n')
        self.bios.write_bytes(b"bios")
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

    def side(self, suffix: str, text: str) -> None:
        """Write one sidecar of the golden."""
        Path("%s.%s" % (self.golden, suffix)).write_text(text)

    def test_unsound_sidecars_are_not_accepted(self) -> None:
        """No manifest is written over a sidecar that is empty, cut, doubled, out of order or at tick 0."""
        rows, end = "psxtrace-spuq 1 build=x\n0 1 5 setkey 0x1 0x2 100 1 1\n1 2 6 setkey 0x1 0x2 200 1 1\n", "# rows=2 records=40\n"
        good = rows + end
        self.side("spuq", good)
        self.manifest()
        for what, text in (("empty", "psxtrace-spuq 1 build=x\n# rows=0 records=40\n"), ("cut", good[:-6]), ("other kind", good.replace("spuq", "spureg")),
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
                "spuxfer": ("0 0 5 0 0 1 0x1 100", "calls"), "vblpos": ("0 0 5 irq 0x1 - 0 0x1 0 1 100 - -", "rows"),
                "spuq": ("0 0 5 setkey 0x1 0x2 100 1 1", "rows"), "spureg": ("0 0 5 0 kon 0x1 0x2 - 100", "rows"), "padcmd": ("0 0 5 1 0x42", "commands"),
                "sio0": ("0 0 5 1", "served"), "rcnt2": ("0 0 5 0x1 0x2", "reads"), "card": ("0 0 5 1 1 9", "starts"), "watch": ("0 0 5 0x1 0x2 0x3 1", "writes"),
                "evcb": ("0 5 0x1 0x2", "words"), "mem": ("0 5 00c0ffee00c0ffee", "rows")}
        self.assertEqual({k.split()[0] for k in sidecar_check.FORMS} - set(rows), {"cdirq"})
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
                ("sio0", "0 0 5 3\n1 0 7 1", False), ("sio0", "0 0 5 2\n1 0 7 1", True), ("spuq", "0 0 5 voiceattr 0x1 0x2 100", False), ("spuq", "0 0 5 allkeys 0x1 0x2 100 0", True)):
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

    def test_names(self) -> None:
        """A golden is named by its game, its reference's folder and its session, wherever the session's folder lies."""
        import oracle_goldens
        for path, name in (("g/spyro-1/demo.bin", "spyro-1/demo"), ("g/spyro-1/ares/demo.bin", "spyro-1/ares/demo"),
                           ("g/spyro-1/soak/a-s0/trace.bin", "spyro-1/soak/a-s0"), ("/mirror/spyro-1/a-s0/trace.bin", "spyro-1/soak/a-s0")):
            self.assertEqual(oracle_goldens.name_of("spyro-1", path), name)

    def test_pins(self) -> None:
        """A golden no script captures again is held to its pinned digest: every file, the card, and that a pin is there."""
        import oracle_goldens
        card = self.dir / "card"
        card.write_bytes(b"card")

        def run(verb: str, *extra: str) -> int:
            """Run a command of oracle_goldens.py on the golden and return its exit code."""
            with unittest.mock.patch.object(sys, "argv", ["x", verb, "spyro-1", str(self.golden), *extra]):
                return oracle_goldens.main()

        with unittest.mock.patch.object(oracle_goldens, "PINS", self.dir / "pins"):
            self.assertEqual(run("check", f"card={card}"), 2)
            self.assertEqual((run("pin", f"card={card}"), run("check", f"card={card}"), run("check")), (0, 0, 2))
            card.write_bytes(b"other")
            self.assertEqual((run("check", f"card={card}"), run("pin", f"card={card}")), (2, 2))
            card.write_bytes(b"card")
            self.side("srand", "psxtrace-srand 1 build=%s\n0 0 5 0x1f\n# calls=1 records=40\n" % self.id)
            self.assertEqual(run("check", f"card={card}"), 2)

    def test_what_a_pin_covers(self) -> None:
        """A pin covers every kind of sidecar, a disc's digest its tracks, and no unsound golden is pinned."""
        import oracle_goldens
        import sidecar_check
        for kind in sorted({k.split()[0] for k in sidecar_check.FORMS} | {"cdctl", "card1.mcd"}):
            was = oracle_goldens.digest(self.golden, [])
            self.side(kind, Path(f"{self.golden}.{kind}").read_text() + "x" if Path(f"{self.golden}.{kind}").exists() else "x")
            self.assertNotEqual(oracle_goldens.digest(self.golden, []), was, kind)
        was = oracle_goldens.disc_digest(self.disc)
        (self.dir / "disc.bin").write_bytes(b"other")
        self.assertNotEqual(oracle_goldens.disc_digest(self.disc), was)
        # A cue that names its track by another name: the tracks beside it count.
        self.disc.write_text('FILE "dumped as.bin" BINARY\n')
        was = oracle_goldens.disc_digest(self.disc)
        (self.dir / "disc.bin").write_bytes(b"a third")
        self.assertNotEqual(oracle_goldens.disc_digest(self.disc), was)
        with unittest.mock.patch.object(oracle_goldens, "PINS", self.dir / "pins"), \
                unittest.mock.patch.object(sys, "argv", ["x", "pin", "spyro-1", str(self.golden)]):
            self.assertEqual(oracle_goldens.main(), 2)
            self.assertFalse((self.dir / "pins").exists())

    def test_a_session_is_pinned_whole(self) -> None:
        """A session's pin covers its folder: the recipe and the movie's flags too, but no log of a run."""
        import oracle_goldens
        folder = self.dir / "spyro-1/soak/a-s0"
        folder.mkdir(parents=True)
        for name in ("trace.bin", "trace.bin.gte", "recipe.conf", "rec.bk2.args", "rec.log"):
            (folder / name).write_text(name)
        def digest() -> str:
            """Return the session's digest."""
            return oracle_goldens.digest(folder / "trace.bin", [])
        was = digest()
        (folder / "rec.log").write_text("another")
        self.assertEqual(digest(), was)
        for name in ("recipe.conf", "rec.bk2.args", "trace.bin.gte"):
            (folder / name).write_text("another")
            self.assertNotEqual(digest(), was, name)
            (folder / name).write_text(name)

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
        return subprocess.run([ROOT / "tests/harness/check_psx_oracle.sh", "--recipe", recipe, *([path] if path else [])], cwd=ROOT, env=env, text=True,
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

    def test_earlier_recording_under_a_capturable_recipe(self) -> None:
        """A recording of the earlier reference named for a recipe of this one is a wrong path: no set is offered for it."""
        self.archived()
        earlier = self.dir / "other.bin"
        earlier.write_bytes(trace((ROOT / "tests/harness/reference-head.txt").read_text().strip()))
        run = self.gate(path=earlier)
        self.assertEqual(run.returncode, 2, run.stdout)
        self.assertIn(f"the path is wrong: {earlier} is a recording of the earlier reference", run.stdout)
        self.assertIn(f"this recipe's golden is {self.golden}", run.stdout)
        for never in ("lies in", "copy the set", "capture one", "STUB RAN"):
            self.assertNotIn(never, run.stdout)

    def test_missing_golden_the_archive_holds(self) -> None:
        """A missing golden is refused, not captured, when the archive has its set."""
        folder = self.archived()
        for path in list(self.dir.glob("golden.bin*")):
            path.unlink()
        self.refused(f"golden.bin missing; this recipe's set lies in {folder}. It belongs in {self.dir.resolve()}: ", code=64)
        self.assertNotIn("capturing it", self.gate().stdout)

    def test_archives_that_hold_no_set(self) -> None:
        """An archive of another id, an empty one, one that lacks a file and one of another recipe do not count as the golden's set."""
        folder = self.archived()
        self.archived("0" * 40)
        self.golden.unlink()  # its sidecars stay: capture_golden.sh refuses beside them before it starts the emulator
        gte = (folder / "golden.bin.gte").read_bytes()
        def not_counted(says: str, **gate) -> None:
            """Require that the gate goes on to a capture, which here is not built or refuses, and says why."""
            run = self.gate(**gate).stdout
            self.assertIn(says, run)
            self.assertNotIn("lies in", run)
            self.assertRegex(run, "missing: capturing it|the reference emulator is not built")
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
