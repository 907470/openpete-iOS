"""Judge the captures and logs of check_filter_mix.sh, whose head says what passes."""
import re
import sys
from collections import Counter

import numpy as np
from PIL import Image

CHANNELS = ("terrain", "moby", "player", "flame", "particle", "shadow", "tracer")
MIN = 30            # pixels a channel with texels changes at the least, summed over a view's captures
WHITE = 32          # pixels at most that no colour can judge, summed likewise
NEAR, INT_ART, HALF_ART, BOUND, FREE = 0, 4, 2, 7, 8      # RHI_TEX_FILTER_* (rhi.h)
NAMES = {"nearest": NEAR, "bilinear": BOUND, "3sf": FREE, "4ib": INT_ART}

work = sys.argv[1]
MIX = {t: dict(e.split(":") for e in text.split(",")) for t, text in zip(("mixa", "mixb", "mixc", "whole"), sys.argv[2:6])}
WALKED = {"walked": True, "cached": False}[sys.argv[6]]      # how the legs were asked to draw the ground
MIX["shared"] = MIX["mixa"]
MIX["free"] = {c: "3sf" for c in CHANNELS}
MIX["ground4"] = {"terrain": "4ib"}
MIX.update({c: {c: "bilinear"} for c in CHANNELS})
bad = False


def say(ok, text):
    """Print a verdict line and keep a failure."""
    global bad
    print(f"[filter-mix]   {'ok  ' if ok else 'FAIL'} {text}", flush=True)
    bad |= not ok


class View:
    """One view's pictures and logs, read at first use."""

    def __init__(self, name, caps, legs, texels, over=""):
        self.name, self.caps, self.over = name, caps.split(","), [p for p in over.split(",") if p]
        self.at = dict(t.split("@") for t in texels.split() if "@" in t)      # the capture a channel is asked for at
        self.texels = [t.split("@")[0] for t in texels.split()]
        self.full, self.alone = legs == "full", CHANNELS if legs == "full" else (legs,)
        self.logs = {}

    def log(self, tag):
        """A leg's log."""
        if tag not in self.logs:
            self.logs[tag] = open(f"{work}/{self.name}.{tag}.log", errors="replace").read()
        return self.logs[tag]

    def pic(self, tag, cap):
        """A leg's capture, as signed integers."""
        return np.asarray(Image.open(f"{work}/{self.name}.{tag}.{cap}-vk.png").convert("RGB")).astype(int)

    def counts(self, tag):
        """Triangles and runs by (channel, filter), and those without a texel bound."""
        rows = re.findall(r"filter-channel: (\S+) filter=(\d+) runs=(\d+) tris=(\d+) blended=(\d+) bare=(\d+)", self.log(tag))
        return {(c, int(f)): tuple(map(int, r)) for c, f, *r in rows}

    def pipes(self, tag, ground=None):
        """The creates by create info; the terrain's own alone, or all but them."""
        rows = re.findall(r"pipe-key: key=(\w+) vs=(\S+) fs=(\S+)", self.log(tag))
        return Counter(k for k, vs, _ in rows if ground is None or vs.startswith("terrain") == ground)

    def bakes(self, tag):
        """How often the retained ground was baked."""
        m = re.search(r"^tercache: bakes=(\d+)", self.log(tag), re.M)
        return int(m[1]) if m else -1

    def tables(self, tag):
        """The neighbour tables with face words published for the retained ground."""
        return sum(int(n) > 0 for n in re.findall(r"^\[tcnbr\] publish .* faces_word=(\d+)", self.log(tag), re.M))


def differs(a, b):
    """Pixels with a colour that differs."""
    return (a != b).any(axis=2)


def filtered(tag):
    """The channels a leg filters."""
    return [c for c in CHANNELS if MIX[tag].get(c, "nearest") != "nearest"]


def judge_channels(v):
    """A channel alone changes pixels exactly where it has texels."""
    for c in v.alone:
        n = sum(int(differs(v.pic(c, p), v.pic("near", p)).sum()) for p in ([v.at[c]] if c in v.at else v.caps))
        few, want = c + "?" in v.texels, c in v.texels
        say(few or (n >= MIN if want else n == 0),
            f"{v.name}: {c} alone changes {n} px{' at ' + v.at[c] if c in v.at else ''} (it has {'few texels' if few else 'texels' if want else 'none'} here)")


def judge_whole(v):
    """Every channel with texels filtered by a mix is the picture of the one filter."""
    for p in v.caps + v.over:
        near = v.pic("near", p)
        n = int(differs(v.pic("whole", p), v.pic("on", p)).sum())
        both = int((differs(v.pic("flame", p), near) & differs(v.pic("particle", p), near)).sum())
        say(n == 0 and (p not in v.over or both >= MIN),
            f"{v.name}: whole at {p}: {n} px differ from on; flame and particles share {both} px")


def judge_pixels(v, tag):
    """Every pixel of a mix is the one the runs of one channel alone say."""
    same = one = layers = clipped = white = wrong = 0
    worst = 0
    alone = filtered(tag)
    for p in v.caps:
        near, mix = v.pic("near", p), v.pic(tag, p)
        legs = np.stack([v.pic(c, p) for c in alone])
        diff = (legs != near).any(axis=3)
        n = diff.sum(axis=0)
        total = near + (legs - near).sum(axis=0)
        off = np.abs(mix - np.clip(total, 0, 255))
        ends = np.concatenate((legs, near[None]))
        full = ((ends == 255) | (ends == 0)).any(axis=0)      # colours that hide by how much they pass 255, or 0 under a layer that subtracts
        part = np.where(full, 0, off).max(axis=2)
        off = off.max(axis=2)
        good = np.where(n < 2, off == 0, off <= 2)
        clip = ~good & (part <= 2)
        blind = clip & full.all(axis=2)      # no colour left to judge by
        clip &= ~blind
        same += int((good & (n == 0)).sum())
        one += int((good & (n == 1)).sum())
        layers += int((good & (n > 1)).sum())
        clipped += int(clip.sum())
        white += int(blind.sum())
        lost = ~good & ~clip & ~blind
        wrong += int(lost.sum())
        worst = max(worst, int(off[lost].max(initial=0)))
    changed = one + layers + clipped      # what is not judged shows nothing
    say(wrong == 0 and changed >= MIN and clipped * 1000 <= changed and white <= WHITE,
        f"{v.name}: {tag}: {one} px as the channel alone, {layers} as the sum of layers, {clipped} by the colours short of 0 and 255, {white} white and not judged, "
        f"{same} as nearest, {wrong} wrong{f' (by up to {worst})' if wrong else ''}")


def judge_ground(v):
    """The ground was drawn as the legs were asked to: baked, or walked and never baked."""
    n = v.bakes("near")
    say(n == 0 if WALKED else n > 0, f"{v.name}: {'walked' if WALKED else 'retained'} ground was asked for, {'no count of' if n < 0 else n} bakes")


def judge_counts(v, tags):
    """Each channel's triangles went through the table's filter."""
    total = None
    for tag in tags:
        rows = v.counts(tag)
        why = []
        seen = Counter()
        kept = sum(runs for (c, _), (runs, tris, *_) in rows.items() if c == "terrain" and not tris)
        if "terrain" in filtered(tag) and bool(kept) == WALKED: why.append(f"{kept} runs of retained ground")
        for (c, f), (runs, tris, _, bare) in rows.items():
            seen[c] += tris
            if c == "terrain": seen["terrain runs"] += runs      # nearest counts walked and retained ground together
            if c not in CHANNELS:
                why.append(f"{tris} triangles {c}")
                continue
            want = NAMES[MIX[tag].get(c, "nearest")]
            if c == "terrain":       # retained ground, counted without triangles, and walked ground
                want = {BOUND: HALF_ART, FREE: HALF_ART}.get(want, want) if not tris else NEAR if want == INT_ART else want
            if f != want: why.append(f"{c} through filter {f}, {want} wanted")
            if want == BOUND and bare: why.append(f"{bare} of {tris} {c} triangles without a bound")
        if tag == "shared":
            if not seen["particle"] or not seen["moby"]: why.append("VACUOUS: no moby was tagged")
            merged = {**seen, "moby": seen["moby"] + seen["particle"], "particle": 0}
            if total and merged != {**total, "moby": total["moby"] + total["particle"], "particle": 0}:
                why.append("another number of triangles")
        elif total is None: total = seen
        elif seen != total: why.append("another number of triangles")
        text = " ".join(f"{c}/{f}:{r[1]}t{r[0]}r" for (c, f), r in rows.items())
        say(bool(rows) and not why, f"{v.name}: {tag}: {text}{'; ' + ', '.join(why) if why else ''}")


def judge_pipes(v):
    """A mix makes no pipeline of its own, and sharp ground has nearest's."""
    known = set().union(*(v.pipes(t) for t in ("near", "on", "free", "ground4")))
    for tag in ("mixa", "mixb", "mixc", "whole"):
        new = set(v.pipes(tag)) - known
        say(not new and len(v.pipes(tag)) > 50, f"{v.name}: {tag} makes {sum(v.pipes(tag).values())} pipelines "
            f"(near {sum(v.pipes('near').values())}, on {sum(v.pipes('on').values())}), {len(new)} that no uniform run has")
    for tag in ("mixb", "moby"):
        say(v.pipes(tag, True) == v.pipes("near", True) and v.bakes(tag) == v.bakes("near"),
            f"{v.name}: {tag}: sharp ground has nearest's {sum(v.pipes('near', True).values())} pipelines and {v.bakes('near')} bakes")
    if WALKED: return      # the walked ground reads no table
    base = v.tables("near")
    for tag in ("mixa", "terrain", "mixb", "moby"):
        n, ground = v.tables(tag), "terrain" in filtered(tag)
        say(n > base if ground else n == base, f"{v.name}: {tag}: {n} neighbour tables under {'filtered' if ground else 'sharp'} ground, {base} under nearest")


views = [line for line in sys.stdin.read().split("\n") if line.strip()]
say(bool(views), f"{len(views)} view(s) to judge")
for line in views:
    view = View(*line.split("|"))
    judge_ground(view)
    judge_channels(view)
    if view.full:
        for mix in ("mixa", "mixb"): judge_pixels(view, mix)
        judge_whole(view)
        judge_counts(view, ("mixa", "mixb", "mixc", "whole", "free", "ground4", *CHANNELS, "shared"))
        judge_pipes(view)
    else:
        judge_counts(view, ("mixa", "mixb", *view.alone))
sys.exit(1 if bad else 0)
