#!/usr/bin/env python3
"""test_oracle_callers.py - a red oracle run stays red through every caller.

The gate runs here on a made-up golden with a stub for openpete that prints a
made-up log, so its whole path from the arguments to the exit code is walked
without a game. A caller is held to every exit code the gate has: CALLERS
names each script that starts the gate and what it takes for green, and a
script that starts it and is not in the table fails this test. The openpete.exe
here is a file whose digest is taken; no Windows program starts
(wslenv-guard: no-launch)."""
# mem-claim-guard: no-launch (a stub stands in for openpete)
import ast
import hashlib
import io
import json
import os
import re
import shutil
import signal
import subprocess
import time
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts/lib"), str(ROOT / "scripts"), str(ROOT / "tools"), str(ROOT / "tools/reference"), str(ROOT / "tests/harness")]
import hostenv  # noqa: E402
import modtest  # noqa: E402
import oracle_fake  # noqa: E402
import oracle_goldens  # noqa: E402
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
    "tests/harness/soak_oracle.sh": ({0}, "test_soak_row, test_oracle_rows"),
    "tools/modtest.py": ({4}, "test_mod_runner"),
    "tests/harness/check_card_boot.sh": ({0}, "test_oracle_rows"),
    "tests/harness/check_ubsan.sh": ({0}, "rc == 0"),
    "tests/harness/check_subtick_ram_guard.sh": ({0}, "verdict=$rc"),
    "tests/harness/check_cd_head.sh": ({4}, "the replay ended with $rc, for any other"),
    "tests/harness/check_vbl_hold.sh": ({0, 2}, "0 for the dry leg, 2 for the held one"),
    "scripts/container.sh": ({0}, "fail on any other"),
    "tests/harness/oracle_program_mutants.py": ({0, 2, 4}, "4 or 0 for the built program, 2 for each mutant"),
    "tests/harness/test_golden_identity.py": (set(), "a test of the gate"),
    "tests/harness/test_load_regions.py": (set(), "a test of the gate"),
    "tests/harness/test_level_memory.py": (set(), "a test of the gate"),
    "tests/harness/test_oracle_rows.py": (set(), "a test with a stand-in for the gate"),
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


# What every row passes to openpete: the arguments `...` stands for in oracle_rows.tsv, and the variables.
EVERY = "--no-config --mods '' --disc DISC --disc-cache 0 --mute 1 --input-lock 1 --psxtrace-verify GOLDEN --frame-limit".split()
EVERY_SET = {"ALSOFT_DRIVERS=null", "OPENPETE_GTE_HASH=1", "OPENPETE_HEADLESS_NATIVE=1", "OPENPETE_PRESENT_RAM_ASSERT=1", "OPENPETE_PSXTRACE_RATCHET=strict",
             "OPENPETE_THREAD_ROLE_FATAL=1", "OPENPETE_VIBRATION=0"}


def alive(pid):
    """Return whether the process PID runs; one that is dead and not yet cleared away does not."""
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] not in "ZX"
    except (FileNotFoundError, ProcessLookupError):
        return False


def code_of(run):
    """Return the exit code of the process RUN, or words that no code equals when it had to be killed after 30 seconds."""
    try:
        return run.wait(30)
    except subprocess.TimeoutExpired:
        run.kill()
        return "still there after 30 s"


class Gate(identity.GoldenIdentity):
    """The gate itself on a run that is healthy or has one fault."""

    def setUp(self):
        """Make the golden, and a stub that writes down what it is given, prints LOG and exits with CODE."""
        super().setUp()
        self.log, self.code, self.module = self.dir / "log.txt", self.dir / "code.txt", self.dir / "spyro.so"
        self.args, self.given = self.dir / "args.txt", self.dir / "env.txt"
        self.module.write_bytes(b"module")
        self.stub.write_text(f'#!/bin/sh\nprintf "%s\\n" "$@" > "{self.args}"\nenv | grep -E "^(OPENPETE_|ALSOFT_)" | sort > "{self.given}"\n'
                             f'cat "{self.log}"\nexit "$(cat "{self.code}")"\n')

    def healthy(self, row="stock", reached=None):
        """Return the log of a healthy run of ROW on this golden."""
        return oracle_fake.healthy(row, reached=reached, golden=str(self.golden), build=self.id, module=str(self.module))[1]

    def run_gate(self, log, *args, code=0, env=None, script=GATE, more="", game="spyro-1", reference="ares", cwd=None):
        """Run the gate on LOG and return (exit code, output, verdict file or None); MORE is added to the recipe, CWD is the checkout."""
        cwd = cwd or self.links
        self.log.write_text(log)
        self.code.write_text(str(code))
        recipe = self.dir / "recipe.conf"
        recipe.write_text(identity.RECIPE.format(reference=reference, golden=self.golden, disc=self.disc, args=" ".join(identity.ARGS),
                                                 anchor="0x80010200") 
                          + f'MODE_RT_CLEARED_MIN=1\nREADS_RT_CLEAR_MAX=0\nVBL_OFFSET=11\nREPLAY="{oracle_fake.replay_file()}"\n' + more)
        out = self.dir / "verdict.json"
        out.unlink(missing_ok=True)
        full = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_") or re.match(r"OPENPETE_(SANDBOX|CARD_|BACKGROUND|BIOS_SHA256)", k)}
        full.update({"OPENPETE_BIN": str(self.stub), "OPENPETE_BIOS": str(self.bios), "OPENPETE_ORACLE_RESULT": str(out), **(env or {})})
        # A windowed row asks for a private display and a software renderer; the stub in place of openpete needs neither.
        shims = self.dir / "shims"
        shims.mkdir(exist_ok=True)
        (shims / "xvfb-run").write_text('#!/bin/sh\nwhile :; do case "$1" in -a) shift ;; -s) shift 2 ;; *) break ;; esac; done\nexec "$@"\n')
        (shims / "xvfb-run").chmod(0o755)
        full.update({"PATH": f"{shims}:{full['PATH']}", "VK_ICD_FILENAMES": full.get("VK_ICD_FILENAMES", "/none/lvp_icd.x86_64.json")})
        short = [args[0]] if script != GATE else []
        run = subprocess.run([cwd / script, *short, "--game", game, "--recipe", recipe, *args[len(short):]], cwd=cwd, env=full, text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        result = json.loads(out.read_text()) if out.exists() else None
        if result and result["owed"]:
            result["with"].remove(self.image())   # every verdict names it
        return run.returncode, self.without_image(run.stdout), result

    def image(self):
        """Return how a verdict names the console image of this test, which is not the goldens'."""
        return f"OPENPETE_BIOS_SHA256={os.environ['OPENPETE_BIOS_SHA256']}"

    def without_image(self, printed):
        """Return PRINTED with that name taken out of the verdict line."""
        return printed.replace(f"; with: {self.image()}\n", "\n").replace(f"{self.image()} ", "").replace(f" {self.image()}", "")

    def test_a_run_with_mods(self):
        """The gate tells the judge that a run was given mods, by a forwarded --mods-dir in either form, and only then."""
        raw = "  1.0000 [warn ] mods: raw-probe uses raw-tier addresses: unstable across engine/decomp updates and region-pinned\n"
        log = self.healthy().replace("said 0 error(s) and 0 ", "said 0 error(s) and 1 ").replace("music: summary", raw + "music: summary")
        for args, wants in ((["--", "--mods-dir", str(self.dir)], 0), (["--", f"--mods-dir={self.dir}"], 0), (["--", "--mods", ""], 2), ([], 2)):
            code, printed, _ = self.run_gate(log, *args)
            self.assertEqual(code, wants, (args, printed))

    def test_the_findings_are_printed(self):
        """oracle_call.sh --findings prints every finding and the verdict of the gate's output, why nothing ran, or that it holds neither; modtest.py and the rungs show them."""
        def shown(text):
            """Return what the second form prints of TEXT."""
            return subprocess.run([ROOT / "scripts/lib/oracle_call.sh", "--findings"], input=text, capture_output=True, text=True, check=True).stdout.splitlines()
        code, printed, result = self.run_gate(self.healthy().replace("said 0 error(s) and 0 ", "said 1 error(s) and 2 ") + "  9.0 [error] cd: lost\n")
        said = shown(printed)
        self.assertEqual((code, len(said)), (2, len(result["findings"]) + 1), printed)
        self.assertTrue(all(f"{f['level']} {f['check']}: " in line for f, line in zip(result["findings"], said)), said)
        self.assertTrue(said[-1].startswith("[psx-oracle] verdict: FAIL"), said)
        self.assertEqual(shown("[psx-oracle] a\n[psx-oracle] golden x missing\n[psx-oracle] verdict: SKIP (nothing was compared)\n"),
                         ["[psx-oracle] golden x missing", "[psx-oracle] verdict: SKIP (nothing was compared)"])
        self.assertEqual(shown("nothing\n"), ["[psx-oracle] the output holds no finding and no verdict"])
        for name in ("tests/harness/check_mods.sh", "tests/harness/mods_multigame_rungs.sh"):
            text = (ROOT / name).read_text()
            self.assertEqual(text.count("scripts/lib/oracle_call.sh \"$SMOKE_FRAMES\""), text.count("oracle_call.sh --findings"), name)
        self.assertIn('"--findings"', (ROOT / "tools/modtest.py").read_text())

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

    def test_a_run_that_hangs_at_its_exit(self):
        """A run that says its end and stays is stopped and made once more, on the card it began with; twice is a FAIL that names it, once is told beside the verdict."""
        tries, log = self.dir / "tries.txt", self.healthy()
        plain = self.stub.read_text()
        for hangs, code in ((1, 0), (2, 2)):
            tries.write_text("")
            self.stub.write_text(plain.replace(f'exit "$(cat "{self.code}")"', f'echo x >> "{tries}"\n[ "$(wc -l < "{tries}")" -gt {hangs} ] || sleep 60\nexit 0'))
            began = time.monotonic()
            got, printed, result = self.run_gate(log, more="EXIT_LIMIT=1\n")
            self.assertEqual((got, len(tries.read_text().split()), "a second try, the first hung at its exit" in printed.splitlines()[-1]), (code, 2, True), printed)
            self.assertLess(time.monotonic() - began, 50)
            self.assertEqual("the run said its end and had not ended 1 s later" in [f["text"] for f in result["findings"]], code == 2, printed)
        # Anything else that is wrong with the first run is the verdict, though a second one would be healthy.
        spoiled = self.dir / "spoiled.log"
        for name in ("verifier-failed", "one-passed-over", "short-count", "an-error"):
            self.assertIn(name, STOCK)
            tries.write_text("")
            spoiled.write_text(oracle_fake.SPOILS[name][2](log))
            self.stub.write_text(plain.replace(f'cat "{self.log}"', f'echo x >> "{tries}"\n[ "$(wc -l < "{tries}")" -gt 1 ] && cat "{self.log}" || cat "{spoiled}"').replace(
                f'exit "$(cat "{self.code}")"', f'[ "$(wc -l < "{tries}")" -gt 1 ] || sleep 60\nexit 0'))
            got, printed, _ = self.run_gate(log, more="EXIT_LIMIT=1\n")
            self.assertEqual((got in (2, 3), len(tries.read_text().split()), "more than that is wrong with it" in printed), (True, 1, True), f"{name}: {printed}")
        # The second try has an expectation of its own: where none can be written, the first one's does not stand in for it.
        tries.write_text("")
        self.stub.write_text(plain.replace(f'exit "$(cat "{self.code}")"', f'echo x >> "{tries}"\n[ "$(wc -l < "{tries}")" -gt 1 ] || sleep 60\nexit 134'))
        shim = self.dir / "shims/python3"
        shim.write_text(f'#!/bin/sh\nif [ "$2" = expect ] && [ "$(wc -l < "{tries}")" -gt 1 ]; then exit 137; fi\nexec "{sys.executable}" "$@"\n')
        shim.chmod(0o755)
        got, printed, _ = self.run_gate(log, more="EXIT_LIMIT=1\n")
        shim.unlink()
        self.assertEqual((got, len(tries.read_text().split()), "no expectation was written" in printed), (2, 2, True), printed)
        # A run that does not say its end is not stopped by the limit.
        tries.write_text("")
        self.stub.write_text(plain.replace(f'cat "{self.log}"', f'echo x >> "{tries}"; sleep 3; cat "{self.log}"'))
        self.assertEqual((self.run_gate(log, more="EXIT_LIMIT=1\n")[0], len(tries.read_text().split())), (0, 1))

    def test_a_run_stopped_from_outside(self):
        """A TERM to the launcher alone is a FAIL and no second try, though the program had said all of a healthy run and ends with 0 on it."""
        tries = self.dir / "tries.txt"
        self.stub.write_text(self.stub.read_text().replace(f'exit "$(cat "{self.code}")"',
                                                           f'echo x >> "{tries}"\ntrap "exit 0" TERM\nkill -TERM "$PPID"\nsleep 20 & wait\nexit 0'))
        code, printed, result = self.run_gate(self.healthy())
        self.assertEqual((code, len(tries.read_text().split())), (2, 1), printed)
        self.assertIn("143", " ".join(f["text"] for f in result["findings"]))

    def test_a_stop_takes_the_whole_group(self):
        """run_to_its_end.py hands on the program's code and leaves no child of a wrapper it stops."""
        tool, log = ROOT / "tools/run_to_its_end.py", self.dir / "end.log"
        def of(script):
            """Return (exit code, output) of SCRIPT under a limit of one second."""
            run = subprocess.run([sys.executable, tool, log, "1", "sh", "-c", script], stdout=subprocess.PIPE, text=True, timeout=40)
            return run.returncode, run.stdout
        self.assertEqual(of("echo a; printf 'exit: reason=x\\r\\nb'; exit 3"), (3, "a\nexit: reason=x\nb"))
        self.assertRegex(log.read_text(), r"\Aa\nexit: reason=x\nb\n\[psx-oracle\] cores: nothing was seen of the run's threads, over \d s\n\Z")   # nobody looks in the first second
        self.assertEqual(of("kill -9 $$")[0], 137)
        code, said = of(f"sleep 60 & echo $! > '{self.dir}/child'; echo exit: reason=x; wait")
        self.assertEqual((code, said.splitlines()[-1]), (124, "[psx-oracle] stopped: the run said its end and had not ended 1 s later"))
        self.assertFalse(alive((self.dir / "child").read_text().strip()))

    def test_a_signal_to_the_launcher_ends_the_group(self):
        """A TERM, INT or HUP to run_to_its_end.py alone ends the program and what it started, by force where that is needed, and one ignored from the start does nothing."""
        tool, log = ROOT / "tools/run_to_its_end.py", self.dir / "end.log"
        wrapper = "sleep 60 & echo $!; wait"
        # openpete's way: it takes the signal, ends in good order and says 0.
        polite = "trap 'exit 0' TERM; " + wrapper
        # A child that ignores TERM in a wrapper that does not, its output its own.
        deaf = "(trap '' TERM; echo deaf >&3; exec sleep 60 3>&-) 3>&1 >/dev/null 2>&1 & echo $!; wait"
        # A program that takes the signal again would end by it, were the launcher to pass on one it was started to ignore.
        keep = f"""exec {sys.executable} -c 'import signal, sys, time
for n in (signal.SIGHUP, signal.SIGINT): signal.signal(n, signal.SIG_DFL)
print("0", flush=True); time.sleep(1); sys.exit(3)'"""
        # What this test was started with ignored, a background job's HUP or INT, does not count: each case sets its own.
        for number, script, code, before in ((signal.SIGTERM, wrapper, 143, signal.SIG_DFL), (signal.SIGINT, wrapper, 130, signal.default_int_handler),
                                             (signal.SIGHUP, wrapper, 129, signal.SIG_DFL), (signal.SIGTERM, deaf, 143, signal.SIG_DFL),
                                             (signal.SIGTERM, polite, 143, signal.SIG_DFL),
                                             (signal.SIGHUP, keep, 3, signal.SIG_IGN), (signal.SIGINT, keep, 3, signal.SIG_IGN)):
            held = signal.signal(number, before)
            run = subprocess.Popen([sys.executable, tool, log, "1", "sh", "-c", script], stdout=subprocess.PIPE, text=True)
            signal.signal(number, held)
            said = [run.stdout.readline().strip() for _ in range(2 if script == deaf else 1)]
            child = next(line for line in said if line.isdigit())
            run.send_signal(number)
            self.assertEqual(code_of(run), code, (number, script))
            run.stdout.close()
            self.assertFalse(child != "0" and alive(child), (number, script))
            self.assertEqual(f"ended from outside: signal {number}," in log.read_text(), code > 128, (number, script))

    def test_a_signal_before_the_launcher_is_ready(self):
        """A signal the program sends as its first act, the loss of the launcher's output, and a log that takes no more leave no program behind."""
        tool, log = ROOT / "tools/run_to_its_end.py", self.dir / "end.log"
        # At the worst moment there is, whatever the machine's load: the program runs, and nobody passes a signal on yet.
        code = ("import os, signal, sys; sys.path.insert(0, 'tools'); from run_to_its_end import Group\n"
                "group = Group(['sleep', '20'], None); os.kill(os.getpid(), signal.SIGTERM); group.take_signals(); group.ended(); print(group.stopped)")
        run = subprocess.run([sys.executable, "-c", code], cwd=ROOT, stdout=subprocess.PIPE, text=True, timeout=40)
        self.assertEqual((run.returncode, run.stdout), (0, "143\n"))
        for _ in range(20):
            run = subprocess.run([sys.executable, tool, log, "1", "sh", "-c", 'echo $$; kill -TERM "$PPID"; exec sleep 60'], stdout=subprocess.PIPE, text=True, timeout=40)
            self.assertEqual(run.returncode, 143)   # first: a launcher that died too early has handed on no number
            self.assertFalse(alive(run.stdout.strip()))
        run = subprocess.Popen([sys.executable, tool, log, "1", "sh", "-c", "echo $$; for i in $(seq 400); do sleep 0.05; echo x; done"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        child = run.stdout.readline().strip()
        run.stdout.close()
        self.assertEqual((code_of(run), alive(child), run.stderr.read()), (143, False, ""))
        run.stderr.close()
        run = subprocess.run([sys.executable, tool, "/dev/full", "1", "sh", "-c", f"echo $$ > '{self.dir}/child'; echo x; exec sleep 60"], stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, text=True, timeout=40)
        self.assertEqual((run.returncode, "No space left" in run.stderr, alive((self.dir / "child").read_text().strip())), (1, True, False), run.stderr)
        # No stdout from the start, and one lost while the program is silent, noticed at the launcher's own last line.
        run = subprocess.run(["sh", "-c", f"exec '{sys.executable}' '{tool}' '{log}' 1 sh -c 'echo $$ > \"{self.dir}/child\"; echo x; exec sleep 60' >&-"],
                             stderr=subprocess.PIPE, text=True, timeout=40)
        self.assertEqual((run.returncode, alive((self.dir / "child").read_text().strip())), (1, False), run.stderr)
        run = subprocess.Popen([sys.executable, tool, log, "1", "sh", "-c", "echo $$; exec sleep 60"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        child = run.stdout.readline().strip()
        run.stdout.close()
        run.send_signal(signal.SIGTERM)
        self.assertEqual((code_of(run), alive(child), run.stderr.read()), (143, False, ""))
        run.stderr.close()

    @unittest.skipUnless(os.path.exists("/proc/self/schedstat"), "the system does not say how long a thread waited for a core")
    def test_the_launcher_says_who_waited_for_a_core(self):
        """The log ends with the seconds the command's threads ran and waited for a core: every thread of every process it starts, to its end, and nobody else's."""
        core, log = str(min(os.sched_getaffinity(0))), self.dir / "cores.log"
        # Three threads beside an idle first one, in a process the command starts, each until it has had one second of the core they share.
        work = ("import hashlib, threading, time\ndef one():\n    while time.thread_time() < 1.0: hashlib.sha256(bytes(1 << 20)).digest()\n"
                "for t in [threading.Thread(target=one) for _ in range(3)]: t.start()")
        other = subprocess.Popen(["taskset", "-c", core, "sh", "-c", "while :; do :; done"])
        try:
            run = subprocess.run([ROOT / "tools/run_to_its_end.py", log, "5", "taskset", "-c", core, "sh", "-c", '"$0" -c "$1" & wait', sys.executable, work], stdout=subprocess.PIPE)
        finally:
            other.kill()
            other.wait()
        said = re.search(rb"\n\[psx-oracle\] cores: the run's threads ran (\d+\.\d) s and waited (\d+\.\d) s for a core, over \d+ s\n\Z", log.read_bytes())
        self.assertEqual((run.returncode, run.stdout), (0, b""))
        self.assertIsNotNone(said, log.read_text())
        ran, waited = float(said[1]), float(said[2])
        self.assertTrue(1.8 <= ran <= 3.7, said[0])   # up to the last second is missing
        self.assertGreater(waited, ran, "three threads and another's loop on one core wait longer than they run")

    def test_what_the_launcher_sees(self):
        """Every thread of the session's processes is noted; one without figures is left out alone; a run nobody saw anything of still gets the last line."""
        import run_to_its_end as launcher
        proc = self.dir / "proc"
        for pid, session, threads in ((5, 5, {5: "2000000000 500000000 9", 6: None, 7: "1000000000 1000000000 9"}), (8, 5, {8: "0 1500000000 1"}), (9, 4, {9: "7000000000 0 1"}), (10, 5, {10: "x"})):
            for thread, said in threads.items():
                (proc / f"{pid}/task/{thread}").mkdir(parents=True)
                if said is not None:
                    (proc / f"{pid}/task/{thread}/schedstat").write_text(said)
            (proc / f"{pid}/stat").write_text(f"{pid} (a) b) S 1 {pid} {session} 0")
        (proc / "11").mkdir()
        (proc / "uptime").write_text("")
        for look, line in ((True, "cores: the run's threads ran 3.0 s and waited 3.0 s for a core, over 0 s"), (False, "cores: nothing was seen of the run's threads, over 0 s")):
            with unittest.mock.patch.object(launcher.Waiting, "PROC", str(proc)):
                waiting = launcher.Waiting(5)
                if look:
                    waiting.look()
                    self.assertEqual(sorted(waiting.seen), [f"{proc}/5/task/5", f"{proc}/5/task/7", f"{proc}/8/task/8"])
                waiting.start()
                self.assertEqual(waiting.line().decode(), f"\n[psx-oracle] {line}\n")

    def test_the_launcher_ends_whatever_holds_it(self):
        """One second after the KILL a stopped launcher ends, though a child that left the group holds the pipe, or nobody reads what it writes."""
        tool = ROOT / "tools/run_to_its_end.py"
        away = f"{sys.executable} -c 'import os, time; os.setsid(); print(os.getpid(), flush=True); time.sleep(60)' & wait"
        flood = "echo $$; head -c 1000000 /dev/zero | tr '\\0' x; sleep 60"
        runs = []
        for name, script in (("away", away), ("flood", flood)):
            log = self.dir / f"{name}.log"
            run = subprocess.Popen([sys.executable, tool, log, "1", "sh", "-c", script], stdout=subprocess.PIPE)
            runs.append((name, log, run, int(run.stdout.readline())))
        time.sleep(1)   # the flood has filled the pipe
        began = time.monotonic()
        for _, _, run, _ in runs:
            run.send_signal(signal.SIGTERM)
        try:
            for name, log, run, child in runs:
                self.assertEqual(code_of(run), 143, name)
                self.assertIn(b"ended from outside: signal 15,", log.read_bytes()[-200:], name)
                self.assertEqual(alive(child), name == "away", name)
        finally:
            for name, _, run, child in runs:
                run.stdout.close()
                if name == "away" and alive(child):
                    os.kill(child, signal.SIGKILL)
        self.assertLess(time.monotonic() - began, 20)

    def test_a_stop_is_marked_before_it_is_sent(self):
        """The program may end by the signal at once: the launcher knows by then that it was stopped."""
        code = ("import sys; sys.path.insert(0, 'tools'); from run_to_its_end import Group\n"
                "group = Group(['true'], None); seen = []; group.send = lambda number: seen.append(group.stopped)\n"
                "group.stop(15); group.stop(1); print(seen, group.stopped)")
        self.assertEqual(subprocess.run([sys.executable, "-c", code], cwd=ROOT, stdout=subprocess.PIPE, text=True, timeout=40).stdout, "[143, 143] 143\n")

    def kinds(self):
        """Yield (kind, game, environment, arguments, recipe lines, owed checks, words passed) of tests/harness/oracle_rows.tsv."""
        for line in (ROOT / "tests/harness/oracle_rows.tsv").read_text().splitlines():
            if line.startswith("#"):
                continue
            kind, game, call, owed, passed = line.split("\t")
            words, more = call.split(), ""
            for own in ("REFERENCE_CLOCK=1", "LOAD_WINDOWS=1"):
                if own in words:
                    words.remove(own)
                    more += own + "\n"
            if "CARD" in words:
                words.remove("CARD")
                card = self.dir / "card.mcd"
                card.write_bytes(bytes(131072))
                more += f'CARD1_FIXTURE="{card}"\nCARD1_END="{card}"\n'
            env = dict(w.split("=", 1) for w in words if re.match(r"[A-Z_]+=", w))
            yield kind, game, env, [w for w in words if not re.match(r"[A-Z_]+=", w)], more, owed.split(), passed.split()

    def was_passed(self):
        """Return the arguments the stub was given, and the OPENPETE_ variables but the test's own as a set."""
        said = self.args.read_text()
        for path, name in ((self.golden, "GOLDEN"), (self.disc, "DISC")):
            said = said.replace(str(path), name)
        said = re.sub(r"\S+/psx-oracle-card\.\w+/", "CARD/", said).replace("\n\n", "\n''\n")
        own = re.compile(r"OPENPETE_(SANDBOX|CARD_DIR|CARD_GUARD|BACKGROUND|THREAD_ROLE_REPORT|ORACLE_RESULT|BIN|BIOS)")
        return said.split(), {x for x in self.given.read_text().splitlines() if not own.match(x)}

    def clock_sidecars(self):
        """Give the golden the three sidecars a clock row needs, and its manifest with them."""
        for side, row in (("vblpos", "0 0 5 irq 0x1 - 0 0x1 0 1 100"), ("spuq", "0 0 5 setkey 0x1 0x2 100 1 1"), ("spureg", "0 0 5 0 kon 0x1 0x2 - 100")):
            self.side(side, "psxtrace-%s 1 build=%s\n%s\n# rows=1 records=40\n" % (side, self.id, row))
        self.memory(True)
        self.manifest()

    def memory(self, there):
        """Give the golden the hashes of further RAM that the made-up clock rows compare, or take them away; its manifest is the caller's to write."""
        side = Path(f"{self.golden}.mem")
        side.unlink(missing_ok=True)
        if there:
            rows = "".join(f"{n} {n} {n + 1:016x}\n" for n in range(oracle_fake.RECORDS))
            self.side("mem", f"psxtrace-mem 1 build={self.id} fold=fnv1a64-u32 80010000:80010060\n{rows}# rows={oracle_fake.RECORDS}\n")

    def test_each_kind_owes_its_checks(self):
        """Each kind of row owes exactly the checks written down for it, and is red without the evidence of any."""
        self.clock_sidecars()
        for kind, game, env, args, more, owed, passed in self.kinds():
            with self.subTest(kind=kind):
                self.memory(kind in ("clock", "windows"))
                self.golden_of(game)
                log = self.healthy(kind if kind in oracle_fake.ROWS else "stock", 21 if kind == "short" else None)
                code, printed, result = self.run_gate(log, *args, env=env, more=more, game=game)
                self.assertEqual(code, 4 if kind == "short" else 0, printed)
                self.assertEqual(result["owed"], owed)
                at = passed.index("...")
                last = next((n for n, w in enumerate(passed) if w.startswith("OPENPETE_")), len(passed))
                self.assertEqual(self.was_passed(), (passed[:at] + EVERY + passed[at + 1:last], EVERY_SET | set(passed[last:])))
                for line in oracle_fake.ROWS.get(kind, ({}, ""))[1].splitlines(keepends=True):
                    code = self.run_gate(log.replace(line.replace("@n@", str(oracle_fake.RECORDS)), ""), *args, env=env, more=more, game=game)[0]
                    self.assertIn(code, (2, 3), f"passes without {line!r}")

    def test_windows_need_the_clock(self):
        """A recipe that asks for load windows alone is refused; one that replays the clock alone has none."""
        self.clock_sidecars()
        log = self.healthy("clock")
        code, printed, _ = self.run_gate(log, more="LOAD_WINDOWS=1\n")
        self.assertEqual((code, "LOAD_WINDOWS without REFERENCE_CLOCK" in printed), (2, True), printed)
        code, printed, result = self.run_gate(log, more="REFERENCE_CLOCK=1\n")
        self.assertEqual((code, "load-windows" in result["owed"]), (0, False), printed)

    def test_card_is_compared(self):
        """A card openpete leaves with one byte changed is red."""
        for kind, game, env, args, more, *_ in self.kinds():
            if kind != "card":
                continue
            self.golden_of(game)
            other = self.dir / "other.mcd"
            other.write_bytes(b"x" + bytes(131071))
            more = re.sub(r'CARD1_END=.*', f'CARD1_END="{other}"', more)
            self.assertEqual(self.run_gate(self.healthy("card"), *args, env=env, more=more, game=game)[0], 2)

    def test_a_card_and_a_short_run(self):
        """A run asked to end early has not reached the card the reference left: it says so, and is no failure by it."""
        self.golden_of("spyro-2")
        card, end = self.dir / "card.mcd", self.dir / "end.mcd"
        card.write_bytes(bytes(131072))
        end.write_bytes(b"x" + bytes(131071))
        more = f'CARD1_FIXTURE="{card}"\nCARD1_END="{end}"\n'
        short = self.healthy("card", reached=21)
        code, _, result = self.run_gate(short, "--truncate", "9", more=more, game="spyro-2")
        self.assertEqual((code, [n for n in result["notes"] if n.startswith("card image")]), (4, ["card image: not compared, since the run was asked to end before the recording"]), result)

    def test_a_golden_by_hand(self):
        """A golden given by hand is judged by no other recording's card."""
        self.golden_of("spyro-2")
        other = self.dir / "golden2.bin"
        for path in self.dir.glob("golden.bin*"):
            shutil.copy(path, self.dir / path.name.replace("golden.bin", "golden2.bin"))
        code, printed, _ = self.run_gate(self.healthy("card"), other, more=f'CARD1_FIXTURE="{self.dir}/card.mcd"\n', game="spyro-2")
        self.assertEqual((code, "whose card the run would be judged by" in printed), (2, True), printed)

    def test_an_option_twice(self):
        """An option of the gate that is given twice is refused: the second would decide unseen."""
        for args, script in ((("--truncate", "9", "--truncate", "8"), GATE), (("9", "--truncate", "8"), "scripts/lib/oracle_call.sh"), (("--game", "spyro-2"), GATE)):
            code, printed, _ = self.run_gate(self.healthy(reached=9), *args, script=script)
            self.assertEqual((code, " is given twice" in printed), (2, True), printed)

    def test_golden_of_short_or_broken_files(self):
        """A golden with another record count, or without a sidecar the recipe records, is refused."""
        self.assertEqual(self.run_gate(self.healthy(), more="FRAMES=41\n")[0], 2)
        # With a manifest that agrees, the gate's own look at the files is what refuses.
        self.manifest(records=41)
        code, printed, _ = self.run_gate(self.healthy(), more="FRAMES=41\n")
        self.manifest()
        manifest = Path(f"{self.golden}.json")
        whole = manifest.read_text()
        self.assertEqual((code, "holds 40 records, the recipe " in printed), (2, True), printed)
        for side, says in (("gte", "has no .gte sidecar"), ("vsync", f"are missing: {self.golden}.vsync")):
            path = Path(f"{self.golden}.{side}")
            text = path.read_text()
            path.unlink()
            held = json.loads(whole)
            del held["files"][path.name]
            manifest.write_text(json.dumps(held))
            self.pin()
            code, printed, _ = self.run_gate(self.healthy())
            self.assertEqual((code, says in printed), (2, True), printed)
            path.write_text(text)

    def test_evidence_is_the_runs_own(self):
        """What another run writes at the caller's path while this one runs is not judged: this one says nothing of a run."""
        shared = self.dir / "shared.log"
        (self.dir / "other.txt").write_text(self.healthy())
        # A gate that keeps its log there clears the file when it opens it, and reads what openpete prints only then:
        # past more lines than the pipes between them hold, the file is open. The other run then writes over its beginning.
        self.stub.write_text(f'#!/bin/sh\nyes x | head -c 1000000\ncat "{self.dir}/other.txt" 1<> "$OPENPETE_ORACLE_LOG"\nexit 0\n')
        code, printed, _ = self.run_gate("", env={"OPENPETE_ORACLE_LOG": str(shared)})
        self.assertEqual(code, 2, printed)
        self.assertEqual({line for line in shared.read_text().splitlines() if line and "] cores: " not in line}, {"x"})

    def test_the_reference_card_is_not_overwritten(self):
        """OPENPETE_ORACLE_CARD_OUT naming the reference's card does not turn a difference into a match."""
        self.golden_of("spyro-2")
        card, end = self.dir / "card.mcd", self.dir / "end.mcd"
        card.write_bytes(bytes(131072))
        end.write_bytes(b"x" + bytes(131071))
        more = f'CARD1_FIXTURE="{card}"\nCARD1_END="{end}"\n'
        self.assertEqual(self.run_gate(self.healthy("card"), more=more, game="spyro-2", env={"OPENPETE_ORACLE_CARD_OUT": str(end)})[0], 2)

    def test_modes_of_somebody_else(self):
        """The re-extract's switch, the log's level, a configuration and another module or timing from outside are refused; a guard that is on is owed."""
        for knob in ("OPENPETE_HEADLESS_REEXTRACT", "OPENPETE_LOG", "OPENPETE_LOG_FILE", "OPENPETE_CONFIG", "OPENPETE_RUN_RECOMP", "OPENPETE_LOAD_DELAY",
                     "OPENPETE_SCHED_BOOT_OWN"):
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
                    ["--", "a\n[psx-oracle] verdict: PASS"], ["a\n[psx-oracle] verdict: PASS"]):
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
        for flag in ("--psxtrace-verify", "--psxtrace-keep-going", "--frame-limit", "--max-runtime-seconds", "--disc", "--game", "--config", "--log-level",
                     "--log-file", "--no-log-file", "--log-format", "--recomp-module", "--load-delay", "--seed-ram", "--seed-cpu", "--test-recomp-call",
                     "--state-load-input", "--help", "--version"):
            for args in ([flag, "9"], [flag + "=9"]):
                code, printed, _ = self.run_gate(log, "--", *args)
                self.assertEqual(code, 2, args)
                self.assertIn("cannot be forwarded", printed)

    def tree(self, game):
        """Return a checkout of its own games, pins and tools; the rest is linked."""
        tree = self.dir / "tree"
        if not tree.exists():
            shutil.copytree(ROOT / "tools", tree / "tools", ignore=shutil.ignore_patterns("__pycache__"))
            (tree / "baselines").symlink_to(self.links / "baselines")
            for part in ("scripts", "tests", "packaging"):
                (tree / part).symlink_to(ROOT / part)
        (tree / f"games/{game}").mkdir(parents=True, exist_ok=True)
        return tree

    def test_which_list(self):
        """A row takes the list named after its reference and golden, on the recorded clock as without it, and none where there is none."""
        self.clock_sidecars()
        tree = self.tree("spyro-1")
        lists = tree / "games/spyro-1/manifest/tolerated"
        lists.mkdir(parents=True)
        def named(**k):
            """Return the list the gate says it holds the run to."""
            return re.search(r"tolerated differences: (\S+)", self.run_gate(self.healthy(), cwd=tree, **k)[1])[1]
        clock = {"OPENPETE_ORACLE_CLOCK": "1"}
        for there in ("golden.toml", "golden-clock.toml"):
            (lists / there).write_text("")
            self.assertEqual((named(), named(env=clock)), ("strict", "strict"), there)
        (lists / "ares-golden.toml").write_text("")
        self.assertEqual((named(), named(env=clock)), ("games/spyro-1/manifest/tolerated/ares-golden.toml",) * 2)

    def test_numbers_go_by_the_reference(self):
        """A golden of a reference this checkout builds is held to that reference's numbers wherever its file lies."""
        rows = oracle_fake.oracle_replay.read_file(oracle_fake.replay_file())
        for name, code in (("ares/golden stock", 0), ("golden stock", 2)):
            with tempfile.NamedTemporaryFile("w", suffix=".txt") as file:
                oracle_fake.oracle_replay.write_file(file.name, {name: rows[name]})
                got, printed, _ = self.run_gate(self.healthy(), more=f'REPLAY="{file.name}"\n')
                self.assertEqual(got, code, printed)

    def test_numbers_are_stored_from_a_judged_run_alone(self):
        """oracle_replay.py write takes the log of a whole run of that row whose sole findings are the stored numbers, with a sentence; anything else leaves the file as it was."""
        file, said, ran = self.dir / "replay.txt", self.dir / "said.json", self.dir / "ran.log"
        row, cause = "ares/golden stock", "the wait loop polls the drive once more"
        def judged(log, *args, env=None):
            """Run the gate on LOG against the file, keep its verdict as `said` and its log as `ran`, and return (exit code, verdict)."""
            code, _, result = self.run_gate(log, *args, more=f'REPLAY="{file}"\n', env={"OPENPETE_ORACLE_LOG": str(ran), **(env or {})})
            said.write_text(json.dumps(result))
            return code, result
        def write(log=ran, name=row, result=said, why=cause):
            """Return why `write` refused and left the file as it was, or 0 when it wrote or had nothing to change."""
            before = file.read_text()
            run = subprocess.run([sys.executable, ROOT / "tools/oracle_replay.py", "write", log, file, name, result, why], capture_output=True, text=True)
            self.assertTrue(run.returncode in (0, 2) and (run.returncode == 0 or file.read_text() == before), run.stderr)
            return run.stderr if run.returncode else 0
        def fresh():
            """Lay down a file whose numbers the healthy run does not say."""
            shutil.copy(oracle_fake.replay_file(True), file)
        fresh()
        code, good = judged(self.healthy())
        self.assertEqual((code, {f["check"] for f in good["findings"]}), (2, {"replay"}))
        more = {"level": "VACUOUS", "check": "music", "kind": "", "text": "x"}
        for other, why in (({"log": "0" * 64}, "is not the verdict of"), ({"ran": good["ran"][1:]}, "did not run: " + good["ran"][0]), ({"owed": [], "ran": []}, "did not run"),
                           ({"findings": [*good["findings"], more]}, "more than the stored numbers, which comes first: music"), ({"with": ["--no-lod"]}, "it was given: --no-lod"),
                           ({"allowed": ["OPENPETE_LOAD_DELAY=1: why"]}, "it was given: OPENPETE_LOAD_DELAY"), ({"replay": good["replay"].replace("stock", "clock")}, "judged by ares/golden clock"),
                           ({"replay": f"/none:{row}"}, "of /none, not by"), ({"records": good["records"] - 1}, "records"), ({"records": 0, "golden_records": 0}, "compared 0 of 0")):
            said.write_text(json.dumps({**good, **other}))
            self.assertIn(why, str(write()), other)
        said.write_text("{}")
        self.assertIn("is no verdict of the gate", str(write()))
        said.write_text(json.dumps(good))
        self.assertIn("No such file", str(write(result=self.dir / "none.json")))
        self.assertIn("judged by", str(write(name="ares/golden clock")))
        for why in ("", "because", "one line and\nanother line of it"):
            self.assertIn("is no sentence", str(write(why=why)))
        self.assertEqual(write(), 0)
        self.assertIn(f"[{row}]\ncause: {cause}\n", file.read_text())
        self.assertEqual(judged(self.healthy())[0], 0)
        stored = file.read_text()
        self.assertEqual((write(why="a sentence for no change at all"), file.read_text()), (0, stored))
        # Real verdicts: a run cut short, one with a fault beside the numbers, one that was given a flag.
        for log, args, why in ((self.healthy(reached=9), ("--truncate", "9"), "before the golden did"), (self.healthy(), ("--", "--no-lod"), "it was given: --no-lod"),
                               (self.healthy().replace("said 0 error(s)", "said 1 error(s)"), (), "more than the stored numbers")):
            fresh()
            self.assertNotEqual(judged(log, *args)[0], 0)
            self.assertIn(why, str(write()), args)
        # A run ahead names its depth in its row, and every record is compared on request.
        self.assertEqual(judged(self.healthy("runahead"), "--", "--runahead", "2", env={"PSXTRACE_KEEP_GOING": "1"})[0], 2)
        self.assertEqual(write(name=f"{row} runahead 2"), 0)

    def test_the_scratch_card_can_be_written(self):
        """A read-only fixture is copied to a card the game can save on; the fixture itself stays as it was."""
        self.golden_of("spyro-2")
        card, saw = self.dir / "read-only.mcd", self.dir / "mode"
        card.write_bytes(bytes(131072))
        card.chmod(0o444)
        look = f'#!/bin/sh\nfor a in "$@"; do case "$a" in */card1.mcr) stat -c %A "$a" > "{saw}" ;; esac; done\n'
        self.stub.write_text(self.stub.read_text().replace("#!/bin/sh\n", look, 1))
        self.run_gate(self.healthy("card"), more=f'CARD1_FIXTURE="{card}"\n', game="spyro-2")
        self.assertEqual((saw.read_text()[1:3], card.stat().st_mode & 0o777), ("rw", 0o444))

    def test_runahead_has_its_own_numbers(self):
        """A run ahead is held to the numbers of its depth, and is red without them, though the row's plain ones stand there."""
        rows = oracle_fake.oracle_replay.read_file(oracle_fake.replay_file())
        for name, code in (("ares/golden stock runahead 2", 0), ("ares/golden stock", 2)):
            with tempfile.NamedTemporaryFile("w", suffix=".txt") as file:
                oracle_fake.oracle_replay.write_file(file.name, {name: rows[name]})
                got, printed, _ = self.run_gate(self.healthy("runahead"), "--", "--runahead", "2", more=f'REPLAY="{file.name}"\n')
                self.assertEqual(got, code, f"{name}: {printed}")

    def test_every_sidecar_is_needed(self):
        """Each sidecar the recipe's options record must be there, and the clock row's three."""
        code, printed, _ = self.run_gate(self.healthy(), env={"OPENPETE_ORACLE_CLOCK": "1"})
        self.assertEqual((code, f"no {self.golden}.vblpos" in printed), (2, True), printed)
        import sidecar_check
        self.assertEqual(set(sidecar_check.RECORDS.values()), {k.split()[0] for k in sidecar_check.FORMS} - {"movie"})
        kept, whole = Path(f"{self.golden}.json"), json.loads(Path(f"{self.golden}.json").read_text())
        for flag, side in sidecar_check.RECORDS.items():
            if Path(f"{self.golden}.{side}").exists() or flag == "--vblpos":   # the clock's is asked for above
                continue
            # A manifest that names the option and not the file it makes.
            kept.write_text(json.dumps({**whole, "capture_args": [*whole["capture_args"], flag, "1"]}))
            self.pin()
            code, printed, _ = self.run_gate(self.healthy(), more=f"CAPTURE_ARGS+=({flag} 1)\n")
            self.assertEqual((code, f"are missing: {self.golden}.{side}" in printed), (2, True), f"{flag}: {printed}")
            # Nobody is told to delete a recording.
            self.assertIn("delete none", printed)

    def test_the_build_is_held(self):
        """The gate does not start on a program whose build directory a build holds."""
        with tempfile.TemporaryDirectory() as d:
            shim = Path(d)
            (shim / "python3").write_text(f'#!/bin/sh\ncase "$1" in *build_lock.py) exit 75 ;; esac\nexec "{sys.executable}" "$@"\n')
            (shim / "python3").chmod(0o755)
            self.assertEqual(self.run_gate(self.healthy(), env={"PATH": f"{shim}:{os.environ['PATH']}"})[0], 75)

    def run_plain(self, log, code=0, env=None, game="spyro-1", more="", module=()):
        """Judge LOG as a package's own run, in a tree whose recipe names the made-up golden and ends with MORE; MODULE is the one the caller names. Return (exit code, output)."""
        tree = self.tree(game)
        (tree / f"games/{game}/oracle.conf").write_text(
            identity.RECIPE.format(reference="ares", golden=self.golden, disc=self.disc, args=" ".join(identity.ARGS), anchor="0x80010200")
            + f'MODE_RT_CLEARED_MIN=1\nREADS_RT_CLEAR_MAX=0\nREPLAY="{oracle_fake.replay_file()}"\n' + more)
        self.log.write_text(log)
        full = {k: v for k, v in os.environ.items() if not k.startswith("OPENPETE_") or k == "OPENPETE_BIOS_SHA256"}
        full.update({"OPENPETE_BIOS": str(self.bios), **(env or {})})
        run = subprocess.run([ROOT / "scripts/lib/oracle_plain.sh", game, self.stub, self.golden, str(code), self.log, *module], cwd=tree, env=full, text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return run.returncode, self.without_image(run.stdout)

    def plain(self, row="psycross"):
        """Return the log of a healthy run of a package, which brings up no native renderer."""
        log = self.healthy(row)
        return log if row == "psycross" else oracle_fake.drop("native-feed: captures")(log)

    def test_plain_module(self):
        """A package's run is of the module its launcher names, not of whichever it attached; where none lies beside the program and none is named, it is not judged."""
        self.golden_of("spyro-1")
        own, other = self.dir / "library/own.so", self.dir / "library/other.so"
        own.parent.mkdir()
        shutil.copy(self.module, own)
        other.write_text("another module")
        log = self.plain().replace(str(self.module), str(own))
        self.module.unlink()
        self.assertEqual([self.run_plain(log, module=m)[0] for m in ((own,), (other,), (), (self.dir / "gone.so",))], [0, 2, 2, 2])

    def test_plain_judge_on_the_clock(self):
        """A recipe on the recorded clock owes the package's run the clock replay and its own numbers; a run without the replay is red."""
        self.golden_of("spyro-1")
        self.clock_sidecars()
        code, printed = self.run_plain(self.plain("clock"), more="REFERENCE_CLOCK=1\n")
        self.assertEqual(code, 0, printed)
        self.assertIn(self.run_plain(self.plain(), more="REFERENCE_CLOCK=1\n")[0], (2, 3))
        self.assertEqual(self.run_plain(self.plain("clock"))[0], 2)

    def test_plain_settings(self):
        """What a package's run is started with is what the gate starts the row with: the clock where the recipe replays it, the row's list where it has one."""
        self.golden_of("spyro-1")
        strict = ["OPENPETE_GTE_HASH=1", "OPENPETE_PSXTRACE_RATCHET=strict"]
        for game, more, want in (("spyro-1", "", []), ("spyro-1", "REFERENCE_CLOCK=1\n", ["OPENPETE_PSXTRACE_CLOCK_REPLAY=1"]), ("spyro-3", "", ["OPENPETE_S3_SCAN_WATCH=1"])):
            self.run_plain("", game=game, more=more)
            self.assertEqual(self.settings(game), strict + want)
        lists = self.tree("spyro-1") / "games/spyro-1/manifest/tolerated"
        lists.mkdir(parents=True)
        (lists / "ares-golden.toml").write_text("")
        self.assertEqual(self.settings("spyro-1")[1], "OPENPETE_PSXTRACE_RATCHET=games/spyro-1/manifest/tolerated/ares-golden.toml")

    def test_plain_store_watch(self):
        """A package's Spyro 3 owes the report of the watch over the code its scans hash."""
        self.golden_of("spyro-3")
        code, printed = self.run_plain(self.plain(), game="spyro-3")
        self.assertEqual((code, "FAIL antipiracy: anti-piracy: the store watch did not report 0 hits" in printed), (2, True), printed)
        watched = oracle_fake.sub("^music: summary", "[s3-scan] watch: in-range stores=7 hits=0 (recompiler=0)\nmusic: summary")(self.plain())
        self.assertEqual(self.run_plain(watched, game="spyro-3")[0], 0)

    def settings(self, game):
        """Return the lines of --env for GAME in the tree run_plain() made."""
        return subprocess.run([ROOT / "scripts/lib/oracle_plain.sh", "--env", game, self.golden], cwd=self.dir / "tree", check=True,
                              stdout=subprocess.PIPE, text=True).stdout.splitlines()

    def test_plain_judge(self):
        """A package's run is judged by the same program as a row of the gate, and is green only when healthy."""
        log = self.plain()
        for game in ("spyro-1", "spyro-2"):
            shutil.rmtree(self.dir / "tree", ignore_errors=True)
            self.golden_of(game)
            code, printed = self.run_plain(log, game=game)
            self.assertEqual(code, 0, printed)
            self.assertNotIn("with:", printed.strip().splitlines()[-1])
        shutil.rmtree(self.dir / "tree")
        self.golden_of("spyro-1")
        for name in ("verifier-failed", "short-count", "schedule-wait-left", "sidecar-cut", "constant-region", "no-music-line", "no-module", "other-golden"):
            self.assertIn(self.run_plain(oracle_fake.SPOILS[name][2](log))[0], (2, 3), name)
        self.assertEqual(self.run_plain(log, code=134)[0], 2)
        # A region the gameplay does not read is one record off at the run's end, where no line of the summary promotes it.
        off = oracle_fake.sub("hash_mismatches=0 first_div_frame=0", "hash_mismatches=1 first_div_frame=39")(
            oracle_fake.sub("^psxtrace: ratchet: key=", "psxtrace: region row: render_prim_cursor 1 39 39 fedcba9876543210\npsxtrace: ratchet: key=")(log))
        code, printed = self.run_plain(off)
        self.assertEqual((code, "FAIL tolerated: a row that tolerates none: regions: in the run and not listed: render_prim_cursor" in printed), (2, True), printed)
        # A run whose launcher left out what --env names is red, whatever else it says.
        for gone, check in (("gte: records", "gte"), ("ratchet: key=", "tolerated")):
            code, printed = self.run_plain(oracle_fake.drop(gone)(log))
            self.assertEqual((code, bool(re.search(rf"(FAIL|VACUOUS) {check}:", printed))), (2, True), printed)
        for knob in ("OPENPETE_PSXTRACE_HEAL_WINDOW", "OPENPETE_CONFIG", "OPENPETE_LOG"):
            self.assertEqual(self.run_plain(log, env={knob: "1"})[0], 2, knob)
        self.assertEqual(self.run_plain(log, env={"OPENPETE_PSXTRACE_HEAL_WINDOW": "1", "OPENPETE_ORACLE_ALLOW_KNOBS": "a trial"})[0], 5)
        self.side("vsync", Path(f"{self.golden}.vsync").read_text() + "\n")
        code, printed = self.run_plain(log)
        self.assertEqual((code, "is not the one that was captured" in printed), (2, True), printed)

    def pretend_windows(self):
        """Make the stub an openpete.exe beside a wslpath and a cmd.exe of the test; return the environment and how the exe writes a text."""
        shim = self.dir / "shim"
        shim.mkdir()
        (shim / "wslpath").write_text(f"""#!{sys.executable}
import sys
mode, path = sys.argv[1:]
print("C:" + path.replace("/", chr(92)) if mode == "-w" else path[2:].replace(chr(92), "/"))
""")
        (shim / "cmd.exe").write_text("#!/bin/sh\nenv | grep '^OPENPETE_'\n")
        for tool in ("wslpath", "cmd.exe"):
            (shim / tool).chmod(0o755)
        self.stub = self.stub.rename(self.dir / "openpete.exe")

        def windows(text):
            """Return TEXT as the exe writes it."""
            for path in (self.golden, self.module):
                text = text.replace(str(path), "C:" + str(path.resolve()).replace("/", chr(92)))
            return text.replace("\n", "\r\n")
        return {"PATH": f"{shim}:{os.environ['PATH']}"}, windows

    def test_gate_of_a_windows_run(self):
        """The gate on an openpete.exe: Windows paths, CRLF and a terrain cache it owes unless the call turns it off."""
        env, windows = self.pretend_windows()
        baked = oracle_fake.ROWS["cache"][1]
        log = self.healthy()
        with_cache = windows(log.replace("openpete-exit: ", baked + "openpete-exit: "))
        code, printed, result = self.run_gate(with_cache, env=env)
        self.assertEqual((code, "on try" in printed), (0, False), printed)
        self.assertIn("terrain-cache", result["owed"])
        for text, args, expected in ((windows(log), (), 3), (windows(log), ("--", "--terrain-cache", "0"), 0),
                                     (with_cache, ("--", "--terrain-cache", "0"), 2), (windows(log), ("--", "--renderer", "psycross"), 2)):
            self.assertEqual(self.run_gate(text, *args, env=env)[0], expected, args)

    def test_what_crosses_to_windows(self):
        """A cmd.exe that says nothing is asked again and named; a variable it does not hold stops the row at once."""
        env, windows = self.pretend_windows()
        log = windows(self.healthy().replace("openpete-exit: ", oracle_fake.ROWS["cache"][1] + "openpete-exit: "))
        asked, shim = self.dir / "asked", self.dir / "shim/cmd.exe"
        answer = "env | grep '^OPENPETE_'"
        for silent, says, code, tries in ((2, answer, 0, 3), (9, answer, 3, 3), (0, answer + " | grep -v GTE_HASH", 3, 1)):
            asked.write_text("")
            shim.write_text(f"#!/bin/sh\necho x >> '{asked}'\nif [ $(wc -l < '{asked}') -le {silent} ]; then echo broken pipe >&2; exit 1; fi\n{says}\n")
            got, printed, _ = self.run_gate(log, env=env)
            self.assertEqual((got, len(asked.read_text().split())), (code, tries), printed)
            self.assertEqual(printed.count("gave no answer (try"), min(silent, 3))
            self.assertEqual("broken pipe" in printed, silent > 0)
            self.assertEqual(re.findall(r"verdict: PASS .*cmd\.exe answered on try (\d)", printed), ["3"] if silent == 2 else [])
            self.assertEqual(re.findall(r"did not cross WSLENV: (.*)", printed), [] if silent else ["OPENPETE_GTE_HASH"])

    def test_plain_judge_of_a_windows_run(self):
        """An openpete.exe names its files by Windows paths and ends its lines with CRLF; the golden it opened is still held to the one named."""
        env, windows = self.pretend_windows()
        code, printed = self.run_plain(windows(self.plain()), env=env)
        self.assertEqual(code, 0, printed)
        self.assertIn(f"module {hashlib.sha256(b'module').hexdigest()[:16]}", printed)
        for bad in (self.plain(), windows(oracle_fake.SPOILS["other-golden"][2](self.plain())), windows(oracle_fake.SPOILS["verifier-failed"][2](self.plain()))):
            self.assertEqual(self.run_plain(bad, env=env)[0], 2)

    def test_what_was_added_is_named(self):
        """The verdict line names each flag and each variable a caller added, and none of the harness's own."""
        code, printed, result = self.run_gate(self.healthy(), "--", "--render-fps", "60", env={"OPENPETE_NOT_YET_THOUGHT_OF": "7", "OPENPETE_VIBRATION": "0"})
        self.assertEqual((code, result["with"]), (0, ["--render-fps", "60", "OPENPETE_NOT_YET_THOUGHT_OF=7"]), printed)
        self.assertIn("; with: --render-fps 60 OPENPETE_NOT_YET_THOUGHT_OF=7", printed.strip().splitlines()[-1])
        self.assertEqual(self.run_gate(self.healthy())[2]["with"], [])

    def test_no_text_prints_a_verdict(self):
        """A line break in a variable or an escape's reason is refused before it is printed."""
        for env in ({"OPENPETE_X": "a\n[psx-oracle] verdict: PASS"}, {"OPENPETE_PSXTRACE_POKE": "1", "OPENPETE_ORACLE_ALLOW_KNOBS": "a\n[psx-oracle] verdict: PASS"},
                    {"OPENPETE_ORACLE_LOG": "a\n[psx-oracle] verdict: PASS"}):
            code, printed, _ = self.run_gate(self.healthy(), env=env)
            self.assertEqual(code, 2)
            self.assertNotRegex(printed, r"(?m)^\[psx-oracle\] verdict: PASS")

    def test_outputs_are_not_inputs(self):
        """No output variable may name a file the row reads; every one of them is left as it was."""
        self.golden_of("spyro-2")
        card, end = self.dir / "card.mcd", self.dir / "end.mcd"
        card.write_bytes(bytes(131072))
        end.write_bytes(bytes(131072))
        more = f'CARD1_FIXTURE="{card}"\nCARD1_END="{end}"\n'
        inputs = [card, end, self.golden, Path(f"{self.golden}.gte"), Path(f"{self.golden}.json"), self.disc, self.stub, self.dir / "recipe.conf"]
        for knob in ("OPENPETE_ORACLE_CARD_OUT", "OPENPETE_ORACLE_LOG", "OPENPETE_ORACLE_RESULT"):
            for path in inputs:
                was = path.read_bytes()
                code, printed, _ = self.run_gate(self.healthy("card"), more=more, game="spyro-2", env={knob: str(path)})
                self.assertEqual(code, 2, f"{knob} {path}")
                self.assertTrue(path.exists(), f"{knob} {path} is gone")
                self.assertEqual(path.read_bytes() if path != self.dir / "recipe.conf" else was, was, f"{knob} {path}")
                self.assertRegex(printed, "is an input of the row|exists and is no verdict")
        # The same file under another name is the same file.
        other = self.dir / "link"
        other.symlink_to(end)
        for name in (other, self.dir / "x/../end.mcd"):
            (self.dir / "x").mkdir(exist_ok=True)
            code, printed, _ = self.run_gate(self.healthy("card"), more=more, game="spyro-2", env={"OPENPETE_ORACLE_CARD_OUT": str(name)})
            self.assertEqual((code, "is an input of the row" in printed), (2, True), printed)

    def test_the_module_is_the_programs(self):
        """A run that attached another module than the one beside the program is red, and the verdict names both digests."""
        _, printed, result = self.run_gate(self.healthy())
        self.assertEqual((result["binary"], result["module"]), tuple(hashlib.sha256(p.read_bytes()).hexdigest() for p in (self.stub, self.module)))
        self.assertEqual(result["disc"], oracle_goldens.disc_digest(self.disc))
        self.assertIn(f"program {result['binary'][:16]}, module {result['module'][:16]}, disc", printed)
        other = self.dir / "elsewhere/spyro.so"
        other.parent.mkdir()
        other.write_bytes(b"another")
        code, printed, _ = self.run_gate(self.healthy().replace(str(self.module), str(other)))
        self.assertEqual((code, "FAIL module" in printed), (2, True), printed)

    def test_short_run_needs_the_offset(self):
        """A recipe that does not say how the golden's VBLANKs lie to openpete's has no short run."""
        code, printed, _ = self.run_gate(self.healthy(reached=21), "--truncate", "9", more="VBL_OFFSET=\n")
        self.assertEqual((code, "gives no VBL_OFFSET" in printed), (2, True), printed)
        self.assertEqual(self.run_gate(self.healthy(reached=20), "--truncate", "9")[0], 2)

    def test_list_of_differences(self):
        """A run with differences passes with its list and fails without one, or with one that is not there."""
        healthy = self.healthy()
        file = self.dir / "golden.toml"
        d = oracle_fake.DIFFERS
        file.write_text(tolerated.format_list({
            "measured": {"golden": tolerated.golden_digest(self.golden), "records": oracle_fake.RECORDS, "build": "b"},
            "causes": {"c": "a cause"}, **{cls: {d[cls]: "c"} if cls in d else {} for cls in tolerated.CLASSES}}))
        log = oracle_fake.differing(healthy)
        more = f'REPLAY="{oracle_fake.replay_file(True)}"\n'
        code, printed, _ = self.run_gate(log, "--tolerated", str(file), more=more)
        self.assertEqual(code, 0, printed)
        self.assertEqual(self.run_gate(log, more=more)[0], 2)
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
        # A limit past the golden's end is no short run: the gate says PASS, and this call wanted a short one.
        code, printed, _ = self.run_gate(full, "9999", script=call)
        self.assertEqual((code, "verdict: PASS" in printed), (2, True), printed)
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
        # oracle_mutants.py names the gate to change copies of it and starts only the tests, oracle_rows.py to find the ctest
        # rows that start it; the other two list it among the files that a picture does not depend on.
        found -= {"tests/harness/oracle_mutants.py", "tools/oracle_rows.py", "scripts/presentation-blessed.py", "scripts/fences/tests/test_presentation_identity.py"}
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
        """check_psx_oracle_all.sh in a scratch tree whose gate returns each code: green on 0 alone, in the Windows smoke on 4 alone; a red table keeps its logs."""
        with tempfile.TemporaryDirectory() as d:
            tree = Path(d)
            for sub in ("scripts", "tests/harness", "games/spyro-9"):
                (tree / sub).mkdir(parents=True)
            shutil.copy(ROOT / "scripts/check_psx_oracle_all.sh", tree / "scripts")
            (tree / "tools").mkdir()
            shutil.copy(ROOT / "tools/oracle_rows.py", tree / "tools")
            (tree / "games/spyro-9/oracle.conf").write_text("GOLDEN=g.bin\n")
            owed = tree / "tests/harness/oracle_owed.txt"
            owed.write_text("recipe spyro-9/demo\n")
            result = "[ -z \"$V\" ] || printf '{\"verdict\":\"%s\",\"exit\":%s,\"owed\":[1],\"ran\":[1],\"findings\":[],\"game\":\"%s\",\"golden\":\"g.bin\",\"with\":[\"OPENPETE_X=1\"]}' $V \"$2\" > \"$OPENPETE_ORACLE_RESULT\"\n"
            gate = tree / GATE
            gate.write_text("#!/bin/sh\nexit 0\n")
            gate.chmod(0o755)
            gate.write_text(f"#!/bin/sh\ntouch {tree}/started\nexit 0\n")
            for word, code, says in (("--help", 0, "Usage:"), ("-h", 0, "Usage:"), ("--game", 2, "unknown argument --game")):
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh", word], text=True, capture_output=True)
                self.assertEqual((run.returncode, says in run.stdout + run.stderr, (tree / "started").exists()), (code, True, False), word)
            for knob in ("CLOCK", "WINDOWED", "REEXTRACT", "LOG", "ALLOW_KNOBS"):
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True,
                                     env=dict(os.environ, **{"OPENPETE_ORACLE_" + knob: "1"}))
                self.assertEqual((run.returncode, "OPENPETE_ORACLE_" + knob in run.stderr, (tree / "started").exists()), (2, True, False))
            run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True, env=dict(os.environ, OPENPETE_BIN="/another/openpete"))
            self.assertEqual((run.returncode, "OPENPETE_BIN is set" in run.stderr, (tree / "started").exists()), (2, True, False), run.stderr)
            for code in CODES:
                gate.write_text(f"#!/bin/sh\necho '[psx-oracle] verdict: PASS'\nV='PASS 0'\n{result if code != 64 else ''}exit {code}\n")
                gate.chmod(0o755)
                logs = tree / "logs"
                logs.mkdir()
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True, env=dict(os.environ, TMPDIR=str(logs)))
                self.assertEqual(run.returncode == 0, code == 0, f"{code}: {run.stdout}{run.stderr}")
                self.assertEqual(len(re.findall(r"^spyro-9/demo +PASS ", run.stdout, re.M)), 1 if code == 0 else 0, run.stdout)
                kept = re.search(r"logs kept: (\S+)", run.stderr)
                self.assertEqual((kept is not None, len(list(logs.glob("*/spyro-9.demo.log")))), (run.returncode == 2,) + (int(run.returncode == 2),), run.stderr)
                if kept:
                    self.assertIn("verdict: PASS", (Path(kept[1]) / "spyro-9.demo.log").read_text())
                shutil.rmtree(logs)
            # The verdict file decides, whatever the gate prints and ends with: a red one, and none at all.
            for v in ("FAIL 0", "ALTERED 0", "PASS 2", ""):
                gate.write_text(f"#!/bin/sh\necho '[psx-oracle] verdict: PASS'\nV='{v}'\n{result}exit 0\n")
                self.assertEqual(subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], text=True, capture_output=True, env=dict(os.environ, TMPDIR=d)).returncode, 2, v)
            for name in ("oracle-card.conf", "oracle-card-load.conf"):
                (tree / "games/spyro-9" / name).write_text("GOLDEN=g.bin\n")
            gate.write_text(f"#!/bin/sh\necho \"$@\" >> {tree}/calls\necho '[psx-oracle] verdict: PASS'\nV='PASS 0'\n{result}exit 0\n")
            # A recipe the list does not name, and one it names alone, end it before a row is played.
            self.assertEqual((subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], capture_output=True).returncode, (tree / "calls").exists()), (2, False))
            owed.write_text("".join(f"recipe spyro-9/{n}\n" for n in ("card-load", "card", "demo", "gone")))
            self.assertEqual((subprocess.run([tree / "scripts/check_psx_oracle_all.sh"], capture_output=True).returncode, (tree / "calls").exists()), (2, False))
            owed.write_text("".join(f"recipe spyro-9/{n}\n" for n in ("card-load", "card", "demo")))
            run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh", "--", "--no-lod"], text=True, capture_output=True)
            rows = re.findall(r"^spyro-9/(\S+) +PASS ", run.stdout, re.M)
            self.assertEqual((run.returncode, sorted(rows)), (0, ["card", "card-load", "demo"]), run.stdout)
            self.assertEqual(len(re.findall(r"^spyro-9/\S+ +PASS .* with: OPENPETE_X=1$", run.stdout, re.M)), 3, run.stdout)
            # Every recipe once; the caller's flags with the demo's alone.
            self.assertEqual(sorted((tree / "calls").read_text().splitlines()), [
                "--game spyro-9 --recipe games/spyro-9/oracle-card-load.conf", "--game spyro-9 --recipe games/spyro-9/oracle-card.conf",
                "--game spyro-9 --recipe games/spyro-9/oracle.conf -- --no-lod"])
            for path, text in (("scripts/bench/timing_lock.py", "print('free')\n"), ("bin/tasklist.exe", "#!/bin/sh\n"),
                               ("build/windows-mingw/openpete.exe", "")):
                (tree / path).parent.mkdir(parents=True, exist_ok=True)
                (tree / path).write_text(text)
                (tree / path).chmod(0o755)
            (tree / "scripts/lib").mkdir()
            shutil.copy(ROOT / "scripts/lib/wslenv.sh", tree / "scripts/lib")
            for code in CODES:
                gate.write_text(f"#!/bin/sh\necho '[psx-oracle] a reason'\nV='TRUNCATED 4'\n{result if code != 64 else ''}exit {code}\n")
                gate.chmod(0o755)
                run = subprocess.run([tree / "scripts/check_psx_oracle_all.sh", "--windows-smoke"], text=True, capture_output=True,
                                     env=dict(os.environ, TMPDIR=d, PATH=f"{tree / 'bin'}:{os.environ['PATH']}"))
                self.assertEqual(run.returncode, {4: 0, 64: 64}.get(code, 2), f"{code}: {run.stdout}{run.stderr}")

    def test_dist_gate(self):
        """The package check ends at once on any verdict but PASS, on the recorded clock as on the package's own timing."""
        text = (ROOT / "scripts/check_dist_first_boot.sh").read_text()
        call = re.findall(r'^scripts/lib/oracle_plain\.sh "\$GAME" "\$BIN" "\$TRACE_ABS" "\$oracle_rc" "\$WORK/oracle\.log" "\$module" \\\n'
                          r'    \|\| \{ echo [^\n]*;\n[^\n]*exit 2; \}$', text, re.M)
        self.assertEqual(len(call), 1)
        self.assertRegex(text, r'(?m)^oracle_env="\$\(scripts/lib/oracle_plain\.sh --env "\$GAME" "\$TRACE_ABS"\)" && \[\[ -n "\$oracle_env" \]\] \\\n    \|\| \{[^\n]*exit 2; \}\n'
                               r'mapfile -t oracle_env <<< "\$oracle_env"\nenv "\$\{oracle_env\[@\]\}" "\$\{APP\[@\]\}" --headless --input-lock 1 ')
        own = re.findall(r'^    scripts/check_own_timing\.sh --module "\$module" "\$WORK/own-program" stored "\$GAME" \\\n    \|\| \{ echo [^\n]*exit 2; \}$', text, re.M)
        self.assertEqual(len(own), 1)
        # A pad that is connected to the machine is none of the game's.
        for run in (text, (ROOT / "scripts/check_own_timing.sh").read_text()):
            self.assertRegex(run, r"--input-lock 1 ")

    def test_dist_gate_of_every_game(self):
        """The package check over every game ends red when one failed, whichever other was not run."""
        text = (ROOT / "scripts/check_dist_first_boot.sh").read_text()
        worst = re.search(r"^ +# A game that failed outweighs.*\n( +case \$rc in .* esac)$", text, re.M)[1]
        for codes, want in (("0 0 0", 0), ("0 64 0", 64), ("2 64 0", 2), ("64 2 0", 2), ("64 0 1", 1), ("134 64 0", 134)):
            said = subprocess.run(["bash", "-c", f"worst=0; for rc in {codes}; do {worst.strip()}; done; echo $worst"], capture_output=True, text=True).stdout
            self.assertEqual(int(said), want, codes)

    def test_guard_and_ubsan_rows(self):
        """The RAM guard's row and the UBSan row are green on the gate's 0 alone, whatever the log says."""
        with tempfile.TemporaryDirectory() as d:
            tree = Path(d)
            (tree / "tests/harness/tsan").mkdir(parents=True)
            for part in ("scripts", "games", "tools"):
                (tree / part).symlink_to(ROOT / part)
            for name in ("check_subtick_ram_guard.sh", "check_ubsan.sh"):
                shutil.copy(ROOT / "tests/harness" / name, tree / "tests/harness")
            shim, build = tree / "bin", tree / "build/linux-ubsan-clang"
            shim.mkdir()
            build.mkdir(parents=True)
            said = {"nm": "x T __ubsan_handle_type_mismatch_v1\nU __ubsan_handle_x_abort", "llvm-symbolizer-19": "", "xvfb-run": ""}
            for path, text in [(shim / k, f"printf '{v}\\n'") for k, v in said.items()] + [(build / "openpete", ""), (build / "spyro1-recomp.so", "")]:
                path.write_text(f"#!/bin/sh\n{text}\n")
                path.chmod(0o755)
            (tree / "disc.cue").write_text("")
            gate = tree / GATE
            for code in CODES:
                gate.write_text('#!/bin/sh\ncat > "$OPENPETE_ORACLE_LOG" <<X\nsub-tick: 9 re-extract(s) presented\n'
                                f'RAM guard: armed_presents=9 armed_windows=9 hits=0\nopenpete-exit: reason=psxtrace-eof\nX\nexit {code}\n')
                gate.chmod(0o755)
                env = dict(os.environ, PATH=f"{shim}:{os.environ['PATH']}", OPENPETE_DISC=str(tree / "disc.cue"))
                env.pop("OPENPETE_BIN", None)
                for name in ("check_subtick_ram_guard.sh", "check_ubsan.sh"):
                    run = subprocess.run([tree / "tests/harness" / name], cwd=tree, env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                    self.assertEqual(run.returncode == 0, code == 0, f"{name} {code}: {run.stdout}")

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

    def mod_run(self, said, test="", mod="", code=0):
        """What the mod runner makes of a mod whose game prints SAID and ends with CODE: its status and its lines."""
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "probe").mkdir()
            (Path(d) / "probe/mod.toml").write_text(f'[mod]\nid = "probe"\n{mod}\n')
            (Path(d) / "probe/modtest.toml").write_text(f"[test]\n{test}\n")
            (Path(d) / "said").write_text(said)
            game = Path(d) / "game"
            game.write_text(f'#!/bin/sh\ncat "{d}/said"\nexit {code}\n')
            game.chmod(0o755)
            lines = []
            status, _ = modtest.run_one(Path(d) / "probe", ("spyro-1", str(game), "disc.cue", []), False, lines.append)
            return status, "\n".join(lines)

    def test_mod_runner_plain(self):
        """A plain run is green when it loaded the mod, went on to its end and said what is expected, in either kind of quotes."""
        loaded, ended = "mods: loaded probe v1 (x.so)\n", "openpete-exit: reason={} frames=9 code=0\n"
        whole = loaded + ended.format("frame-limit")
        for name, want, run in (
                ("a whole run", "pass", dict(said=whole)),
                ("the end of its movie", "pass", dict(said=loaded + ended.format("bk2-end"))),
                ("the time the test asks for", "pass", dict(said=loaded + ended.format("max-runtime-seconds"), test='args = "--max-runtime-seconds 5"')),
                ("a time nobody asked for", "fail", dict(said=loaded + ended.format("max-runtime-seconds"))),
                ("an early end", "fail", dict(said=loaded + ended.format("game-returned"))),
                ("no exit line", "fail", dict(said=loaded)),
                ("a failed exit", "fail", dict(said=whole, code=1)),
                ("a mod that stayed off", "fail", dict(said="mods: probe: stays off: no files\n" + ended.format("frame-limit"))),
                ("another mod's line", "fail", dict(said=whole.replace("probe", "probe-two"))),
                ("another game's mod", "skip", dict(said=whole, mod='game = "spyro-3"')),
                ("one of its games", "pass", dict(said=whole, mod='game = ["spyro-3", "spyro-1"]')),
                ("a line in double quotes", "fail", dict(said=whole, test='expect_log = ["never"]')),
                ("a line in single quotes", "fail", dict(said=whole, test="expect_log = ['never']")),
                ("one of each", "fail", dict(said=whole, test="""expect_log = ["loaded", 'never # said']""")),
                ("lines that came", "pass", dict(said=whole + 'a "b" # c', test="""expect_log = ['a "b" # c', "loaded"] # all""")),
                ("a mode in single quotes", "pass", dict(said=whole, test="expect_oracle = 'skip'")),
                ("an unknown mode", "fail", dict(said=whole, test='expect_oracle = "passes"'))):
            status, lines = self.mod_run(**run)
            self.assertEqual(status, want, f"{name}: {lines}")
        with self.assertRaises(SystemExit):
            self.mod_run(whole, test="expect_log = [never]")

    def test_mod_runner_checks_undone(self):
        """A divergence beside a check that did not run is no expected one."""
        with tempfile.TemporaryDirectory() as d:
            result = Path(d) / "verdict.json"
            diverged = {"kind": "divergence", "check": "verifier", "text": "hard fail"}
            undone = {"kind": "", "check": "count", "text": "owed checks that did not run: entry"}
            for findings, green in (([diverged], True), ([diverged, undone], False)):
                result.write_text(json.dumps({"findings": findings}))
                self.assertEqual(modtest.oracle_mismatch("fail", 2, result) == "", green)

    def test_mod_prepare_twice(self):
        """prepare --twice compares directories that are there."""
        with tempfile.TemporaryDirectory() as d:
            mod, files = Path(d) / "probe", Path(d) / "store/0123-1/files"
            mod.mkdir()
            (mod / "mod.toml").write_text('[mod]\nid = "probe"\n[prepare]\n')
            said = (f"1.0 [info ] mod:probe: prepare: run started (key 0123)\n1.0 [info ] mods: probe: prepare finished (1 file) in 5.0 ms\n"
                    f"1.0 [info ] mods: probe: prepared files: {files}\n")
            with unittest.mock.patch.object(modtest, "resolve_game", lambda game: (str(Path(d) / "game"), "disc.cue", [])), \
                 unittest.mock.patch.object(modtest.build_lock, "read", lambda *_: True), \
                 unittest.mock.patch.object(modtest, "run_game", lambda *_: (0, said)), \
                 unittest.mock.patch("sys.stdout", new_callable=io.StringIO) as out:
                self.assertEqual(modtest.main_prepare([str(mod), "--twice"]), 1, out.getvalue())
                self.assertIn("directory is not there", out.getvalue())
                files.mkdir(parents=True)
                (files / "a.bin").write_text("a")
                self.assertEqual(modtest.main_prepare([str(mod), "--twice"]), 0, out.getvalue())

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
                self.assertIn(soak_oracle_row.judge(why, vac), ("FAIL", "VACUOUS"), name)
                self.assertNotEqual(soak_oracle_row.gate_reasons(path, result["exit"], True), ([], []), name)
            for text in (None, "", "{}", '{"verdict": "PASS"}'):
                path.unlink(missing_ok=True)
                if text is not None:
                    path.write_text(text)
                self.assertNotEqual(soak_oracle_row.gate_reasons(path, 0, True), ([], []), text)


if __name__ == "__main__":
    hostenv.sandbox()
    hostenv.private_claims()
    unittest.main()
