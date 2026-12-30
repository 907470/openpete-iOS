#!/usr/bin/env python3
"""tests/harness/test_oracle_rows.py - how a run of oracle rows ends: tools/oracle_rows.py itself, and every script
that ends with it, each with instruments that pass, fail, are VACUOUS, were not run, or say nothing.

No game runs: the gate, openpete and the instruments are stand-ins that write what they are told to, the .exe among them
(wslenv-guard: no-launch)."""
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import oracle_rows as rows  # noqa: E402
import own_timing  # noqa: E402

GATE = "tests/harness/check_psx_oracle.sh"
SOUND = "audio: feed: pushed=9 held=0 overflow=0 consumed=8 periods=1\n"
# What an instrument says -> what the run returns; None is an instrument that says nothing.
ENDS = {"PASS": 0, "FAIL": 2, "VACUOUS": 3, "SKIP": 64, None: 2}


def verdict_file(verdict, code, **more):
    """Return the text of a gate's verdict file."""
    findings = [] if verdict in ("PASS", "TRUNCATED") else [{"level": verdict, "check": "records", "kind": "", "text": "lost"}]
    return json.dumps({"verdict": verdict, "exit": code, "owed": ["records"], "ran": ["records"], "findings": findings, **more})


class Close(unittest.TestCase):
    """What a run returns for the results in its folder."""

    def ended(self, parts, results, gate=None):
        """Return (exit code, printed) of a run of one row that owes PARTS and was told RESULTS, {part: verdict}; GATE is its verdict file's text."""
        folder = rows.open_run({"spyro-2/one": parts})
        self.addCleanup(shutil.rmtree, folder, True)
        for part, verdict in results.items():
            rows.tell(folder, "spyro-2/one", part, verdict, "why")
        if gate is not None:
            rows.file_of(folder, "spyro-2/one", "gate").write_text(gate)
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            return rows.close(folder), printed.getvalue()

    def test_every_part_decides(self):
        """A row passes when every part it owes did; the worst of them is the row's verdict, and one that is missing a failure."""
        for one in ENDS:
            for other in ENDS:
                told = {part: v for part, v in (("card", one), ("commands", other)) if v}
                want = 0 if (one, other) == ("PASS", "PASS") else 2
                if set(told.values()) == {"SKIP"}:
                    want = 64
                elif "VACUOUS" in told.values() and "FAIL" not in told.values():
                    want = 3
                code, printed = self.ended(["card", "commands"], told)
                self.assertEqual(code, want, (one, other, printed))
        self.assertIn("no result of: commands", self.ended(["card", "commands"], {"card": "PASS"})[1])

    def test_the_gates_file(self):
        """The gate's file is green as PASS with every check run and nothing found, or as TRUNCATED where a short run is owed, and holds the code it ended with."""
        whole, short = verdict_file("PASS", 0), verdict_file("TRUNCATED", 4)
        for parts, gate, code in ((["gate"], whole, 0), (["gate"], short, 2), (["gate=TRUNCATED"], short, 0), (["gate=TRUNCATED"], whole, 2),
                                  (["gate"], verdict_file("PASS", 0, ran=[]), 2), (["gate"], verdict_file("PASS", 0, owed=[], ran=[]), 2),
                                  (["gate"], verdict_file("PASS", 0, findings=[{"level": "FAIL", "check": "x", "text": "y"}]), 2),
                                  (["gate"], verdict_file("FAIL", 2), 2), (["gate"], verdict_file("VACUOUS", 3), 3), (["gate"], verdict_file("ALTERED", 5), 2),
                                  (["gate"], "{", 2), (["gate"], "[]", 2), (["gate"], None, 2)):
            self.assertEqual(self.ended(parts, {}, gate)[0], code, (parts, gate))
        recipe = Path(tempfile.mkdtemp()) / "r.conf"
        self.addCleanup(shutil.rmtree, recipe.parent, True)
        recipe.write_text("GOLDEN=g.bin\n")
        of = {"game": "spyro-2", "golden": "g.bin"}
        for ended, code, more in ((0, 0, of), (2, 2, of), (4, 2, of), (134, 2, of), (0, 2, {}), (0, 2, {**of, "game": "spyro-3"}), (0, 2, {**of, "golden": "other.bin"})):
            folder = rows.open_run({"spyro-2/one": ["gate", "exit"]})
            rows.file_of(folder, "spyro-2/one", "gate").write_text(verdict_file("PASS", 0, **more))
            rows.ran(folder, "spyro-2/one", ended, os.devnull, recipe)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(rows.close(folder), code, ended)
            shutil.rmtree(folder, True)

    def test_what_is_refused(self):
        """A run without a row, a part twice, a part or a row not owed, and a word that is no verdict are refused; a folder that is no run is red."""
        folder = rows.open_run({"spyro-2/one": ["card"]})
        self.addCleanup(shutil.rmtree, folder, True)
        rows.tell(folder, "spyro-2/one", "card", "FAIL", "")
        for args in (("spyro-2/one", "card", "PASS"), ("spyro-2/one", "gate", "PASS"), ("spyro-2/two", "card", "PASS"), ("spyro-2/one", "card", "pass")):
            self.assertRaises(rows.Refused, rows.tell, folder, *args)
        for none in ({}, {"one": ["card"]}, {"spyro-2/one": []}, {"spyro-2/one": [""]}):
            self.assertRaises(rows.Refused, rows.open_run, none)
        with contextlib.redirect_stdout(io.StringIO()), tempfile.TemporaryDirectory() as empty:
            self.assertEqual(rows.close(empty), 2)
            (Path(empty) / "owed.json").write_text('{"rows": {}}')
            self.assertEqual(rows.close(empty), 2)

    def test_the_worst_row_decides(self):
        """One red row among passing ones is red, whichever it is; one that was not run is no pass."""
        for bad, code in (("FAIL", 2), ("VACUOUS", 3), ("SKIP", 64), (None, 2)):
            for place in range(3):
                names = [f"spyro-2/r{n}" for n in range(3)]
                folder = rows.open_run({n: ["card"] for n in names})
                for n, name in enumerate(names):
                    verdict = bad if n == place else "PASS"
                    if verdict:
                        rows.tell(folder, name, "card", verdict)
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(rows.close(folder), code, (bad, place))
                shutil.rmtree(folder, True)


class Listed(unittest.TestCase):
    """The committed list of rows."""

    def test_the_list_is_the_trees(self):
        """Every recipe, session and cutscene of the tree is listed, and none that is gone; ctest holds its own rows to it (oracle_rows_listed)."""
        self.assertEqual(rows.differs(rows.in_tree(), [r for r in rows.listed() if r[0] != "ctest"]), [])
        self.assertTrue({k for k, _ in rows.listed()} >= {"recipe", "session", "cutscene", "ctest"})

    def test_a_row_that_is_gone(self):
        """A recipe, a session or a cutscene that is taken out of the tree, or put in, is refused by name before anything runs."""
        with tempfile.TemporaryDirectory() as d:
            tree = Path(d)
            made(tree, "tools", "scripts/soak_session.py", "scripts/lib", "tests/harness/check_cutscene_audio.sh", rows.LIST)
            for game in ("spyro-1", "spyro-2", "spyro-3"):
                (tree / f"games/{game}/bk2/soak").mkdir(parents=True)
                for path in (ROOT / f"games/{game}").glob("oracle*.conf"):
                    shutil.copy(path, tree / f"games/{game}")
                if game != "spyro-1":
                    shutil.copy(ROOT / f"games/{game}/bk2/soak/sessions.txt", tree / f"games/{game}/bk2/soak")
            ask = lambda kind: subprocess.run([sys.executable, tree / "tools/oracle_rows.py", "open", "--listed", kind, "part"], capture_output=True, text=True, env={**os.environ, "TMPDIR": d})  # noqa: E731
            self.assertEqual([ask(k).returncode for k in ("recipe", "session", "cutscene")], [0, 0, 0])
            (tree / "games/spyro-2/oracle-card.conf").unlink()
            (tree / "games/spyro-1/oracle-new.conf").write_text("")
            said = ask("recipe")
            self.assertEqual((said.returncode, "listed and gone: recipe spyro-2/card;" in said.stderr, "not listed: recipe spyro-1/new" in said.stderr), (2, True, True), said.stderr)
            path = tree / "games/spyro-3/bk2/soak/sessions.txt"
            path.write_text("".join(path.read_text().splitlines(True)[:-1]))
            self.assertEqual(ask("session").returncode, 2)
            path = tree / "tests/harness/check_cutscene_audio.sh"
            path.write_text(path.read_text().replace("1 oracle-cutscene-intro.conf", "1 -"))
            self.assertIn("listed and gone: cutscene spyro-2/intro:recording,ring", ask("cutscene").stderr)

    def test_parts(self):
        """--part I/N takes every N-th row from the I-th on: together each once; one without a row is refused."""
        names = rows.owed("session", "spyro-2")
        parts = [rows.owed("session", "spyro-2", f"{n}/7") for n in range(1, 8)]
        self.assertEqual((sorted(x for part in parts for x in part), parts[1][:2]), (sorted(names), [names[1], names[8]]))
        for part in (f"{len(names) + 1}/{len(names) + 1}", "0/3", "4/3", "x", ""):
            self.assertRaises(rows.Refused, rows.owed, "session", "spyro-2", part)

    def test_a_run_owes_what_is_listed(self):
        """A run opened from the list owes every row of it that was asked for, a cutscene with the parts it is listed with; an option that is none, or given twice, is refused."""
        for more, want in ((("--game", "spyro-2"), rows.owed("cutscene", "spyro-2")), (("--row", "intro", "--game", "spyro-2"), ["spyro-2/intro:recording,ring"])):
            folder, *names = rows.open_listed("cutscene", "-", *more)
            self.addCleanup(shutil.rmtree, folder, True)
            owes = json.loads((Path(folder) / "owed.json").read_text())["rows"]
            self.assertEqual(([f"{n}:{','.join(p)}" for n, p in owes.items()], names), (want, list(owes)))
        for more in (("--row", "nobody"), ("--game",), ("--games", "spyro-2"), ("--row", "intro", "--row", "outro")):
            self.assertRaises(rows.Refused, rows.open_listed, "cutscene", "-", *more)

    def test_how_ctest_counts_a_row(self):
        """A row that ctest does not run, counts the other way round, counts as passed when it was not run, or has under another label is another row."""
        with tempfile.TemporaryDirectory() as d:
            def listed(properties):
                """Return the one row of a build whose row has PROPERTIES."""
                (Path(d) / "CTestTestfile.cmake").write_text(f'add_test(row "{ROOT}/{GATE}")\nset_tests_properties(row PROPERTIES {properties})\n')
                (row,) = rows.in_ctest(d)
                return row
            own = listed('LABELS "oracle"')
            self.assertEqual(own, ("ctest", f"row {GATE} | labels=oracle"))
            for other in ('LABELS "slow"', 'LABELS "oracle" DISABLED TRUE', 'LABELS "oracle" WILL_FAIL TRUE', 'LABELS "oracle" SKIP_RETURN_CODE 2'):
                self.assertNotEqual(listed(other), own, other)
        self.assertTrue({"live_pad", "interrupt_stack", "soak_session_again"} <= {name.split()[0] for kind, name in rows.listed() if kind == "ctest"})


def made(tree, *paths):
    """Copy PATHS of the checkout, files or folders, into TREE."""
    for path in paths:
        (tree / path).parent.mkdir(parents=True, exist_ok=True)
        if (ROOT / path).is_dir():
            shutil.copytree(ROOT / path, tree / path, ignore=shutil.ignore_patterns("__pycache__", "texfilter", "reference"), dirs_exist_ok=True)
        else:
            shutil.copy(ROOT / path, tree / path)


def program(path, text):
    """Write the shell program TEXT to PATH."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/usr/bin/env bash\n" + text)
    path.chmod(0o755)


class Wrappers(unittest.TestCase):
    """Every script that ends with oracle_rows.py, in a scratch tree."""

    def setUp(self):
        """Make the tree: the scripts and tools as they are, a disc and a program that are only there."""
        held = tempfile.TemporaryDirectory()
        self.addCleanup(held.cleanup)
        self.tree = Path(held.name)
        made(self.tree, "tools", "scripts/lib", "scripts/bench", "scripts/presentation-game.sh", "scripts/soak_session.py", "scripts/check_own_timing.sh", "tests/harness/soak_oracle.sh",
             "tests/harness/check_card_boot.sh", "tests/harness/check_cutscene_audio.sh", "tests/harness/make_full_card.py", "tests/harness/check_cd_head.sh",
             "tests/harness/check_vbl_hold.sh", "tests/harness/check_loop_trace.sh", rows.LIST)
        for game, serial in (("spyro-2", "SCUS-94425"), ("spyro-3", "SCUS-94467")):
            disc = self.tree / f"games/{game}/{game}/build/{serial}.cue"
            disc.parent.mkdir(parents=True)
            disc.write_text("")
            (self.tree / f"games/{game}/oracle.conf").write_text(f"DISC=games/{game}/{game}/build/{serial}.cue\n")
        self.program = self.tree / "build/linux-release/openpete"
        program(self.program, "exit 0\n")

    def run_it(self, *args, env=None):
        """Run ARGS in the tree and return (exit code, output); what a red run leaves goes with the tree."""
        clean = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_") or k.startswith(("OPENPETE_SANDBOX", "OPENPETE_CARD"))}
        scratch = self.tree / "tmp"
        scratch.mkdir(exist_ok=True)
        run = subprocess.run([str(a) for a in args], cwd=self.tree, env={**clean, "OPENPETE_BIN": str(self.program), "TMPDIR": str(scratch), **(env or {})},
                             text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        return run.returncode, run.stdout

    def test_sessions(self):
        """soak_oracle.sh: one session and all of them, in parts, return what the session's instrument told, and nothing else."""
        (self.tree / "games/spyro-2/bk2/soak").mkdir(parents=True)
        names = ("a-s0", "b-s0", "c-s0", "d-s0", "e-s0")
        (self.tree / "games/spyro-2/bk2/soak/sessions.txt").write_text("".join(f"{n} level 0 9 - - -\n" for n in names))
        (self.tree / rows.LIST).write_text("".join(f"session spyro-2/{n}\n" for n in names))
        (self.tree / "scripts/lib/level_table.py").write_text("def levels(*_): return {}\ndef resolve(*_): return ('level', 7)\n")
        maker = self.tree / "scripts/soak_session.py"
        maker.write_text(maker.read_text().replace("def main(argv):", "def main(argv):\n    Path(argv[-1]).write_text('GOLDEN=none\\n')\n    return 0\n\n\ndef old_main(argv):"))
        program(self.tree / GATE, 'echo "$*" >> calls\nexit 2\n')
        row = self.tree / "scripts/soak_oracle_row.py"
        check = ("tests/harness/soak_oracle.sh", "check", "--game", "spyro-2")
        for says, code in ENDS.items():
            for place in ("", "c-s0"):   # every session says it, or one among passing ones
                row.write_text("import sys\nsys.path.insert(0, 'tools')\nimport oracle_rows as r\na = dict(zip(sys.argv[1::2], sys.argv[2::2]))\n"
                               f"says = {says!r} if {place!r} in ('', a['--session']) else 'PASS'\n"
                               "if says: r.tell(a['--tell'], 'spyro-2/' + a['--session'], 'session', says)\n")
                self.assertEqual(self.run_it(*check, "--all")[0], code, (says, place))
            self.assertEqual(self.run_it(*check, "--session", "c-s0")[0], code, says)
        row.write_text(row.read_text().replace("says = None", "says = 'PASS'"))
        (self.tree / "calls").unlink()
        self.assertEqual([self.run_it(*check, "--all", "--part", f"{n}/3")[0] for n in (1, 2, 3)], [0, 0, 0])
        self.assertEqual([line.split("/")[-2] for line in (self.tree / "calls").read_text().splitlines()], ["a-s0", "d-s0", "b-s0", "e-s0", "c-s0"])
        for wrong in (("--all", "--part", "6/6"), ("--session", "nobody"), ("--sesion", "c-s0"), ()):
            code, printed = self.run_it(*check, *wrong)
            self.assertEqual(code, 2, printed)
        (self.tree / rows.LIST).write_text("session spyro-2/a-s0\n")
        self.assertEqual(self.run_it(*check, "--all")[0], 2)

    def save_row(self, gate="PASS", code=0, spoil=""):
        """Run the save row of check_card_boot.sh on a made-up recording: the gate says GATE and ends with CODE, and SPOIL is what goes wrong beside it."""
        card = bytearray(131072)
        card[128 + 10:128 + 27] = b"BASCUS-94425SP2RR"
        (self.tree / "left.mcd").write_bytes(card)
        window = [f"C 0 0 0 4 {64 + n} {n}\n" for n in range(40)]
        (self.tree / "g.bin.cardwin").write_text("".join(w.replace("0 0 0 4", "0 0 0 57") for w in window))
        if spoil == "card":
            card[9000] ^= 1
        (self.tree / "g.bin.card1-end.mcd").write_bytes(card)
        if spoil == "commands":
            window[7] = "C 0 0 0 4 71 8\n"
        (self.tree / "window").write_text("" if spoil == "nothing written" else "".join(window))
        (self.tree / "log").write_text("psxtrace: summary: records=9 frames_compared=9 not_compared=0 hash_mismatches=0\npsxtrace: verifier end: clean (hard_failed=0)\n")
        (self.tree / "games/spyro-2/oracle-card-save.conf").write_text("GOLDEN=g.bin CARD1_FIXTURE=none CARD1_END=g.bin.card1-end.mcd\n")
        (self.tree / "verdict").write_text(verdict_file(gate, code, game="spyro-2", golden="g.bin"))
        program(self.tree / GATE, "echo '[psx-oracle] golden missing'\n" + ("" if code == 64 else 'cp verdict "$OPENPETE_ORACLE_RESULT"\n')
                + ("" if spoil == "no window" else 'cp window "$OPENPETE_CARD_WINDOW"\n') + 'cp log "$OPENPETE_ORACLE_LOG"; cp left.mcd "$OPENPETE_ORACLE_CARD_OUT"\n' + f"exit {code}\n")
        return self.run_it("tests/harness/check_card_boot.sh", "--row=save-ref")

    def test_card_rows(self):
        """check_card_boot.sh: a row on a recording owes the gate, its exit code, the same commands and the same card."""
        for args, want in (({}, 0), ({"gate": "FAIL", "code": 2}, 2), ({"gate": "VACUOUS", "code": 3}, 2), ({"code": 64}, 64), ({"code": 2}, 2), ({"code": 134}, 2),
                           ({"spoil": "card"}, 2), ({"spoil": "commands"}, 2), ({"spoil": "no window"}, 2), ({"spoil": "nothing written"}, 3)):
            code, printed = self.save_row(**args)
            self.assertEqual(code, want, (args, printed))
        code, printed = self.save_row(spoil="commands")
        self.assertEqual(("commands: " in printed, "command 7 is write of sector 71 at VBLANK 8, on the reference write of sector 71 at VBLANK 7" in printed), (True, True), printed)
        self.assertEqual(self.run_it("tests/harness/check_card_boot.sh", "--row=nothing")[0], 2)
        self.assertEqual(self.run_it("tests/harness/check_card_boot.sh", "--rows=boot")[0], 2)

    def test_card_rows_without_a_recording(self):
        """check_card_boot.sh's own rows: a run that ends badly is red, one without its program was not run, and both rows of the default are owed."""
        check = "tests/harness/check_card_boot.sh"
        program(self.program, "for i in 1 2; do echo '[x] bios: 0xB0(0x32) y'; done\necho started\nexit 0\n")
        self.assertEqual(self.run_it(check, "--row=boot")[0], 0)
        self.assertNotEqual(self.run_it(check)[0], 0)      # the save row has nothing to show
        program(self.program, "echo started\nexit 0\n")
        self.assertEqual(self.run_it(check, "--row=boot")[0], 3)
        program(self.program, "echo started\nexit 7\n")
        self.assertEqual(self.run_it(check, "--row=boot")[0], 2)
        self.assertEqual([self.run_it(check, f"--row={row}")[0] for row in ("save", "autosave")], [2, 2])   # the repository holds their movie
        self.program.unlink()
        self.assertEqual((self.run_it(check, "--row=boot")[0], self.run_it(check, "--row=autosave")[0]), (64, 64))

    def test_the_drives_head(self):
        """check_cd_head.sh: every game's replay, control and comparison and the title's track are owed; one that was not run is no pass and no failure, and a word it does not know is one."""
        check = "tests/harness/check_cd_head.sh"
        for game in ("spyro-1", "spyro-2", "spyro-3"):
            (self.tree / f"games/{game}").mkdir(exist_ok=True)
        shutil.copytree(self.tree / "games/spyro-2/spyro-2", self.tree / "games/spyro-1/spyro-1")
        (self.tree / "games/spyro-1/spyro-1/build/SCUS-94425.cue").rename(self.tree / "games/spyro-1/spyro-1/build/SCUS-94228.cue")
        for game in ("spyro-1", "spyro-2", "spyro-3"):
            (self.tree / f"games/{game}/oracle.conf").write_text(f"GOLDEN=g.bin\nDISC={next((self.tree / f'games/{game}').rglob('*.cue'))}\n")
        program(self.program, 'touch "$OPENPETE_XA_LOG"\n')
        program(self.tree / GATE, 'c="$(cat "code.$2")"\necho "[psx-oracle] golden missing"\n[ "$c" != 4 ] || echo \'{"records": 9}\' > "$OPENPETE_ORACLE_RESULT"\nexit "$c"\n')
        (self.tree / "tools/getlocp_check.py").write_text("import sys\nrate = '--rate' in sys.argv\nsays = open('says').read()\n"
                                                          "print('[getlocp] not_replayed=0 over=9 x verdict=' + ('FAIL' if rate else says))\nsys.exit(rate or says != 'PASS')\n")
        (self.tree / "tools/xa_head_check.py").write_text("print('[xa-head] spyro-2 verdict=PASS')\n")
        for says, codes, want in (("PASS", (4, 4, 4), 0), ("FAIL", (4, 4, 4), 2), ("PASS", (4, 64, 4), 64), ("PASS", (64, 2, 4), 2), ("PASS", (4, 4, 0), 2)):
            (self.tree / "says").write_text(says)
            for n, code in enumerate(codes, 1):
                (self.tree / f"code.spyro-{n}").write_text(str(code))
            code, printed = self.run_it(check)
            self.assertEqual(code, want, (says, codes, printed))
        self.assertEqual(self.run_it(check, "--games=spyro-2")[0], 2)

    def test_a_held_vblank(self):
        """check_vbl_hold.sh: a leg whose replay was not run is 64, one that said nothing 2, and a row or an option it does not know 2."""
        check = "tests/harness/check_vbl_hold.sh"
        for gate, want in ((64, 64), (0, 2), (2, 2)):
            program(self.tree / GATE, f"exit {gate}\n")
            code, printed = self.run_it(check, "--row=hold-on")
            self.assertEqual(code, want, (gate, printed))
        self.assertEqual([self.run_it(check, wrong)[0] for wrong in ("--row=nothing", "--rows=cadence")], [2, 2])
        self.program.unlink()
        self.assertEqual(self.run_it(check, "--row=cadence")[0], 64)

    def test_loop_traces(self):
        """check_loop_trace.sh: every row of the manifest is owed and held to its line; one that was not run beside one that passed is no pass, and a row or an option it does not know is 2."""
        check = ("tests/harness/check_loop_trace.sh", "--game", "spyro-2")
        (self.tree / "games/spyro-2/corpus").mkdir()
        manifest = self.tree / "games/spyro-2/corpus/loop-trace.manifest"
        manifest.write_text("one | boot | - | - | iterations\ntwo | boot | - | - | iterations\n")
        (self.tree / "tests/golden/spyro-2").mkdir(parents=True)
        base = self.tree / "tests/golden/spyro-2/loop-trace-baseline.tsv"
        (self.tree / "tests/harness/looptrace.py").write_text("import sys\nprint({'digest': 'abc 9', 'counts': open('counts').read()}[sys.argv[1]])\n")
        program(self.program, 'echo x > "$OPENPETE_LOOP_TRACE"\n')
        for counts, second, want in (("iterations=9", "abc", 0), ("iterations=9", "abd", 2), ("iterations=0", "abc", 3)):
            (self.tree / "counts").write_text(counts)
            base.write_text(f"one\t0\t9\tabc\tx\ntwo\t0\t9\t{second}\tx\n")
            code, printed = self.run_it(*check)
            self.assertEqual(code, want, (counts, second, printed))
        (self.tree / "counts").write_text("iterations=9")
        base.write_text("one\t0\t9\tabc\tx\n")
        self.assertEqual(self.run_it(*check)[0], 2)                       # a row without its line
        self.assertEqual(self.run_it(*check, "--row", "one")[0], 0)
        self.assertEqual([self.run_it(*check, *wrong)[0] for wrong in (("--row", "nobody"), ("--rows", "one"))], [2, 2])
        manifest.write_text("one | boot | - | - | iterations\ntwo | bk2 | gone.bk2 | - | iterations\n")
        self.assertEqual(self.run_it(*check)[0], 64)                      # one passed, one was not run
        manifest.unlink()
        self.assertEqual(self.run_it(*check)[0], 2)

    def test_cutscenes(self):
        """check_cutscene_audio.sh: the recording is there, whole and of this recorder before a row is played on it; the instrument's word decides."""
        (self.tree / "tools/audio_ring_check.py").write_text(
            "import sys, os\nimport oracle_rows as r\nopen('ring', 'a').write(' '.join(sys.argv) + '\\n')\nsays = open('says').read()\n"
            "if says: r.tell(os.environ['ORACLE_RUN'], os.environ['ORACLE_ROW'], 'ring', says)\nprint('[audio-ring] said', says)\n")
        program(self.program, "\n".join(f'touch "${v}"' for v in ("OPENPETE_AUDIO_DUMP", "OPENPETE_AUDIO_HEAD_LOG"))
                + '\ntouch "$OPENPETE_AUDIO_DUMP.idx"\necho "bound-words: presents=0"\nexit "$(cat code)"\n')
        lib = self.tree / "scripts/lib/oracle_inputs.sh"
        real = lib.read_text()
        check = ("tests/harness/check_cutscene_audio.sh", "--game=spyro-2")
        (self.tree / "code").write_text("0")
        # The recording's own checks are test_golden_identity.py's: here it is accepted, foreign or absent.
        accepted = {"there": 'op_recipe_golden() { echo g.bin; }\n', "foreign": 'op_recipe_golden() { echo "not the one" >&2; return 2; }\n',
                    "absent": 'op_recipe_golden() { echo "missing" >&2; return 64; }\n'}
        for recording, says, want in (("there", "PASS", 0), ("there", "FAIL", 2), ("there", "VACUOUS", 3), ("there", "", 2), ("foreign", "PASS", 2), ("absent", "PASS", 64)):
            lib.write_text(real + accepted[recording])
            (self.tree / "says").write_text(says)
            (self.tree / "ring").write_text("")
            code, printed = self.run_it(*check)
            self.assertEqual(code, want, (recording, says, printed))
            # The row that names a recording is played on it or not at all.
            called = [line for line in (self.tree / "ring").read_text().splitlines() if "spyro-2/intro" in line]
            self.assertEqual([("--ref g.bin" in line, "body=reference" in line) for line in called], [(True, True)] if recording == "there" else [])
        lib.write_text(real + accepted["there"])
        (self.tree / "says").write_text("PASS")
        code, printed = self.run_it("tests/harness/check_cutscene_audio.sh", "--row=credits-pitch")
        self.assertEqual((code, "which the repository holds" in printed), (2, True), printed)
        (self.tree / "code").write_text("7")
        self.assertEqual(self.run_it(*check, "--row=ending")[0], 2)
        self.assertEqual([self.run_it(*check, wrong)[0] for wrong in ("--row=nothing", "--rows=ending")], [2, 2])
        self.program.unlink()
        self.assertEqual(self.run_it(*check, "--row=ending")[0], 64)

    def own_timing(self, code=0, log="", env=None, args=("stored",), demo=None, options=(), more=(), run=None, sound=True):
        """Run check_own_timing.sh on a made-up demo of 30 rows whose program ends with CODE and prints LOG."""
        game = self.tree / "games/spyro-2"
        (game / "manifest").mkdir(exist_ok=True)
        whole = "frame,vbl,fnv1a64,g_Pad\n" + "".join(f"{n},{n},{n:x},{n:x}\n" for n in range(1, 31))
        (game / "oracle.conf").write_text(f"DEMO_VBLS=30\nDISC=games/spyro-2/spyro-2/build/SCUS-94425.cue\n")
        (self.tree / "whole.csv").write_text(whole)
        stored = game / "manifest/own-timing.txt"
        stored.write_text("".join(f"{name} {value}\n" for name, value in own_timing.read_run(self.tree / "whole.csv").items()))
        (self.tree / "demo.csv").write_text(demo or whole)
        (self.tree / "demo.log").write_text(SOUND + (log or "log: said 0 error(s) and 1 warning(s)\nopenpete-exit: reason=frame-limit frames=30 key=31 key_kind=vbl ms=1 code=0\n") if sound else log)
        program(self.program, f'env | grep ^ALSOFT_ > sound\necho "$*" > given\nwhile [ $# -gt 0 ]; do [ "$1" != --gameplay-hash-log ] || cp demo.csv "$2"; shift; done\ncat demo.log\nexit {code}\n')
        return self.run_it("scripts/check_own_timing.sh", *options, run or self.program, *args, "spyro-2", *more, env=env)

    def test_own_timing(self):
        """check_own_timing.sh: green for the stored run alone, played to its end by a program that ended well and logged no error."""
        self.assertEqual(self.own_timing()[0], 0)
        # The sound is on and goes to a device that keeps nothing; a run whose device took none is red.
        given, sound = (self.tree / "given").read_text(), (self.tree / "sound").read_text()
        self.assertEqual(("--mute 0" in given, "ALSOFT_DRIVERS=wave" in sound, "/alsoft.conf" in sound), (True,) * 3, given + sound)
        self.assertEqual(list((self.tree / "tmp").glob("own-timing.*")), [])
        off = (self.tree / "whole.csv").read_text().replace("\n17,17,11,11\n", "\n17,17,11,12\n")
        code, printed = self.own_timing(demo=off)
        self.assertEqual((code, "from rows 1 30 on" in printed, "1 regions differ: g_Pad" in printed), (2, True, True), printed)
        left = [str(p) for p in (self.tree / "tmp").glob("own-timing.*/program.log")]
        self.assertEqual([p.rpartition("/")[0] in printed for p in left], [True], printed)
        healthy = "log: said 0 error(s) and 1 warning(s)\nopenpete-exit: reason=frame-limit frames=30 key=31 key_kind=vbl ms=1 code=0\n"
        for none in ("", "audio: feed: no frame pushed or consumed (device none)\n", SOUND.replace("consumed=8", "consumed=0")):
            code, printed = self.own_timing(log=none + healthy, sound=False)
            self.assertEqual((code, "no sound device took a sample" in printed), (2, True), printed)
        ended = "openpete-exit: reason=frame-limit frames=30 key=31 key_kind=vbl ms=1 code=0\n"
        for how in ({"code": 3}, {"log": ended}, {"log": "log: said 2 error(s) and 0 warning(s)\n" + ended}, {"log": "log: said 0 error(s) and 0 warning(s)\n"},
                    {"env": {"OPENPETE_PSXTRACE_CLOCK_REPLAY": "1"}}, {"env": {"OPENPETE_LOG": "x"}},
                    {"env": {"OPENPETE_PSXTRACE_CLOCK_REPLAY": "1", "OPENPETE_ORACLE_ALLOW_KNOBS": "why"}}):
            code, printed = self.own_timing(**how)
            self.assertEqual(code, 2, (how, printed))
        self.assertIn("with: OPENPETE_SPARE=1", self.own_timing(env={"OPENPETE_SPARE": "1"})[1])
        self.assertEqual(self.own_timing(args=("nowhere.csv",))[0], 64)
        (self.tree / "games/spyro-2/manifest/own-timing.txt").unlink()
        self.assertEqual(self.run_it("scripts/check_own_timing.sh", self.program, "stored", "spyro-2")[0], 2)

    def test_own_timing_reference(self):
        """A folder to keep that holds something is refused, the reference in it above all, and stays as it was; two programs are compared row by row."""
        kept = self.tree / "kept"
        self.assertEqual(self.own_timing(env={"OPENPETE_OWN_TIMING_KEEP": str(kept)})[0], 0)
        self.assertTrue((kept / "program.csv").is_file())
        other = (kept / "program.csv").read_text().replace("\n17,17,11,11\n", "\n17,17,11,12\n")
        (kept / "program.csv").write_text(other)
        code, printed = self.own_timing(env={"OPENPETE_OWN_TIMING_KEEP": str(kept)}, args=(kept / "program.csv",))
        self.assertEqual((code, "holds something already" in printed, (kept / "program.csv").read_text()), (2, True, other), printed)
        code, printed = self.own_timing(args=(kept / "program.csv",))
        self.assertEqual((code, "first difference at row 17" in printed), (2, True), printed)
        self.assertEqual(self.own_timing(args=(self.tree / "whole.csv",))[0], 0)
        self.assertEqual(self.own_timing(args=(self.tree / "whole.csv",), code=3)[0], 2)

    def test_own_timing_stores_what_it_kept(self):
        """The folder a red run was kept in is what `write` takes; one that was given a flag it does not."""
        off = "frame,vbl,fnv1a64,g_Pad\n" + "".join(f"{n},{n},{n:x},{n + 1:x}\n" for n in range(1, 31))
        for name, more, code in (("plain", (), 0), ("flagged", ("--", "--no-lod"), 2)):
            kept = self.tree / name
            self.assertEqual(self.own_timing(demo=off, env={"OPENPETE_OWN_TIMING_KEEP": str(kept), "OPENPETE_BENCH_DIR": str(self.tree)}, more=more)[0], 2)
            run = subprocess.run([sys.executable, "tools/own_timing.py", "write", kept, "games/spyro-2/manifest/own-timing.txt", "the pad is read once more"], cwd=self.tree, capture_output=True, text=True)
            self.assertEqual((run.returncode, "it was given: --no-lod" in run.stderr), (code, code == 2), run.stderr)

    def test_own_timing_of_a_module(self):
        """--module reaches the program as its own option and is named; a Windows program gets both paths translated and no sound device; a missing one is not run, a word that is no option red."""
        module = self.tree / "spyro2.so"
        module.write_text("")
        code, printed = self.own_timing(options=("--module", "spyro2.so"))
        self.assertEqual((code, "with: module spyro2.so" in printed, f"--recomp-module {module}" in (self.tree / "given").read_text()), (0, True, True), printed)
        program(self.tree / "bin/wslpath", 'echo "W:$2"\n')
        exe = self.tree / "openpete.exe"
        path = {"PATH": f"{self.tree / 'bin'}:{os.environ['PATH']}"}
        program(exe, 'echo "$*" > given\nenv | grep -E "^(ALSOFT_|WSLENV=)" > sound\nexit 1\n')
        self.own_timing(options=("--module", "spyro2.so"), env=path, run=exe)
        given, sound = (self.tree / "given").read_text(), (self.tree / "sound").read_text()
        self.assertEqual((f"--recomp-module W:{module}" in given, "--disc W:" in given, "--mute 1" in given, "ALSOFT_DRIVERS=null" in sound, "ALSOFT_DRIVERS/w" in sound), (True,) * 5, given + sound)
        self.assertEqual(self.own_timing(options=("--module", "none.so"))[0], 64)
        for wrong in (("--module",), ("--modul", "spyro2.so")):
            self.assertEqual(self.own_timing(options=wrong)[0], 2, wrong)
        self.assertEqual(self.run_it("scripts/check_own_timing.sh", self.program, "stored", "spyro-9")[0], 2)
        self.assertEqual(self.run_it("scripts/check_own_timing.sh", self.program)[0], 2)

    def test_own_timing_waits_for_a_build(self):
        """The program's build directory is held: a build that holds it ends the check with 75."""
        (self.tree / "scripts/lib/build_lock.py").write_text("import sys\nsys.exit(75)\n")
        self.assertEqual(self.own_timing()[0], 75)


if __name__ == "__main__":
    unittest.main()
