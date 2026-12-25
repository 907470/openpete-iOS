#!/usr/bin/env python3
"""igpu_release_host.py: the part of igpu_release_check.py that runs on the
integrated-Intel test machine. Standard library only; the caller copies it
there and calls it over ssh. Each command prints one JSON object as its last
line.

  info                     power source, power profile, driver versions, the
                           GPU clock files, the panel's mode, scale and dpms
  guard                    owns the panel for one session: reads the mode,
                           scale and dpms state, writes them to ROOT/panel.json,
                           sets 1920x1080@120 at scale 1 with the panel on,
                           and puts the recorded state back when stdin closes,
                           when no byte arrives for GUARD_TIMEOUT_S, or on
                           SIGTERM. It stops the game of a leg still running
                           first. A panel.json left by a killed guard is the
                           state to restore, so the next guard starts from it.
  build SPEC               one headless boot of an unpacked release, which
                           builds the game's recompiled module
  leg SPEC                 one windowed run: every output line that matters
                           with its arrival time, and the GPU clock sampled
                           at CLOCK_HZ beside it

  prune NAME...            delete every unpacked release but the named ones

SPEC is a JSON object: pkg, root, game_args, env, tag, timeout, stop_after.

Every per-user directory, card and cache of a run points into the release's
own root on this machine (sandbox-guard: intentional releases older than
OPENPETE_SANDBOX resolve the XDG directories only).
xvfb-guard: intentional the machine's own display and GPU are what is measured.
input-lock-guard: intentional the caller passes --input-lock in game_args.
"""
import glob
import json
import os
import re
import select
import shutil
import signal
import subprocess
import sys
import threading
import time

ROOT = os.path.expanduser("~/.cache/openpete-igpu-check")
PANEL_STATE = os.path.join(ROOT, "panel.json")
LEG_PID = os.path.join(ROOT, "leg.pid")
MODE = "1920x1080@120"
MODE_SIZE = (1920, 1080)
GUARD_TIMEOUT_S = 60.0
CLOCK_HZ = 10.0
SETTLE_S = 30.0
# Log lines a leg hands back: the GPU timer report, the render size, the
# device, and the background pipeline walk.
KEEP = re.compile(r"^\[gpu-pass|^\[render-res\]|pre-pass target \d+x\d+|^\[rhi/vk\] device="
                  r"|background walk:|GPU pass timers|recomp module attached|module build")


def wayland_env():
    """The environment that reaches the logged-in session's compositor."""
    e = dict(os.environ)
    e["XDG_RUNTIME_DIR"] = "/run/user/%d" % os.getuid()
    e.setdefault("WAYLAND_DISPLAY", "wayland-0")
    e["DISPLAY"] = ":0"
    return e


def read(path, default=""):
    """The stripped text of a small file, or `default`."""
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def kscreen(*args):
    """(returncode, stdout) of one kscreen-doctor call."""
    try:
        r = subprocess.run(["kscreen-doctor", *args], env=wayland_env(), capture_output=True,
                           text=True, timeout=20)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, str(e)
    return r.returncode, r.stdout


def panel_from_json(text):
    """{name, mode, size, scale} of the one enabled output in a
    `kscreen-doctor -j` document; ValueError when there is not exactly one."""
    outs = [o for o in json.loads(text)["outputs"] if o.get("connected") and o.get("enabled")]
    if len(outs) != 1:
        raise ValueError("%d enabled outputs (want one): %s" % (
            len(outs), ", ".join(o.get("name", "?") for o in outs) or "none"))
    o = outs[0]
    mode = next((m for m in o["modes"] if m["id"] == o["currentModeId"]), None)
    if mode is None:
        raise ValueError("output %s names no current mode" % o["name"])
    return {"name": o["name"], "mode": mode["name"],
            "size": [mode["size"]["width"], mode["size"]["height"]], "scale": o["scale"]}


def dpms(name):
    """On or Off from the connector's DRM file."""
    for c in glob.glob("/sys/class/drm/card*-%s/dpms" % name):
        return read(c, "?")
    return "?"


def panel_now():
    """panel_from_json of the live session, with its dpms state."""
    rc, out = kscreen("-j")
    if rc != 0:
        raise ValueError("kscreen-doctor -j failed: %s" % out[:200])
    p = panel_from_json(out)
    p["dpms"] = dpms(p["name"])
    return p


def panel_set(name, mode, scale):
    """Ask for a mode and scale; the caller reads the result back."""
    kscreen("output.%s.mode.%s" % (name, mode), "output.%s.scale.%g" % (name, scale))


def same_panel(a, b):
    """Equal mode and scale (dpms is compared by the caller)."""
    return a["mode"] == b["mode"] and abs(a["scale"] - b["scale"]) < 1e-6


def stop_leg():
    """End the game of a leg that outlived its caller. The pid file names it
    and /proc confirms the process still runs out of ROOT."""
    pid = read(LEG_PID)
    if not pid.isdigit():
        return
    try:
        exe = os.readlink("/proc/%s/exe" % pid)
    except OSError:
        return
    if not exe.startswith(ROOT + os.sep):
        return
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.kill(int(pid), sig)
        except OSError:
            return
        for _ in range(50):
            if not os.path.exists("/proc/%s" % pid):
                return
            time.sleep(0.1)


def restore(found):
    """Put mode, scale and dpms back, three tries; (state read back, ok)."""
    now = None
    for _ in range(3):
        panel_set(found["name"], found["mode"], found["scale"])
        time.sleep(2)
        if found["dpms"] == "Off":
            kscreen("--dpms", "off")
            time.sleep(2)
        try:
            now = panel_now()
        except ValueError:
            continue
        if same_panel(now, found) and now["dpms"] == found["dpms"]:
            os.unlink(PANEL_STATE)
            return now, True
    return now, False


def settled_panel():
    """The panel state to restore later. A panel already in the test mode may
    belong to a job that has released the window and not yet restored it, so
    that reading is kept only when it lasts SETTLE_S."""
    for _ in range(int(SETTLE_S)):
        now = panel_now()
        if now["mode"] != MODE:
            return now
        time.sleep(1)
    return now


def take_panel(name):
    """Set the test mode with the panel on, again when another job's late
    restore undoes it; (state read back, ok)."""
    now = {}
    for _ in range(5):
        kscreen("--dpms", "on")
        time.sleep(3)
        panel_set(name, MODE, 1)
        time.sleep(3)
        try:
            now = panel_now()
        except ValueError as e:
            now = {"error": str(e)}
            continue
        if tuple(now["size"]) == MODE_SIZE and now["scale"] == 1 and now["dpms"] == "On":
            return now, True
    return now, False


def cmd_guard():
    """Own the panel until the caller closes stdin, stops sending or dies."""
    for s in (signal.SIGHUP, signal.SIGPIPE):
        signal.signal(s, signal.SIG_IGN)
    ended = []
    signal.signal(signal.SIGTERM, lambda *_: ended.append("SIGTERM"))
    if os.getsid(0) != os.getpid():
        try:
            os.setsid()
        except OSError:
            pass
    os.makedirs(ROOT, exist_ok=True)

    def say(**kw):
        try:
            os.write(1, (json.dumps(kw) + "\n").encode())
        except OSError:
            pass

    left = read(PANEL_STATE)
    found = json.loads(left) if left else settled_panel()
    if not left:
        tmp = PANEL_STATE + ".tmp"
        with open(tmp, "w") as f:
            json.dump(found, f)
        os.replace(tmp, PANEL_STATE)
    now, ok = take_panel(found["name"])
    say(event="set", ok=ok, found=found, now=now, left_by_a_killed_guard=bool(left))
    last = time.monotonic()
    while ok and not ended:
        ready, _, _ = select.select([0], [], [], 1.0)
        if ready:
            if not os.read(0, 4096):
                ended.append("stdin closed")
            last = time.monotonic()
        elif time.monotonic() - last > GUARD_TIMEOUT_S:
            ended.append("no beat for %.0f s" % GUARD_TIMEOUT_S)
    stop_leg()
    now, back = restore(found)
    with open(os.path.join(ROOT, "guard.log"), "a") as f:
        f.write("%s %s: restored=%s %s\n" % (time.strftime("%FT%T%z"), ended or "mode refused",
                                             back, json.dumps(now)))
    say(event="restored", ok=back, found=found, now=now, why=ended)
    return 0 if back and ok else 1


def freq_dir():
    """The xe (or i915) GPU clock files: (actual, max, hardware max) paths."""
    for d in glob.glob("/sys/class/drm/card*/device/tile0/gt0/freq0"):
        return d + "/act_freq", d + "/max_freq", d + "/rp0_freq"
    for d in glob.glob("/sys/class/drm/card?"):
        if os.path.exists(d + "/gt_act_freq_mhz"):
            return d + "/gt_act_freq_mhz", d + "/gt_max_freq_mhz", d + "/gt_RP0_freq_mhz"
    return None


def power():
    """The power source and profile: {ac, profile, platform}."""
    mains = [read(os.path.join(p, "online")) for p in glob.glob("/sys/class/power_supply/*")
             if read(os.path.join(p, "type")) == "Mains"]
    try:
        prof = subprocess.run(["powerprofilesctl", "get"], capture_output=True, text=True,
                              timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        prof = ""
    return {"ac": ("1" in mains) if mains else None, "profile": prof,
            "platform": read("/sys/firmware/acpi/platform_profile")}


def cmd_info():
    """The machine's state, for the caller's refusals."""
    f = freq_dir()
    out = power()
    out["host"] = os.uname().nodename
    out["kernel"] = os.uname().release
    try:
        out["mesa"] = subprocess.run(["pacman", "-Q", "vulkan-intel"], capture_output=True,
                                     text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        out["mesa"] = ""
    out["gpu_vendor"] = read("/sys/class/drm/card0/device/vendor")
    out["gpu_device"] = read("/sys/class/drm/card0/device/device")
    out["clock"] = [int(read(p, "0") or 0) for p in f] if f else None
    try:
        out["panel"] = panel_now()
    except ValueError as e:
        out["panel"] = {"error": str(e)}
    print(json.dumps(out))
    return 0


def game_env(spec):
    """The run's environment: every per-user path inside the release's root."""
    e = wayland_env()
    x = os.path.join(spec["root"], "home")
    for var, sub in (("XDG_CONFIG_HOME", "config"), ("XDG_DATA_HOME", "data"),
                     ("XDG_STATE_HOME", "state"), ("XDG_CACHE_HOME", "cache"),
                     ("OPENPETE_CARD_DIR", "cards"), ("MESA_SHADER_CACHE_DIR", "mesa"),
                     ("OPENPETE_PIPELINE_CACHE_DIR", "pipelines")):
        e[var] = os.path.join(x, sub)
        os.makedirs(e[var], exist_ok=True)
    e.pop("OPENPETE_BACKGROUND", None)
    e.update(SDL_VIDEODRIVER="wayland", SDL_VIDEO_WAYLAND_SCALE_TO_DISPLAY="1",
             OPENPETE_VIBRATION="0", OPENPETE_UPDATE_CHECK_FAKE="off")
    e.update(spec.get("env", {}))
    return e


def game_argv(spec):
    """The release's own executable and the caller's arguments."""
    for name in ("openpete", "openpete-" + spec["game"].replace("-", "")):
        exe = os.path.join(spec["pkg"], name)
        if os.path.exists(exe):
            return [exe] + (["--game", spec["game"]] if name == "openpete" else []) \
                + spec["game_args"]
    raise SystemExit("no executable for %s in %s" % (spec["game"], spec["pkg"]))


def cmd_build(spec):
    """One headless boot, which builds the module when the release has none."""
    t0 = time.monotonic()
    r = subprocess.run(game_argv(spec), cwd=spec["pkg"], env=game_env(spec),
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, timeout=spec["timeout"])
    text = r.stdout.decode(errors="replace").splitlines()
    print(json.dumps({"rc": r.returncode, "wall_s": time.monotonic() - t0,
                      "lines": [t for t in text if KEEP.search(t)][:20], "tail": text[-12:]}))
    return 0


def sample_clock(path, panel, out, stop):
    """Append [monotonic time, MHz, dpms] to `out` at CLOCK_HZ until `stop`
    is set."""
    n = 0
    state = dpms(panel)
    while not stop.is_set():
        if n % 10 == 0:
            state = dpms(panel)
        out.append([round(time.monotonic(), 3), int(read(path, "0") or 0), state])
        n += 1
        stop.wait(1.0 / CLOCK_HZ)


def cmd_leg(spec):
    """One windowed run, its kept lines timed and the GPU clock sampled, all on
    this machine's monotonic clock."""
    f = freq_dir()
    panel = panel_now()
    kscreen("--dpms", "on")
    before = power()
    clock, lines, tail, stop = [], [], [], threading.Event()
    sampler = threading.Thread(target=sample_clock, args=(f[0], panel["name"], clock, stop))
    log = open(os.path.join(spec["root"], spec["tag"] + ".log"), "wb")
    t0 = time.monotonic()
    p = subprocess.Popen(game_argv(spec), cwd=spec["pkg"], env=game_env(spec),
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    with open(LEG_PID, "w") as fh:
        fh.write(str(p.pid))
    sampler.start()
    killer = threading.Timer(spec["timeout"], p.kill)
    killer.start()
    stopper = None
    for raw in p.stdout:
        log.write(raw)
        t = raw.decode(errors="replace").rstrip()
        tail = (tail + [t])[-8:]
        if KEEP.search(t):
            lines.append([round(time.monotonic(), 3), t])
            if spec.get("stop_after") and re.search(spec["stop_after"], t) and not stopper:
                # The pipeline cache is written just after the walk ends.
                stopper = threading.Timer(8.0, p.terminate)
                stopper.start()
    rc = p.wait()
    timed_out = not killer.is_alive()
    killer.cancel()
    stop.set()
    sampler.join()
    log.close()
    os.unlink(LEG_PID)
    print(json.dumps({"rc": rc, "timed_out": timed_out, "start": t0, "end": time.monotonic(),
                      "lines": lines, "clock": clock, "tail": tail, "panel": panel,
                      "power": before, "power_after": power()}))
    return 0


def cmd_prune(keep):
    """Delete the unpacked releases not named in `keep`; only directories that
    carry the unpack marker are touched."""
    gone = []
    for d in sorted(glob.glob(os.path.join(ROOT, "*", ""))):
        name = os.path.basename(d.rstrip("/"))
        if name not in keep and os.path.exists(os.path.join(d, "unpacked")):
            shutil.rmtree(d, ignore_errors=True)
            gone.append(name)
    print(json.dumps({"pruned": gone}))
    return 0


def main(argv):
    cmds = {"info": cmd_info, "guard": cmd_guard}
    if argv[:1] and argv[0] in cmds:
        return cmds[argv[0]]()
    if argv[:1] == ["prune"]:
        return cmd_prune(argv[1:])
    if len(argv) == 2 and argv[0] in ("build", "leg"):
        spec = json.loads(argv[1])
        return (cmd_build if argv[0] == "build" else cmd_leg)(spec)
    sys.stderr.write(__doc__)
    return 66


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
