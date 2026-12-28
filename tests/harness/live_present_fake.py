"""A made-up openpete run for the tests of the live-present check.

`healthy(order, leg, path)` is the log and the images of a run with nothing
wrong, for the row an order (`key=value` pairs, live_present_judge.py) names;
SPOILS are the faults a run can have, each one change to that run. A log line
has the wording openpete prints. `play()` is the body of a stand-in for the
openpete binary, which writes the same run from the command line and the
environment check_live_present_ab.sh gives it.
"""
import json
import os
import re
import sys

import numpy as np
from PIL import Image

KINDS = ("canonical", "intermediate", "inline")


def option(launch, name, default=None):
    """Return the value after an option of a launch field."""
    words = launch.split()
    return words[words.index(name) + 1] if name in words else default


class Run:
    """The parts of one run a spoil can change: log lines, images by path, exit status and leg record."""

    def __init__(self, order, leg, path):
        """Hold the row and the leg directory; healthy() fills in the rest."""
        self.order, self.leg, self.path = order, leg, path
        self.lines, self.images, self.links, self.rc = [], {}, {}, 0
        self.record = {"run": order["run"], "leg": leg, "build": order[f"{leg.lower()}_build"], "others": "3"}
        self.missing = set()

    def swap(self, old, new):
        """Replace a text the log must hold."""
        text = "\n".join(self.lines)
        assert old in text, old
        self.lines = text.replace(old, new).split("\n")

    def at(self, start):
        """Return the indices of the lines that begin with a text; there is one at least."""
        hits = [i for i, ln in enumerate(self.lines) if ln.startswith(start)]
        assert hits, start
        return hits

    def write_images(self):
        """Write the images and the links between them."""
        os.makedirs(self.path, exist_ok=True)
        for path, img in self.images.items():
            Image.fromarray(img).save(path)
        for path, target in self.links.items():
            os.link(target, path)

    def write(self):
        """Write the leg directory: images, log, exit status and record."""
        self.write_images()
        files = {"run.log": "\n".join(self.lines) + "\n", "rc": f"{self.rc}\n",
                 "leg": "".join(f"{k}={v}\n" for k, v in self.record.items())}
        for name in set(files) - self.missing:
            with open(os.path.join(self.path, name), "w", encoding="utf-8") as f:
                f.write(files[name])


def picture(size, seed):
    """Return an image of noise that depends on a seed."""
    w, h = map(int, size.split("x"))
    return np.random.default_rng(seed).integers(0, 255, (h, w, 3), dtype=np.uint8)


def number_presents(run):
    """Number the [present] lines from 1 on and make the census say what they add up to."""
    counts = dict.fromkeys(KINDS, 0)
    for n, i in enumerate(run.at("[present] "), 1):
        run.lines[i] = re.sub(r"#\d+", f"#{n}", run.lines[i], count=1)
        counts[re.search(r"kind=(\w+)", run.lines[i])[1]] += 1
    for kind in KINDS:
        for i, ln in enumerate(run.lines):
            if f"present-census: {kind}: " in ln:
                run.lines[i] = re.sub(r"\d+ frame\(s\): \d+ scene", f"{counts[kind]} frame(s): {counts[kind]} scene", ln)


def present_line(kind, vbl, size, tokens, retained):
    """Return the [present] line of a scene extracted at a VBL."""
    psycross = tokens["arm"] == "psycross"
    return (f"[present] #0 kind={kind} shows={tokens['shows']} frame={5 if psycross else vbl} stamp={vbl:08x} n=10 "
            f"tc={retained} alpha=0.0000 paired=0 {size} now={vbl if psycross else vbl + 1} world=10 twod=0 "
            f"clear=00000000 hold=-1 arm={tokens['arm']}")


def head(order, leg):
    """Return the log up to the first present: game, module, mods, movie, level and the row's log texts."""
    launch, tokens = order["launch"], order["want"].split()
    game = order["game"]
    out = [f"  0.1 [info ] boot: identified {game} by disc (disc x.cue, serial X)",
           f"  0.1 [info ] recomp: shared recomp module attached: {order[leg.lower() + '_module']}"]
    out += [f"  0.2 [info ] mods: loaded {m} v0.1.0 (/x/{m}.so)" for m in filter(None, option(launch, "--mods", "").split(","))]
    if "--bk2" in launch:
        out.append(f"  0.3 [info ] bk2: loaded 9 frames from {option(launch, '--bk2')}, first input at bk2-frame=1")
    if "--skip-to-level" in launch:
        out.append("[skip-to-level] loader took level=10 at vbl=50")
    out += [t[4:].replace("_", " ") for t in tokens if t.startswith("log=")]
    if "precompile" in tokens:
        out.append("precompile: installed 4 lazy slots (0 mod postfx passes)")
    if "overlays" in tokens:
        out += [f"[text-glyph vbl=1] consumer={c} verts=30 glyph_verts=30 source=disc" for c in ("perf", "menu", "osd", "version")]
    return out


def tail(order, stage, chain, canon):
    """Return the log from the exit line on."""
    wf = "1.5000" if "wide" in order["want"].split() else "1.0000"
    out = [f"  9.0 [info ] present-census: {kind}: 0 frame(s): 0 scene, 0 vram-fb" for kind in KINDS]
    out.append("  9.0 [info ] present-census: compose arms: psycross=0 direct=9 ssaa=0 base=0 base-ssaa=0; "
               f"ends: stage={stage} swapchain={chain}")
    if canon:
        out.append(f"  9.0 [info ] ring-audit: {canon} canonical present(s) compared, 0 drew a path short of its scene")
    return out + [f"openpete-exit: reason=frame-limit frames=9 key={order['limit']} key_kind=frame ms=9 code=0",
                  f"[render-res] why=exit value=window B=8x8 T=8x8 V=0,0,8x8 C=8x8 wf={wf} wf'={wf} crop=0.000",
                  "[freeze-bd] rendered=1 edges=1",
                  "[rhi/vk] swapchain census: 1 recreates, 0 create failures, 0 surface rebuilds, 9 presents, 3 after the last recreate",
                  "  9.9 [info ] exit: last openpete_frame=9", "---- LOG CLOSED ----"]


def healthy(order, leg, path, seed=0):
    """Return the run of a row with nothing wrong; two legs of one seed show equal pictures."""
    run = Run(order, leg, path)
    tokens = dict(t.partition("=")[::2] for t in order["want"].split())
    size = tokens.get("resized") or option(order["launch"], "--window")
    run.lines = head(order, leg)
    if order["kind"] == "eager":
        tokens = {"arm": "direct", "shows": "scene"}
        run.lines.append("  1.0 [info ] eager: engaged")
        run.lines += [present_line(k, 100 + i, size, tokens, 5) for i, k in enumerate(["inline"] + ["canonical", "intermediate", "intermediate"] * 10)]
        stage = 30 if "unstaged" not in order["want"].split() else 0
        run.lines += ["  8.0 [info ] eager: 10 span(s): 33 scene(s) produced, 0 skipped",
                      "  8.0 [info ] scene-ring: 33 scene(s) published, 30 presented, 3 superseded unpresented, 0 refused (ring full)"]
        run.lines += tail(order, stage, 31 - stage, 10)
    else:
        first, count = int(order["first"]), int(order["count"])
        for i in range(-6, count + 2):
            vbl = first + 1 + 2 * i
            run.lines.append(present_line("inline", vbl, size, tokens, 5))
            if 0 <= i < count:
                img = os.path.join(path, f"p{i:05d}-inline-f{vbl}-s{vbl:08x}.png")
                run.images[img] = picture(size, [seed, 0 if "still" in tokens else i])
                run.lines.append(f"[pt-dump] seq={i} kind=inline stamp={vbl:08x} frame={vbl} freeze={'80000000' if 'frozen' in tokens else '00000000'}"
                                 f" tri=10 target=0.000ms alpha=0.0000 paired=0 arm={tokens['arm']} -> {img}")
        run.lines += tail(order, 0, count + 8, 0)
    number_presents(run)
    return run


def swap(old, new):
    """Return a spoil that replaces a text of the log."""
    return lambda run: run.swap(old, new)


def drop_presents(run):
    """Leave out the traces of the last three images, so that the first one's trace stands before all."""
    for i in reversed(run.at("[pt-dump]")[1:]):
        del run.lines[i - 1]


def untraced_audit(run):
    """The ring audit says it compared one present."""
    i = next(i for i, ln in enumerate(run.lines) if "ring-audit: " in ln)
    run.lines[i] = re.sub(r"ring-audit: \d+", "ring-audit: 1", run.lines[i])


def few_eager(run):
    """The ring presented one in-between scene."""
    keep = run.at("[present] #13")[:1] + [i for i in run.at("[present] ") if "kind=intermediate" not in run.lines[i]]
    run.lines = [ln for i, ln in enumerate(run.lines) if not ln.startswith("[present] ") or i in keep]
    number_presents(run)
    canon = sum("kind=canonical" in ln for ln in run.lines)
    total = len(run.at("[present] "))
    run.swap("30 presented", f"{total - 1} presented")
    run.swap("stage=30 swapchain=1", f"stage={total - 1} swapchain=1")
    assert canon == 10


def other_leg_images(run):
    """The log names the images of the leg beside this one."""
    there = os.path.join(os.path.dirname(run.path), {"a": "b", "b": "a"}[os.path.basename(run.path)])
    run.lines = [ln.replace(run.path + "/", there + "/") if ln.startswith("[pt-dump]") else ln for ln in run.lines]


def linked_images(run):
    """The leg's images are links to those of leg A."""
    run.links = {p: os.path.join(os.path.dirname(run.path), "a", os.path.basename(p)) for p in run.images}
    run.images = {}


def paint(share):
    """Return a spoil that paints a share of every image in one colour, from the top."""
    def spoil(run):
        for img in run.images.values():
            img[:int(round(img.shape[0] * share))] = 7
    return spoil


def one_pixel(run):
    """The third image differs in one pixel."""
    img = list(run.images.values())[2]
    img[3, 5, 1] ^= 1


def resized(run):
    """The images are smaller than the window."""
    run.images = {p: img[:-2] for p, img in run.images.items()}


def record(key, value):
    """Return a spoil that changes one key of the leg record."""
    return lambda run: run.record.update({key: value})


def missing(name):
    """Return a spoil that leaves out a file of the leg directory."""
    return lambda run: run.missing.add(name)


def crashed(run):
    """The run exits by a signal."""
    run.rc = 139


def cut_log(run):
    """The log ends with the last image."""
    run.lines = run.lines[:run.at("[pt-dump]")[-1] + 1]


def image_gone(run):
    """An image the log names was never written."""
    del run.images[list(run.images)[1]]


def image_torn(run):
    """An image file is cut short."""
    run.write_images()
    path = list(run.images)[1]
    run.images = {p: i for p, i in run.images.items() if p != path}
    os.truncate(path, 60)


def one_file(run):
    """Every image line names the first image."""
    paths = list(run.images)
    for p in paths[1:]:
        run.swap(p, paths[0])


SPOILS = {
    "one pixel": one_pixel, "crashed": crashed, "images of the other leg": other_leg_images,
    "linked images": linked_images, "traces left out": drop_presents, "log cut": cut_log,
    "resized": resized, "blank": paint(1.0), "nearly blank": paint(0.97), "half blank": paint(0.5),
    "image gone": image_gone, "image torn": image_torn, "one file": one_file,
    "no freeze field": lambda run: [run.lines.__setitem__(i, re.sub(r" freeze=\w+", "", run.lines[i])) for i in run.at("[pt-dump]")[1:]],
    "quit early": swap("reason=frame-limit", "reason=quit"),
    "short of the limit": lambda run: run.swap(f"key={run.order['limit']} ", "key=77 "),
    "another movie": swap("bk2: loaded 9 frames from games/", "bk2: loaded 9 frames from other/"),
    "no movie": lambda run: run.lines.__delitem__(next(i for i, ln in enumerate(run.lines) if "bk2: loaded" in ln)),
    "another game": swap("identified spyro-1", "identified spyro-2"),
    "another module": swap("module attached: ", "module attached: /elsewhere"),
    "no level": lambda run: run.lines.__delitem__(run.at("[skip-to-level]")[0]),
    "another level": swap("took level=10", "took level=11"),
    "a mod too many": lambda run: run.lines.insert(2, "  0.2 [info ] mods: loaded extra v0.1.0 (/x/extra.so)"),
    "no mod": lambda run: run.lines.__delitem__(next(i for i, ln in enumerate(run.lines) if "mods: loaded" in ln)),
    "fewer sectors": swap(" tc=5 ", " tc=1 "), "no sector": swap(" tc=5 ", " tc=0 "),
    "another run": record("run", "0-0"), "another build": record("build", "feedfeedfeed"),
    "the other letter": record("leg", "A"),
    "no rc": missing("rc"), "no record": missing("leg"), "no log": missing("run.log"),
    "audit of one": untraced_audit, "few eager": few_eager,
}


def play():
    """Write the run the command line and the environment ask for; the stand-in binary's body.

    The row is the one the log's directory is named after, read from the
    manifest of the working directory; spoils.json, beside the directory of
    the binary, names the spoil of a `<row>/<leg directory>`.
    """
    argv, env = sys.argv[1:], os.environ
    path = os.path.dirname(os.readlink("/proc/self/fd/1"))
    row, leg = os.path.basename(os.path.dirname(path)), os.path.basename(path)
    here = os.path.dirname(os.path.abspath(sys.argv[0]))
    with open("games/spyro-1/corpus/live-present-ab.manifest", encoding="utf-8") as f:
        fields = next(c for c in ([w.strip() for w in ln.split("|")] for ln in f) if c[0] == row)
    order = dict(zip(("row", "kind", "first", "count", "limit", "want", "launch"), fields))
    order.update(run="", game="spyro-1", a_build="", b_build="", a_module="", b_module="")
    order[f"{leg}_module"] = os.path.join(here, "spyro1-recomp.so")
    if order["kind"] == "inline":
        assert (env["OPENPETE_PT_DUMP"], os.path.realpath(env["OPENPETE_PT_DUMP_PATH"])) == (order["first"], path)
    assert argv[argv.index("--frame-limit") + 1] == order["limit"]
    run = healthy(order, leg.upper(), path, seed=len(option(order["launch"], "--mods", "")))
    with open(os.path.join(here, "..", "spoils.json"), encoding="utf-8") as f:
        spoil = json.load(f).get(f"{row}/{leg}")
    if spoil == "replaces itself":
        os.utime(sys.argv[0])
    elif spoil:
        SPOILS[spoil](run)
    run.write_images()
    sys.stdout.write("\n".join(run.lines) + "\n")
    sys.exit(run.rc)
