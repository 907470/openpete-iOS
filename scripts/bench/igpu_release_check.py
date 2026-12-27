#!/usr/bin/env python3
"""igpu_release_check.py: does a release candidate cost more GPU work per
present than the last release on integrated Intel graphics?

  scripts/bench/igpu_release_check.py CANDIDATE.tar.xz REFERENCE.tar.xz
      [--out DIR] [--wait S] [--dry-run]
  scripts/bench/igpu_release_check.py --judge DIR

Run once before a release, not per change. The archives are the Linux
.tar.xz packages a release publishes. The machine is the fleet host `ptah`
(Intel Arc 140V, Mesa ANV) on its own panel.

Rows: Spyro 1 at the Artisans spawn under --lod extended and --lod original,
Spyro 2 at the Summer Forest spawn under --lod extended. Every leg renders
1920x1080 fullscreen, --ssaa 1, fog off, --vsync 0, --render-fps 60, for
FRAME_LIMIT VBLs; REPS legs per arm and row, the arms alternating and the
order flipping each repetition.

Measure: GPU work per present in Mcyc, the sum of the depth-0 GPU timer
zones (the [gpu-pass] report without OPENPETE_GPU_TIMERS_VERBOSE, which
prints exactly those) times the mean GPU clock, both over the last
WINDOW_LINES reports of the leg (one report per second). The clock is sampled
on the machine at 10 Hz; a sample of 0 is a sleeping GPU and is left out.

Verdict per row: FAIL when the candidate's mean is more than 5% above the
reference's, else PASS. VACUOUS, never PASS, when a leg is not evidence (see
leg_problems) or a row cannot carry a 5% verdict (see judge_row). A row the
reference has no game for is NOT COMPARED and says so.

The timing window of the host (timing_lock.py) is taken once per archive
preparation and once per repetition and released between, so another job gets
in after at most one session. The first run of an archive unpacks it, builds
its modules and lets its background pipeline compile finish; later runs reuse
that. During a session igpu_release_host.py's guard owns the panel: it
records the mode, scale and dpms state and restores them when this process
ends, also by SIGKILL or a lost connection. The power profile is never set;
every leg must have run under the same one.

Results: DIR/<row>.<arm>.<rep>.json and .oppl, DIR/plan.json, DIR/result.json.
A run given the --out of an interrupted one keeps that run's legs when the
archives are the same. --judge repeats the verdict from DIR alone.

Exit: 0 PASS, 2 FAIL, 65 refused or VACUOUS, 64 SKIP (no such machine),
66 usage.

sandbox-guard: intentional the host half points every per-user path into the
release's own root, since releases older than OPENPETE_SANDBOX ignore it.
xvfb-guard: intentional the test machine's own display and GPU are measured.
"""
# mem-claim-guard: intentional the legs run alone on the measuring host, not on this machine
import argparse
import json
import os
import re
import select
import shlex
import signal
import subprocess
import sys
import tarfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "scripts", "pacing"))
import pacelog                                              # noqa: E402
import preflight                                            # noqa: E402
import timing_lock                                          # noqa: E402

EXIT_PASS, EXIT_FAIL, EXIT_SKIP, EXIT_REFUSED, EXIT_USAGE = 0, 2, 64, 65, 66
HOST = "ptah"
GPU = ("0x8086", "0x64a0")
REMOTE = ".cache/openpete-igpu-check"
# Row name, game, level, --lod.
ROWS = (("artisans-extended", "spyro-1", "artisans", "extended"),
        ("artisans-original", "spyro-1", "artisans", "original"),
        ("summer-forest-extended", "spyro-2", "summer_forest", "extended"))
DISCS = {"spyro-1": "m2bench/discs/spyro-1/SCUS-94228.cue",
         "spyro-2": "m2bench/discs/spyro-2/SCUS-94425.cue"}
ARMS = ("ref", "cand")
REPS = 3
SIZE = "1920x1080"
CAP = 60
FRAME_LIMIT = 3200
WINDOW_LINES = 18
LIMIT = 1.05

# Bounds, each from 30 capped legs in ten cells (two builds, five views)
# taken on this machine over this window.
#
# Presents per second under the 60 cap read 59.0 to 60.05 there.
RATE_MIN, RATE_MAX = 57.0, 61.0
# (max - min) / mean of three legs read 0.1% to 1.9% on the rows above. Three
# legs with range r have a mean with standard error r/2.9, so the ratio of two
# such means has r/2.1: at 4% that is 1.9%, and a wider cell cannot tell 5%
# from noise.
SPREAD_MAX = 0.04
# Cost against clock, from five builds and views measured both near 650 MHz
# and near 1600 MHz: 1.6% to 3.1% more cycles per 100 MHz (memory does not
# speed up with the core).
SLOPE_PER_100MHZ = (0.016, 0.031)
# The clock gap whose largest correction reaches 2% of the cost, under half
# of the 5% limit. Capped cells of one session differed by at most 35 MHz.
CLOCK_GAP_MAX = 60.0
CLOCK_SAMPLES_MIN = 30

SSH = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=10"]


class Refused(Exception):
    """A precondition failed: the run ends without a verdict."""


class Skip(Exception):
    """The test machine does not answer."""


# ---- the verdict, from stored legs -------------------------------------------

def gpu_lines(leg):
    """[(time, {zone: us})] of the leg's [gpu-pass] reports. A name with a dot
    is a nested zone and is left out."""
    out = []
    for t, text in leg["lines"]:
        if not text.startswith("[gpu-pass"):
            continue
        w = re.sub(r"^\[gpu-pass[^\]]*\]", "", text).replace("(ema us)", "").split()
        out.append((t, {w[i]: float(w[i + 1]) for i in range(0, len(w) - 1, 2)
                        if "." not in w[i]}))
    return out


def render_size(leg):
    """The size the leg drew last: the [render-res] target, else (a release
    without that line) the depth pre-pass target; None when neither is
    printed."""
    sizes = [m.group(1) for _, t in leg["lines"]
             for m in [re.search(r"^\[render-res\].*?\bT=(\d+x\d+)", t)] if m]
    sizes = sizes or [m.group(1) for _, t in leg["lines"]
                      for m in [re.search(r"pre-pass target (\d+x\d+)", t)] if m]
    return sizes[-1] if sizes else None


def pace_summary(path):
    """{rate, live_s, present_mode, fullscreen, render_fps} of a leg's pace
    log: presents per second over the measured window's length, and the seconds
    of live play before the log's end."""
    log = pacelog.read(path)
    rate = preflight.present_rate(log, float(WINDOW_LINES))
    live = [r.t_ns for r in log.records
            if r.type == pacelog.VBL and not r.flags & pacelog.F_NOT_LIVE]
    end = max((r.t_ns for r in log.records), default=0)
    return {"rate": rate[0] if rate else 0.0,
            "live_s": (end - min(live)) / 1e9 if live else 0.0,
            "present_mode": log.env.get("present_mode"),
            "fullscreen": log.env.get("fullscreen"), "render_fps": log.env.get("render_fps")}


def measure(leg):
    """{ms, mhz, mcyc, zones, samples} over the leg's last WINDOW_LINES
    reports, or None with fewer reports or no running clock sample."""
    lines = gpu_lines(leg)[-WINDOW_LINES:]
    if len(lines) < WINDOW_LINES:
        return None
    t0, t1 = lines[0][0] - 1.0, lines[-1][0]
    mhz = [c[1] for c in leg["clock"] if t0 <= c[0] <= t1 and c[1] > 0]
    zones = {}
    for _, z in lines:
        for k, v in z.items():
            zones[k] = zones.get(k, 0.0) + v / len(lines)
    us = sum(zones.values())
    if not mhz or us <= 0:
        return None
    clk = sum(mhz) / len(mhz)
    return {"ms": us / 1000, "mhz": clk, "mcyc": us * clk / 1e6, "samples": len(mhz),
            "zones": {k: v * clk / 1e6 for k, v in zones.items()}, "t0": t0, "t1": t1}


def walk_problem(leg, t0):
    """Why the background pipeline compile disqualifies the leg, or None. A
    release without that compile prints no such line."""
    walks = [(t, s) for t, s in leg["lines"] if "background walk:" in s]
    if leg.get("walks_expected") and not walks:
        return "the background pipeline compile did not finish"
    for t, s in walks:
        made = re.search(r"created (\d+)", s)
        if t > t0:
            return "the background pipeline compile ended inside the measured window"
        if made and int(made.group(1)) > 0:
            return "%s pipelines were still uncompiled (cold cache)" % made.group(1)
    return None


def leg_problems(leg):
    """Every reason the leg is not evidence, as text; empty for a good leg."""
    out = []
    if leg["rc"] != 0 or leg["timed_out"]:
        out.append("exit %s%s: %s" % (leg["rc"], " at the time limit" if leg["timed_out"] else "",
                                      " | ".join(leg["tail"][-2:])[:200]))
    size = render_size(leg)
    if size != SIZE:
        out.append("rendered %s, not %s" % (size or "at an unknown size", SIZE))
    if not gpu_lines(leg):
        out.append("the GPU timers gave no zones")
    m = measure(leg)
    if m is None:
        out.append("under %d GPU timer reports, zero cost or no clock reading" % WINDOW_LINES)
    else:
        if m["samples"] < CLOCK_SAMPLES_MIN:
            out.append("%d clock readings (want %d)" % (m["samples"], CLOCK_SAMPLES_MIN))
        if any(c[2] != "On" for c in leg["clock"] if m["t0"] <= c[0] <= m["t1"]):
            out.append("the panel was off inside the measured window")
        w = walk_problem(leg, m["t0"])
        if w:
            out.append(w)
    p = leg["pace"]
    if not RATE_MIN <= p["rate"] <= RATE_MAX:
        out.append("%.1f presents/s: the %d cap was not held" % (p["rate"], CAP))
    if p["live_s"] < WINDOW_LINES + 1:
        out.append("%.1f s of live play (want %d)" % (p["live_s"], WINDOW_LINES + 1))
    if (p["present_mode"], p["fullscreen"], p["render_fps"]) != ("immediate", "1", str(CAP)):
        out.append("ran present mode %s, fullscreen %s, cap %s" % (
            p["present_mode"], p["fullscreen"], p["render_fps"]))
    for when in ("power", "power_after"):
        if leg[when]["ac"] is not True:
            out.append("not on mains power")
            break
    if leg["power"] != leg["power_after"]:
        out.append("the power profile or source changed during the leg")
    return out


def stats(values):
    """(mean, min, max)."""
    return sum(values) / len(values), min(values), max(values)


def spread(values):
    """(max - min) / mean."""
    mean, lo, hi = stats(values)
    return (hi - lo) / mean


def corrected(ratio, gap_mhz, slope):
    """`ratio` with the candidate's cost moved to the reference's clock."""
    return ratio * (1.0 - slope * gap_mhz / 100.0)


def decide(ratio, gap, problems):
    """(verdict, reasons) from the raw ratio, the arms' clock gap (candidate
    minus reference, MHz) and the reasons already found."""
    if problems:
        return "VACUOUS", problems
    over = {r > LIMIT for r in [ratio] + [corrected(ratio, gap, s) for s in SLOPE_PER_100MHZ]}
    if len(over) > 1:
        return "VACUOUS", ["the %+.0f MHz clock gap decides which side of %.2f the ratio is on"
                           % (gap, LIMIT)]
    if over == {True}:
        return "FAIL", []
    if abs(gap) > CLOCK_GAP_MAX:
        return "VACUOUS", ["the arms' clocks differ by %+.0f MHz (bound %.0f)"
                           % (gap, CLOCK_GAP_MAX)]
    return "PASS", []


def judge_row(legs):
    """The verdict of one row from {arm: [leg]}: {verdict, reasons, ratio,
    gap, arms}."""
    reasons, arms = [], {}
    for arm in ARMS:
        if len(legs[arm]) != REPS:
            reasons.append("%s: %d of %d legs" % (arm, len(legs[arm]), REPS))
        for i, leg in enumerate(legs[arm], 1):
            reasons += ["%s leg %d: %s" % (arm, i, p) for p in leg_problems(leg)]
        ms = [m for m in map(measure, legs[arm]) if m]
        if not ms:
            continue
        a = {k: [m[k] for m in ms] for k in ("mcyc", "ms", "mhz")}
        a["rate"] = [leg["pace"]["rate"] for leg in legs[arm]]
        names = {z for m in ms for z in m["zones"]}
        a["zones"] = {z: sum(m["zones"].get(z, 0.0) for m in ms) / len(ms) for z in names}
        arms[arm] = a
        if spread(a["mcyc"]) > SPREAD_MAX:
            reasons.append("%s: the legs spread %.1f%% of their mean (bound %.0f%%)" % (
                arm, 100 * spread(a["mcyc"]), 100 * SPREAD_MAX))
    both = legs["ref"] + legs["cand"]
    for what, key in (("power profiles", lambda g: "%s/%s" % (g["power"]["profile"],
                                                              g["power"]["platform"])),
                      ("drivers", lambda g: g["driver"])):
        seen = sorted({key(g) for g in both})
        if len(seen) > 1:
            reasons.append("the legs ran under different %s: %s" % (what, ", ".join(seen)))
    if len(arms) < 2:
        return {"verdict": "VACUOUS", "reasons": reasons, "arms": arms}
    ratio = stats(arms["cand"]["mcyc"])[0] / stats(arms["ref"]["mcyc"])[0]
    gap = stats(arms["cand"]["mhz"])[0] - stats(arms["ref"]["mhz"])[0]
    verdict, reasons = decide(ratio, gap, reasons)
    return {"verdict": verdict, "reasons": reasons, "ratio": ratio, "gap": gap, "arms": arms}


def overall(rows):
    """The run's verdict: FAIL over VACUOUS over PASS; VACUOUS when no row was
    compared."""
    seen = {r["verdict"] for r in rows.values()} - {"NOT COMPARED"}
    for v in ("FAIL", "VACUOUS", "PASS"):
        if v in seen:
            return v
    return "VACUOUS"


def print_row(name, r):
    """One row's two arms, ratio, verdict and reasons."""
    for arm in ARMS:
        a = r.get("arms", {}).get(arm)
        if not a:
            continue
        print("%-23s %-4s  %s  %s  %s  %5.1f" % (
            (name, arm) + tuple(f % stats(a[k]) for f, k in (
                ("%6.3f [%6.3f-%6.3f]", "mcyc"), ("%6.2f [%5.2f-%5.2f]", "ms"),
                ("%5.0f [%4.0f-%4.0f]", "mhz"))) + (stats(a["rate"])[0],)))
    tail = "  ratio %.3f  clock gap %+.0f MHz" % (r["ratio"], r["gap"]) if "ratio" in r else ""
    print("%-23s %s%s" % (name, r["verdict"], tail))
    for why in r["reasons"]:
        print("    " + why)
    if r["verdict"] == "FAIL":
        za, zb = r["arms"]["ref"]["zones"], r["arms"]["cand"]["zones"]
        top = sorted(set(za) | set(zb), key=lambda z: za.get(z, 0) - zb.get(z, 0))[:4]
        print("    largest rises, Mcyc: " + ", ".join(
            "%s %.2f -> %.2f" % (z, za.get(z, 0), zb.get(z, 0)) for z in top))


def judge(out):
    """Read DIR, print the table, write result.json; the exit code."""
    with open(os.path.join(out, "plan.json")) as f:
        plan = json.load(f)
    print("candidate %s\nreference %s" % (plan["cand"]["name"], plan["ref"]["name"]))
    print("%-23s %-4s  %-22s  %-19s  %-17s  %s" % (
        "row", "arm", "Mcyc/present", "GPU ms", "clock MHz", "presents/s"))
    rows = {}
    for name, game, _, _ in ROWS:
        if game not in plan["ref"]["games"]:
            rows[name] = {"verdict": "NOT COMPARED", "reasons": [
                "the reference %s has no %s" % (plan["ref"]["name"], game)]}
        else:
            legs = {arm: [load_leg(out, name, arm, r) for r in range(1, REPS + 1)]
                    for arm in ARMS}
            rows[name] = judge_row({a: [g for g in v if g] for a, v in legs.items()})
        print_row(name, rows[name])
    verdict = overall(rows)
    n = sum(1 for r in rows.values() if r["verdict"] != "NOT COMPARED")
    print("verdict: %s (%d of %d rows compared, limit %.2f)" % (verdict, n, len(ROWS), LIMIT))
    with open(os.path.join(out, "result.json"), "w") as f:
        json.dump({"verdict": verdict, "rows": rows, "plan": plan}, f, indent=1)
    return {"PASS": EXIT_PASS, "FAIL": EXIT_FAIL}.get(verdict, EXIT_REFUSED)


def load_leg(out, row, arm, rep):
    """A stored leg, or None."""
    try:
        with open(os.path.join(out, "%s.%s.%d.json" % (row, arm, rep))) as f:
            return json.load(f)
    except OSError:
        return None


# ---- archives ----------------------------------------------------------------

def archive_games(names):
    """The games a Linux release archive runs, from its member names: those
    with a module manifest for the one executable, or the one game a per-game
    executable names."""
    rel = {n.split("/", 1)[1] for n in names if "/" in n}
    if "openpete" in rel:
        return sorted({m.group(1) for n in rel
                       for m in [re.match(r"recomp/manifest/(spyro-\d)(/|$)", n)] if m})
    return sorted("spyro-" + m.group(1) for n in rel
                  for m in [re.fullmatch(r"openpete-spyro(\d)", n)] if m)


def read_archive(path):
    """{path, name, sha, games} of a release archive; Refused for anything
    else."""
    if not path.endswith(".tar.xz"):
        raise Refused("%s is not a Linux release .tar.xz" % path)
    try:
        sha = preflight._sha(path)
        with tarfile.open(path) as t:
            names = t.getnames()
    except (OSError, tarfile.TarError) as e:
        raise Refused("%s: %s" % (path, e)) from e
    games = archive_games(names)
    if not games:
        raise Refused("%s holds no openpete executable with a game" % path)
    return {"path": os.path.abspath(path), "name": os.path.basename(path)[:-len(".tar.xz")],
            "sha": sha, "games": games}


# ---- the machine -------------------------------------------------------------

class Machine:
    """The test machine over ssh: igpu_release_host.py's commands."""

    def __init__(self, ssh):
        self.ssh = ssh

    def sh(self, script, timeout=60, check=True):
        """stdout of a bash script on the machine."""
        r = subprocess.run([*SSH, self.ssh, "bash -s"], input=script, capture_output=True,
                           text=True, timeout=timeout)
        if r.returncode == 255:
            raise Skip("%s does not answer: %s" % (self.ssh, r.stderr.strip()[:200]))
        if check and r.returncode != 0:
            raise Refused("on %s: %s" % (HOST, (r.stderr or r.stdout).strip()[-300:]))
        return r.stdout

    def copy(self, src, dst, timeout=600):
        """scp one file to or from the machine (a `:`-led path is remote)."""
        full = [self.ssh + p if p.startswith(":") else p for p in (src, dst)]
        r = subprocess.run(["scp", "-q", "-o", "BatchMode=yes", *full], timeout=timeout,
                           capture_output=True, text=True)
        if r.returncode != 0:
            raise Refused("scp %s: %s" % (src, r.stderr.strip()[:200]))

    def tool(self, *args, timeout=60):
        """The JSON object a host command prints last."""
        out = self.sh("exec python3 %s/host.py %s\n" % (
            REMOTE, " ".join(shlex.quote(a) for a in args)), timeout)
        return json.loads(out.strip().splitlines()[-1])

    def install(self):
        """Copy the host half over; Skip when the machine does not answer."""
        try:
            self.sh("mkdir -p %s" % REMOTE, 30)
        except subprocess.TimeoutExpired as e:
            raise Skip("%s does not answer" % self.ssh) from e
        self.copy(os.path.join(HERE, "igpu_release_host.py"), ":%s/host.py" % REMOTE)


class Panel:
    """One session's panel guard (igpu_release_host.py guard) and its beat."""

    def __init__(self, machine):
        self.p = subprocess.Popen([*SSH, machine.ssh, "exec python3 %s/host.py guard" % REMOTE],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.done = threading.Event()
        self.first = self._line(120)
        if not self.first or not self.first["ok"]:
            self.close()
            raise Refused("the panel did not take %s: %s" % (SIZE, self.first))
        threading.Thread(target=self._beat, daemon=True).start()

    def _line(self, timeout):
        if not select.select([self.p.stdout], [], [], timeout)[0]:
            return None
        text = self.p.stdout.readline()
        return json.loads(text) if text.strip() else None

    def _beat(self):
        while not self.done.wait(10):
            try:
                os.write(self.p.stdin.fileno(), b"\n")
            except (OSError, ValueError):
                return

    def close(self):
        """End the session: the guard's restore report, or None."""
        self.done.set()
        try:
            self.p.stdin.close()
        except OSError:
            pass
        last = self._line(60)
        try:
            self.p.wait(10)
        except subprocess.TimeoutExpired:
            self.p.kill()
        ok = bool(last and last.get("ok"))
        print("panel restored: %s" % (last["now"] if ok else "NOT CONFIRMED %s" % last))
        return ok


ACCEPT = ("tuned", "power-profile", "display-on")


def machine_checks(exe, args):
    """preflight's checks of the host for one leg. The power profile is
    compared between the legs instead, a package has no build tree, and the
    guard turns the panel on. This machine's OPENPETE_BACKGROUND does not reach
    the leg."""
    decl = preflight.Decl("cost", timer=True, pixels=SIZE)
    checks = preflight.run_checks(HOST, exe, args, {"OPENPETE_BACKGROUND": "0"}, None, decl)
    return preflight.apply_accepts(checks, set(ACCEPT))


class Session:
    """One hold of the host's timing window with the panel in the test mode.
    Entering waits, holding nothing, until the machine is idle, then takes the
    window and checks again."""

    def __init__(self, machine, purpose, wait_s):
        self.machine, self.purpose, self.wait_s = machine, purpose, wait_s
        self.window = self.panel = None
        self.token = None

    def _blocking(self, held):
        bad = [c for c in machine_checks(None, ()) if c.blocks()]
        return [c for c in bad if held or c.name != "lock"]

    def _take(self):
        end = time.monotonic() + self.wait_s
        told = None
        while True:
            bad = self._blocking(held=False)
            if not bad:
                left = max(1.0, end - time.monotonic())
                self.window = timing_lock.acquire(self.purpose, HOST, timeout=left)
                if self.window is None:
                    raise Refused("%s: the timing window stayed held for %d s"
                                  % (HOST, self.wait_s))
                self.token = os.environ.get(timing_lock.TOKEN_ENV)
                os.environ[timing_lock.TOKEN_ENV] = self.window.token
                bad = self._blocking(held=True)
                if not bad:
                    return
                self._drop()
            text = "; ".join("%s: %s" % (c.name, c.reading[:120]) for c in bad)
            if not all(c.waitable() for c in bad) or time.monotonic() >= end:
                raise Refused("%s is not ready: %s" % (HOST, text))
            if text != told:
                print("waiting for %s: %s" % (HOST, text), flush=True)
                told = text
            time.sleep(preflight.WAIT_POLL_S)

    def _drop(self):
        if self.window:
            self.window.release()
            self.window = None
            os.environ.pop(timing_lock.TOKEN_ENV, None)
            if self.token:
                os.environ[timing_lock.TOKEN_ENV] = self.token

    def __enter__(self):
        self._take()
        try:
            self.panel = Panel(self.machine)
        except BaseException:
            self._drop()
            raise
        return self

    def __exit__(self, *exc):
        try:
            back = self.panel.close()
        finally:
            self._drop()
        if not back and exc[0] is None:
            raise Refused("the panel state was not restored; see %s/guard.log on %s"
                          % (REMOTE, HOST))


def game_args(help_text, game, level, lod, limit, pace):
    """The leg's arguments. Fog off is spelled --fog off, or --fog-scale 100
    in a release whose --help has no --fog."""
    fog = ["--fog", "off"] if re.search(r"^\s*--fog\s", help_text, re.M) else \
        ["--fog-scale", "100"]
    return ["--no-config", "--no-card", "--input-lock", "--vibration", "0", "--mute", "1",
            "--fullscreen", "1", "--ssaa", "1", "--disc", "$HOME/" + DISCS[game],
            "--skip-to-level", level, "--lod", lod, *fog, "--vsync", "0",
            "--render-fps", str(CAP), "--frame-limit", str(limit), "--pace-log", pace]


def spec_json(home, **kw):
    """A host command's SPEC with $HOME written out."""
    return json.dumps(kw).replace("$HOME", home)


class Run:
    """One check: the machine, the two archives and the output directory."""

    def __init__(self, machine, plan, out, wait_s):
        self.machine, self.plan, self.out, self.wait_s = machine, plan, out, wait_s
        self.home = machine.sh("printf %s \"$HOME\"")
        self.help = {}

    def root(self, arm):
        return "%s/%s/%s" % (self.home, REMOTE, self.plan[arm]["sha"][:12])

    def spec(self, arm, game, args, tag, timeout, **kw):
        return spec_json(self.home, pkg=self.root(arm) + "/pkg", root=self.root(arm), game=game,
                         game_args=args, tag=tag, timeout=timeout,
                         env={"OPENPETE_GPU_TIMERS": "1"}, **kw)

    def unpacked(self, arm):
        """Read the release's --help as unpack() stored it; False when the
        machine does not hold the release."""
        self.help[arm] = self.machine.sh("cd %s 2>/dev/null && [ -e unpacked ] && cat help.txt "
                                         "|| true" % self.root(arm))
        return bool(self.help[arm])

    def unpack(self, arm):
        """Copy and unpack the archive and store its --help. Called inside a
        session: the copy and the decompression load the machine."""
        a, root = self.plan[arm], self.root(arm)
        print("copying %s" % a["name"], flush=True)
        self.machine.sh("mkdir -p %s/pkg" % root)
        self.machine.copy(a["path"], ":%s/archive.tar.xz" % root)
        self.machine.sh(
            "cd %s && tar xJf archive.tar.xz -C pkg --strip-components=1 && rm -f archive.tar.xz "
            "&& for e in pkg/openpete pkg/openpete-spyro?; do [ -x $e ] && "
            "{ OPENPETE_VIBRATION=0 ./$e --help > help.txt 2>&1; break; }; done; "
            "[ -s help.txt ] && touch unpacked" % root, 300)
        if not self.unpacked(arm):
            raise Refused("%s printed no --help" % a["name"])

    def games(self):
        """The games of the rows both archives run."""
        return [g for g in dict.fromkeys(r[1] for r in ROWS) if g in self.plan["ref"]["games"]]

    def prepared(self, arm, game, mesa):
        mark = self.machine.sh("cat %s/warm.%s 2>/dev/null || true" % (self.root(arm), game))
        return mark.strip() == mesa

    def prepare(self, arm, game, mesa):
        """Build the game's module and let the background pipeline compile
        finish, so no leg measures either."""
        root = self.root(arm)
        base = game_args(self.help[arm], game, "", "", 300, "")
        boot = base[:base.index("--fullscreen")] + ["--headless", "--disc",
                                                    "$HOME/" + DISCS[game],
                                                    "--frame-limit", "300"]
        r = self.machine.tool("build", self.spec(arm, game, boot, "build", 1500), timeout=1600)
        if r["rc"] != 0:
            raise Refused("%s: the first %s boot failed (%d): %s" % (
                self.plan[arm]["name"], game, r["rc"], " | ".join(r["tail"][-3:])))
        print("%s %s: module ready in %.0f s" % (self.plan[arm]["name"], game, r["wall_s"]),
              flush=True)
        level, lod = next((lv, ld) for _, g, lv, ld in ROWS if g == game)
        args = game_args(self.help[arm], game, level, lod, 12000, root + "/warm.oppl")
        leg = self.machine.tool("leg", self.spec(arm, game, args, "warm", 330,
                                                 stop_after="background walk:"), timeout=400)
        walked = any("background walk:" in t for _, t in leg["lines"])
        if not gpu_lines(leg):
            raise Refused("%s: the warm-up run of %s gave no GPU timer zones: %s" % (
                self.plan[arm]["name"], game, " | ".join(leg["tail"][-3:])))
        self.machine.sh("printf %%s %s > %s/warm.%s; printf %%d %d > %s/walks.%s" % (
            shlex.quote(mesa), root, game, walked, root, game))
        print("%s %s: pipelines warm in %.0f s (%s)" % (
            self.plan[arm]["name"], game, leg["end"] - leg["start"],
            "background compile finished" if walked else "no background compile reported"),
            flush=True)

    def leg(self, row, arm, rep, mesa):
        """Run and store one leg."""
        name, game, level, lod = row
        tag = "%s.%s.%d" % (name, arm, rep)
        pace = "%s/%s.oppl" % (self.root(arm), tag)
        args = game_args(self.help[arm], game, level, lod, FRAME_LIMIT, pace)
        exe = "%s/pkg/openpete" % self.root(arm)
        for attempt in range(4):
            bad = [c for c in machine_checks(exe, args) if c.blocks()]
            if not bad:
                break
            if attempt == 3 or any(c.name not in ("load", "idle") for c in bad):
                raise Refused("%s before %s: %s" % (HOST, tag, "; ".join(
                    "%s: %s" % (c.name, c.reading[:120]) for c in bad)))
            time.sleep(10)
        self.machine.sh("rm -f %s" % shlex.quote(pace))
        leg = self.machine.tool("leg", self.spec(arm, game, args, tag, 180), timeout=240)
        leg["driver"] = mesa
        leg["walks_expected"] = self.machine.sh(
            "cat %s/walks.%s" % (self.root(arm), game)).strip() == "1"
        local = os.path.join(self.out, tag + ".oppl")
        try:
            self.machine.copy(":" + pace, local)
            leg["pace"] = pace_summary(local)
        except (Refused, SystemExit) as e:
            raise Refused("%s wrote no pace log: %s | %s" % (tag, e, " | ".join(
                leg["tail"][-3:]))) from e
        with open(os.path.join(self.out, tag + ".json"), "w") as f:
            json.dump(leg, f)
        m, bad = measure(leg), leg_problems(leg)
        print("  %-28s %s%s" % (tag, "%.3f Mcyc  %.2f ms  %.0f MHz  %.1f presents/s" % (
            m["mcyc"], m["ms"], m["mhz"], leg["pace"]["rate"]) if m else "no measure",
            "  NOT EVIDENCE: " + "; ".join(bad) if bad else ""), flush=True)

    def repetition(self, rep, mesa):
        """Every row once per arm, inside one session; stored legs are kept."""
        order = ARMS if rep % 2 else ARMS[::-1]
        todo = [(row, arm) for row in ROWS if row[1] in self.plan["ref"]["games"]
                for arm in order if load_leg(self.out, row[0], arm, rep) is None]
        if not todo:
            return
        with Session(self.machine, "igpu-release-check rep %d" % rep, self.wait_s):
            for row, arm in todo:
                self.leg(row, arm, rep, mesa)


def check_machine(info):
    """Refuse a machine state no session can measure in."""
    if (info["gpu_vendor"], info["gpu_device"]) != GPU:
        raise Refused("%s's GPU is %s:%s, not the Arc 140V" % (
            HOST, info["gpu_vendor"], info["gpu_device"]))
    if info["ac"] is not True:
        raise Refused("%s is not on mains power" % HOST)
    if not info["clock"]:
        raise Refused("%s has no GPU clock files" % HOST)
    if "error" in info["panel"]:
        raise Refused("%s's panel: %s" % (HOST, info["panel"]["error"]))


def open_plan(out, cand, ref):
    """The run's plan, kept when `out` already holds one for the same two
    archives, refused when it holds another's."""
    plan = {"cand": cand, "ref": ref}
    path = os.path.join(out, "plan.json")
    if os.path.exists(path):
        with open(path) as f:
            old = json.load(f)
        if any(old[a]["sha"] != plan[a]["sha"] for a in ARMS):
            raise Refused("%s holds a run of other archives" % out)
        print("continuing %s: its legs are kept" % out)
        return plan
    os.makedirs(out, exist_ok=True)
    with open(path, "w") as f:
        json.dump(plan, f, indent=1)
    return plan


def run(a):
    """The whole check; the exit code."""
    t0 = time.monotonic()
    cfg = preflight._fleet_hosts().get(HOST)
    if not cfg or cfg.get("transport") != "ssh":
        raise Skip("%s is not in fleet-hosts.toml" % HOST)
    cand, ref = read_archive(a.candidate), read_archive(a.reference)
    missing = [g for g in {r[1] for r in ROWS} if g not in cand["games"]]
    if missing:
        raise Refused("the candidate has no %s" % ", ".join(sorted(missing)))
    machine = Machine(cfg["ssh"])
    machine.install()
    info = machine.tool("info")
    print("%s: %s, kernel %s, profile %s, panel %s" % (
        HOST, info["mesa"], info["kernel"], info["profile"], info["panel"]), flush=True)
    check_machine(info)
    machine.sh("".join("[ -f %s ] || { echo missing $HOME/%s; exit 1; }\n" % (d, d)
                       for d in DISCS.values()))
    if a.dry_run:
        bad = [c for c in machine_checks(None, ()) if c.blocks() and c.name != "lock"]
        print("window: %s" % timing_lock.describe(timing_lock.state(HOST)))
        for c in bad:
            print("not ready: %s: %s" % (c.name, c.reading))
        print("dry run: %d legs would run" % sum(
            2 * REPS for r in ROWS if r[1] in ref["games"]))
        return EXIT_REFUSED if bad else EXIT_PASS
    out = a.out or os.path.join(timing_lock.bench_dir(), "igpu-release", "%s-vs-%s-%s" % (
        cand["name"], ref["name"], time.strftime("%Y%m%d-%H%M%S")))
    plan = open_plan(out, cand, ref)
    print("results: %s" % out, flush=True)
    r = Run(machine, plan, out, a.wait)
    mesa = "%s %s" % (info["mesa"], info["kernel"])
    for arm in ARMS:
        held = r.unpacked(arm)
        todo = [g for g in r.games() if not held or not r.prepared(arm, g, mesa)]
        if todo:
            with Session(machine, "igpu-release-check prepare %s" % plan[arm]["name"], a.wait):
                if not held:
                    r.unpack(arm)
                for g in todo:
                    r.prepare(arm, g, mesa)
    for rep in range(1, REPS + 1):
        r.repetition(rep, mesa)
    machine.tool("prune", *(plan[arm]["sha"][:12] for arm in ARMS))
    after = machine.tool("info")
    if (after["profile"], after["platform"]) != (info["profile"], info["platform"]):
        print("NOTE: the power profile went from %s to %s during the run; this tool does not "
              "set it" % (info["profile"], after["profile"]))
    print("wall time %.1f min" % ((time.monotonic() - t0) / 60))
    return judge(out)


class Parser(argparse.ArgumentParser):
    """argparse with the usage exit moved off 2, which means FAIL here."""

    def error(self, message):
        self.print_usage(sys.stderr)
        self.exit(EXIT_USAGE, "%s: %s\n" % (self.prog, message))


def main(argv=None):
    p = Parser(description=__doc__.split("\n\n")[0])
    p.add_argument("candidate", nargs="?", help="the candidate's Linux .tar.xz")
    p.add_argument("reference", nargs="?", help="the last release's Linux .tar.xz")
    p.add_argument("--out", help="results directory (an interrupted run's: continue it)")
    p.add_argument("--wait", type=float, default=14400.0,
                   help="seconds each session waits for an idle machine and its window")
    p.add_argument("--dry-run", action="store_true",
                   help="check the archives and the machine; start nothing")
    p.add_argument("--judge", metavar="DIR", help="repeat the verdict from a results directory")
    a = p.parse_args(argv)
    if a.judge:
        return judge(a.judge)
    if not a.candidate or not a.reference:
        p.error("name the candidate and the reference archive")
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda n, _: sys.exit(128 + n))
    try:
        return run(a)
    except Skip as e:
        print("verdict: SKIP (%s)" % e)
        return EXIT_SKIP
    except Refused as e:
        print("verdict: REFUSED (%s)" % e)
        return EXIT_REFUSED


if __name__ == "__main__":
    sys.exit(main())
