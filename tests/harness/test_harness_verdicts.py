#!/usr/bin/env python3
"""test_harness_verdicts.py - an end that shows nothing is no verdict.

oracle_mutants.py on made-up tests, test_level_memory.py with a stand-in for
the gate, check_vk_validation.sh with a stand-in for openpete and for the
validation layer, the texture filters' checks on made-up runs and pictures, and
check_state_roundtrip.sh and check_levelwarp_progress.sh on made-up logs. No game runs."""
# mem-claim-guard: no-launch, rumble-guard: no-launch, xvfb-guard: no-launch (a stub stands in for openpete)
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "tests/harness")]
import hostenv  # noqa: E402
import oracle_mutants  # noqa: E402
import test_level_memory as level_memory  # noqa: E402

TEST = """import os, signal, subprocess, sys, time, unittest
sys.path.insert(0, "tools")
class T(unittest.TestCase):
    def test_a(self):
        weak = "= 2" in open("tools/x.py").read()
        {body}
unittest.main()
"""
# What a test does on the weakened copy -> whether that notices the mutant.
ENDS = {
    "self.assertFalse(weak)": True,
    "self.assertFalse(weak and sys.argv[1:] != ['T.test_a'])": False,     # not alone
    "pass": False,
    "weak and os.kill(os.getpid(), signal.SIGKILL)": False,
    "weak and subprocess.run(['sleep', '5'], timeout=0.1)": False,
    "weak and sys.exit(1)": False,
    "weak and os._exit(1)": False,
    "weak and {}[1]": False,
}
# A healthy run of the cache leg, without its end.
RUN = """[rhi/vk] validation layer enabled
[rhi/vk] pipeline libraries: 4 parts
tercache: bakes=7
bound-words: presents=1 models_filter=1
"""


class Mutants(unittest.TestCase):
    """oracle_mutants.run on a tree of one weakened file and small tests."""

    def noticed(self, *bodies):
        """Return what noticed the mutant, given one test a body."""
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            (base / "tools").mkdir()
            (base / "tests/harness").mkdir(parents=True)
            (base / "tools/x.py").write_text("x = 1\n")
            names = [f"test_{n}.py" for n in range(len(bodies))]
            for name, body in zip(names, bodies):
                (base / "tests/harness" / name).write_text(TEST.replace("{body}", body))
            with unittest.mock.patch.object(oracle_mutants, "TESTS", names):
                return oracle_mutants.run(("weak", "tools/x.py", "= 1", "= 2"), base)[1]

    def test_only_an_assertion_notices(self):
        """A test that is killed, times out, exits or raises notices nothing, and the next test is asked."""
        for body, wanted in ENDS.items():
            with self.subTest(body=body):
                self.assertEqual(self.noticed(body).startswith("test_"), wanted)
        self.assertEqual(self.noticed("weak and {}[1]", "self.assertFalse(weak)"), "test_1.py")
        self.assertRegex(self.noticed("weak and {}[1]"), r"nobody \(test_0.py exit 1: FAILED \(errors=1\)\)")

    def test_three_outcomes(self):
        """A mutant noticed by an assertion, one that only crashes a test and one that nothing notices are counted apart."""
        ends = [oracle_mutants.outcome(self.noticed(body)) for body in ("self.assertFalse(weak)", "weak and {}[1]", "pass")]
        self.assertEqual(ends, ["noticed", "ERROR ONLY", "UNNOTICED"])

    def test_an_unknown_name_is_refused(self):
        """A word no mutant carries ends the run before a test, also beside one that is known."""
        for words in (["no such mutant"], [oracle_mutants.BY_HAND[0][0], "no such mutant"]):
            said = io.StringIO()
            with unittest.mock.patch.object(sys, "argv", ["oracle_mutants.py", *words]), contextlib.redirect_stderr(said), \
                    unittest.mock.patch.object(oracle_mutants, "copy_tree", side_effect=AssertionError("a run began")):
                self.assertEqual(oracle_mutants.main(), 2)
            self.assertIn("no mutant is called no such mutant", said.getvalue())

    def test_an_exception_before_the_assertion(self):
        """The assertion of a later case of the same test still notices."""
        self.assertEqual(self.noticed("weak and {}[1]\n    def test_b(self):\n        self.assertNotIn('= 2', open('tools/x.py').read())"), "test_0.py")


class LevelMemory(unittest.TestCase):
    """test_level_memory.main with a gate that finds every case wrong."""

    def test_a_missing_golden_hides_no_case(self):
        """With the second game's golden missing the row skips before a case ran; with both there it is red."""
        with tempfile.TemporaryDirectory() as d:
            root, calls = Path(d), []
            (root / "openpete").touch()
            first, second = (root / f"tests/golden/{game}/ares" / level_memory.NAME for game in ("spyro-1", "spyro-2"))

            def gate(*args, **_where):
                """Stand in for a gate that is green on whatever it is given."""
                calls.append(args)
                return 0, ""

            def row():
                """Return the row's exit code."""
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    return level_memory.main()

            for golden, there in ((first, True), (second, False)):
                golden.parent.mkdir(parents=True)
                if there:
                    self.golden(golden)
            with unittest.mock.patch.multiple(level_memory, ROOT=root, gate=gate), unittest.mock.patch.object(hostenv, "sandbox"), \
                 unittest.mock.patch.object(level_memory.oracle_goldens, "own_set", lambda game, name: root / f"tests/golden/{game}/ares" / name), \
                 unittest.mock.patch.dict(os.environ, OPENPETE_BIN="openpete"), unittest.mock.patch.object(sys, "argv", ["x", "spyro-1", "spyro-2"]):
                self.assertEqual((row(), calls), (64, []))
                self.golden(second)
                self.assertEqual(row(), 1)
                self.assertTrue(calls)

    @staticmethod
    def golden(path):
        """Write a golden with the two files the row reads."""
        path.touch()
        Path(f"{path}.mem").write_text(f"# 0x80010000:0x80020000 0x80030000:0x80040000\n{level_memory.RECORD} {level_memory.RECORD} {'0' * 16}\n")
        Path(f"{path}.json").write_text(json.dumps({"files": {}}))


class Validation(unittest.TestCase):
    """check_vk_validation.sh on a stand-in that writes a run's log and picture."""

    def check(self, leg, code, log=RUN):
        """Run a leg whose openpete writes LOG and ends with CODE; return the exit code and the output."""
        with tempfile.TemporaryDirectory() as d:
            here = Path(d)
            (here / "layer").mkdir()
            (here / "layer/lib.so").write_text("VK_EXT_graphics_pipeline_library")
            (here / "layer/v.json").write_text(json.dumps({"layer": {"name": "VK_LAYER_KHRONOS_validation", "api_version": "1.4", "library_path": "./lib.so"}}))
            (here / "log").write_text(log)
            (here / "disc.cue").touch()
            stub = here / "openpete"
            stub.write_text(f'''#!/usr/bin/env bash
cat "{here}/log"
while [ $# -gt 1 ]; do
    case "$1" in --screenshot-on-frame) n=$2;; --screenshot-output) out=$2;; esac
    shift
done
[ {leg} = bringup ] || touch "$(sed "s/{{n}}/$n-vk/" <<<"$out")"
exit {code}
''')
            stub.chmod(0o755)
            env = dict(os.environ, OPENPETE_BIN=str(stub), OPENPETE_DISC=str(here / "disc.cue"), VK_LAYER_PATH=str(here / "layer"))
            run = subprocess.run([ROOT / "tests/harness/check_vk_validation.sh", "--game", "spyro-1", f"--leg={leg}", f"--build-dir={here}"],
                                 cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
            return run.returncode, run.stdout

    def test_a_run_that_was_cut_off(self):
        """A healthy log passes with the end its leg has, and with no other."""
        failed = RUN.replace("tercache", "RHI setup failed; continuing without native renderer\ntercache")
        for leg, log, good in (("cache", RUN, 0), ("boot", RUN, 0), ("bringup", failed, 3)):
            for code in (0, 1, 3, 124, 137):
                with self.subTest(leg=leg, code=code):
                    got, said = self.check(leg, code, log)
                    self.assertEqual((got, "verdict=PASS" in said), (0, True) if code == good else (1, False), said)

    def test_what_pg_capture_refuses(self):
        """Bound words uploaded without a filter on model faces are a refusal of pg_capture, whatever the run's code."""
        got, said = self.check("cache", 0, RUN.replace("models_filter=1", "models_filter=0"))
        self.assertEqual((got, "verdict=FAIL" in said), (1, True), said)


# A stand-in for openpete under check_filter_mod.sh: a run's log, and a picture
# in which each stage of the row owns a line that the moved text turns white.
FILTER_GAME = """#!/usr/bin/env python3
import os, sys
from PIL import Image
arg = dict(zip(sys.argv[1:], sys.argv[2:]))
which, plant = arg["--texture-filter"], os.environ.get("OPENPETE_FILTER_STAGE_PLANT", "")
end = {end}
if end == "replay" and plant: which, plant = "mod:filter-moved", ""
if end == "one plant" and plant: plant = "terrain.frag.spv"
if end == "gone" and which == "mod:filter-example": sys.exit(64)
if which != "bilinear": print(f"texture filter table 1: {which} terrain=smooth\\ntexture-filter -> mod filter 0")
print("bound-words: presents=1 models_filter=1")
image = Image.new("RGB", (8, 4))
rows = {"mod:filter-moved": (0, 1, 2), "mod:filter-number": (3,), "mod:filter-literal": (3,), "mod:filter-both": {"terrain.frag.spv": (0,), "terrain_nofold.frag.spv": (1,)}.get(plant, ())}
for y in rows.get(which, ()):
    for x in range(8): image.putpixel((x, y), (255, 255, 255))
image.save(arg["--screenshot-output"].replace(".png", "-vk.png"))
"""
# The filters section of check_mods.sh with made-up runs in place of the game's.
FILTER_RUNGS = """
say() { :; }; ok() { echo "PASS $*"; }; bad() { echo "FAIL $*"; }
run_game() { echo "texture filter table 1: mod:one"; return "$CODE"; }
eval "$(sed -n '/^ft_game()/,/^}/p; /^ft_end()/p; /^ft_ended()/p; /^ft_tables()/p; /^ft_leg()/,/^}/p' tests/harness/mods_filter_rungs.sh)"
ft_leg "a start" "$WANT" "$(ft_game)"
ft_leg "a log cut off" "$WANT" "$(run_game)"
"""


class Filters(unittest.TestCase):
    """The checks of the texture filters, where nothing ran or nothing was judged."""

    def mod(self, end):
        """Run a row of two stages of check_filter_mod.sh on the stand-in; return the exit code and the output."""
        with tempfile.TemporaryDirectory() as d:
            here = Path(d)
            (here / "disc.cue").touch()
            stub = here / "openpete"
            stub.write_text(FILTER_GAME.replace("{end}", repr(end)))
            stub.chmod(0o755)
            env = dict(os.environ, OPENPETE_BIN=str(stub), OPENPETE_DISC=str(here / "disc.cue"), CJ_BUDGET_MIB="99999999")
            run = subprocess.run([ROOT / "tests/harness/check_filter_mod.sh", "--row", "ground", "--out", str(here / "out")],
                                 cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
            return run.returncode, run.stdout

    def test_a_run_of_another_leg(self):
        """Every stage's own leg is looked at: another leg's run in its place, one stage twice or a leg that did not run is a failure."""
        for end, code, word in (("", 0, "PASS, 1 row"), ("replay", 1, "the log is not of mod:filter-both"),
                                ("one plant", 1, "is one picture"), ("gone", 1, "the run failed")):
            with self.subTest(end=end):
                got, said = self.mod(end)
                self.assertEqual((got, word in said), (code, True), said)

    def rungs(self, code, want="mod:one"):
        """Return what the filters section says of a run that ended with CODE."""
        return subprocess.run(["bash", "-c", FILTER_RUNGS], cwd=ROOT, env=dict(os.environ, CODE=str(code), WANT=want),
                              stdout=subprocess.PIPE, text=True, check=True).stdout.splitlines()

    def test_a_start_that_was_killed(self):
        """The right tables count for a run that came to its end, and for no other."""
        self.assertRegex(self.rungs(0)[0], "^PASS a start$")
        self.assertRegex(self.rungs(0, "nearest")[0], "^FAIL a start$")
        for code in (1, 124, 137):
            self.assertRegex(self.rungs(code)[0], f"^FAIL a start: .*ended: {code}$")
        self.assertRegex(self.rungs(0)[1], "^FAIL a log cut off: .*no exit code$")

    def test_without_a_display(self):
        """The legs that need a window fail where no private display can be had."""
        text = (ROOT / "tests/harness/mods_filter_rungs.sh").read_text()
        text = 'ok() { :; }; bad() { echo "FAIL $*"; }\n' + text[text.index("# shellcheck source=scripts/lib/xvfb.sh"):]
        env = dict(os.environ, OPENPETE_HARNESS_REAL_DISPLAY="1", DISPLAY="", WAYLAND_DISPLAY="")
        said = subprocess.run(["bash", "-c", text], cwd=ROOT, env=env, stdout=subprocess.PIPE, text=True, check=True).stdout
        self.assertIn("FAIL the legs of a first enable did not run", said)

    def mix(self, change, views="v|1|full|", legs=("terrain", "mixa"), ground="cached", log=""):
        """Judge a view of white pictures in which 30 pixels of some legs have another colour; return the lines.

        LOG is every leg's log, or a function that gives a leg's."""
        import numpy as np
        from PIL import Image
        channels = "terrain moby player flame particle shadow tracer".split()
        with tempfile.TemporaryDirectory() as d:
            for tag in ("near", "on", "mixa", "mixb", "mixc", "whole", "free", "ground4", "shared", *channels):
                pixels = np.full((8, 8, 3), 255, np.uint8)
                if tag in legs: pixels.reshape(-1, 3)[:30] = change
                Image.fromarray(pixels).save(f"{d}/v.{tag}.1-vk.png")
                Path(d, f"v.{tag}.log").write_text(log(tag) if callable(log) else log)
            run = subprocess.run([sys.executable, "tests/harness/filter_mix.py", d, "terrain:bilinear", "moby:bilinear", "moby:3sf", "moby:bilinear", ground],
                                 cwd=ROOT, input=views, stdout=subprocess.PIPE, text=True, check=False)
        return run.returncode, run.stdout.splitlines()

    def test_pixels_that_nothing_judges(self):
        """Pixels that no colour can judge do not count as looked at, and no view at all is a failure."""
        def verdict(lines): return next(line.split()[1] for line in lines if " mixa: " in line and "wrong" in line)
        self.assertEqual(verdict(self.mix((200, 200, 200))[1]), "ok")
        self.assertEqual(verdict(self.mix((200, 200, 200), legs=("mixa",))[1]), "FAIL")
        code, lines = self.mix(0, views="\n")
        self.assertEqual((code, len(lines)), (1, 1), lines)

    def test_ground_that_was_not_drawn(self):
        """A log without the count of bakes, without a leg's runs of retained ground or of the other ground is a failure."""
        bakes = {"cached": "tercache: bakes=7 grow=0\n", "walked": "tercache: bakes=0 grow=0\n"}
        runs = {"cached": "runs=12 tris=0", "walked": "runs=12 tris=90"}
        art = {"cached": 2, "walked": 7}      # how each ground names the bilinear filter

        def said(ground, drawn, count=True, without=(), other=""):
            """Return the verdicts on the ground, on mixa's counts and on terrain's; WITHOUT has no runs of the ground."""
            def log(tag):
                on = {"mixa": art[drawn], "terrain": art[drawn]}.get(tag, 0)
                row = f"filter-channel: terrain filter={on} {runs[drawn]} blended=0 bare=0\n"
                return (bakes[drawn] if count else "") + other + ("" if tag in without else row)
            lines = self.mix(0, views="v|1|terrain|", ground=ground, log=log)[1]
            return [next(line.split()[1] for line in lines if text in line)
                    for text in (" ground was asked for", " mixa: ", " terrain: ")]
        for ground in ("cached", "walked"):
            self.assertEqual(said(ground, ground), ["ok"] * 3)
            self.assertEqual(said(ground, ground, count=False)[0], "FAIL")
            self.assertEqual(said(ground, "walked" if ground == "cached" else "cached"), ["FAIL"] * 3)
        player = "filter-channel: player filter=0 runs=1 tris=5 blended=0 bare=0\n"
        self.assertEqual(said("cached", "cached", without=("terrain",), other=player)[2], "FAIL")

    def test_a_leg_without_neighbour_tables(self):
        """Retained ground that is filtered without a neighbour table is a failure, also where no bake is counted."""
        for log in ("tercache: bakes=7 grow=0\n", ""):
            lines = self.mix(0, log=log)[1]
            self.assertTrue(any("FAIL" in line and "mixa: 0 neighbour tables" in line for line in lines), lines)


class CreateFailure(unittest.TestCase):
    """The surface leg of check_vk_create_failure.sh on made-up ends of its run."""

    def surface(self, code, log):
        """Return the leg's verdict on a run that ended with CODE and left LOG."""
        text = (ROOT / "tests/harness/check_vk_create_failure.sh").read_text()
        judge = text[text.index("verdict() {"):text.index("# --- instance")]
        leg = text[text.index("# --- surface"):text.index("# --- lost")]
        begin, end = leg.index("op_mem_run"), leg.index("rc=$?")
        with tempfile.TemporaryDirectory() as d:
            Path(d, "end.log").write_text(log)
            run = judge + leg[:begin] + f'(cp "$OUT/end.log" "$log"; exit {code})\n' + leg[end:]
            said = subprocess.run(["bash", "-uc", run], env=dict(os.environ, OUT=d), stdout=subprocess.PIPE, text=True, check=True).stdout
        return said.split("verdict=")[1].split(":")[0].strip()

    def test_only_a_whole_run_skips(self):
        """The leg skips for a run with a surface that came to its end, and for no other."""
        end = "openpete-exit: reason=frame-limit code=0\n"
        refused = ("device creation failed: The window's Vulkan surface could not be created: none\n"
                   "SDL_Vulkan_CreateSurface failed\ncontinuing on PsyCross's GL window\n")
        self.assertEqual(self.surface(0, end), "SKIP")
        self.assertEqual(self.surface(0, refused + end), "PASS")
        for code, log in ((1, "FATAL: device lost\nopenpete-exit: reason=device-lost code=1\n"), (124, ""), (137, ""), (0, ""), (1, end)):
            self.assertEqual(self.surface(code, log), "FAIL", (code, log))


# A stand-in for openpete under check_state_roundtrip.sh: the hash log of 300
# frames, and of a rewind leg what REWIND makes of them.
HASH_GAME = """#!/usr/bin/env python3
import sys
rows = [(n, n + 500, f"{{n:016x}}") for n in range(1, 301)]
if "--state-stress-rewind" in sys.argv: rows = {rewind}
with open(sys.argv[sys.argv.index("--gameplay-hash-log") + 1], "w") as out:
    for row in [("frame", "vbl", "fnv1a64"), *rows]: print(*row, sep=",", file=out)
"""
REPLAYED = "rows[:200] + rows[50:]"
# The log of a warp that kept the player's progress.
WARP = """levelwarp: harness: warp to level 11 at frame 900
[state] vbl=1400 frame=899 lvl=10 gs=0 demo=0 gems=5 orbs=1 talismans=0 lives=4 levelgems=7 collected=8 orbmask=9 x=1 y=2 z=3
levelwarp: leaving level 10 for 11
levelwarp: arrived in level 11 at vbl=2000
[state] vbl=2001 frame=1500 lvl=11 gs=0 demo=0 gems=5 orbs=1 talismans=0 lives=4 levelgems=7 collected=8 orbmask=9 x=1 y=2 z=3
"""


class CutShort(unittest.TestCase):
    """check_state_roundtrip.sh and check_levelwarp_progress.sh on a run whose output is not whole."""

    def run_on(self, stub, script, *args):
        """Run a harness with STUB as its openpete; return the exit code and the output."""
        with tempfile.TemporaryDirectory() as d:
            here = Path(d)
            (here / "disc.cue").touch()
            (here / "openpete").write_text(stub)
            (here / "openpete").chmod(0o755)
            env = dict(os.environ, OPENPETE_BIN=str(here / "openpete"), OPENPETE_DISC=str(here / "disc.cue"), TMPDIR=d,
                       LEVELWARP_PROGRESS_OUT=str(here / "warp"))
            run = subprocess.run([ROOT / "tests/harness" / script, *args], cwd=ROOT, env=env, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, check=False)
            return run.returncode, run.stdout

    def test_a_rewind_log_without_the_run(self):
        """A hash log of one row repeated, of frames the clean run has not, or cut short is red; a rewound one is green."""
        row = ("check_state_roundtrip.sh", "--row", "artisans-lp-waterfall.bk2")
        for rewind, want in ((REPLAYED, 0), ("rows[:1] * 101", 1), ("[(n + 300, v, h) for n, v, h in rows] * 2", 1),
                             (f"({REPLAYED})[:-1]", 1)):
            with self.subTest(rewind=rewind):
                code, said = self.run_on(HASH_GAME.format(rewind=rewind), *row)
                self.assertEqual((code, "-> PASS" in said), (want, want == 0), said)

    def test_a_rewind_log_of_a_row_without_gameplay(self):
        """A row that replays nothing still has to log every frame."""
        for rewind, want in (("rows", True), ("[]", False)):
            with self.subTest(rewind=rewind):
                said = self.run_on(HASH_GAME.format(rewind=rewind), "check_state_roundtrip.sh", "--game", "spyro-2", "--row", "s2-format-card.bk2")[1]
                self.assertEqual("none replayed PASS" in said, want, said)

    def test_a_warp_log_that_cannot_be_read(self):
        """A last state line cut inside a field, or without one, is red."""
        for log, want in ((WARP, 0), (WARP[:WARP.rindex("=8")], 1), (WARP.replace("gems=5 ", ""), 1)):
            with self.subTest(log=log[-60:]):
                code, said = self.run_on(f"#!/usr/bin/env bash\ncat <<'EOF'\n{log}\nEOF\n", "check_levelwarp_progress.sh",
                                         "--filter=sf_orb_to_idol_springs")
                self.assertEqual((code, "PASS (1 rows" in said), (want, want == 0), said)


if __name__ == "__main__":
    hostenv.sandbox()
    unittest.main()
