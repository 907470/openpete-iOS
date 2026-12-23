#!/usr/bin/env python3
"""test_oracle_callers.py - a red oracle run stays red through every caller.

The gate runs here on a made-up golden with a stub for openpete that prints a
made-up log, so its whole path from the arguments to the exit code is walked
without a game. A caller is held to every exit code the gate has: CALLERS
names each script that starts the gate and what it takes for green, and a
script that starts it and is not in the table fails this test."""
import ast
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "scripts"), str(ROOT / "tools"), str(ROOT / "tests/harness")]
import hostenv  # noqa: E402
import modtest  # noqa: E402
import oracle_fake  # noqa: E402
import oracle_tolerated as tolerated  # noqa: E402
import soak_oracle_row  # noqa: E402
import test_golden_identity as identity  # noqa: E402

GATE = "tests/harness/check_psx_oracle.sh"
CODES = (0, 1, 2, 3, 4, 5, 64, 75, 134)
STOCK = [name for name, (row, _, _) in oracle_fake.SPOILS.items() if row == "stock"]

# Every script that starts the gate -> the gate's exit codes it takes for
# green, and where that is held: a test below, or the harness's own rows,
# whose green is a real run and whose decision is the exit code it reads.
CALLERS = {
    "scripts/lib/oracle_call.sh": ({4}, "test_short_call"),
    "scripts/check_psx_oracle_all.sh": ({0}, "test_all_rows"),
    "tests/harness/soak_oracle.sh": ({0}, "test_soak_row"),
    "tools/modtest.py": ({4}, "test_mod_runner"),
    "tests/harness/check_card_boot.sh": ({0}, "rc == '0' in every row"),
    "tests/harness/check_ubsan.sh": ({0}, "rc == 0"),
    "tests/harness/check_subtick_ram_guard.sh": ({0}, "verdict=$rc"),
    "tests/harness/check_vbl_hold.sh": ({0, 2}, "0 for the dry leg, 2 for the held one"),
    "tests/harness/check_livepad.sh": ({0, 2}, "its own report; the gate's verdict file names what else is wrong"),
    "scripts/container.sh": ({0}, "fail on any other"),
    "tests/harness/test_golden_identity.py": (set(), "a test of the gate"),
    "tests/harness/test_load_windows.py": (set(), "a test of the gate"),
    "tests/harness/test_oracle_callers.py": (set(), "this test"),
}


def starts_gate(path):
    """Whether the script at PATH names the gate or oracle_call.sh outside its comments, messages and docstrings."""
    names = re.compile(r"check_psx_oracle\.sh|oracle_call\.sh")
    if not path.is_file() or path.suffix not in (".sh", ".py", ""):
        return False
    text = path.read_text(errors="replace")
    if not names.search(text):
        return False
    if path.suffix == ".py":
        tree = ast.parse(text)
        docs = {id(n.value) for n in ast.walk(tree) if isinstance(n, ast.Expr)}
        return any(isinstance(n, ast.Constant) and isinstance(n.value, str) and id(n) not in docs and names.search(n.value)
                   for n in ast.walk(tree))
    return any(names.search(line) and not re.search(r"^\s*#|\becho\b", line) for line in text.splitlines())


class Gate(identity.GoldenIdentity):
    """The gate itself on a run that is healthy or has one fault."""

    def setUp(self):
        """Make the golden, and a stub that prints LOG and exits with CODE."""
        super().setUp()
        self.log, self.code = self.dir / "log.txt", self.dir / "code.txt"
        self.stub.write_text(f'#!/bin/sh\n[ -n "$OPENPETE_PSXTRACE_RATCHET" ] || exit 9\ncat "{self.log}"\nexit "$(cat "{self.code}")"\n')

    def healthy(self, row="stock", reached=None):
        """Return the log of a healthy run of ROW on this golden."""
        return oracle_fake.healthy(row, reached=reached, golden=str(self.golden), build=self.id)[1]

    def run_gate(self, log, *args, code=0, env=None, script=GATE, more="", game="spyro-1", reference="ares"):
        """Run the gate on LOG and return (exit code, output, verdict file or None); MORE is added to the recipe."""
        self.log.write_text(log)
        self.code.write_text(str(code))
        recipe = self.dir / "recipe.conf"
        recipe.write_text(identity.RECIPE.format(reference=reference, golden=self.golden, disc=self.disc, args=" ".join(identity.ARGS),
                                                 anchor="0x80010200") + "MODE_RT_CLEARED_MIN=1\nREADS_RT_CLEAR_MAX=0\n" + more)
        out = self.dir / "verdict.json"
        out.unlink(missing_ok=True)
        full = {k: v for k, v in os.environ.items() if not re.match(r"OPENPETE_(ORACLE|PSXTRACE|GTE|DISC|FRAME|LOG|IDENT|TERRAIN|SUBTICK|HEADLESS)", k)}
        full.update({"OPENPETE_BIN": str(self.stub), "OPENPETE_BIOS": str(self.bios), "OPENPETE_ORACLE_RESULT": str(out), **(env or {})})
        short = [args[0]] if script != GATE else []
        run = subprocess.run([ROOT / script, *short, "--game", game, "--recipe", recipe, *args[len(short):]], cwd=ROOT, env=full, text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return run.returncode, run.stdout, json.loads(out.read_text()) if out.exists() else None

    def test_healthy_run(self):
        """The control: nothing wrong is exit 0, and the last line says PASS."""
        code, printed, result = self.run_gate(self.healthy())
        self.assertEqual((code, result["verdict"]), (0, "PASS"), printed)
        self.assertTrue(printed.strip().splitlines()[-1].startswith("[psx-oracle] verdict: PASS (checks "), printed)

    def test_every_fault_reaches_the_exit_code(self):
        """Each fault of a stock run leaves the gate as 2 or 3, and no line says `verdict: PASS`."""
        log = self.healthy()
        for name in STOCK:
            code, printed, _ = self.run_gate(oracle_fake.SPOILS[name][2](log))
            self.assertIn(code, (2, 3), f"{name}: {printed}")
            self.assertNotIn("verdict: PASS", printed, name)

    def kinds(self):
        """Yield (kind, game, environment, arguments, recipe lines, owed checks) of tests/harness/oracle_rows.tsv."""
        for line in (ROOT / "tests/harness/oracle_rows.tsv").read_text().splitlines():
            if line.startswith("#"):
                continue
            kind, game, call, owed = line.split("\t")
            words, more = call.split(), ""
            if "REFERENCE_CLOCK=1" in words:
                words.remove("REFERENCE_CLOCK=1")
                more = "REFERENCE_CLOCK=1\n"
            if "CARD" in words:
                words.remove("CARD")
                card = self.dir / "card.mcd"
                card.write_bytes(bytes(131072))
                more = f'CARD1_FIXTURE="{card}"\nCARD1_END="{card}"\n'
            env = dict(w.split("=", 1) for w in words if re.match(r"[A-Z_]+=", w))
            more += self.counts(game)
            yield kind, game, env, [w for w in words if not re.match(r"[A-Z_]+=", w)], more, owed.split()

    def counts(self, game):
        """Return the recipe line that points a clock row at the numbers of the made-up golden."""
        return f'CLOCK_COUNTS="{oracle_fake.counts_file(game + "/" + self.golden.name.rsplit(".", 1)[0])}"\n'

    def clock_sidecars(self):
        """Give the golden the three sidecars a clock row needs, and its manifest with them."""
        for side, row in (("vblpos", "0 0 5 irq 0x1 - 0 0x1 0 1 100"), ("spuq", "0 0 5 setkey 0x1 0x2 100 1 1"), ("spureg", "0 0 5 0 kon 0x1 0x2 1 100")):
            self.side(side, "psxtrace-%s 1 build=%s\n%s\n" % (side, self.id, row))
        self.manifest()

    def test_each_kind_owes_its_checks(self):
        """Each kind of row owes exactly the checks written down for it, and is red without the evidence of any."""
        self.clock_sidecars()
        for kind, game, env, args, more, owed in self.kinds():
            with self.subTest(kind=kind):
                self.golden_of(game)
                log = self.healthy(kind if kind in oracle_fake.ROWS else "stock", 21 if kind == "short" else None)
                code, printed, result = self.run_gate(log, *args, env=env, more=more, game=game)
                self.assertEqual(code, 4 if kind == "short" else 0, printed)
                self.assertEqual(result["owed"], owed)
                for line in oracle_fake.ROWS.get(kind, ({}, ""))[1].splitlines(keepends=True):
                    code = self.run_gate(log.replace(line, ""), *args, env=env, more=more, game=game)[0]
                    self.assertIn(code, (2, 3), f"passes without {line!r}")

    def test_card_is_compared(self):
        """A card openpete leaves with one byte changed is red."""
        for kind, game, env, args, more, _ in self.kinds():
            if kind != "card":
                continue
            self.golden_of(game)
            other = self.dir / "other.mcd"
            other.write_bytes(b"x" + bytes(131071))
            more = re.sub(r'CARD1_END=.*', f'CARD1_END="{other}"', more)
            self.assertEqual(self.run_gate(self.healthy("card"), *args, env=env, more=more, game=game)[0], 2)

    def test_golden_of_short_or_broken_files(self):
        """A golden with another record count, or without a sidecar the recipe records, is refused."""
        self.assertEqual(self.run_gate(self.healthy(), more="FRAMES=41\n")[0], 2)
        # With a manifest that agrees, the gate's own look at the files is what refuses.
        self.manifest(records=41)
        code, printed, _ = self.run_gate(self.healthy(), more="FRAMES=41\n")
        self.assertEqual((code, "holds 40 records, expected 41" in printed), (2, True), printed)
        for side, says in (("gte", "has no .gte sidecar"), ("vsync", f"are missing: {self.golden}.vsync")):
            path = Path(f"{self.golden}.{side}")
            text = path.read_text()
            path.unlink()
            self.manifest()
            code, printed, _ = self.run_gate(self.healthy())
            self.assertEqual((code, says in printed), (2, True), printed)
            path.write_text(text)

    def test_frozen_golden_needs_its_pin(self):
        """A golden of the reference no script runs any more is refused when it is not the pinned one."""
        earlier = (ROOT / "tests/harness/reference-head.txt").read_text().split()[0]
        self.golden.write_bytes(identity.trace(earlier))
        for side in ("vsync", "gte"):
            path = Path(f"{self.golden}.{side}")
            path.write_text(path.read_text().replace(self.id, earlier))
        code, printed, _ = self.run_gate(oracle_fake.healthy(golden=str(self.golden), build=earlier)[1], reference="earlier")
        self.assertEqual((code, "is not the one that was captured" in printed), (2, True), printed)

    def test_evidence_is_the_runs_own(self):
        """The log at the caller's path is a copy made at the end: what another run writes there is not judged."""
        shared = self.dir / "shared.log"
        self.stub.write_text(f'#!/bin/sh\ncat "{self.log}"\ncp "{self.dir}/other.txt" "{shared}"\nexit 0\n')
        (self.dir / "other.txt").write_text(self.healthy())
        self.assertEqual(self.run_gate("nothing\n", env={"OPENPETE_ORACLE_LOG": str(shared)})[0], 2)
        self.assertEqual(shared.read_text(), "nothing\n")

    def test_the_reference_card_is_not_overwritten(self):
        """OPENPETE_ORACLE_CARD_OUT naming the reference's card does not turn a difference into a match."""
        self.golden_of("spyro-2")
        card, end = self.dir / "card.mcd", self.dir / "end.mcd"
        card.write_bytes(bytes(131072))
        end.write_bytes(b"x" + bytes(131071))
        more = f'CARD1_FIXTURE="{card}"\nCARD1_END="{end}"\n'
        self.assertEqual(self.run_gate(self.healthy("card"), more=more, game="spyro-2", env={"OPENPETE_ORACLE_CARD_OUT": str(end)})[0], 2)

    def test_modes_of_somebody_else(self):
        """The re-extract's switch and the log's level from outside are refused; a guard that is on is owed."""
        for knob in ("OPENPETE_HEADLESS_REEXTRACT", "OPENPETE_LOG", "OPENPETE_LOG_FILE"):
            self.assertEqual(self.run_gate(self.healthy(), env={knob: "1"})[0], 2, knob)
        written = self.healthy() + oracle_fake.GUARD.replace("hits=0", "hits=317")
        self.assertEqual(self.run_gate(written)[0], 2)
        self.assertEqual(self.run_gate(written, env={"OPENPETE_SUBTICK_RAM_GUARD": "1"})[0], 2)

    def test_process_failure(self):
        """A healthy log from a process that failed is a failure."""
        self.assertEqual(self.run_gate(self.healthy(), code=134)[0], 2)

    def test_short_runs(self):
        """--truncate is exit 4; a short run nobody asked for, or one asked for through the environment, is 2."""
        log = self.healthy(reached=21)
        code, printed, _ = self.run_gate(log, "--truncate", "9")
        self.assertEqual(code, 4, printed)
        self.assertNotIn("verdict: PASS", printed)
        self.assertEqual(self.run_gate(log)[0], 2)
        code, printed, _ = self.run_gate(log, env={"OPENPETE_FRAME_LIMIT": "9"})
        self.assertEqual(code, 2)
        self.assertIn("--truncate", printed)
        for bad in (["--truncate"], ["--truncate", "x"], ["--truncate", "-1"], ["--truncate", "08"], ["--truncate", "0"],
                    ["--", "a\n[psx-oracle] verdict: PASS"]):
            code, printed, _ = self.run_gate(self.healthy(), *bad)
            self.assertEqual(code, 2, bad)
            self.assertNotRegex(printed, r"(?m)^\[psx-oracle\] verdict: PASS")

    def test_absent_and_wrong(self):
        """What is absent skips, or fails under OPENPETE_ORACLE_REQUIRE; what is there and wrong always fails."""
        log = self.healthy()
        absent = {"OPENPETE_BIN": str(self.dir / "none")}
        self.assertEqual(self.run_gate(log, env=absent)[0], 64)
        self.assertEqual(self.run_gate(log, env=dict(absent, OPENPETE_ORACLE_REQUIRE="1"))[0], 2)
        self.bios.write_bytes(b"another")
        self.assertEqual(self.run_gate(log)[0], 2)

    def test_knobs_and_escapes(self):
        """Every knob of the verifier is refused; under a declared escape the run is ALTERED, exit 5."""
        log = self.healthy()
        for knob in ("OPENPETE_PSXTRACE_UNSCHEDULED", "OPENPETE_PSXTRACE_POKE", "OPENPETE_PSXTRACE_RATCHET", "OPENPETE_PSXTRACE_HEAL_WINDOW",
                     "OPENPETE_GTE_HASH_POKE", "OPENPETE_GTE_NOT_YET_THOUGHT_OF"):
            code, printed, _ = self.run_gate(log, env={knob: "1"})
            self.assertEqual(code, 2, knob)
            self.assertIn(knob, printed)
        code, printed, _ = self.run_gate(log, env={"OPENPETE_PSXTRACE_HEAL_WINDOW": "20000", "OPENPETE_ORACLE_ALLOW_KNOBS": "a trial"})
        self.assertEqual(code, 5, printed)
        self.assertNotIn("verdict: PASS", printed)

    def test_forwarded_flags(self):
        """A forwarded flag that would change what is judged is refused, in both spellings."""
        log = self.healthy()
        for flag in ("--psxtrace-verify", "--psxtrace-keep-going", "--frame-limit", "--disc"):
            for args in ([flag, "9"], [flag + "=9"]):
                code, printed, _ = self.run_gate(log, "--", *args)
                self.assertEqual(code, 2, args)
                self.assertIn("cannot be forwarded", printed)

    def test_list_of_differences(self):
        """A run with differences passes with its list and fails without one, or with one that is not there."""
        healthy = self.healthy()
        file = self.dir / "golden.toml"
        d = oracle_fake.DIFFERS
        file.write_text(tolerated.format_list({
            "measured": {"golden": tolerated.golden_digest(self.golden), "records": oracle_fake.RECORDS, "build": "b"},
            "causes": {"c": "a cause"}, "regions": d["regions"], "counts": {}, **{cls: {d[cls]: "c"} for cls in tolerated.CLASSES}}))
        log = oracle_fake.differing(healthy)
        self.assertEqual(self.run_gate(log, "--tolerated", str(file))[0], 0)
        self.assertEqual(self.run_gate(log)[0], 2)
        self.assertEqual(self.run_gate(healthy, "--tolerated", str(file))[0], 2)
        self.assertEqual(self.run_gate(healthy, "--tolerated", str(self.dir / "none.toml"))[0], 2)

    def test_old_result_does_not_survive(self):
        """A gate that refuses to start leaves no verdict file of an earlier run."""
        old = self.dir / "old.json"
        old.write_text('{"verdict": "PASS"}')
        self.assertEqual(self.run_gate("", env={"OPENPETE_FRAME_LIMIT": "9", "OPENPETE_ORACLE_RESULT": str(old)})[0], 2)
        self.assertFalse(old.exists())

    def test_judge_dies(self):
        """An expectation that cannot be written fails the row: here a runahead depth that is no number."""
        code, printed, _ = self.run_gate(self.healthy(), "--", "--runahead", "two")
        self.assertEqual(code, 2, printed)
        self.assertIn("no expectation was written", printed)

    def test_short_call(self):
        """oracle_call.sh is green on a clean short run alone."""
        full, short = self.healthy(), self.healthy(reached=21)
        call = "scripts/lib/oracle_call.sh"
        self.assertEqual(self.run_gate(short, "9", script=call)[0], 0)
        self.assertEqual(self.run_gate(full, "9", script=call)[0], 2)
        for name in ("verifier-failed", "nothing-fed"):
            self.assertIn(self.run_gate(oracle_fake.SPOILS[name][2](short), "9", script=call)[0], (2, 3))
        self.assertEqual(self.run_gate(short, "9", script=call, env={"OPENPETE_BIN": "/none"})[0], 64)


# The identity cases run in their own test.
for _name in [n for n in dir(identity.GoldenIdentity) if n.startswith("test_")]:
    setattr(Gate, _name, None)


class Callers(unittest.TestCase):
    """What each caller makes of the gate's exit code."""

    def test_table_is_complete(self):
        """Every script that starts the gate is in CALLERS, and every row still starts it."""
        listed = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "scripts", "tests", "tools"], cwd=ROOT, check=True,
                                capture_output=True, text=True).stdout.split()
        found = {name for name in listed if name != GATE and starts_gate(ROOT / name)}
        # oracle_mutants.py names the gate to change copies of it and starts only the tests.
        found -= {"tests/harness/oracle_mutants.py"}
        short_callers = {"tests/harness/check_mods.sh", "tests/harness/mods_multigame_rungs.sh"}
        self.assertEqual(found - set(CALLERS) - short_callers, set(), "scripts that start the gate and are not in the table")
        self.assertEqual({n for n in CALLERS if not (ROOT / n).is_file()}, set())
        for name in short_callers:
            self.assertNotIn(GATE, "\n".join(x for x in (ROOT / name).read_text().splitlines() if not x.lstrip().startswith("#")), name)

    def test_no_caller_reads_the_verdict_text(self):
        """No script decides on the words of the gate's output."""
        for name in list(CALLERS) + ["tests/harness/check_mods.sh", "tests/harness/mods_multigame_rungs.sh", "scripts/check_dist_first_boot.sh"]:
            if name.startswith("tests/harness/test_"):
                continue
            for line in (ROOT / name).read_text().splitlines():
                self.assertFalse(re.search(r'(grep|in out|re\.\w+\().*verdict: PASS', line), f"{name}: {line.strip()}")

    def test_all_rows(self):
        """check_psx_oracle_all.sh in a scratch tree whose gate returns each code: green on 0 alone."""
        with tempfile.TemporaryDirectory() as d:
            tree = Path(d)
            for sub in ("scripts", "tests/harness", "games/spyro-9"):
                (tree / sub).mkdir(parents=True)
            shutil.copy(ROOT / "scripts/check_psx_oracle_all.sh", tree / "scripts")
            (tree / "games/spyro-9/oracle.conf").write_text("")
            gate = tree / GATE
            gate.write_text("#!/bin/sh\nexit 0\n")
            gate.chmod(0o755)
            for knob in ("CLOCK", "WINDOWED", "REEXTRACT", "LOG", "ALLOW_KNOBS"):
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True,
                                     env=dict(os.environ, **{"OPENPETE_ORACLE_" + knob: "1"}))
                self.assertEqual((run.returncode, "OPENPETE_ORACLE_" + knob in run.stderr), (2, True))
            for code in CODES:
                gate.write_text(f"#!/bin/sh\necho '[psx-oracle] verdict: PASS'\nexit {code}\n")
                gate.chmod(0o755)
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True)
                self.assertEqual(run.returncode == 0, code == 0, f"{code}: {run.stdout}{run.stderr}")
                self.assertEqual(len(re.findall(r"^spyro-9 .* PASS ", run.stdout, re.M)), 2 if code == 0 else 0, run.stdout)

    def test_dist_gate(self):
        """The package check ends at once on any verdict but PASS, and oracle_plain.sh passes the judge's code on."""
        text = (ROOT / "scripts/check_dist_first_boot.sh").read_text()
        call = re.findall(r'^scripts/lib/oracle_plain\.sh "\$GAME" "\$\{APP\[-1\]\}" "\$TRACE_ABS" "\$oracle_rc" "\$WORK/oracle\.log" \\\n'
                          r'    \|\| \{ echo [^\n]*;\n[^\n]*exit 2; \}$', text, re.M)
        self.assertEqual(len(call), 1)
        plain = (ROOT / "scripts/lib/oracle_plain.sh").read_text().rstrip().splitlines()
        self.assertEqual(plain[-1], 'python3 tools/oracle_verdict.py judge "$_dir/expect.json" "$_log"')
        self.assertIn("set -euo pipefail", plain)

    def test_mod_runner(self):
        """A mod expecting no difference needs 4; one expecting a divergence needs 2 and the verifier's finding."""
        with tempfile.TemporaryDirectory() as d:
            result = Path(d) / "verdict.json"
            for code in CODES:
                self.assertEqual(modtest.oracle_mismatch("pass", code, result) == "", code == 4)
            want, log = oracle_fake.healthy()
            import oracle_verdict
            diverged = oracle_fake.SPOILS["verifier-failed"][2](log).replace(
                "psxtrace: verifier end", "psxtrace:   hard fail: non-transient at frame=7 region=3 (g_Spu)\npsxtrace: verifier end")
            for name, text, green in (("a divergence", diverged, True), ("no reason", oracle_fake.SPOILS["verifier-failed"][2](log), False),
                                      ("nothing fed", oracle_fake.SPOILS["nothing-fed"][2](log), False), ("no output", "", False)):
                found = oracle_verdict.judge(want, text)
                result.write_text(json.dumps(found))
                self.assertEqual(modtest.oracle_mismatch("fail", found["exit"], result) == "", green, name)
            result.unlink()
            self.assertNotEqual(modtest.oracle_mismatch("fail", 2, result), "")

    def test_soak_row(self):
        """The soak row keeps every finding of the gate, and VACUOUS stays VACUOUS."""
        import oracle_verdict
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "verdict.json"
            want, log = oracle_fake.healthy()
            path.write_text(json.dumps(oracle_verdict.judge(want, log)))
            self.assertEqual(soak_oracle_row.gate_reasons(path, 0, False), ([], []))
            for code in CODES[1:]:
                self.assertNotEqual(soak_oracle_row.gate_reasons(path, code, True), ([], []), code)
            for name in STOCK:
                result = oracle_verdict.judge(want, oracle_fake.SPOILS[name][2](log))
                path.write_text(json.dumps(result))
                why, vac = soak_oracle_row.gate_reasons(path, result["exit"], False)
                self.assertTrue(why or vac, name)
                verdict = soak_oracle_row.judge(why, vac, False)
                self.assertIn(verdict, ("FAIL", "VACUOUS"), name)
                if {f["kind"] for f in result["findings"]} - {"stopped", "divergence"}:
                    self.assertNotEqual(soak_oracle_row.gate_reasons(path, result["exit"], True), ([], []), name)
            for text in (None, "", "{}", '{"verdict": "PASS"}'):
                path.unlink(missing_ok=True)
                if text is not None:
                    path.write_text(text)
                self.assertNotEqual(soak_oracle_row.gate_reasons(path, 0, True), ([], []), text)


if __name__ == "__main__":
    hostenv.sandbox()
    unittest.main()
