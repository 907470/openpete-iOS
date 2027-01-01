#!/usr/bin/env python3
"""modtest.py - the mod test runner ([test] block in modtest.toml).

The modtest harness:
a mod declares its own regression test in its manifest; this runner
replays it and checks the assertions. In-tree PoC rungs run through it
in CI (tests/harness/check_mods.sh); third-party modders run the *identical*
harness locally:

    tools/modtest.py mods/my-mod
    tools/modtest.py --game spyro-3 mods/my-mod

modtest.toml schema (CI-side, next to mod.toml):

    [test]
    args = "--skip-to-level artisans" # optional extra engine flags
    frames = 8000              # run window (--frame-limit)
    expect_oracle = "pass"     # "pass" | "fail" | "skip" (default skip)
                               #   pass: PSX-oracle byte-exact (observer
                               #         mods - the neutrality gate)
                               #   fail: oracle MUST diverge (gameplay
                               #         mods - expected divergence)
                               #   skip: plain headless run, log
                               #         assertions only
    expect_log = ["..."]       # substrings that must appear in the log
    input = "test/movie.bk2"   # optional bk2 replay, relative to mod dir
    requires = ["path", ...]   # inputs the test cannot run without,
                               #   relative to the repo root. Any one
                               #   missing SKIPs the mod, naming the
                               #   absent path. For mods whose assets are
                               #   derived locally from a disc and are
                               #   never committed.

    [test.spyro-2]             # optional, per game slug: assertions
    expect_log = ["..."]       #   added when --game names that game

Strings stand in "double" or 'single' quotes. Every mode also fails a run
that did not load the mod; "skip" one that ended before its limit. A mod
whose manifest does not name the game under `game` is skipped.

The fixture is composed automatically: the mod + its hard-dependency
closure (deps resolved as sibling directories), enabled in
dependency-first order.

--game SLUG (default spyro-1) picks the binary, the disc and the game's
boot flags through scripts/lib/game.sh, the resolver every harness uses;
OPENPETE_BIN and OPENPETE_DISC override the first two there.
--jobs N runs up to N mods at once; each mod's output is buffered and
printed whole in argument order, so the log reads as a serial run's.
Exit 0 = all executed [test] blocks green; 1 = any failure, or
no [test] block executed at all; 2 = a wrong command line; 75 = a build
holds the directory of the binary.

A mod with a [prepare] block has a command of its own, which runs that step
without a window and says what it made, or why it failed:

    tools/modtest.py prepare mods/my-mod
    tools/modtest.py prepare --game spyro-3 mods/my-mod

--store DIR     keep the made files in DIR and use them again the next time
                (an empty or new directory, or one this option made)
--rebuild       make the files again although DIR has them
--twice         make them a second time and compare; exit 1 names each file
                that came out different
--manifest FILE write a line per made file, sorted by path: the path, the
                size and the SHA-256, with a tab between them. Two machines
                that made the same files write the same FILE.
-v              print the game's whole log too

Exit 0 = the files are there (and, with --twice, came out the same);
1, 2 and 75 as above. Nothing of the player's is read or written.
"""

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import signal
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "scripts" / "lib"))
from hostenv import mem_claim, sandbox, sandbox_own_cache, sandbox_run_root  # noqa: E402
import build_lock  # noqa: E402

ARR_RE = re.compile(r'"((?:[^"\\]|\\.)*)"|'"'([^']*)'")


def strings(val: str):
    """Return the strings of a TOML array, in either kind of quotes."""
    return [m[1] if m[1] is not None else m[2] for m in ARR_RE.finditer(val)]


def asserted(val: str):
    """Return the strings of an array the verdict rests on, and end the program when it holds anything else."""
    if ARR_RE.sub("", val).strip("[], \t"):
        sys.exit(f"modtest: cannot read the list {val}")
    return strings(val)


def scalar(val: str) -> str:
    """Return a string value without its quotes, of either kind."""
    return val[1:-1] if len(val) > 1 and val[0] == val[-1] and val[0] in "\"'" else val


def strip_comment(line: str) -> str:
    """Cut a trailing # comment, respecting quoted strings ('#' inside
    quotes is content - e.g. expect_log = ["call #1"])."""
    out = []
    quote = ""
    escape = False
    for ch in line:
        if escape:
            out.append(ch)
            escape = False
            continue
        if ch == "\\" and quote == '"':
            out.append(ch)
            escape = True
            continue
        if quote:
            quote = "" if ch == quote else quote
        elif ch in "\"'":
            quote = ch
        elif ch == "#":
            break
        out.append(ch)
    return "".join(out).strip()


def parse_manifest(mod_dir: Path):
    """Tiny targeted parse: [mod] id/deps + [test] block keys."""
    text = (mod_dir / "mod.toml").read_text(encoding="utf-8")
    mt = mod_dir / "modtest.toml"
    if mt.exists():
        text += "\n" + mt.read_text(encoding="utf-8")
    section = None
    m = {"id": mod_dir.name, "deps": [], "game": [], "test": None, "test_game": {},
         "prepare": None}
    lines = []
    for line in text.splitlines():
        line = strip_comment(line)
        # An array value left open on its line continues on the next ones.
        if lines and lines[-1].count("[") > lines[-1].count("]") \
                and "=" in lines[-1]:
            lines[-1] += " " + line
        else:
            lines.append(line)
    for line in lines:
        if not line:
            continue
        if line.startswith("["):
            section = line.strip("[]").strip()
            if section.startswith("test."):
                m["test_game"].setdefault(section[5:], {"expect_log": []})
            if section == "prepare":
                m["prepare"] = {"files": ["src/**"], "config": [], "discs": []}
            if section == "test":
                m["test"] = {"frames": 8000, "expect_oracle": "skip",
                             "expect_log": [], "input": None, "args": None,
                             "requires": []}
            continue
        if "=" not in line:
            continue
        key, val = [x.strip() for x in line.split("=", 1)]
        if section == "mod":
            if key == "id":
                m["id"] = scalar(val)
            elif key == "game":
                m["game"] = strings(val)
            elif key == "deps":
                m["deps"] = strings(val)
        elif section == "prepare" and key in m["prepare"]:
            m["prepare"][key] = strings(val)
        elif section == "test" and m["test"] is not None:
            if key == "frames":
                m["test"]["frames"] = int(val)
            elif key == "expect_oracle":
                m["test"]["expect_oracle"] = scalar(val)
            elif key == "expect_log":
                m["test"]["expect_log"] = asserted(val)
            elif key == "input":
                m["test"]["input"] = scalar(val)
            elif key == "args":
                m["test"]["args"] = scalar(val)
            elif key == "requires":
                m["test"]["requires"] = asserted(val)
        elif section and section.startswith("test.") and key == "expect_log":
            m["test_game"][section[5:]]["expect_log"] = asserted(val)
    return m


GAME_DISC = {"spyro-1": "SCUS-94228", "spyro-2": "SCUS-94425", "spyro-3": "SCUS-94467"}


def mod_games(mod_dir: Path):
    """Return the games a mod's manifest names in requires_games and optional_games."""
    games = []
    try:
        text = (mod_dir / "mod.toml").read_text()
    except OSError:
        return games
    for line in text.splitlines():
        key = line.split("=", 1)[0].strip()
        if key in ("requires_games", "optional_games") and "=" in line:
            games += [g for g in strings(line.split("=", 1)[1]) if g not in games]
    return games


def seed_library(sbroot: str, games):
    """Install the repository's built disc of each named game in a sandbox's launcher library.

    A sandbox root starts with an empty library, so the mod loader's
    required-games check refuses a mod that needs a disc other than the booted
    one. Each entry is the layout the library reads: meta.toml naming the game,
    disc.cue and the .bin its FILE line names, linked from games/<g>/<g>/build.
    A game whose disc is not built is left out, and the loader reports it."""
    lib = Path(sbroot) / "data" / "openpete" / "library"
    for g in games:
        serial = GAME_DISC.get(g)
        if not serial:
            continue
        build = REPO / "games" / g / g / "build"
        cue, bin_ = build / f"{serial}.cue", build / f"{serial}.bin"
        if not (cue.is_file() and bin_.is_file()):
            continue
        entry = lib / f"modtest-{g}"
        entry.mkdir(parents=True, exist_ok=True)
        (entry / "meta.toml").write_text(f'label = "{g} (modtest)"\ngame = "{g}"\n')
        for name, src in (("disc.cue", cue), (bin_.name, bin_)):
            link = entry / name
            if link.is_symlink():  # a kept root may name a checkout that is gone
                link.unlink()
            link.symlink_to(src)


def dep_closure(mod_dir: Path):
    """[dep dirs...] + mod_dir, dependency-first (siblings by id)."""
    ordered, seen = [], set()

    def visit(d: Path):
        mid = d.name
        if mid in seen:
            return
        seen.add(mid)
        for dep in parse_manifest(d)["deps"]:
            sib = d.parent / dep
            if (sib / "mod.toml").exists():
                visit(sib)
        ordered.append(d)

    visit(mod_dir.resolve())
    return ordered


def write_fixture(mod_dir: Path, fixture: Path):
    """Fill a mods directory with links to the mod and its dependencies, all enabled."""
    with (fixture / "enabled.txt").open("w") as en:
        for d in dep_closure(mod_dir):
            (fixture / d.name).symlink_to(d)
            en.write(d.name + "\n")


def sandbox_env(sbroot: str, mod_dir: Path):
    """The environment of a run in the sandbox root, whose library gets the discs the mod names.

    The root keeps the files of prepare steps to itself, so a step runs in every fresh root."""
    sandbox_own_cache(sbroot)
    env = dict(os.environ)
    env["OPENPETE_VIBRATION"] = "0"
    env["OPENPETE_SANDBOX"] = sbroot
    env["OPENPETE_CARD_DIR"] = os.path.join(sbroot, "cards")
    seed_library(sbroot, mod_games(mod_dir))
    return env


AUDIO_RE = re.compile(r"alcOpenDevice|ALC_|AL lib:|OpenAL|PsyX_SPUAL|"
                      r"sound device|wav override")


def print_audio_device_lines(mid: str, out: str, emit):
    """Emit the run's audio-device and wav-override log lines.

    Lines the engine logs after the OpenAL check (the wav override's
    streaming and active lines) are absent when the device failed to open,
    for example alcOpenDevice returning ALC_OUT_OF_MEMORY; these lines show
    the device state beside the missing-line failure."""
    lines = [ln for ln in out.splitlines() if AUDIO_RE.search(ln)]
    emit(f"[modtest] {mid}: audio-device lines ({len(lines)}):")
    for ln in lines[:20]:
        emit(f"[modtest]   {ln.strip()}")


def resolve_game(game: str):
    """(binary, disc, boot flags) for a game slug, from scripts/lib/game.sh's
    pg_resolve, which honours OPENPETE_BIN and OPENPETE_DISC."""
    r = subprocess.run(
        ["bash", "-c", 'source scripts/lib/game.sh && '
         'GAME="$(pg_parse_game --game "$1")" && pg_resolve "$GAME" && '
         'printf "%s\\n%s\\n%s\\n" "$PG_BIN" "$PG_DISC" "${PG_RUN_ARGS[*]-}"',
         "_", game], cwd=REPO, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"modtest: cannot resolve game {game!r}: {r.stderr.strip()}")
    bin_path, disc, run_args = (r.stdout.split("\n") + ["", "", ""])[:3]
    if not Path(bin_path).is_absolute():
        bin_path = str(REPO / bin_path)
    if disc and not Path(disc).is_absolute():
        disc = str(REPO / disc)
    return bin_path, disc, shlex.split(run_args)


def oracle_mismatch(mode: str, code: int, result: Path) -> str:
    """Why a short oracle run is not what `mode` expects, or '' when it is.

    "pass" is the gate's exit 4 alone. "fail" is a divergence from the golden:
    exit 2 with a hard failure of the verifier's that names a record, not a
    run that died, could not be judged or never engaged, and not one that
    left a check it owes undone."""
    if mode == "pass":
        return "" if code == 4 else f"oracle exit {code}, expected 4 (no difference in a short run)"
    try:
        findings = json.loads(result.read_text())["findings"]
        found = {f["kind"] for f in findings}
        undone = [f["text"] for f in findings if f["check"] == "count"]
    except (OSError, ValueError, KeyError) as e:
        return f"oracle exit {code} and no verdict to read ({e})"
    if undone:
        return f"oracle exit {code}: {undone[0]}"
    return "" if code == 2 and "divergence" in found else f"oracle exit {code} without the divergence expected"


def plain_fault(code: int, out: str, args: str) -> str:
    """Why a plain run is no run to its end, or '' when it is.

    It ends at its frame limit, at the end of its movie, or for a limit whose
    flag (--max-runtime-seconds) stands in the test's own args."""
    if code != 0:
        return f"run exited {code}"
    ends = re.findall(r"openpete-exit: reason=(\S+)", out)
    if not ends:
        return "run printed no openpete-exit line"
    if ends[-1] in ("frame-limit", "bk2-end") or f"--{ends[-1]}" in args:
        return ""
    return f"run ended early: {ends[-1]}"


def run_one(mod_dir: Path, game, verbose: bool, emit,
            concurrent_run: bool = False):
    """Run one mod's [test] block. Returns ("pass"|"skip"|"fail", reason).

    Every report line goes through emit (one line per call, as print would
    write it), so a caller running mods concurrently can buffer each mod's
    lines and print them in order. With concurrent_run set, an inherited
    OPENPETE_ORACLE_LOG path gains a ".<mod id>" suffix so two oracle runs
    never write one file. `game` is (slug, binary, disc, boot flags)."""
    slug, bin_path, disc, run_args = game
    man = parse_manifest(mod_dir)
    test = man["test"]
    mid = man["id"]
    if test is None:
        reason = "no [test] block"
        emit(f"[modtest] {mid}: SKIP - {reason}")
        return "skip", reason
    if man["game"] and slug not in man["game"]:
        reason = f"not a mod for {slug}"
        emit(f"[modtest] {mid}: SKIP - {reason}")
        return "skip", reason
    expect_log = test["expect_log"] + \
        man["test_game"].get(slug, {}).get("expect_log", [])

    # A test whose inputs are derived locally (converted from a disc) and
    # never committed cannot run on a fresh clone. Skip it by name rather
    # than failing on the absence or passing without the assets.
    for req in test["requires"]:
        if not (REPO / req).exists():
            reason = f"missing input {req}"
            emit(f"[modtest] {mid}: SKIP - {reason}")
            return "skip", reason

    with tempfile.TemporaryDirectory(prefix="openpete-modtest-") as tmp:
        fixture = Path(tmp)
        write_fixture(mod_dir, fixture)

        frames = str(test["frames"])
        mode = test["expect_oracle"]
        if mode not in ("pass", "fail", "skip"):
            emit(f"[modtest] {mid}: FAIL - expect_oracle = {mode!r} is none of pass, fail and skip")
            return "fail", ""
        # A sandbox root per mod run; the oracle harness keeps an inherited
        # root under the sandbox parent.
        sbroot = sandbox_run_root()
        env = sandbox_env(sbroot, mod_dir)
        if mode in ("pass", "fail"):
            result = Path(sbroot) / "verdict.json"
            env["OPENPETE_ORACLE_RESULT"] = str(result)
            if concurrent_run and env.get("OPENPETE_ORACLE_LOG"):
                env["OPENPETE_ORACLE_LOG"] += f".{mid}"
            cmd = [str(REPO / "tests/harness/check_psx_oracle.sh"),
                   "--game", slug, "--truncate", frames, "--", "--mods-dir", str(fixture)]
        else:
            cmd = [bin_path, "--headless", "--disc", disc, *run_args,
                   "--frame-limit", frames, "--mods-dir", str(fixture)]
        if test["input"]:
            cmd += ["--bk2", str(mod_dir / test["input"]), "--bk2-stop-on-end"]
        if test["args"]:
            # engine flags; in oracle mode cmd already ends with the
            # post-`--` engine-arg tail, so appending works in both modes
            cmd += shlex.split(test["args"])


        # Claimed here, outside the timeout, for the oracle harness too, which
        # takes none of its own below this one.
        with mem_claim([bin_path, "--game", slug, "--headless"], env) as cover:
            r = subprocess.run(cmd, cwd=REPO, env={**env, **cover}, timeout=600,
                               capture_output=True, text=True)
        out = r.stdout + r.stderr

        # The oracle reports 64 when the golden trace, the binary, or the
        # disc is absent. Nothing was compared, so the mod is skipped by
        # name rather than counted green.
        if mode in ("pass", "fail") and r.returncode == 64:
            reason = "psx oracle prerequisites missing (exit 64)"
            emit(f"[modtest] {mid}: SKIP - {reason}")
            return "skip", reason

        ok = True
        # Engagement floor: a [test] block with no expect_log would otherwise
        # report PASS for a run that crashed on startup, ended early or left
        # the mod out. The oracle modes' exit code IS the verdict on the run
        # (2 = divergence, which "fail" mode requires).
        fault = "" if mode in ("pass", "fail") else plain_fault(r.returncode, out, test["args"] or "")
        if fault:
            emit(f"[modtest] {mid}: FAIL - {fault}")
            ok = False
        if not re.search(rf"\bloaded {re.escape(mid)} v", out):
            emit(f"[modtest] {mid}: FAIL - the game did not load the mod")
            ok = False
        if mode in ("pass", "fail"):
            wrong = oracle_mismatch(mode, r.returncode, result)
            if wrong:
                emit(f"[modtest] {mid}: FAIL - {wrong}")
                said = subprocess.run([REPO / "scripts/lib/oracle_call.sh", "--findings"], input=out, capture_output=True, text=True).stdout
                for line in said.splitlines():
                    emit(f"[modtest] {mid}: {line}")
                ok = False
        missing = [n for n in expect_log if n not in out]
        for needle in missing:
            emit(f"[modtest] {mid}: FAIL - log missing: {needle!r}")
            ok = False
        if missing:
            print_audio_device_lines(mid, out, emit)
        if ok:
            emit(f"[modtest] {mid}: PASS ({mode}, {frames} frames, "
                 f"{len(expect_log)} log asserts)")
        elif verbose:
            emit(out[-3000:])
        return ("pass" if ok else "fail"), ""


# ---- prepare: run a mod's prepare step and say what came of it ------------

PREPARE_TIMEOUT_S = 600
LOG_RE = re.compile(r"\s*[\d.]+ \[(\w+)\s*\] ([^ ]+): (.*)")
LIST_MAX = 20


@dataclass
class Prepared:
    """What one boot did for a mod's prepare step."""
    log: str = ""
    ran: bool = False           # the step's code was called
    seconds: float = 0.0        # how long the last call took
    dir: Path = None            # the directory with the files, None without a result
    why: str = ""               # why there are none
    said: list = field(default_factory=list)      # the step's own log lines
    warnings: list = field(default_factory=list)  # what the engine warns the author of
    last: str = ""              # the last thing the engine said about the mod
    files: dict = field(default_factory=dict)     # path -> (size, SHA-256)


def hash_files(root: Path):
    """{path below root, with /: (size, SHA-256)} of every file there."""
    out = {}
    for path in root.rglob("*"):
        if not path.is_file():
            continue
        sha, size = hashlib.sha256(), 0
        with path.open("rb") as f:
            while chunk := f.read(1 << 20):
                sha.update(chunk)
                size += len(chunk)
        out[path.relative_to(root).as_posix()] = (size, sha.hexdigest())
    return out


def read_prepare_log(mid: str, log: str) -> Prepared:
    """Take the lines about the mod's step out of a boot's log."""
    p = Prepared(log=log)
    running = False
    for line in log.splitlines():
        m = LOG_RE.match(line)
        if not m:
            continue
        level, tag, text = m.groups()
        if tag == f"mod:{mid}" and text.startswith("prepare: run started"):
            p.ran = running = True
            p.said = []  # a run that starts over replaces the one before
        elif tag == f"mod:{mid}" and running:
            p.said.append(text)
        elif tag == "mods" and text.startswith((f"{mid} [", f"{mid} targets ")):
            p.last = text
        elif tag == "mods" and text.startswith(f"{mid}: "):
            p.last = text
            text = text[len(mid) + 2:]
            if (t := re.match(r"prepare finished .* in ([\d.]+) ms", text)) and running:
                p.seconds, running = float(t.group(1)) / 1000, False
            elif text.startswith("prepared files: "):
                p.dir = Path(text.split(": ", 1)[1])
            elif text.startswith(("stays off: ", "enters without prepared files: ")):
                why = text.split(": ", 1)[1]
                p.why = why.removeprefix("its files could not be prepared: ")
            elif level in ("warn", "error"):
                p.warnings.append(text)
    return p


def run_game(cmd, env):
    """Run a game to its end. Returns (exit status or None after the time limit, log).

    At the limit the game is asked to end first, so that it gives the step up
    in order and a kept store does not remember a crash."""
    with mem_claim(cmd, env) as cover:
        with subprocess.Popen(cmd, cwd=REPO, env={**env, **cover}, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace") as game:
            try:
                log = game.communicate(timeout=PREPARE_TIMEOUT_S)[0]
                return game.returncode, log
            except subprocess.TimeoutExpired:
                game.send_signal(signal.SIGTERM)
                try:
                    return None, game.communicate(timeout=15)[0]
                except subprocess.TimeoutExpired:
                    game.kill()
                    return None, game.communicate()[0]


def compile_errors(mod_dir: Path, slug: str):
    """The error lines of the mod's last compile, with paths that start at its folder."""
    log = mod_dir / ".build" / slug / "compile.log"
    try:
        return [ln.split(f"/{mod_dir.name}/", 1)[-1]
                for ln in log.read_text(errors="replace").splitlines() if "error:" in ln]
    except OSError:
        return []


def boot_prepare(mod_dir: Path, mid: str, game, root: str, rebuild: bool) -> Prepared:
    """Boot the game for a moment, with the step's files kept under root, and read what the step did."""
    _, bin_path, disc, run_args = game
    env = sandbox_env(root, mod_dir)
    env.pop("OPENPETE_MODS_PREPARE_REBUILD", None)
    if rebuild:
        env["OPENPETE_MODS_PREPARE_REBUILD"] = mid
    with tempfile.TemporaryDirectory(prefix="openpete-modtest-") as fixture:
        write_fixture(mod_dir, Path(fixture))
        status, log = run_game([bin_path, "--headless", "--no-config", "--disc", disc, "--disc-cache", "0",
                                *run_args, "--frame-limit", "12", "--mods-dir", fixture], env)
    # The author knows the mod by its own folder, not by the link in the fixture.
    p = read_prepare_log(mid, log.replace(f"{fixture}/{mod_dir.name}/", f"{mod_dir}/"))
    unsettled = p.dir is None and not p.why
    if status is None:
        p.why = f"it was still running after {PREPARE_TIMEOUT_S} s and was stopped"
    elif status != 0 and unsettled and p.ran:
        p.why = f"the game ended while the step ran (exit status {status}): the step crashed or called exit"
    elif status != 0:
        p.why = p.why or f"the game ended with exit status {status}"
    elif unsettled and p.ran:
        p.why = "the game ended while the step ran: the step called exit"
    elif unsettled:
        p.why = f"the game did not load the mod: {p.last}" if p.last else \
            "the game did not load the mod; -v prints its log"
        p.warnings = compile_errors(mod_dir, game[0]) if "compile.log" in p.last else []
    if not p.why and not p.dir.is_dir():
        p.why = f"its directory is not there: {p.dir}"
    if not p.why:
        p.files = hash_files(p.dir)
    return p


def print_some(lines, more: str):
    """Print the first lines indented, and how many are left out."""
    for line in lines[:LIST_MAX]:
        print(f"    {line}")
    if len(lines) > LIST_MAX:
        print(f"    and {len(lines) - LIST_MAX} more; {more}")


def print_prepared(mid: str, slug: str, block, p: Prepared, kept: bool):
    """Print the record of one boot."""
    if p.why:
        print(f"[modtest] {mid}: FAIL - no files for {slug}: {p.why}")
        if kept and not p.ran and not p.warnings:
            print("  The step did not run this time. If the reason is from an earlier run, --rebuild runs the step again.")
    else:
        size = sum(s for s, _ in p.files.values())
        what = f"{len(p.files)} file(s), {size} bytes, for {slug}"
        if p.ran:
            print(f"[modtest] {mid}: made {what} in {p.seconds:.2f} s")
        else:
            print(f"[modtest] {mid}: found {what}; no input has changed, so the step did not run "
                  "(--rebuild makes them again)")
    print("  The step may read, by [prepare] in mod.toml:")
    print(f"    files:    {', '.join(block['files']) or 'none'}")
    print(f"    settings: {', '.join(block['config']) or 'none'}")
    print(f"    discs:    {', '.join(block['discs']) or slug}")
    if p.said:
        print("  The step said:")
        print_some(p.said, "-v prints them all")
    if p.warnings:
        print("  The game or the compiler says about the mod:")
        print_some(p.warnings, "-v prints them all")
    if p.why:
        return
    print(f"  Files in {p.dir}:" if kept else "  Files, deleted when this command ends (--store DIR keeps them):")
    print_some([f"{s:>10}  {path}" for path, (s, _) in sorted(p.files.items())], "--manifest FILE lists them all")


def compare_prepared(mid: str, first: Prepared, second: Prepared) -> bool:
    """Say whether two runs made the same files, naming those that differ."""
    if not second.ran:
        print(f"[modtest] {mid}: FAIL - the step did not run a second time, so nothing was compared")
        return False
    if first.dir.parent.name.split("-")[0] != second.dir.parent.name.split("-")[0]:
        print(f"[modtest] {mid}: FAIL - a file, a setting or a disc the step reads changed between the two runs; "
              "run this again")
        return False
    lines = []
    for path in sorted(first.files.keys() | second.files.keys()):
        a, b = first.files.get(path), second.files.get(path)
        if a != b:
            lines.append(f"{path}: " + ("only the second run made it" if a is None else
                                        "only the first run made it" if b is None else
                                        f"{a[0]} bytes, then {b[0]}" if a[0] != b[0] else "other content, same size"))
    if not lines:
        print(f"[modtest] {mid}: PASS - made twice, the same {len(second.files)} file(s) both times")
        return True
    print(f"[modtest] {mid}: FAIL - two runs from the same inputs made different files:")
    print_some(lines, "mend these first")
    print("  Look there for the time, random numbers, a path or a pointer written out, memory that was never set,\n"
          "  and work of several threads that is written in the order it ends.")
    return False


def store_root(store: Path, mod_dir: Path, ap) -> str:
    """The sandbox root of a prepare run: a fresh one, or the directory --store names, made ready."""
    if store is None:
        return sandbox_run_root()
    root = store.resolve()
    if root.is_relative_to(mod_dir):
        ap.error(f"--store {store} is inside the mod's folder; name a directory outside it")
    if root.exists() and not root.is_dir():
        ap.error(f"--store {store} is a file")
    if root.is_dir() and any(root.iterdir()) and not (root / "state" / "openpete").is_dir():
        ap.error(f"--store {store} holds other files; name an empty or a new directory")
    sandbox()  # waits out a timing window
    root.mkdir(parents=True, exist_ok=True)
    sandbox_own_cache(str(root))
    (root / "cards").mkdir(exist_ok=True)
    return str(root)


def write_manifest(path: Path, files):
    """Write one line per file, sorted by path: path, size and SHA-256 with tabs between."""
    rows = sorted((name.encode(), size, sha) for name, (size, sha) in files.items())
    path.write_bytes(b"".join(b"%s\t%d\t%s\n" % (name, size, sha.encode()) for name, size, sha in rows))


def main_prepare(argv) -> int:
    """The prepare command: argv is the command line without the word itself."""
    ap = argparse.ArgumentParser(prog="modtest.py prepare",
                                 description="Run a mod's prepare step without a window and say what it made.")
    ap.add_argument("mod", type=Path, help="the mod's folder")
    ap.add_argument("--game", default="spyro-1", help="game to run it for; default spyro-1")
    ap.add_argument("--rebuild", action="store_true", help="make the files again although the store has them")
    ap.add_argument("--store", type=Path, metavar="DIR", help="keep the files in DIR and use them again the next time")
    ap.add_argument("--twice", action="store_true", help="make the files a second time and compare")
    ap.add_argument("--manifest", type=Path, metavar="FILE", help="write path, size and SHA-256 of each file to FILE")
    ap.add_argument("-v", "--verbose", action="store_true", help="print the game's whole log too")
    args = ap.parse_args(argv)
    mod_dir = args.mod.resolve()
    if not (mod_dir / "mod.toml").is_file():
        ap.error(f"{args.mod} has no mod.toml; name the mod's folder")
    if args.manifest and not args.manifest.resolve().parent.is_dir():
        ap.error(f"--manifest {args.manifest}: its directory does not exist")
    man = parse_manifest(mod_dir)
    mid, block = man["id"], man["prepare"]
    if block is None:
        print(f"[modtest] {mid}: FAIL - mod.toml has no [prepare] block, so there is no step to run")
        return 1
    game = (args.game, *resolve_game(args.game))
    if not build_lock.read(game[1], "modtest"):
        return 75
    root = store_root(args.store, mod_dir, ap)

    def boot(rebuild: bool) -> Prepared:
        p = boot_prepare(mod_dir, mid, game, root, rebuild)
        if args.verbose:
            print(p.log)
        return p

    first = last = boot(args.rebuild)
    print_prepared(mid, args.game, block, first, args.store is not None)
    ok = not first.why
    if ok and args.rebuild and not first.ran:
        print(f"[modtest] {mid}: FAIL - the step did not run again")
        ok = False
    if ok and args.twice:
        last = boot(True)
        if last.why:
            print(f"[modtest] {mid}: FAIL - the second run made no files: {last.why}")
            ok = False
        else:
            ok = compare_prepared(mid, first, last)
    if args.manifest and ok:
        write_manifest(args.manifest, last.files)
        print(f"  {args.manifest} lists path, size and SHA-256 of each file.")
    elif args.manifest:
        print(f"  {args.manifest} was not written.")
    return 0 if ok else 1


def prepare_argv(argv):
    """The command line without the word prepare when that is the command, --game before it allowed; else None."""
    lead = 0
    if argv and argv[0].startswith("--game"):
        lead = 1 if "=" in argv[0] else 2
    return argv[:lead] + argv[lead + 1:] if argv[lead:lead + 1] == ["prepare"] else None


def main():
    prepare = prepare_argv(sys.argv[1:])
    if prepare is not None:
        return main_prepare(prepare)
    ap = argparse.ArgumentParser(epilog="modtest.py prepare --help: run a mod's prepare step")
    ap.add_argument("mods", nargs="+", type=Path)
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("-j", "--jobs", type=int, default=1,
                    help="mods run at once (default 1)")
    ap.add_argument("--game", default="spyro-1",
                    help="game slug (scripts/lib/game.sh); default spyro-1")
    args = ap.parse_args()
    if args.jobs < 1:
        ap.error("--jobs must be at least 1")

    game = (args.game, *resolve_game(args.game))
    # Hold the build directory against a build for the whole run (build_lock.py).
    if not build_lock.read(game[1], "modtest"):
        sys.exit(75)

    def run_buffered(mod_dir: Path):
        """Run one mod, returning its result, its buffered report lines and
        the exception that ended it (None when it returned)."""
        lines = []
        try:
            status, reason = run_one(mod_dir, game, args.verbose,
                                     lines.append, args.jobs > 1)
        except Exception as exc:  # re-raised in order, after the lines
            return None, None, lines, exc
        return status, reason, lines, None

    passed, failed, skipped = [], [], []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        # Results are consumed in submission order: a mod's lines print once
        # it and every mod before it have finished.
        futures = [pool.submit(run_buffered, d) for d in args.mods]
        results = []
        for fut in futures:
            status, reason, lines, exc = fut.result()
            for line in lines:
                print(line)
            sys.stdout.flush()
            if exc is not None:
                for other in futures:
                    other.cancel()
                raise exc
            results.append((status, reason))
    for mod_dir, (status, reason) in zip(args.mods, results):
        if status == "pass":
            passed.append(mod_dir.name)
        elif status == "skip":
            skipped.append((mod_dir.name, reason))
        else:
            failed.append(mod_dir.name)

    n = len(args.mods)
    print(f"[modtest] summary: {n} mod(s) - {len(passed)} passed, "
          f"{len(skipped)} skipped, {len(failed)} failed")
    for mid, reason in skipped:
        print(f"[modtest]   skipped: {mid} - {reason}")
    for mid in failed:
        print(f"[modtest]   failed: {mid}")

    # A run that executed nothing proves nothing: report it as a failure
    # rather than as a green gate.
    if not passed and not failed:
        print("[modtest] no [test] block executed - VACUOUS")
        return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
