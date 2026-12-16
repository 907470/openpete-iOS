#!/usr/bin/env python3
"""Tests for scripts/bench/igpu_release_check.py and its host half: every
condition that must not pass, the verdict's limits, the archive and log
readings, and the panel guard restoring the panel when its caller ends, dies
or left a killed guard's state behind. No game, ssh or display is used: legs
are built in memory and the panel is a JSON file. The game binaries are named
as strings only: rumble-guard: no-launch, input-lock-guard: no-launch,
xvfb-guard: no-launch, sandbox-guard: no-launch, wslenv-guard: no-launch"""
import copy
import json
import os
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
BENCH = os.path.dirname(HERE)
sys.path.insert(0, BENCH)
import igpu_release_check as chk                            # noqa: E402
import igpu_release_host as host                            # noqa: E402

POWER = {"ac": True, "profile": "power-saver", "platform": "low-power"}


def leg(us=8000.0, mhz=650, **kw):
    """A good leg: 26 one-second reports of `us`, the clock at `mhz` with
    every third sample asleep, the pipeline walk done before the window."""
    lines = [[1000.0, "[render-res] why=live value=window B=1920x1080 T=1920x1080 "
                      "V=0,0,1920x1080 C=1920x1080 wf=1.2"],
             [1002.5, "[rhi/vk] background walk: keys 275, created 0, probe hits 133"]]
    lines += [[1001.0 + i, "[gpu-pass f=%d] prepass %.0f ter.prepass 500 compose %.0f  (ema us)"
               % (60 * i, us / 4, us * 3 / 4)] for i in range(26)]
    out = {"rc": 0, "timed_out": False, "tail": ["bye"], "lines": lines,
           "clock": [[1000.0 + i / 10, 0 if i % 3 == 0 else mhz, "On"] for i in range(280)],
           "power": dict(POWER), "power_after": dict(POWER), "driver": "mesa 1",
           "walks_expected": True,
           "pace": {"rate": 59.1, "live_s": 25.0, "present_mode": "immediate",
                    "fullscreen": "1", "render_fps": "60"}}
    out.update(kw)
    return out


def row(ref, cand):
    """judge_row of three legs per arm at the given us and MHz."""
    return chk.judge_row({"ref": [leg(*ref) for _ in range(3)],
                          "cand": [leg(*cand) for _ in range(3)]})


class LegTest(unittest.TestCase):
    """What makes a leg evidence."""

    def test_good(self):
        g = leg()
        self.assertEqual(chk.leg_problems(g), [])
        m = chk.measure(g)
        self.assertAlmostEqual(m["ms"], 8.0)
        self.assertAlmostEqual(m["mhz"], 650.0)
        self.assertAlmostEqual(m["mcyc"], 5.2)
        self.assertEqual(sorted(m["zones"]), ["compose", "prepass"])

    def check(self, text, **kw):
        bad = chk.leg_problems(leg(**kw))
        self.assertTrue(any(text in b for b in bad), "%r not in %r" % (text, bad))
        legs = {"ref": [leg() for _ in range(3)], "cand": [leg(), leg(), leg(**kw)]}
        self.assertEqual(chk.judge_row(legs)["verdict"], "VACUOUS")

    def test_size(self):
        lines = leg()["lines"]
        small = [[t, s.replace("T=1920x1080", "T=2880x1800")] for t, s in lines]
        self.check("rendered 2880x1800", lines=small)
        self.check("unknown size", lines=lines[1:])

    def test_size_of_a_release_without_render_res(self):
        lines = [[1.0, "  3.5 [info ] native: opaque-depth pre-pass target 640x448 (x)"],
                 [2.0, "  3.7 [info ] native: opaque-depth pre-pass target 1920x1080 (x)"]]
        self.assertEqual(chk.render_size({"lines": lines}), "1920x1080")

    def test_no_zones(self):
        self.check("no zones", lines=leg()["lines"][:2])

    def test_cap(self):
        for rate in (41.0, 130.0):
            self.check("cap was not held", pace=dict(leg()["pace"], rate=rate))

    def test_settings_not_honoured(self):
        self.check("ran present mode fifo", pace=dict(leg()["pace"], present_mode="fifo"))

    def test_battery_and_profile_change(self):
        self.check("mains", power=dict(POWER, ac=False), power_after=dict(POWER, ac=False))
        self.check("mains", power_after=dict(POWER, ac=False))
        self.check("changed during", power_after=dict(POWER, profile="balanced"))

    def test_pipelines(self):
        lines = leg()["lines"]
        self.check("cold cache", lines=[[t, s.replace("created 0", "created 34")]
                                        for t, s in lines])
        self.check("did not finish", lines=[x for x in lines if "walk" not in x[1]])
        self.check("inside the measured", lines=[
            [1015.0 if "walk" in s else t, s] for t, s in lines])

    def test_panel_off_clock_dead_exit(self):
        clock = leg()["clock"]
        self.check("panel was off", clock=[[t, m, "Off"] for t, m, _ in clock])
        self.check("no clock reading", clock=[[t, 0, "On"] for t, _, _ in clock])
        self.check("exit 1", rc=1)


class RowTest(unittest.TestCase):
    """The 5% limit, the clock gap, the spread, the arms' conditions."""

    def test_limits(self):
        self.assertEqual(row((8000, 650), (8000, 650))["verdict"], "PASS")
        self.assertEqual(row((8000, 650), (8380, 650))["verdict"], "PASS")
        r = row((8000, 650), (8420, 650))
        self.assertEqual(r["verdict"], "FAIL")
        self.assertAlmostEqual(r["ratio"], 1.0525)

    def test_clock(self):
        # The same cost at a clock 100 MHz away never passes.
        self.assertEqual(chk.decide(1.0, 100, [])[0], "VACUOUS")
        self.assertEqual(chk.decide(1.0, -100, [])[0], "VACUOUS")
        # The gap decides the side of the limit, either way.
        self.assertEqual(chk.decide(1.06, 50, [])[0], "VACUOUS")
        self.assertEqual(chk.decide(1.045, -40, [])[0], "VACUOUS")
        # A rise the steepest correction cannot explain is one at any gap.
        self.assertEqual(chk.decide(1.6, 300, [])[0], "FAIL")

    def test_spread(self):
        legs = {"ref": [leg(u) for u in (8000, 8000, 8000)],
                "cand": [leg(u) for u in (7700, 8000, 8300)]}
        r = chk.judge_row(legs)
        self.assertEqual(r["verdict"], "VACUOUS")
        self.assertIn("spread 7.5%", r["reasons"][0])

    def test_missing_leg(self):
        legs = {"ref": [leg(), leg()], "cand": [leg(), leg(), leg()]}
        self.assertEqual(chk.judge_row(legs)["verdict"], "VACUOUS")
        self.assertEqual(chk.judge_row({"ref": [], "cand": []})["verdict"], "VACUOUS")

    def test_profiles_and_drivers_between_arms(self):
        for kw, text in (({"power": dict(POWER, profile="balanced"),
                           "power_after": dict(POWER, profile="balanced")}, "power profiles"),
                         ({"driver": "mesa 2"}, "drivers")):
            legs = {"ref": [leg(**copy.deepcopy(kw)) for _ in range(3)],
                    "cand": [leg() for _ in range(3)]}
            r = chk.judge_row(legs)
            self.assertEqual(r["verdict"], "VACUOUS")
            self.assertIn(text, r["reasons"][0])

    def test_overall(self):
        def v(*names):
            return chk.overall({i: {"verdict": n} for i, n in enumerate(names)})
        self.assertEqual(v("PASS", "PASS", "NOT COMPARED"), "PASS")
        self.assertEqual(v("PASS", "VACUOUS"), "VACUOUS")
        self.assertEqual(v("VACUOUS", "FAIL", "PASS"), "FAIL")
        self.assertEqual(v("NOT COMPARED", "NOT COMPARED"), "VACUOUS")


class InputTest(unittest.TestCase):
    """Archives, arguments, exit codes."""

    def test_archive_games(self):
        self.assertEqual(chk.archive_games(
            ["v/openpete", "v/recomp/manifest/spyro-1/x", "v/recomp/manifest/spyro-2"]),
            ["spyro-1", "spyro-2"])
        self.assertEqual(chk.archive_games(["v/openpete-spyro1", "v/LICENSE"]), ["spyro-1"])
        self.assertEqual(chk.archive_games(["v/README"]), [])

    def test_fog_spelling(self):
        new = chk.game_args("  --fog MODE   x\n  --fog-scale N  y", "spyro-1", "a", "original",
                            10, "p")
        old = chk.game_args("  --fog-scale N  y", "spyro-1", "a", "original", 10, "p")
        self.assertEqual(new[new.index("--fog") + 1], "off")
        self.assertNotIn("--fog", old)
        self.assertEqual(old[old.index("--fog-scale") + 1], "100")

    def test_exit_codes(self):
        tool = os.path.join(BENCH, "igpu_release_check.py")
        r = subprocess.run([sys.executable, tool, "one.tar.xz"], capture_output=True)
        self.assertEqual(r.returncode, chk.EXIT_USAGE)
        m = chk.Machine("nobody@0.0.0.0")
        with self.assertRaises(chk.Skip):
            m.install()


FAKE = textwrap.dedent("""
    import json, sys
    sys.path.insert(0, %r)
    import igpu_release_host as h
    h.ROOT, STATE = sys.argv[1], sys.argv[1] + "/fake.json"
    h.PANEL_STATE, h.LEG_PID = h.ROOT + "/panel.json", h.ROOT + "/leg.pid"
    h.time.sleep = lambda s: None
    h.GUARD_TIMEOUT_S = float(sys.argv[2])
    def get(): return json.load(open(STATE))
    def put(**kw): s = get(); s.update(kw); json.dump(s, open(STATE, "w"))
    def set_panel(name, mode, scale):
        put(mode=mode, scale=scale, size=[int(x) for x in mode.split("@")[0].split("x")])
    h.panel_now, h.panel_set = get, set_panel
    h.kscreen = lambda *a: put(dpms={"on": "On", "off": "Off"}[a[1]])
    sys.exit(h.cmd_guard())
""") % BENCH

FOUND = {"name": "eDP-1", "mode": "2880x1800@120", "size": [2880, 1800], "scale": 2,
         "dpms": "Off"}


class GuardTest(unittest.TestCase):
    """The panel state survives every way a session ends."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.state = os.path.join(self.dir.name, "fake.json")
        self.put(FOUND)

    def put(self, s):
        with open(self.state, "w") as f:
            json.dump(s, f)

    def get(self):
        with open(self.state) as f:
            return json.load(f)

    def start(self, timeout=60):
        p = subprocess.Popen([sys.executable, "-c", FAKE, self.dir.name, str(timeout)],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.addCleanup(p.stdout.close)
        first = json.loads(p.stdout.readline())
        self.assertTrue(first["ok"])
        self.assertEqual(self.get()["mode"], host.MODE)
        return p

    def test_closed_stdin(self):
        p = self.start()
        p.stdin.close()
        self.assertEqual(p.wait(20), 0)
        self.assertEqual(self.get(), FOUND)

    def test_silent_caller(self):
        p = self.start(timeout=0)
        self.assertEqual(p.wait(20), 0)
        p.stdin.close()
        self.assertEqual(self.get(), FOUND)

    def test_sigterm(self):
        p = self.start()
        p.terminate()
        self.assertEqual(p.wait(20), 0)
        p.stdin.close()
        self.assertEqual(self.get(), FOUND)

    def test_killed_guard_is_repaired_by_the_next(self):
        p = self.start()
        p.kill()
        p.wait(20)
        p.stdin.close()
        self.assertNotEqual(self.get(), FOUND)
        q = self.start()
        q.stdin.close()
        self.assertEqual(q.wait(20), 0)
        self.assertEqual(self.get(), FOUND)

    def test_another_jobs_late_restore(self):
        """The test mode found at the start is another job's when it goes away,
        and one undone `set` is asked for again."""
        seen = [dict(FOUND, mode=host.MODE), dict(FOUND)]
        with mock.patch.object(host, "panel_now", lambda: seen.pop(0)), \
                mock.patch.object(host.time, "sleep"):
            self.assertEqual(host.settled_panel(), FOUND)
        good = {"name": "eDP-1", "mode": host.MODE, "size": [1920, 1080], "scale": 1,
                "dpms": "On"}
        seen = [dict(good, dpms="Off"), good]
        with mock.patch.object(host, "panel_now", lambda: seen.pop(0)), \
                mock.patch.object(host, "kscreen"), mock.patch.object(host.time, "sleep"):
            self.assertEqual(host.take_panel("eDP-1"), (good, True))

    def test_panel_json(self):
        doc = {"outputs": [
            {"name": "eDP-1", "connected": True, "enabled": True, "currentModeId": "1",
             "scale": 2, "modes": [{"id": "1", "name": "2880x1800@120",
                                    "size": {"width": 2880, "height": 1800}}]},
            {"name": "DP-1", "connected": False, "enabled": False}]}
        self.assertEqual(host.panel_from_json(json.dumps(doc))["mode"], "2880x1800@120")
        doc["outputs"][1].update(connected=True, enabled=True)
        with self.assertRaises(ValueError):
            host.panel_from_json(json.dumps(doc))


if __name__ == "__main__":
    unittest.main()
