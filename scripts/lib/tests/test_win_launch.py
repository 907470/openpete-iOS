#!/usr/bin/env python3
"""Tests for a Windows launch that WSL refuses (scripts/lib/wslenv.sh
win_launch_refused and win_launch, tests/harness/check_record_minimize.sh).

LogTest: which logs read as a refused launch. LaunchTest: win_launch's tries,
its status when none started, and a started program's own status passed
through. RecordMinimizeTest runs check_record_minimize.sh in a scratch tree
with shell stand-ins for the exe, powershell.exe, wslpath and ffprobe: the
exe or the PowerShell side refused once and then started, the exe refused on
every try or from the second leg on, and an exe that starts and fails.
CacheDirTest: the pipeline-cache directory a sandboxed launch hands the exe,
by wslenv_forward and by hostenv.child_env.

Run: python3 scripts/lib/tests/test_win_launch.py

The stand-ins are shell scripts; nothing here launches a game
(input-lock-guard: no-launch, sandbox-guard: no-launch, wslenv-guard: no-launch,
rumble-guard: no-launch).
"""
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
REFUSAL = "<3>WSL (900596 - ) ERROR: UtilAcceptVsock:271: accept4 failed 110"

# refuse NAME: print WSL's error and exit while the count in $FAKE/NAME is above 0.
REFUSE = r"""#!/usr/bin/env bash
refuse() {
    local n; n=$(cat "$FAKE/$1" 2>/dev/null || echo 0)
    (( n > 0 )) || return 0
    echo $((n - 1)) > "$FAKE/$1"
    echo '""" + REFUSAL + r"""' >&2
    exit 1
}
"""
EXE = REFUSE + r"""
echo x >> "$FAKE/exe-tries"
[[ ! -e "$FAKE/starts" ]] || (( $(wc -l < "$FAKE/exe-tries") <= $(cat "$FAKE/starts") )) || echo 1 > "$FAKE/exe-refusals"
refuse exe-refusals
rm -f "$FAKE/min" "$FAKE/restore"
clip="" full=""
while (( $# )); do [[ $1 == --record ]] && clip=${2//\\//}; [[ $1 == --fullscreen ]] && full=1; shift; done
until_file() { for _ in $(seq 200); do [[ -e $1 ]] && return; sleep 0.05; done; }
state() { echo "[info ] native: window state ($1): minimized=$2 fullscreen=$3 pixels=$4 window=$4 driver=windows"; }
if [[ -n $full ]]; then
    echo "launcher device 1 created on window 2 (640x448)"
    size=2560x1440
    if (( $(wc -l < "$FAKE/exe-tries") > 1 )); then
        size=$(cat "$FAKE/restored-size")
        until_file "$FAKE/min"; echo "surface extent 0x0"
        state bring-up "$(cat "$FAKE/bringup-minimized" 2>/dev/null || echo 1)" 0 640x448
        echo "loop: frame=1 prims_last=1"
        until_file "$FAKE/restore"; echo "[rhi/vk] swapchain: 3 images"
        sleep 0.3
    fi
    state exit 0 1 "$size"
    exit 0
fi
echo "level playable - presents resume"
[[ -z $clip ]] || echo "record: armed"
until_file "$FAKE/min"; echo "surface extent 0x0"
until_file "$FAKE/restore"; echo "[rhi/vk] swapchain: 3 images"
sleep 0.3
[[ -z $clip ]] || { : > "$clip"; echo "record: finalized 10 frame(s) captured, 0 dropped"; }
exit "$(cat "$FAKE/exe-status" 2>/dev/null || echo 0)"
"""
POWERSHELL = REFUSE + r"""
if [[ " $* " == *" -Command "* ]]; then refuse count-refusals; cat "$FAKE/running" 2>/dev/null || echo 0; exit; fi
refuse helper-refusals
echo ready
while read -r cmd; do [[ $cmd == quit ]] && break; : > "$FAKE/$cmd"; echo "$cmd iconic=1"; done
"""


def write(path, text):
    """Write an executable script."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)
    os.chmod(path, 0o755)


class Scratch(unittest.TestCase):
    """A temporary directory per test."""

    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="win-launch.")
        self.addCleanup(shutil.rmtree, self.d, ignore_errors=True)


class LogTest(Scratch):
    """win_launch_refused over stored logs."""

    def refused(self, text):
        """True when win_launch_refused reads text as a refused launch."""
        log = os.path.join(self.d, "log")
        with open(log, "w") as f:
            f.write(text)
        return subprocess.run(["bash", "-c", '. "$1"; win_launch_refused "$2"', "t",
                               f"{ROOT}/scripts/lib/wslenv.sh", log]).returncode == 0

    def test_refused(self):
        self.assertTrue(self.refused(REFUSAL + "\n"))
        self.assertTrue(self.refused(f"\r\n{REFUSAL}\r\n<3>WSL (12 - ) ERROR: UtilOther:9: x failed 1\n"))

    def test_not_refused(self):
        for text in ("", "FATAL: device lost\n", f"[rhi/vk] device=x\n{REFUSAL}\n", f"{REFUSAL}\nrecord: armed\n",
                     "<3>WSL (12 - ) ERROR: UtilOther:9: x failed 1\n"):
            self.assertFalse(self.refused(text), text)


class LaunchTest(Scratch):
    """win_launch over a stand-in program."""

    def launch(self, refusals, status=0):
        """(rc, stderr, tries) of win_launch over a program refused refusals times that then exits with status."""
        for name, val in (("exe-refusals", refusals), ("status", status)):
            with open(os.path.join(self.d, name), "w") as f:
                f.write(str(val))
        write(f"{self.d}/prog", REFUSE + 'echo x >> "$FAKE/tries"\nrefuse exe-refusals\necho up\nexit "$(cat "$FAKE/status")"\n')
        p = subprocess.run(["bash", "-c", 'set -eu; . "$1"; prog() { "$FAKE/prog" > "$FAKE/log" 2>&1; }; '
                                          'win_launch "$FAKE/log" prog', "t", f"{ROOT}/scripts/lib/wslenv.sh"],
                           env=dict(os.environ, FAKE=self.d, WIN_LAUNCH_TRIES="3", WIN_LAUNCH_WAIT_S="0"),
                           capture_output=True, text=True, timeout=30)
        with open(f"{self.d}/tries") as f:
            return p.returncode, p.stderr, len(f.readlines())

    def test_refused_once(self):
        rc, err, tries = self.launch(1)
        self.assertEqual((rc, tries, err.count("NOT STARTED")), (0, 2, 1), err)

    def test_refused_always(self):
        rc, err, tries = self.launch(99)
        self.assertEqual((rc, tries, err.count("NOT STARTED")), (69, 3, 3), err)

    def test_started_and_failed(self):
        self.assertEqual(self.launch(0, status=7), (7, "", 1))


class RecordMinimizeTest(Scratch):
    """check_record_minimize.sh end to end over stand-ins."""

    def check(self, *args, **counts):
        """(rc, last line, output, exe launches) of the check run with args, the FAKE state files preset from counts."""
        t = f"{self.d}/tree"
        fake = f"{self.d}/fake"
        os.makedirs(fake)
        os.makedirs(f"{t}/tests/harness")
        os.makedirs(f"{t}/games/spyro-2/spyro-2/build")
        os.symlink(f"{ROOT}/scripts", f"{t}/scripts")
        shutil.copy(f"{ROOT}/tests/harness/check_record_minimize.sh", f"{t}/tests/harness/")
        write(f"{t}/games/spyro-2/spyro-2/build/SCUS-94425.cue", "")
        write(f"{t}/build/windows-mingw/openpete.exe", EXE)
        write(f"{self.d}/bin/powershell.exe", POWERSHELL)
        write(f"{self.d}/bin/wslpath", '#!/usr/bin/env bash\necho "${@: -1}"\n')
        write(f"{self.d}/bin/ffprobe", "#!/usr/bin/env bash\necho 10\n")
        for name, val in counts.items():
            with open(f"{fake}/{name.replace('_', '-')}", "w") as f:
                f.write(str(val))
        env = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_")}
        env.update(FAKE=fake, PATH=f"{self.d}/bin:{os.environ['PATH']}", WIN_LAUNCH_TRIES="3", WIN_LAUNCH_WAIT_S="0",
                   OPENPETE_BENCH_DIR=f"{self.d}/bench", OPENPETE_SANDBOX_PARENT=f"{self.d}/sandbox",
                   OPENPETE_SANDBOX_CACHE=f"{self.d}/cache")
        p = subprocess.run(["bash", f"{t}/tests/harness/check_record_minimize.sh", *args], env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=120)
        tries = 0
        if os.path.exists(f"{fake}/exe-tries"):
            with open(f"{fake}/exe-tries") as f:
                tries = len(f.readlines())
        return p.returncode, p.stdout.strip().splitlines()[-1], p.stdout, tries

    def test_started(self):
        rc, last, out, tries = self.check()
        self.assertEqual((rc, tries), (0, 2), out)
        self.assertTrue(last.startswith("check_record_minimize: PASS"), out)

    def test_fullscreen(self):
        rc, last, out, tries = self.check("--fullscreen", restored_size="2560x1440")
        self.assertEqual((rc, tries), (0, 3), out)
        self.assertTrue(last.startswith("check_record_minimize: PASS"), out)

    def test_fullscreen_lost_size(self):
        rc, last, out, _ = self.check("--fullscreen", restored_size="656x471")
        self.assertEqual((rc, last), (1, "check_record_minimize: FAIL"), out)

    def test_fullscreen_minimized_too_late(self):
        rc, last, out, _ = self.check("--fullscreen", restored_size="2560x1440", bringup_minimized=0)
        self.assertEqual((rc, last), (2, "check_record_minimize: VACUOUS"), out)

    def test_exe_refused_once(self):
        rc, last, out, tries = self.check(exe_refusals=1)
        self.assertEqual((rc, tries, out.count("NOT STARTED")), (0, 3, 1), out)
        self.assertTrue(last.startswith("check_record_minimize: PASS"), out)

    def test_exe_refused_always(self):
        rc, last, out, tries = self.check(exe_refusals=99)
        self.assertEqual((rc, tries), (69, 3), out)
        self.assertTrue(last.startswith("check_record_minimize: NOT STARTED"), out)
        self.assertNotIn("FAIL", out)
        self.assertNotIn("PASS", out)

    def test_second_leg_refused(self):
        rc, last, out, tries = self.check(starts=1)
        self.assertEqual((rc, tries), (69, 4), out)
        self.assertTrue(last.startswith("check_record_minimize: NOT STARTED"), out)

    def test_first_leg_fails_second_refused(self):
        rc, last, out, tries = self.check(starts=1, exe_status=3)
        self.assertEqual((rc, last, tries), (1, "check_record_minimize: FAIL", 4), out)

    def test_powershell_refused_once(self):
        rc, last, out, tries = self.check(helper_refusals=1, count_refusals=1)
        self.assertEqual((rc, tries), (0, 2), out)
        self.assertTrue(last.startswith("check_record_minimize: PASS"), out)

    def test_powershell_refused_always(self):
        rc, last, out, tries = self.check(count_refusals=99)
        self.assertEqual((rc, tries), (69, 0), out)
        self.assertTrue(last.startswith("check_record_minimize: NOT STARTED"), out)

    def test_exe_fails(self):
        rc, last, out, tries = self.check(exe_status=3)
        self.assertEqual((rc, last, tries), (1, "check_record_minimize: FAIL", 2), out)

    def test_already_running(self):
        rc, _last, out, tries = self.check(running=2)
        self.assertEqual((rc, tries), (3, 0), out)


class CacheDirTest(unittest.TestCase):
    """A sandbox root whose cache is a Linux link, which Windows cannot follow."""

    BASH = ('. scripts/lib/wslenv.sh; wslenv_forward "$@"; [ ${#WSLENV_ARGS[@]} -eq 0 ] || '
            'env "${WSLENV_ARGS[@]}" bash -c \'echo "$WSLENV"; echo "${OPENPETE_PIPELINE_CACHE_DIR:-}"\'')
    PYTHON = ('import sys; sys.path.insert(0, "scripts/lib"); from hostenv import child_env; '
              'e = child_env(dict(a.split("=", 1) for a in sys.argv[1:])); '
              'print(e.get("WSLENV", "")); print(e.get("OPENPETE_PIPELINE_CACHE_DIR", ""))')

    def setUp(self):
        self.d = os.path.realpath(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.d)
        self.shared, self.root = f"{self.d}/shared", f"{self.d}/root"
        os.makedirs(self.shared)
        os.makedirs(f"{self.root}/state/openpete")
        self.cache = f"{self.root}/state/openpete/cache"

    def forward(self, *knobs, **ambient):
        """{helper: (the names that cross, the directory the child reads)}."""
        env = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_") and k != "WSLENV"}
        env.update(ambient)
        out = {}
        for name, argv in (("bash", ["bash", "-c", self.BASH, "_"]), ("python", ["python3", "-c", self.PYTHON])):
            r = subprocess.run(argv + list(knobs), cwd=ROOT, env=env, capture_output=True, text=True, check=True)
            wslenv, _, path = (r.stdout.rstrip("\n") + "\n").partition("\n")
            out[name] = (set(filter(None, wslenv.split(":"))), path.strip())
        return out

    def test_link(self):
        os.symlink(self.shared, self.cache)
        for name, (names, path) in self.forward("OPENPETE_VIBRATION=0", OPENPETE_SANDBOX=self.root).items():
            with self.subTest(name):
                self.assertEqual(path, self.shared)
                self.assertEqual(names, {"OPENPETE_VIBRATION/w", "OPENPETE_SANDBOX/wp",
                                         "OPENPETE_PIPELINE_CACHE_DIR/wp"})

    def test_plain_directory(self):
        os.makedirs(self.cache)
        for name, (names, path) in self.forward(OPENPETE_SANDBOX=self.root).items():
            with self.subTest(name):
                self.assertEqual((names, path), ({"OPENPETE_SANDBOX/wp"}, ""))

    def test_callers_directory_wins(self):
        os.symlink(self.shared, self.cache)
        for own, flag in (("/mine", "/wp"), ("C:\\own", "/w")):
            for name, (names, path) in self.forward(f"OPENPETE_PIPELINE_CACHE_DIR={own}",
                                                    OPENPETE_SANDBOX=self.root).items():
                with self.subTest(name, own=own):
                    self.assertEqual(path, own)
                    self.assertEqual(names, {"OPENPETE_PIPELINE_CACHE_DIR" + flag, "OPENPETE_SANDBOX/wp"})

    def test_ambient_directory_crosses(self):
        os.symlink(self.shared, self.cache)
        for sandbox in ({"OPENPETE_SANDBOX": self.root}, {}):
            for own, flag in (("/mine", "/wp"), ("C:\\own", "/w")):
                for name, (names, path) in self.forward(OPENPETE_PIPELINE_CACHE_DIR=own, **sandbox).items():
                    with self.subTest(name, own=own, sandbox=bool(sandbox)):
                        self.assertEqual(path, own)
                        self.assertEqual(names, {"OPENPETE_PIPELINE_CACHE_DIR" + flag} | {k + "/wp" for k in sandbox})

    def test_no_sandbox(self):
        for name, (names, path) in self.forward("OPENPETE_VIBRATION=0").items():
            with self.subTest(name):
                self.assertEqual((names, path), ({"OPENPETE_VIBRATION/w"}, ""))


if __name__ == "__main__":
    unittest.main()
