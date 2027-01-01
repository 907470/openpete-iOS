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
import signal
import sys
import tempfile
import unittest
import unittest.mock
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
            want, log = oracle_fake.healthy(row)
            result = ov.judge(want, log)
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
        """A process that failed is red whatever its log says, and only the verifier's own stop is called one."""
        want, log = oracle_fake.healthy()
        for code in (1, 2, 134, -6):
            want["exit_code"] = code
            self.assertEqual(ov.judge(want, log)["verdict"], "FAIL")
            for reason, stopped in (("psxtrace-divergence", code == 2), ("crash", False), ("hang", False)):
                found = ov.judge(want, log.replace("psxtrace-eof", reason))["findings"]
                self.assertEqual({f["kind"] for f in found if f["text"].startswith("the run exited")}, {"stopped" if stopped else ""})

    def test_counts_of_a_short_run(self):
        """A short run that consumed more than the golden holds is red, and one that compared nothing is VACUOUS."""
        want, log = oracle_fake.healthy(reached=21)
        more = log.replace("records=21 frames_compared=21", "records=41 frames_compared=41").replace("gte: records=20", "gte: records=40")
        self.assertNotEqual(more, log)
        self.assertEqual([(f["check"], f["level"]) for f in ov.judge(want, more)["findings"]], [("records", "FAIL")] * 2)
        want, log = oracle_fake.healthy()
        found = ov.judge(want, log.replace("frames_compared=40", "frames_compared=0"))["findings"]
        self.assertIn(("records", "VACUOUS"), [(f["check"], f["level"]) for f in found])

    def test_level_memory_of_a_short_run(self):
        """A short run is held to its memory hashes: all compared, none differing."""
        want, log = oracle_fake.healthy("clock", reached=21)
        self.assertEqual(ov.judge(want, log)["verdict"], "TRUNCATED")
        for text in ("21 records compared, 1 differ", "0 records compared, 0 differ", "40 records compared, 0 differ"):
            spoiled = log.replace("21 records compared, 0 differ", text)
            self.assertNotEqual(spoiled, log)
            self.assertEqual([f["check"] for f in ov.judge(want, spoiled)["findings"]], ["level-memory"], text)

    def test_a_limit_past_the_end(self):
        """A run that was given a limit and reached the golden's end owes the numbers of a full run."""
        want, log = oracle_fake.healthy("clock")
        want.update(truncate=10**6, reach=want["records"])
        self.assertEqual(ov.judge(want, log)["verdict"], "PASS")
        for name in ("late-row-missed", "cdsync-answers-other", "srand-argument-changed", "memory-not-compared", "schedule-wait-left"):
            _, check, spoil = oracle_fake.SPOILS[name]
            result = ov.judge(want, spoil(log))
            self.assertEqual((result["verdict"], check in [f["check"] for f in result["findings"]]), ("FAIL", True), name)

    def test_music_bounds_are_needed(self):
        """A recipe without the music bounds is red, whatever was counted."""
        want, log = oracle_fake.healthy()
        self.assertEqual(ov.judge(dict(want, music_rt_cleared_min=-1), log)["verdict"], "FAIL")
        self.assertEqual(ov.judge(dict(want, music_rt_clear_max=-1), log)["verdict"], "FAIL")

    def test_kinds(self):
        """Only a hard failure that names a record is called a divergence."""
        want, log = oracle_fake.healthy()
        for reason, kind in (("ratchet-gte at frame=7 region=-1 (<total>)", "divergence"), ("non-transient at frame=7 region=3 (g_Spu)", "divergence"),
                             ("memory at frame=7 region=-1 (<total>)", "divergence"),
                             ("schedule at frame=7 region=-1 (<total>)", ""), ("ratchet-stale at frame=40 region=-1 (<total>)", ""), ("", "")):
            text = log.replace("verifier end: clean (hard_failed=0", "verifier end: failed (hard_failed=1")
            text = text.replace("psxtrace: verifier end", f"psxtrace:   hard fail: {reason}\npsxtrace: verifier end") if reason else text
            self.assertEqual([f["kind"] for f in ov.judge(want, text)["findings"] if f["check"] == "verifier"], [kind], reason)

    def test_nothing_engages_unasked(self):
        """Each part whose sign is in the log of a row that does not owe it is named."""
        want, log = oracle_fake.healthy("psycross")
        want.update(gte=False, tolerated="-", schedule=False)
        log = log.replace("key=strict armed=1", "key=x armed=1")
        signs = "".join(extra for _, extra in oracle_fake.ROWS.values()) + "native-feed: captures=40 fed=40 tris=1 headless=1\n"
        found = next(f["text"] for f in ov.judge(want, signs + log)["findings"] if f["check"] == "asked")
        self.assertEqual(set(found.split(": ")[1].split()), {
            "gte", "tolerated", "clock", "load-windows", "schedule", "level-memory", "scan-watch", "native-feed", "terrain-cache", "sector-filled",
            "runahead", "ident-audit", "windowed", "re-extract", "ram-guard", "card"})

    def test_a_list_of_another_name(self):
        """The list is named by its file alone; any other name fails, a cut Windows path among them."""
        for key, held in (("strict", True), ("\\\\wsl", False), ("C:\\some one\\strict", False), ("not-strict", False)):
            want, log = oracle_fake.healthy()
            result = ov.judge(want, log.replace("ratchet: key=strict ", f"ratchet: key={key} "))
            self.assertEqual([f["check"] for f in result["findings"]], [] if held else ["tolerated"], key)

    def test_two_pipes_out_of_step(self):
        """What the program prints beside its log may stand anywhere among the log's last lines, as on Windows."""
        want, log = oracle_fake.healthy()
        beside = re.search(r"^openpete-exit: .*\n", log, re.M)[0]
        rest = log.replace(beside, "")
        for text in (re.sub(r"^(psxtrace: summary: )", lambda m: beside + m[1], rest, flags=re.M), re.sub(r"^(psxtrace: verifier end: )", lambda m: beside + m[1], rest, flags=re.M), rest + beside):
            self.assertNotEqual(text, log)
            self.assertEqual(ov.judge(want, text)["findings"], [])

    def test_long_logs(self):
        """A log of very many empty lines, or with one very long line, is judged in the time its length asks for."""
        want, log = oracle_fake.healthy()

        def late(*_):
            """Stop a judge that takes the square of it."""
            raise TimeoutError
        was = signal.signal(signal.SIGALRM, late)
        try:
            for text in ("\n" * 200000 + log, "\0" * 500000 + "\n" + log):
                signal.alarm(10)
                self.assertEqual(ov.judge(want, text)["verdict"], "PASS")
        finally:
            signal.alarm(0)
            signal.signal(signal.SIGALRM, was)

    def test_strict_refuses_a_region(self):
        """Without a list no region may differ, whatever its class and however rarely, in a full and in a short run."""
        for reached in (None, 21):
            want, log = oracle_fake.healthy(reached=reached)
            result = ov.judge(want, log.replace("psxtrace: summary", "psxtrace: region row: g_Spu 1 7 7 00000000000000aa\npsxtrace: summary")
                              .replace("hash_mismatches=0 first_div_frame=0", "hash_mismatches=1 first_div_frame=7").replace("compared, 0 hash", "compared, 1 hash"))
            self.assertEqual([(f["check"], "g_Spu 1 7 7" in f["text"]) for f in result["findings"]], [("tolerated", True)])

    def test_numbers_that_cannot_be_read(self):
        """A count that is not there is no zero, and a count of zero is no engagement."""
        for row, check, a, b in (("stock", "gte", "mismatches=0 ops_hashed", "ops_hashed"), ("windowed", "ram-guard", " hits=0", ""),
                                 ("windowed", "windowed", "37 scene(s) presented", "0 scene(s) presented")):
            want, log = oracle_fake.healthy(row)
            self.assertIn(a, log)
            self.assertIn(check, {f["check"] for f in ov.judge(want, log.replace(a, b, 1))["findings"]}, (row, a))

        want, log = oracle_fake.healthy("windowed")
        texts = [f["text"] for f in ov.judge(want, log.replace("37 scene(s) presented", "0 scene(s) presented"))["findings"]]
        self.assertIn("windowed: the present thread never presented", texts)
        want, log = oracle_fake.healthy()
        row = next(x for x in log.splitlines() if "gte: records=" in x)
        for name in ("mismatches", "ops_hashed", "ref_ops", "skipped"):
            found = ov.judge(want, log.replace(row, row.replace(f" {name}=", f" no_{name}=")))["findings"]
            self.assertIn("gte: unreadable summary line", [f["text"] for f in found], name)

    def test_short_runs_of_other_checks(self):
        """A short run's clock counts add up, its music line can be read."""
        want, log = oracle_fake.healthy("clock", reached=21)
        self.assertEqual(ov.judge(want, log)["verdict"], "TRUNCATED")
        self.assertIn("clock", {f["check"] for f in ov.judge(want, log.replace("delivered=11 covered", "delivered=9 covered"))["findings"]})
        self.assertIn("music", {f["check"] for f in ov.judge(want, oracle_fake.SPOILS["music-unreadable"][2](log))["findings"]})

    def test_module(self):
        """The module that ran is the one beside the program."""
        want, log = oracle_fake.healthy()
        for ran, own in (("e" * 64, want["module"]), ("-", want["module"]), ("-", "-"), ("e" * 63, "e" * 63), ("", "")):
            self.assertEqual({f["check"] for f in ov.judge(dict(want, module_ran=ran, module=own), log)["findings"]}, {"module"}, (ran, own))

    def test_replay_numbers(self):
        """Every number of every replay line is compared; a row or a file that is not there, or is broken, is red."""
        for row in ("stock", "clock"):
            want, log = oracle_fake.healthy(row)
            for line in ov.replay.LINE.findall(log) + ov.replay.READ.findall(log) + [x for _, form in ov.replay.PLACED for x in form.findall(log)]:
                bare = re.sub(r" from \S+$", "", line)
                for m in ov.replay.NUMBER.finditer(bare):
                    other = bare[:m.end() - 1] + ("1" if m[0][-1] != "1" else "2") + bare[m.end():]
                    found = {f["check"] for f in ov.judge(want, log.replace(bare, other))["findings"]}
                    self.assertIn("replay", found, other)
        path, _, name = want["replay"].rpartition(":")
        for replay in (f"{path}:another clock", f"/none:{name}", f"{path}.none:{name}"):
            self.assertEqual(ov.judge(dict(want, replay=replay), log)["verdict"], "FAIL")
        with tempfile.TemporaryDirectory() as d:
            copy, good = Path(d) / "replay.txt", Path(path).read_text()
            for bad in (good + f"[{name}]\n", good + good[good.index("["):], good + "nothing\n", good + good.splitlines()[-1] + "\n", "loaded x = 1\n" + good):
                copy.write_text(bad)
                self.assertEqual(ov.judge(dict(want, replay=f"{copy}:{name}"), log)["verdict"], "FAIL")

    def test_replay_of_a_short_run(self):
        """A short run says every line: what was loaded with the stored numbers, the end with its own."""
        want, log = oracle_fake.healthy(reached=21)
        self.assertEqual(ov.judge(want, log.replace("consumed 9/9", "consumed 4/9").replace("9 of 9 waits compared", "4 of 4 waits compared"))["verdict"], "TRUNCATED")
        for a, b in (("12 commands", "11 commands"), ("schedule: 5 game reads", "schedule: 4 game reads")):
            self.assertEqual(ov.judge(want, log.replace(a, b))["verdict"], "FAIL")
        for name in ("no-schedule-line", "sidecar-not-loaded", "controller-says-nothing", "replay-line-twice"):
            self.assertEqual(ov.judge(want, oracle_fake.SPOILS[name][2](log))["verdict"], "FAIL", name)

    def test_replay_of_a_run_that_always_ends_there(self):
        """Its row is named by the VBLANK it ends at and holds the end's numbers too; without that row it is red, though the golden's plain one stands there."""
        want, log = oracle_fake.healthy(reached=21)
        other = log.replace("consumed 9/9", "consumed 4/9").replace("9 of 9 waits compared", "4 of 4 waits compared")
        path, _, name = want["replay"].rpartition(":")
        own = f"{name} {want['truncate']}"
        with tempfile.TemporaryDirectory() as d:
            copy = Path(d) / "replay.txt"
            for rows, verdicts in (((name, own), ("TRUNCATED", "FAIL")), ((name,), ("FAIL", "FAIL")), ((name, f"{own}0"), ("FAIL", "FAIL"))):
                ov.replay.write_file(copy, {row: ov.replay.read_log(log) for row in rows})
                self.assertEqual(tuple(ov.judge(dict(want, replay=f"{copy}:{own}"), x)["verdict"] for x in (log, other)), verdicts, rows)
            self.assertEqual(ov.judge(dict(want, replay=f"{copy}:{name}"), other)["verdict"], "TRUNCATED")   # one asked to be short this once

    def test_replay_without_the_gte_row(self):
        """A run made without the gate says no GTE line, and is held to the others."""
        want, log = oracle_fake.healthy()
        want.update(gte=False, tolerated="-")
        for gone in ("gte: records", "gte: 40 reference rows", "ratchet: key="):
            log = oracle_fake.drop(gone)(log)
        self.assertEqual(ov.judge(want, log)["findings"], [])
        self.assertEqual(ov.judge(dict(want, gte=True), log)["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, oracle_fake.SPOILS["sidecar-cut"][2](log))["verdict"], "FAIL")

    def test_complaints(self):
        """An error or a warning is a finding, one a kind with its count, whatever its subject; the one that names the stop is of the stop's kind."""
        want, log = oracle_fake.healthy()
        def found(lines, errors, warnings, log=log):
            """Return (kind, text) of the findings on LINES put before the end of LOG."""
            said = log.replace("said 0 error(s) and 0 ", f"said {errors} error(s) and {warnings} ")
            result = ov.judge(want, said.replace("music: summary", "".join(f"  1.0000 {line}\n" for line in lines) + "music: summary"))
            return [(f["kind"], f["text"]) for f in result["findings"] if f["check"] == "complaints"]
        got = found(["[error] native: broken 1", "[error] native: broken 2", "[warn ] bus: load", "[info ] fine: 1 failed"], 2, 1)
        self.assertEqual(got, [("", "the run says 2 time(s): [error] native: broken 1"), ("", "the run says 1 time(s): [warn] bus: load")])
        device = "[error] psyx: [SPUAL_DeviceOpenThread] - audio device open: FAILED after 9.5 ms: ALC_OUT_OF_MEMORY"
        self.assertEqual(len(found([device], 1, 0)), 1)
        # One more than said is a finding beside the line itself, and one said and not shown is one alone.
        self.assertEqual([text for _, text in found(["[error] cd: lost"], 0, 0)][0], "the run said 0 error(s) and 0 warning(s), and the log shows 1 and 0")
        self.assertEqual([text for _, text in found([], 0, 1)], ["the run said 0 error(s) and 1 warning(s), and the log shows 0 and 0"])
        self.assertEqual([f["text"] for f in ov.judge(want, re.sub(r".*log: said.*\n", "", log))["findings"]], ["the run says 0 times how many errors and warnings it wrote"])
        # A warning lost and an error doubled leave the sum alone.
        self.assertEqual(found([device, device], 1, 1)[0], ("", "the run said 1 error(s) and 1 warning(s), and the log shows 2 and 0"))
        got = found([f"[error] part{chr(97 + n)}: broken" for n in range(24)], 24, 0)
        self.assertEqual((len(got), got[-1][1]), (21, "and 4 more kinds of errors and warnings"))

    @staticmethod
    def with_slips(log, lines, totals=None):
        """Return LOG with LINES before the music's summary and, behind it, the pacer's totals: TOTALS, or what the late loops among LINES come to."""
        dropped = [int(m[2]) for line in lines if (m := re.search(ov.LATE_LOOP.pattern + "$", line)) and "[warn ]" in line]
        events, periods = (len(dropped), sum(dropped)) if totals is None else totals
        said = f"  2.0000 [info ] pacer: slip totals: sim {events} event(s) / {periods} period(s) discarded; render 9 event(s) / 9 period(s)\n" if events is not None else ""
        return log.replace("music: summary", "".join(f"  1.0000 {line}\n" for line in lines) + said + "music: summary")

    def test_the_loop_of_a_windowed_run_comes_late(self):
        """That the loop came late for the wall clock is no complaint of the windowed row, in this one sentence, as a warning, and counted; in every other row it is."""
        slip = "[warn ] pacer: sim slip: host stalled 196.4 ms (dropped 11 VBL period(s) of wall time)"
        for row, lines, said, texts in (
                ("windowed", [slip, slip], "0 error(s) and 2 ", []), ("windowed", [slip], "0 error(s) and 0 ", ["the run said"]),
                ("windowed", [slip + " again"], "0 error(s) and 1 ", ["the run says 1"]), ("windowed", [slip.replace("warn ", "error")], "1 error(s) and 0 ", ["the run says 1"]),
                ("windowed", [slip, "[warn ] cd: lost"], "0 error(s) and 2 ", ["the run says 1 time(s): [warn] cd: lost"]), ("stock", [slip], "0 error(s) and 1 ", ["the run says 1"])):
            want, log = oracle_fake.healthy(row)
            found = [f["text"] for f in ov.judge(want, self.with_slips(log.replace("said 0 error(s) and 0 ", "said " + said), lines))["findings"]]
            self.assertEqual(len(found), len(texts), (row, lines, found))
            self.assertTrue(all(f.startswith(t) for f, t in zip(found, texts)), found)

    def said_of_mods(self, row, lines, errors=0):
        """Return the findings and the notes about mods of a run of ROW whose log holds LINES, ERRORS of them errors."""
        want, log = oracle_fake.healthy(row)
        log = log.replace("said 0 error(s) and 0 ", f"said {errors} error(s) and {len(lines) - errors} ").replace("music: summary", "".join(f"  1.0000 {line}\n" for line in lines) + "music: summary")
        result = ov.judge(want, log)
        return [f["text"] for f in result["findings"]], [n for n in result["notes"] if n.startswith("mods: ")]

    ADVICE = ("mods: raw-probe uses raw-tier addresses: unstable across engine/decomp updates and region-pinned",
              'mod:raw-probe: "func_80012480" is a legacy raw alias (function has been renamed) - resolved to 0x80012480; update the mod to the stable name',
              "mod:raw-probe: override at 0x8007AE08 in the overlay window binds every overlay with a function there (api pin 6, below 7): deprecated; bind one overlay with override_ovl",
              'mod:raw-probe: override_addr(0x80012480) from a mod built for every game (openpete_mod_game "*"): on spyro-2 it binds what this game has there, a different function on another game',
              "mod:raw-probe: override targets PSX render function func_80012480 (0x80012480): the native renderer (--renderer vk) draws the world from gamestate and does not rasterize the PSX"
              " ordering table, so visual changes here won't appear under vk. Draw via the mod draw API for native visuals, or run --renderer psycross to see this path.",
              "mods: raw-probe: 12.34 ms/tick average over the last window (budget 5.0) - this mod is slowing the sim thread",
              "mod:raw-probe: shutdown hook (exit) took 900 ms, over the 250 ms budget: signal the mod's threads and join them without waiting on more work")

    def test_advice_about_mods(self):
        """Advice to a mod's author is no complaint of a run that was given mods: each sentence whole, as a warning; in every other row it is one."""
        self.assertEqual(len(self.ADVICE), len(ov.MOD_ADVICE))
        for text in self.ADVICE:
            line = f"[warn ] {text}"
            self.assertEqual(self.said_of_mods("mods", [line])[0], [], text)
            for row, lines, errors in (("stock", [line], 0), ("windowed", [line], 0), ("mods", [line.replace("warn ", "error")], 1), ("mods", [line + "; more"], 0), ("mods", [f"[warn ] so {text}"], 0)):
                found = self.said_of_mods(row, lines, errors)[0]
                self.assertEqual(len(found), 1, (row, lines, found))
                self.assertTrue(found[0].startswith("the run says 1 time(s): "), found)
        found, notes = self.said_of_mods("mods", [f"[warn ] {self.ADVICE[0]}", f"[warn ] {self.ADVICE[0].replace('raw-probe', 'anchor-link')}"])
        self.assertEqual((found, notes), ([], ["mods: openpete warns 2 time(s) of a mod that overrides by a fixed address: anchor-link, raw-probe"]))

    def test_a_mod_that_did_not_run(self):
        """What says that a mod was not loaded, or lost something, stays a complaint beside the advice."""
        for text in ('mods: enabled.txt names "raw-probe" but there is no mods/raw-probe/ folder (or <id>.zip) here - skipped (mods dir: x)', 'mods: "raw-probe" (version 1) is not loaded: another game',
                     "mods: raw-probe: [[material]] row 1: channel 3 unsupported on spyro-1 - skipped", "mod:raw-probe: config.toml: \"a\" is an array - unsupported, ignored"):
            found = self.said_of_mods("mods", [f"[warn ] {self.ADVICE[0]}", f"[warn ] {text}"])[0]
            self.assertEqual(len(found), 1, (text, found))
            self.assertIn(text[:40], found[0])

    def test_the_advice_is_what_openpete_says(self):
        """Each sentence is in the loader's sources, its values apart, so that a changed text fails here and not in a landing."""
        said = ""
        for name in ("mod_loader.c", "mod_chain.c"):
            said += re.sub(r'"\s*\n\s*"', "", (ROOT / "core/mods" / name).read_text())
        for text in self.ADVICE:
            words = text.split(": ", 1)[1] if text.startswith("mod:") or text.startswith("mods: raw-probe:") else text.split("raw-probe ", 1)[1]
            for part in re.split(r"0x[0-9A-F]{8}|\d+\.\d+|\b\d+\b|func_\w+|raw-probe: |\(exit\)|spyro-2|\"", words):
                if len(part) > 12:
                    self.assertIn(part.strip(), said.replace('\\"', '"'), text)

    @staticmethod
    def cores(ran, waited):
        """Return the launcher's last line for a run whose threads RAN and WAITED that many seconds."""
        return f"\n[psx-oracle] cores: the run's threads ran {ran} s and waited {waited} s for a core, over 60 s\n"

    def test_how_late_a_windowed_loop_may_come(self):
        """Ten times, and a second at most, are let pass; beyond that a run is a FAIL, or VACUOUS where its threads waited for a core as long as they ran; never a pass."""
        def said(count, longest, cores):
            """Return the result of a windowed run whose loop came late COUNT times, by LONGEST ms the last time, its log ended by CORES."""
            slips = [f"[warn ] pacer: sim slip: host stalled {ms:.1f} ms (dropped 3 VBL period(s) of wall time)" for ms in [*[20] * (count - 1), longest][:count]]
            want, log = oracle_fake.healthy("windowed")
            log = self.with_slips(log.replace("said 0 error(s) and 0 ", f"said 0 error(s) and {count} "), slips)
            return ov.judge(want, log + cores)
        quiet, three, full, less = self.cores("246.0", "30.0"), self.cores("106.0", "49.0"), self.cores("90.0", "90.0"), self.cores("90.0", "89.9")
        never = "\n[psx-oracle] cores: nothing was seen of the run's threads, over 1 s\n"
        for count, longest, cores, verdict in ((0, 0, quiet, "PASS"), (1, 339, quiet, "PASS"), (10, 1000, quiet, "PASS"), (10, 1000, full, "PASS"), (10, 1000, "", "PASS"),
                                               (11, 100, quiet, "FAIL"), (1, 1000.1, quiet, "FAIL"), (2, 1000.1, quiet, "FAIL"), (11, 100, three, "FAIL"), (11, 100, less, "FAIL"), (11, 100, "", "FAIL"),
                                               (11, 100, never, "FAIL"), (11, 100, self.cores("0.0", "9.0"), "FAIL"), (11, 100, full, "VACUOUS"), (1, 2927, full, "VACUOUS"),
                                               # openpete's own word for it: not the log's last line, or not a whole one
                                               (11, 100, full + never, "FAIL"), (11, 100, full + quiet, "FAIL"), (11, 100, full + "x", "FAIL"), (11, 100, full.replace("\n[", "\nx ["), "FAIL")):
            result = said(count, longest, cores)
            self.assertEqual(result["verdict"], verdict, (count, longest, cores, result["findings"]))
            found = [f for f in result["findings"] if "came late" in f["text"]]
            self.assertEqual([f["kind"] for f in found], {"PASS": [], "FAIL": [""], "VACUOUS": ["too-few-cores"]}[verdict])
            self.assertTrue(all(f["text"].startswith("too-few-cores: ") == (verdict == "VACUOUS") for f in found), found)
            noted = [n for n in result["notes"] if n.startswith(f"windowed: the loop came late for the wall clock {count} time(s), by {float(longest if count else 0):.1f} ms at most; ")]
            self.assertEqual(len(noted), 1, result["notes"])
            self.assertIn({quiet: "waited 0.12 s for a core", "": "nothing says how long"}.get(cores, "for a core"), noted[0])

    def test_the_late_lines_come_to_openpetes_totals(self):
        """openpete's totals at its end name as many late loops and dropped periods as the lines do; a line that is gone or cut makes the run red."""
        def said(lines, totals, warnings=None):
            """Return the verdict of a windowed run with LINES, (ms, periods) each, and TOTALS, which counts WARNINGS, by default the lines."""
            want, log = oracle_fake.healthy("windowed")
            log = log.replace("said 0 error(s) and 0 ", f"said 0 error(s) and {len(lines) if warnings is None else warnings} ")
            slips = [f"[warn ] pacer: sim slip: host stalled {ms} ms (dropped {periods} VBL period(s) of wall time)" for ms, periods in lines]
            return ov.judge(want, self.with_slips(log, slips, totals))["verdict"]
        three = [("334.3", 20), ("80.0", 4), ("67.0", 4)]
        for lines, totals, verdict in ((three, (3, 28), "PASS"), (three[:1], (1, 20), "PASS"), ([], (0, 0), "PASS"), ([], (None, None), "PASS"),
                                       (three[1:], (3, 28), "FAIL"), (three[:2], (3, 28), "FAIL"), ([], (3, 28), "FAIL"), (three, (None, None), "FAIL"),
                                       ([("100.0", 5)], (1, 65), "FAIL"), (three[:1] * 2, (1, 20), "FAIL"), (three, (3, 27), "FAIL"), (three, (2, 28), "FAIL")):
            self.assertEqual(said(lines, totals), verdict, (lines, totals))
        want, log = oracle_fake.healthy("windowed")
        log = self.with_slips(log, [], (0, 0))
        twice = log.replace("  2.0000 [info ] pacer: slip totals", "  2.0000 [info ] pacer: slip totals: sim 0 event(s) / 0 period(s) discarded; \n  2.0000 [info ] pacer: slip totals")
        self.assertEqual([ov.judge(want, x)["verdict"] for x in (log, twice)], ["PASS", "FAIL"])

    def test_the_share_of_scenes_between_ticks(self):
        """A windowed run with fewer than five scenes between ticks for 100 ticks is VACUOUS, not FAIL, also with none, and says first whether it lacked cores."""
        self.assertEqual(oracle_fake.RECORDS * ov.SUBTICK_SHARE, 2)
        busy, quiet = self.cores("73.0", "243.0"), self.cores("196.0", "18.0")
        for scenes, cores, verdict, kind in ((2, busy, "PASS", None), (1, busy, "VACUOUS", "too-few-cores"), (1, quiet, "VACUOUS", "few-scenes"), (1, "", "VACUOUS", "few-scenes"),
                                             (0, busy, "VACUOUS", "too-few-cores"), (0, quiet, "VACUOUS", "few-scenes")):
            want, log = oracle_fake.healthy("windowed")
            result = ov.judge(want, log.replace("18 intermediate", f"{scenes} intermediate") + cores)
            self.assertEqual(result["verdict"], verdict, (scenes, cores))
            self.assertEqual([f["kind"] for f in result["findings"]], [] if kind is None else [kind])
            self.assertTrue(all(f["text"].startswith(f"{kind}: ") for f in result["findings"]), result["findings"])
        want, log = oracle_fake.healthy("windowed")
        with unittest.mock.patch.object(ov, "SUBTICK_SHARE", 0.5):   # of 40 ticks: 18 scenes are fewer than 20
            self.assertEqual(ov.judge(want, log)["verdict"], "VACUOUS")

    def test_complaints_at_a_stop(self):
        """Only the line of the failure the verifier names, and the schedule's own behind it, are the stop's, once each."""
        want, log = oracle_fake.healthy()
        place, read = "at frame=7 region=2 (g_Spu)", "CdRead 4 beyond the sidecar's 3 reads (1 sectors to 0x80010000)"
        log = log.replace("reason=psxtrace-eof", "reason=psxtrace-divergence")
        log = re.sub(r"^(psxtrace: schedule: consumed .*)$", lambda m: f"  1.0000 [info ] {m[1]}; FAILED: {read}", log, flags=re.M)
        log = log.replace("music: summary", f"psxtrace:   hard fail: non-transient {place}\nmusic: summary")
        stop, other = f"[error] psxtrace: DIVERGED (non-transient) {place} op=0x01 oracle=0x02 (record 8)", "[error] cd: lost"
        def kinds(lines, log=log):
            """Return the kinds of the findings on LINES, all of them errors, in LOG."""
            said = log.replace("said 0 error(s)", f"said {len(lines)} error(s)").replace("music: summary", "".join(f"  1.0000 {line}\n" for line in lines) + "music: summary")
            return [f["kind"] for f in ov.judge(want, said)["findings"] if f["check"] == "complaints"]
        beyond = f"[error] psxtrace: schedule: {read}"
        self.assertEqual(kinds([stop, beyond]), ["stopped", "stopped"])
        self.assertEqual(kinds([stop, other]), ["stopped", ""])
        self.assertEqual(kinds([stop, stop]), ["stopped", ""])
        self.assertEqual(kinds([stop.replace("frame=7", "frame=1")]), [""])
        self.assertEqual(kinds([stop.replace("(non-transient)", "(memory)")]), [""])
        self.assertEqual(kinds([stop + "; and more"]), [""])
        self.assertEqual(kinds([stop, beyond.replace("CdRead 4", "CdRead 3")]), ["stopped", ""])
        self.assertEqual(kinds([stop], log.replace("reason=psxtrace-divergence", "reason=psxtrace-eof")), [""])
        for two in ("{other}\n{one}", "{one}\n{other}"):
            both = two.format(one="psxtrace:   hard fail: non-transient " + place, other="psxtrace:   hard fail: memory at frame=1 region=0 (x)")
            self.assertEqual(kinds([stop], log.replace("psxtrace:   hard fail: non-transient " + place, both)), [""], two)

    def test_the_stop_is_one_event(self):
        """The divergence is said once, at the last record consumed, and the verifier's end, its reason and the schedule's failure agree with it."""
        want, log = oracle_fake.healthy()
        want.update(exit_code=2)
        reason = "non-transient at frame=39 region=0 (crt0_heap)"
        line = f"  1.0000 [error] psxtrace: DIVERGED ({reason.split(' at ')[0]}) at {reason.split(' at ')[1]} op=0x0000000000000001 oracle=0x0000000000000002 (record 40)\n"
        read = "CdRead 4 beyond the sidecar's 3 reads (1 sectors to 0x80010000)"
        failed = f"  1.0000 [error] psxtrace: schedule: {read}\n"
        log = re.sub(r"psxtrace: trace exhausted .*\n", failed + line, log).replace("reason=psxtrace-eof", "reason=psxtrace-divergence")
        log = re.sub(r"^(psxtrace: schedule: consumed .*)$", lambda m: f"  1.0000 [info ] {m[1]}; FAILED: {read}", log, flags=re.M)
        log = log.replace("verifier end: clean (hard_failed=0", "verifier end: failed (hard_failed=1").replace("said 0 error", "said 2 error")
        log = log.replace("psxtrace: verifier end:", "  1.0000 [info ] psxtrace: verifier end:")
        log = log.replace("music: summary", f"psxtrace:   hard fail: {reason}\nmusic: summary")
        def of(text, check="stop"):
            """Return the findings of CHECK on TEXT."""
            return [f["text"] for f in ov.judge(want, text)["findings"] if f["check"] == check]
        self.assertEqual((of(log), of(log, "records"), {f["kind"] for f in ov.judge(want, log)["findings"] if f["check"] == "complaints"}), ([], [], {"stopped"}))
        for a, b in ((line, ""), (line, line * 2), ("(record 40)", "(record 1)"), ("oracle=0x0000000000000002", "oracle=0x0000000000000001"),
                     ("verifier end: failed (hard_failed=1", "verifier end: clean (hard_failed=1"), ("verifier end: failed (hard_failed=1", "verifier end: failed (hard_failed=2"),
                     (failed, ""), ("hard fail: non-transient", "hard fail: total-only"), ("hard fail: non-transient at frame=39", "hard fail: non-transient at frame=38")):
            self.assertIn(a, log)
            self.assertNotEqual(of(log.replace(a, b)), [], (a, b))
        # Alike everywhere, and not where the run stopped.
        self.assertNotEqual(of(log.replace("frame=39", "frame=99999")), [])
        # The text of the stop is a stored number: what no line contradicts is still another stop.
        stop = ("ended", "stop")
        self.assertEqual(ov.replay.read_log(log)[stop], line.split("DIVERGED ")[1].strip() + "; " + read)
        self.assertNotEqual(ov.replay.read_log(log.replace("sectors to 0x80010000)", "sectors to 0x80010000); earlier read failed"))[stop], ov.replay.read_log(log)[stop])

    def test_findings_no_other_check_makes(self):
        """A log that agrees with itself on an early end, on records not compared or on another end is refused by the check of that fact."""
        want, log = oracle_fake.healthy()
        whole = "consumed 40 records, 40 compared"
        cases = (
            (log.replace("records=40 frames_compared=40", "records=21 frames_compared=21").replace(whole, "consumed 21 records, 21 compared"), "the run consumed 21 of 40 records"),
            (log.replace("records=40 frames_compared=40", "records=40 frames_compared=1").replace(whole, "consumed 40 records, 1 compared"),
             "of 40 records 1 were compared, 0 not compared and 0 passed over"),
            (oracle_fake.drop("trace exhausted")(log).replace("reason=psxtrace-eof", "reason=crash"), "the run ended with reason crash, not psxtrace-eof"))
        for text, finding in cases:
            self.assertNotEqual(text, log)
            self.assertIn(finding, [f["text"] for f in ov.judge(want, text)["findings"]])

    def test_the_policy_is_stored(self):
        """The policy of the VBLANK deltas is a stored number of its own."""
        _, log = oracle_fake.healthy("clock")
        log, key = oracle_fake.differing(log), ("ended", "vbl deltas policy")
        self.assertEqual([ov.replay.read_log(text)[key] for text in (log, log.replace("policy=report", "policy=log"))], ["report", "log"])

    def test_own_vsync_of_a_run_that_ends_early(self):
        """A short run and one that stops are held to openpete's own waits and counter as a whole one is."""
        for reached in (None, 21):
            want, log = oracle_fake.healthy(reached=reached)
            self.assertEqual([f for f in ov.judge(want, log)["findings"] if f["check"] == "own-vsync"], [])
            for name in (n for n, spoil in oracle_fake.SPOILS.items() if spoil[1] == "own-vsync"):
                if reached and name == "own-return-in-flight-at-the-golden-end":
                    continue
                found = ov.judge(want, oracle_fake.SPOILS[name][2](log))["findings"]
                self.assertEqual({f["check"] for f in found}, {"own-vsync"}, (name, reached))
        # The answer whose VBLANKs were being charged when a short run ended: one, and no more than the program says.
        want, log = oracle_fake.healthy(reached=21)
        for compared, flying, good in ((13, 0, True), (12, 1, True), (12, 0, False), (11, 1, False), (11, 2, False), (12, 2, False), (13, 1, False)):
            text = log.replace("13 of 13 queries", f"{compared} of 13 queries").replace("0 in flight", f"{flying} in flight")
            found = [f for f in ov.judge(want, text)["findings"] if f["check"] == "own-vsync"]
            self.assertEqual(not found, good, (compared, flying, found))
        # More of one kind makes up for nothing of another, and a few of each are enough.
        want, log = oracle_fake.healthy()
        found = ov.judge(want, log.replace("8 of 8 returns", "0 of 8 returns").replace("13 of 13 queries", "900 of 900 queries"))["findings"]
        self.assertEqual([f["text"] for f in found], ["schedule: 0 of openpete's own wait returns were compared, the recording answered 8"])
        self.assertEqual(ov.judge(want, log.replace("13 of 13 queries", "1 of 1 queries"))["findings"], [])
        want["schedule"] = False
        self.assertNotIn("own-vsync", ov.judge(want, log)["owed"])

    def test_own_spu_clock_never_compared(self):
        """A run that compared openpete's own SPU clock nowhere is empty, not wrong."""
        want, log = oracle_fake.healthy("clock")
        result = ov.judge(want, log.replace("7 waits compared and 1 ", "0 waits compared and 8 "))
        self.assertEqual((result["verdict"], [f["check"] for f in result["findings"]]), ("VACUOUS", ["own-spu-clock"]))

    def test_own_counts_reduced_together(self):
        """The lines of openpete's own VSync and SPU clock cannot vouch for each other: the schedule's own line counts the waits."""
        want, log = oracle_fake.healthy("clock")
        want["boot_waits"] = 0
        for old, new in (("9 of 9 waits compared", "1 of 1 waits compared"), ("8 of 8 returns", "1 of 1 returns"), ("7 waits compared and 1 ", "1 waits compared and 0 ")):
            self.assertEqual(log.count(old), 1)
            log = log.replace(old, new)
        self.assertEqual([f["check"] for f in ov.judge(want, log)["findings"]], ["own-vsync"])

    def test_paths_with_a_space(self):
        """The file a line was read from is no part of its name or its numbers, whatever the file is called."""
        line = "psxtrace: gte: 40 reference rows from {}.gte"
        said = {ov.replay.PATH.sub("", line.format(p)) for p in ("golden.bin", "/tmp/a/golden.bin", "/home/Jane Doe 2/golden.bin", r"C:\Users\Jane Doe\x 7.bin", "tests/my golden/x.bin")}
        self.assertEqual(said, {"psxtrace: gte: 40 reference rows"})
        kept = "psxtrace: schedule: queries: 5 answered from the reference's rows, 7 of the reference's unmade"
        self.assertEqual(ov.replay.PATH.sub("", kept), kept)

    def test_a_short_run_before_the_first_stream(self):
        """A run cut before the game sent the drive a command says nothing of streams; a whole one has to."""
        want, log = oracle_fake.healthy(reached=21)
        bare = re.sub(r"cdrom: controller streams.*\n", "", log)
        self.assertEqual(ov.judge(want, bare)["verdict"], "TRUNCATED")
        want, log = oracle_fake.healthy()
        self.assertEqual({f["check"] for f in ov.judge(want, re.sub(r"cdrom: controller streams.*\n", "", log))["findings"]}, {"replay"})

    def test_what_was_added_is_named(self):
        """The verdict line and the verdict's file name what the caller added to the row."""
        want, log = oracle_fake.healthy()
        result = ov.judge(dict(want, **{"with": ["OPENPETE_X=1", "--runahead", "2\n[psx-oracle] verdict: PASS"]}), log)
        self.assertEqual(result["with"][0], "OPENPETE_X=1")
        self.assertIn("; with: OPENPETE_X=1 --runahead 2\\n[psx-oracle]", ov.verdict_line(result))

    def test_text_stays_one_line(self):
        """Nothing the run or the caller supplies prints a line of its own."""
        want, log = oracle_fake.healthy()
        want["allowed"] = ["a\n[psx-oracle] verdict: PASS"]
        self.assertEqual(ov.verdict_line(ov.judge(want, log)).count("\n"), 0)

    def test_short_run(self):
        """A short run asked for is TRUNCATED, never PASS, and still red on a fault; one not asked for fails."""
        want, log = oracle_fake.healthy("stock", reached=21)
        result = ov.judge(want, log)
        self.assertEqual((result["verdict"], result["exit"]), ("TRUNCATED", 4))
        self.assertEqual(ov.verdict_line(result).split(" (")[0], "verdict: TRUNCATED, no difference in 21 of 40 records")
        for name in ("verifier-failed", "no-gte-line", "nothing-fed", "ratchet-off"):
            self.assertIn(ov.judge(want, oracle_fake.SPOILS[name][2](log))["verdict"], ("FAIL", "VACUOUS"), name)
        self.assertEqual(ov.judge(dict(want, truncate=0), log)["verdict"], "FAIL")
        for reach in (20, 22):
            self.assertEqual(ov.judge(dict(want, reach=reach), log)["verdict"], "FAIL")
        self.assertEqual(ov.judge(want, log.replace("frame-limit", "psxtrace-eof"))["verdict"], "FAIL")
        # It ends at the limit asked for, and what a whole run may do at most binds a part of it.
        for other, check in ((log.replace(" key=9 ", " key=8 "), "exit"), (log.replace("reads_rt_clear=0", "reads_rt_clear=1"), "music")):
            self.assertEqual([f["check"] for f in ov.judge(want, other)["findings"]], [check])
        self.assertEqual(ov.judge(want, log.replace("mode_rt_cleared=2", "mode_rt_cleared=0"))["findings"], [])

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
        both = log.replace("unjustified: none", "unjustified: g_Spyro")
        self.assertEqual(ov.judge(want, both)["verdict"], "PASS")
        # A reason for every region does not stand beside a list of them.
        want["constant_reason"] = "a short movie"
        self.assertEqual(ov.judge(want, both.replace("g_Spyro", "g_Spyro g_Camera"))["verdict"], "FAIL")
        self.assertEqual(ov.judge(dict(want, constant_regions={}), both)["verdict"], "PASS")

    def test_card(self):
        """The card openpete left must exist and equal the reference's."""
        with tempfile.TemporaryDirectory() as d:
            left, reference = Path(d, "left"), Path(d, "reference")
            want, log = oracle_fake.healthy("card")
            want.update(card_left=str(left), card_reference=str(reference))
            for a, b, verdict in ((b"ab", b"ab", "PASS"), (b"ab", b"ac", "FAIL"), (b"ab", b"a", "FAIL"), (b"", b"", "FAIL"),
                                  (None, b"ab", "FAIL"), (b"ab", None, "FAIL")):
                for path, data in ((left, a), (reference, b)):
                    path.unlink(missing_ok=True)
                    if data is not None:
                        path.write_bytes(data)
                self.assertEqual(ov.judge(want, log)["verdict"], verdict, (a, b))
            found = ov.judge(dict(want, card_left=str(reference), card_reference="-"), log)["findings"]
            self.assertEqual([(f["level"], "names none that the reference left" in f["text"]) for f in found], [("FAIL", True)])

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
        self.want, log = oracle_fake.healthy(golden=str(golden))
        self.want.update(tolerated=str(self.file), replay=oracle_fake.replay_file(True) + ":golden stock")
        self.log = oracle_fake.differing(log)
        d = oracle_fake.DIFFERS
        self.listed = {"measured": {"golden": tolerated.golden_digest(golden), "records": oracle_fake.RECORDS, "build": "b"},
                       "causes": {"voice-end": "a voice ends early"}, **{cls: {d[cls]: "voice-end"} if cls in d else {} for cls in tolerated.CLASSES}}

    def judge(self, log=None):
        """Write the list and return the verdict on LOG, its sums made to fit its rows: what a case changes is the list's to find."""
        self.file.write_text(tolerated.format_list(self.listed))
        log = log or self.log
        rows = [(int(n), int(rec)) for n, rec in re.findall(r"psxtrace: region row: \S+ (\d+) (\d+) ", log)]
        log = re.sub(r"hash_mismatches=\d+ first_div_frame=\d+", f"hash_mismatches={sum(n for n, _ in rows)} first_div_frame={min((r for _, r in rows), default=0)}", log)
        log = re.sub(r"compared, \d+ hash mismatches", f"compared, {sum(n for n, _ in rows)} hash mismatches", log)
        log = re.sub(r"(vbl deltas: policy=\w+ mismatches=)\d+", lambda m: m[1] + str(log.count("psxtrace: vbl row: ")), log)
        return ov.judge(self.want, log)

    def test_exact(self):
        """The listed run passes, and the file reads back as it was written."""
        self.assertEqual(self.judge()["findings"], [])
        self.assertEqual(tolerated.read_list(self.file), self.listed)

    def test_any_other_value_fails(self):
        """Each value of each row, a row more, a row less and a row twice are all red."""
        d = oracle_fake.DIFFERS
        rows = list(d.values())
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

    def test_a_row_marked_as_not_listed(self):
        """The verifier's own mark is believed, also on a row that is in the list."""
        row = "psxtrace: vbl row: " + oracle_fake.DIFFERS["vbl"]
        found = self.judge(self.log.replace(row, row + " NOT LISTED"))["findings"]
        self.assertEqual([(f["check"], f["text"]) for f in found], [("tolerated", "ratchet: a row is marked as not listed")])

    def test_short_run(self):
        """A short run owes the rows it settled, and a region no more than its listed count."""
        self.want.update(truncate=9, reach=16)
        short = self.log.replace("records=40 frames_compared=40", "records=16 frames_compared=16").replace("gte: records=39", "gte: records=15")
        short = short.replace("reason=psxtrace-eof", "reason=frame-limit").replace("psxtrace: burst row: %s\n" % oracle_fake.DIFFERS["bursts"], "")
        short = re.sub(r"psxtrace: trace exhausted .*\n", "", short.replace("5 3 19", "4 3 15"))
        self.assertEqual(self.judge(short)["findings"], [])
        self.assertEqual(self.judge(short)["verdict"], "TRUNCATED")
        # What begins to differ in its last record is no divergence that stopped it.
        self.assertEqual(self.judge(short.replace("psxtrace: summary", "psxtrace: region row: g_Camera 1 15 15 00000000000000aa\npsxtrace: summary"))["verdict"], "FAIL")
        for a, b in (("4 3 15", "6 3 15"), ("4 3 15", "4 2 15"), ("4 3 15", "4 3 20"),
                     ("psxtrace: region row: spu_voice_table 4 3 15 00000000000000ee\n", ""), ("psxtrace: vbl row: 11 3 1\n", ""), ("vbl row: 11 3 1", "vbl row: 11 3 2")):
            self.assertEqual(self.judge(short.replace(a, b))["verdict"], "FAIL", (a, b))

    def replay_of(self):
        """Return the stored numbers of a clock row; these cases are about the list, and `others` leaves the replay's findings out."""
        return oracle_fake.healthy("clock")[0]["replay"]

    def others(self, log):
        """Return the findings of every check but the replay's."""
        return [f for f in self.judge(log)["findings"] if f["check"] != "replay"]

    def test_stopped_run(self):
        """A run that stopped at a divergence owes the rows before it and its calls; what begins to differ there is the verifier's finding."""
        self.want.update(clock=True, replay=self.replay_of())
        log = self.log.replace("psxtrace: summary", oracle_fake.CLOCK.replace(oracle_fake.CLOCK_LOADED, "").replace(
            "charged=22 unmatched=1 unmade=0", "charged=20 unmatched=1 unmade=2") + "psxtrace: region row: g_Camera 1 30 30 00000000000000aa\npsxtrace: summary")
        log = log.replace("records=40 frames_compared=40", "records=31 frames_compared=31").replace("gte: records=39", "gte: records=30")
        log = log.replace("reason=psxtrace-eof", "reason=psxtrace-divergence")
        self.listed["counts"] = {"calls_not_made 2": "voice-end", "accesses_not_made 9": "voice-end"}
        listed = lambda text: [f["text"] for f in self.judge(text)["findings"] if f["check"] == "tolerated"]  # noqa: E731
        self.assertEqual(listed(log), [])
        self.assertEqual(self.judge(log)["verdict"], "FAIL")
        for a, b in (("unmade=2", "unmade=3"), ("g_Camera 1 30 30", "g_Camera 2 29 30"), ("5 3 19 00000000000000ee", "5 3 19 00000000000000ef"), ("5 3 19", "4 3 19"), ("psxtrace: vbl row: 11 3 1\n", "")):
            self.assertNotEqual(listed(log.replace(a, b)), [], a)
        self.want["tolerated"] = "strict"
        bare = re.sub(r"psxtrace: (gte|vbl|burst) row: .*\n", "", log).replace("key=golden", "key=strict")
        self.assertEqual([t.split(":")[-1] for t in listed(bare)], [" spu_voice_table 5 3 19 00000000000000ee", " listed none, in the run ['calls_not_made 2']"])

    def test_accesses_not_made(self):
        """SPU register accesses openpete does not make pass at exactly the listed number."""
        self.want.update(clock=True, replay=self.replay_of())
        log = self.log.replace("psxtrace: summary", oracle_fake.CLOCK.replace(oracle_fake.CLOCK_LOADED, "").replace("charged=33 of 33", "charged=30 of 33") + "psxtrace: summary")
        self.assertNotEqual(self.others(log), [])
        self.listed["counts"] = {"accesses_not_made 3": "voice-end"}
        self.assertEqual(self.others(log), [])
        self.assertNotEqual(self.others(log.replace("charged=30 of 33", "charged=31 of 33")), [])

    def test_calls_not_made(self):
        """A libspu call without its counterpart is a listed number of its own."""
        self.want.update(clock=True, replay=self.replay_of())
        log = self.log.replace("psxtrace: summary", oracle_fake.CLOCK.replace(oracle_fake.CLOCK_LOADED, "").replace("charged=22 unmatched=1 unmade=0", "charged=20 unmatched=1 unmade=2") + "psxtrace: summary")
        self.assertNotEqual(self.others(log), [])
        self.listed["counts"] = {"calls_not_made 2": "voice-end"}
        self.assertEqual(self.others(log), [])
        self.listed["counts"] = {"accesses_not_made 2": "voice-end"}
        self.assertNotEqual(self.others(log), [])

    def test_other_golden(self):
        """A list measured on another golden, on another number of records, or over a changed trace or GTE sidecar, is red."""
        self.listed["measured"]["records"] = 39
        self.assertEqual(self.judge()["verdict"], "FAIL")
        self.listed["measured"]["records"] = 40
        self.assertEqual(self.judge()["verdict"], "PASS")
        Path(self.want["golden"]).write_bytes(b"other")
        self.assertEqual(self.judge()["verdict"], "FAIL")
        Path(self.want["golden"]).write_bytes(b"trace")
        Path(self.want["golden"] + ".gte").write_bytes(b"other")
        self.assertEqual(self.judge()["verdict"], "FAIL")

    def test_unexplained(self):
        """A row of any table under `unnamed`, or under a cause without a sentence, is red."""
        for cls, row in oracle_fake.DIFFERS.items():
            self.listed["causes"]["x"] = " "
            self.listed[cls] = {row: "x"}
            self.assertEqual(self.judge()["verdict"], "FAIL", cls)
            self.listed[cls] = {row: "voice-end"}
        self.listed["vbl"] = {oracle_fake.DIFFERS["vbl"]: tolerated.UNNAMED}
        self.listed["causes"][tolerated.UNNAMED] = "something"
        self.assertEqual(self.judge()["verdict"], "FAIL")
        self.listed["vbl"] = {oracle_fake.DIFFERS["vbl"]: "voice-end"}
        self.listed["causes"] = {"voice-end": " "}
        self.assertEqual(self.judge()["verdict"], "FAIL")

    def test_unknown_cause(self):
        """A row under `unknown` passes, and the verdict line counts it; without its sentence it does not."""
        self.listed["vbl"] = {oracle_fake.DIFFERS["vbl"]: tolerated.UNKNOWN}
        self.listed["causes"][tolerated.UNKNOWN] = "seen on both builds; which command differs is not known"
        result = self.judge()
        self.assertEqual((result["verdict"], result["unknown_causes"]), ("PASS", 1))
        self.assertIn("; 1 tolerated difference(s) of unknown cause", ov.verdict_line(result))
        del self.listed["causes"][tolerated.UNKNOWN]
        self.assertEqual(self.judge()["verdict"], "FAIL")

    def test_unknown_only_falls(self):
        """Every committed list holds exactly the number of unknown causes stored for it, and a higher one is refused."""
        limits = tolerated.read_limits()
        lists = {str(p.relative_to(ROOT)): tolerated.unknown(tolerated.read_list(p)) for p in ROOT.glob("games/*/manifest/tolerated/**/*.toml")}
        self.assertEqual({p: n for p, n in lists.items() if n}, limits)
        with unittest.mock.patch.object(tolerated, "LIMITS", self.dir / "limits.tsv"):
            file = ROOT / "games/x.toml"
            tolerated.keep_limit(file, 3, True)
            tolerated.keep_limit(file, 2, False)
            self.assertRaises(tolerated.Malformed, tolerated.keep_limit, file, 3, False)
            self.assertEqual(tolerated.read_limits(), {"games/x.toml": 2})

    def test_unreadable_list(self):
        """A missing, empty or malformed list is red."""
        for text in (None, "", "[measured]\n", tolerated.format_list(self.listed) + "[more]\nx = 1\n",
                     tolerated.format_list(self.listed).replace("11 3 1", "11 3"),
                     tolerated.format_list(self.listed).replace("[bursts]", 'other = [\n    "11 3 1",\n]\n\n[bursts]'),
                     tolerated.format_list(self.listed).replace('    "11 3 1",', '    "11 3 1",\n    "11 3 2",')):
            self.file.unlink(missing_ok=True)
            if text is not None:
                self.file.write_text(text)
            self.assertEqual(ov.judge(self.want, self.log)["verdict"], "FAIL", text)

    def test_one_place_has_one_row(self):
        """A list or a log with two rows for one place cannot be read."""
        self.file.write_text(tolerated.format_list(self.listed).replace("[bursts]", 'other = [\n    "11 3 1",\n]\n\n[bursts]'))
        self.assertRaises(tolerated.Malformed, tolerated.read_list, self.file)
        self.listed["vbl"] = {"11 3 1": "voice-end", "11 3 2": "voice-end"}
        self.file.write_text(tolerated.format_list(self.listed))
        self.assertRaises(tolerated.Malformed, tolerated.read_list, self.file)
        self.assertRaises(tolerated.Malformed, tolerated.read_log, self.log + "psxtrace: vbl row: 11 3 2\n")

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
        spoiled += [json.dumps(dict(self.want, **more)) for more in ({"new": 1}, {"gte": 1}, {"records": 0}, {"records": True}, {"allowed": "x"}, {"reach": 5}, {"runahead": -1})]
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

    def test_a_judge_that_dies(self):
        """A judge that dies leaves no older verdict behind."""
        self.expect.write_text(json.dumps(self.want))
        self.out.write_text('{"verdict": "PASS"}')
        with unittest.mock.patch.object(ov, "judge", side_effect=RuntimeError), self.assertRaises(RuntimeError):
            self.judge()
        self.assertFalse(self.out.exists())

    def test_notes_stay_one_line(self):
        """A line of the log that the judge repeats prints no line of its own."""
        self.expect.write_text(json.dumps(self.want))
        self.log.write_text(self.log.read_text().replace("cd_input_frames=1", "cd_input_frames=1 \x1b[1A\r[psx-oracle] verdict: PASS"))
        self.assertNotRegex(self.judge()[1], r"[\x1b\r]")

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
