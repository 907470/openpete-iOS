#!/usr/bin/env python3
"""test_oracle_verdict.py - tools/oracle_verdict.py turns every fault red.

Each fault of oracle_fake.SPOILS is one change to the log of a healthy run;
the check it aims at must object. An input that cannot be judged, a check that
does not run and a row that owes nothing are red too. No game runs."""
import contextlib
import copy
import io
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/harness")]
import oracle_fake  # noqa: E402
import oracle_tolerated as tolerated  # noqa: E402
import oracle_verdict as ov  # noqa: E402


class Verdicts(unittest.TestCase):
    """judge() on healthy and on spoiled runs."""

    def test_healthy_rows_pass(self):
        """Every kind of row passes with nothing wrong, and says how many checks ran."""
        for row in oracle_fake.ROWS:
            result = ov.judge(*oracle_fake.healthy(row))
            self.assertEqual((result["verdict"], result["findings"]), ("PASS", []), row)
            self.assertEqual(result["ran"], result["owed"])
            self.assertTrue(ov.verdict_line(result).startswith("verdict: PASS (checks %d of %d, 40 of 40" % ((len(result["owed"]),) * 2)))

    def test_every_fault_is_red(self):
        """The check a fault aims at objects to it, and the run is neither PASS nor TRUNCATED."""
        for name, (row, check, spoil) in oracle_fake.SPOILS.items():
            want, log = oracle_fake.healthy(row)
            result = ov.judge(want, spoil(log))
            self.assertIn(result["verdict"], ("FAIL", "VACUOUS"), name)
            self.assertIn(check, {f["check"] for f in result["findings"]}, name)
            self.assertNotIn("verdict: PASS", ov.verdict_line(result))

    def test_every_check_has_a_fault(self):
        """No check is without a fault that turns it red; the card's are below."""
        aimed = {check for _, check, _ in oracle_fake.SPOILS.values()} | {"card"}
        self.assertEqual({name for name, _, _ in ov.CHECKS}, aimed)

    def test_exit_code(self):
        """A process that failed is red whatever its log says."""
        want, log = oracle_fake.healthy()
        for code in (1, 2, 134, -6):
            want["exit_code"] = code
            self.assertEqual(ov.judge(want, log)["verdict"], "FAIL")

    def test_short_run(self):
        """A short run asked for is TRUNCATED, never PASS, and still red on a fault; one not asked for fails."""
        want, log = oracle_fake.healthy("stock", reached=21)
        result = ov.judge(want, log)
        self.assertEqual((result["verdict"], result["exit"]), ("TRUNCATED", 4))
        self.assertEqual(ov.verdict_line(result).split(" (")[0], "verdict: TRUNCATED, no difference in 21 of 40 records")
        for name in ("verifier-failed", "no-gte-line", "nothing-fed", "ratchet-off"):
            self.assertIn(ov.judge(want, oracle_fake.SPOILS[name][2](log))["verdict"], ("FAIL", "VACUOUS"), name)
        self.assertEqual(ov.judge(dict(want, truncate=0), log)["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, log.replace("frame-limit", "psxtrace-eof"))["verdict"], "FAIL")

    def test_fail_outranks_vacuous(self):
        """A run that is both keeps the FAIL, in either order."""
        want, log = oracle_fake.healthy()
        for first, second in (("nothing-fed", "short-count"), ("short-count", "nothing-fed")):
            self.assertEqual(ov.judge(want, oracle_fake.SPOILS[second][2](oracle_fake.SPOILS[first][2](log)))["verdict"], "FAIL")

    def test_escape(self):
        """A run under a declared escape is ALTERED at best, and its line does not say PASS."""
        for reached in (None, 21):
            want, log = oracle_fake.healthy(reached=reached)
            want["allowed"] = ["OPENPETE_PSXTRACE_HEAL_WINDOW=20000: a trial"]
            result = ov.judge(want, log)
            self.assertEqual((result["verdict"], result["exit"]), ("ALTERED", 5))
            self.assertTrue(ov.verdict_line(result).startswith("verdict: ALTERED, no difference"))
            self.assertEqual(ov.judge(want, oracle_fake.SPOILS["nothing-fed"][2](log))["verdict"], "VACUOUS")

    def test_constant_regions(self):
        """A region declared constant is accepted, one that changed after all is not."""
        want, log = oracle_fake.healthy()
        want["constant_regions"] = {"g_Spyro": "never reached"}
        self.assertEqual(ov.judge(want, log)["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, log.replace("unjustified: none", "unjustified: g_Spyro"))["verdict"], "PASS")

    def test_card(self):
        """The card openpete left must exist and equal the reference's."""
        with tempfile.TemporaryDirectory() as d:
            left, reference = Path(d, "left"), Path(d, "reference")
            want, log = oracle_fake.healthy()
            want.update(card_left=str(left), card_reference=str(reference))
            for a, b, verdict in ((b"ab", b"ab", "PASS"), (b"ab", b"ac", "FAIL"), (b"ab", b"a", "FAIL"), (b"", b"", "FAIL"),
                                  (None, b"ab", "FAIL"), (b"ab", None, "FAIL")):
                for path, data in ((left, a), (reference, b)):
                    path.unlink(missing_ok=True)
                    if data is not None:
                        path.write_bytes(data)
                self.assertEqual(ov.judge(want, log)["verdict"], verdict, (a, b))

    def test_checks_that_do_not_run(self):
        """A check that raises or returns nothing, and a row that owes too little, are red."""
        want, log = oracle_fake.healthy()

        def raises(_run):
            """Fail to run."""
            raise RuntimeError("broken")
        for bad in (raises, lambda run: None):
            checks = tuple((n, o, bad if n == "music" else f) for n, o, f in ov.CHECKS)
            result = ov.judge(want, log, checks)
            self.assertEqual(result["verdict"], "FAIL")
            self.assertEqual(len(result["ran"]) + 1, len(result["owed"]))
        self.assertEqual(ov.judge(want, log, ())["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, log, ov.CHECKS[:3])["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, "")["verdict"], "FAIL")


class Lists(unittest.TestCase):
    """A row held to a list of tolerated differences."""

    def setUp(self):
        """Make a golden and the list of a run that differs from it."""
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.dir = Path(scratch.name)
        golden = self.dir / "golden.bin"
        golden.write_bytes(b"trace")
        Path(str(golden) + ".gte").write_bytes(b"rows")
        self.file = self.dir / "golden.toml"
        self.want, log = oracle_fake.healthy()
        self.want.update(golden=str(golden), tolerated=str(self.file))
        self.log = oracle_fake.differing(log)
        d = oracle_fake.DIFFERS
        self.listed = {"measured": {"golden": tolerated.golden_digest(golden), "records": oracle_fake.RECORDS, "build": "b"},
                       "causes": {"voice-end": "a voice ends early"}, "regions": dict(d["regions"]),
                       **{cls: {d[cls]: "voice-end"} for cls in tolerated.CLASSES}}

    def judge(self, log=None):
        """Write the list and return the verdict on LOG."""
        self.file.write_text(tolerated.format_list(self.listed))
        return ov.judge(self.want, log or self.log)

    def test_exact(self):
        """The listed run passes, and the file reads back as it was written."""
        self.assertEqual(self.judge()["findings"], [])
        self.assertEqual(tolerated.read_list(self.file), self.listed)

    def test_any_other_value_fails(self):
        """Each value of each row, a row more, a row less and a row twice are all red."""
        d = oracle_fake.DIFFERS
        rows = [d[cls] for cls in tolerated.CLASSES] + list(d["regions"].values())
        for row in rows:
            for m in re.finditer(r"[0-9a-f]+", row):
                if not re.fullmatch(r"\d+|[0-9a-f]{16}", m[0]):
                    continue
                last = "1" if m[0][-1] != "1" else "2"
                other = row[:m.end() - 1] + last + row[m.end():]
                self.assertEqual(self.judge(self.log.replace(row, other))["verdict"], "FAIL", other)
            line = next(x for x in self.log.splitlines(True) if row in x)
            self.assertEqual(self.judge(self.log.replace(line, ""))["verdict"], "FAIL", "without " + line)
            self.assertEqual(self.judge(self.log.replace(line, line * 2))["verdict"], "FAIL", "twice " + line)

    def test_short_run(self):
        """A short run owes the rows it settled, and a region no more than its listed count."""
        self.want.update(truncate=100)
        short = self.log.replace("records=40 frames_compared=40", "records=16 frames_compared=16").replace("gte: records=39", "gte: records=15")
        short = short.replace("reason=psxtrace-eof", "reason=frame-limit").replace("psxtrace: burst row: %s\n" % oracle_fake.DIFFERS["bursts"], "")
        short = short.replace("psxtrace: region row: g_Spu 2 20 21 00000000000000dd\n", "").replace("5 3 19", "4 3 15")
        self.assertEqual(self.judge(short)["findings"], [])
        self.assertEqual(self.judge(short)["verdict"], "TRUNCATED")
        for a, b in (("4 3 15", "6 3 15"), ("4 3 15", "4 2 15"), ("psxtrace: vbl row: 11 3 1\n", ""), ("vbl row: 11 3 1", "vbl row: 11 3 2")):
            self.assertEqual(self.judge(short.replace(a, b))["verdict"], "FAIL", (a, b))

    def test_other_golden(self):
        """A list measured on another golden, or a changed GTE sidecar, is red."""
        Path(self.want["golden"] + ".gte").write_bytes(b"other")
        self.assertEqual(self.judge()["verdict"], "FAIL")

    def test_unexplained(self):
        """A row under `unnamed`, or under a cause without a sentence, is red."""
        self.listed["vbl"] = {oracle_fake.DIFFERS["vbl"]: tolerated.UNNAMED}
        self.listed["causes"][tolerated.UNNAMED] = "something"
        self.assertEqual(self.judge()["verdict"], "FAIL")
        self.listed["vbl"] = {oracle_fake.DIFFERS["vbl"]: "voice-end"}
        self.listed["causes"] = {"voice-end": " "}
        self.assertEqual(self.judge()["verdict"], "FAIL")

    def test_unreadable_list(self):
        """A missing, empty or malformed list is red."""
        for text in (None, "", "[measured]\n", tolerated.format_list(self.listed) + "[more]\nx = 1\n",
                     tolerated.format_list(self.listed).replace("11 3 1", "11 3")):
            self.file.unlink(missing_ok=True)
            if text is not None:
                self.file.write_text(text)
            self.assertEqual(ov.judge(self.want, self.log)["verdict"], "FAIL", text)

    def test_rewrite_keeps_causes(self):
        """A row whose place was listed keeps its cause, a new one is assigned or unnamed."""
        seen = tolerated.read_log(self.log)
        seen["vbl"] = ["11 3 2", "12 1 3", "30 2 1"]
        new = tolerated.carry_causes(self.listed, seen, [(r"^vbl 12 ", "start")])
        self.assertEqual(new["vbl"], {"11 3 2": "voice-end", "12 1 3": "start", "30 2 1": tolerated.UNNAMED})


class Inputs(unittest.TestCase):
    """The command line on inputs that cannot be judged."""

    def setUp(self):
        """Make a scratch directory with a healthy expectation and log."""
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.dir = Path(scratch.name)
        self.want, log = oracle_fake.healthy()
        self.expect, self.log, self.out = self.dir / "expect.json", self.dir / "log", self.dir / "verdict.json"
        self.log.write_text(log)

    def judge(self):
        """Run `judge` and return (exit code, output, verdict file)."""
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            code = ov.cmd_judge(type("Args", (), {"expectation": self.expect, "log": self.log, "out": self.out}))
        return code, printed.getvalue(), json.loads(self.out.read_text())

    def test_healthy(self):
        """The control: a complete expectation and a healthy log exit 0."""
        self.expect.write_text(json.dumps(self.want))
        self.assertEqual(self.judge()[0], 0)

    def test_unreadable_expectation(self):
        """No file, an empty or cut one, a missing, unknown or mistyped field: each a FAIL that says so."""
        spoiled = [None, "", "{}", "[]", "null", json.dumps(self.want)[:-9]]
        for name in self.want:
            less = copy.deepcopy(self.want)
            del less[name]
            spoiled.append(json.dumps(less))
        spoiled += [json.dumps(dict(self.want, **more)) for more in ({"new": 1}, {"gte": 1}, {"records": 0}, {"records": True}, {"allowed": "x"})]
        for text in spoiled:
            self.expect.unlink(missing_ok=True)
            if text is not None:
                self.expect.write_text(text)
            code, printed, result = self.judge()
            self.assertEqual((code, result["verdict"]), (2, "FAIL"), text)
            self.assertIn("verdict: FAIL (checks 0 of 0", printed)

    def test_missing_log(self):
        """No log is a FAIL, and an older verdict file does not survive."""
        self.expect.write_text(json.dumps(self.want))
        self.out.write_text('{"verdict": "PASS"}')
        self.log.unlink()
        self.assertEqual(self.judge()[2]["verdict"], "FAIL")

    def test_expect_refuses(self):
        """`expect` writes a complete expectation only and removes an older file otherwise."""
        def text(value):
            """Return VALUE as the command line spells it."""
            return str(int(value)) if isinstance(value, bool) else value if isinstance(value, str) else json.dumps(value)
        pairs = [f"{k}={text(v)}" for k, v in self.want.items() if k != "schema"]
        write = lambda fields: ov.cmd_expect(type("Args", (), {"expectation": self.expect, "fields": fields}))  # noqa: E731
        with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(write(pairs), 0)
            self.assertEqual(json.loads(self.expect.read_text()), self.want)
            for bad in (pairs[1:], pairs + ["new=1"], pairs + pairs[:1], ["gte=yes" if p == "gte=1" else p for p in pairs], []):
                self.assertEqual(write(bad), 2)
                self.assertFalse(self.expect.exists())


if __name__ == "__main__":
    unittest.main()
