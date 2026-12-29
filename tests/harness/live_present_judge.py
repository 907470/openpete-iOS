#!/usr/bin/env python3
"""Judge one row of tests/harness/check_live_present_ab.sh from its legs' logs and images, and its manifest before any row runs.

usage: live_present_judge.py inline --row FILE [--ref-row FILE --ref DIR] A_DIR B_DIR
       live_present_judge.py eager --row FILE B_DIR
       live_present_judge.py manifest PATH [--filter ROWS] [--leg inline|eager] [--bin FILE]...

FILE is the row's order, `key=value` lines the harness writes before the row
runs: run, game, row, kind, first, count, limit, want, launch, and per leg L
in (a, b) L_build and L_module. A leg directory holds run.log
(OPENPETE_PRESENT_TRACE=1), rc, leg (`key=value` lines written after the run:
run, leg, build, others: the share of the machine's cores, in percent, that
other programs used during an eager run) and, for an inline leg, the images OPENPETE_PT_DUMP wrote. A
leg whose files are missing or name another run, row or build was not run for
this verdict and is refused.

The last line printed is `verdict=PASS|FAIL|VACUOUS|BUSY` with the figures it
rests on, or `cause=<word> reason=<text>` for a refusal; the exit status is 0,
1, 3 or 75. The row's rules stand in the harness's header. `manifest` prints one line
per mistake and exits 1 on any, else `refs=` and the rows a differs= token of
the selection names and the selection leaves out.
"""
import argparse
import os
import re
import sys

import numpy as np
from PIL import Image

DUMP = re.compile(r"^\[pt-dump\] seq=(?P<seq>\d+) kind=(?P<kind>\w+) stamp=(?P<stamp>[0-9a-f]+) frame=(?P<vbl>\d+) "
                  r"freeze=(?P<freeze>[0-9a-f]+) .* arm=(?P<arm>[\w-]+) -> (?P<path>.+)$")
PRESENT = re.compile(r"^\[present\] #(?P<n>\d+) kind=(?P<kind>\w+) shows=(?P<shows>[\w-]+) frame=(?P<vbl>\d+) "
                     r"stamp=(?P<stamp>[0-9a-f]+) n=(?P<tris>-?\d+) tc=(?P<tc>\d+) .* (?P<w>\d+)x(?P<h>\d+) .*?"
                     r"now=(?P<now>\d+) .* arm=(?P<arm>[\w-]+)$")
END = re.compile(r"^openpete-exit: reason=(\S+) .*?\bkey=(\d+) ")
CLOSED = "---- LOG CLOSED ----"
IDENTIFIED = re.compile(r"boot: identified (\S+) by")
MODULE = re.compile(r"recomp: shared recomp module attached: (.+)$")
MOD = re.compile(r"mods: loaded (\S+) v")
MOVIE = re.compile(r"bk2: loaded \d+ frames from (.+?), first input")
LEVEL = re.compile(r"^\[skip-to-level\] loader took level=(\d+)")
BACKDROP = re.compile(r"^\[freeze-bd\] rendered=(\d+)")
EXIT_WF = re.compile(r"^\[render-res\] why=exit .* wf=([\d.]+) ")
ARMS = re.compile(r"compose arms: (.*); ends: stage=(\d+) swapchain=(\d+)")
GLYPHS = re.compile(r"^\[text-glyph vbl=\d+\] consumer=(\w+) verts=(\d+)")
PRECOMPILE = re.compile(r"precompile: installed (\d+) lazy slots")
CENSUS = re.compile(r"present-census: (canonical|intermediate|inline): (\d+) frame\(s\): (\d+) scene")
RING = re.compile(r"scene-ring: (\d+) scene\(s\) published, (\d+) presented")
SPANS = re.compile(r"eager: (\d+) span\(s\)")
AUDIT = re.compile(r"ring-audit: (\d+) canonical present\(s\) compared, (\d+) drew a path short")
FENCE = re.compile(r"display-seam fence: (\d+) call")
REMADE = re.compile(r"swapchain census: (\d+) recreates")

KINDS = ("canonical", "intermediate", "inline")   # of a present, in its trace and in the census
ARM_NAMES = ("direct", "ssaa", "base", "base-ssaa", "psycross")
SHOWS_NAMES = ("scene", "vram-fb", "psycross-ref")
# An image whose commonest colour covers more than this share holds no picture.
BLANK_SHARE = 0.95
# From this share of the cores on, in percent, other programs can keep an eager run from presenting.
BUSY_OTHERS = 25
# Flags and variables the harness gives every leg: a row naming one would undo it.
HARNESS_FLAGS = ("--frame-limit", "--render-fps", "--vsync", "--headless", "--disc", "--game", "--config",
                 "--mods-dir", "--max-runtime-seconds", "--input-lock", "--background")
HARNESS_ENV = ("OPENPETE_PT_DUMP", "OPENPETE_PT_DUMP_COUNT", "OPENPETE_PT_DUMP_PATH", "OPENPETE_PT_DUMP_MAXN",
               "OPENPETE_PRESENT_TRACE", "OPENPETE_TEXT_GLYPH_CENSUS")


class Refused(Exception):
    """A row that did not pass: its verdict, a one-word cause and the reason."""

    verdict, status = "", 0

    def __init__(self, cause, reason):
        """Keep the cause apart, since tests/harness/live_present_faults.py matches it."""
        super().__init__(reason)
        self.cause = cause


class Busy(Refused):
    """An eager leg other programs kept from presenting: no verdict on the build."""

    verdict, status = "BUSY", 75


class Vacuous(Refused):
    """A leg that did not reach what its row claims to judge."""

    verdict, status = "VACUOUS", 3


class Failed(Refused):
    """A leg that broke a rule of its row."""

    verdict, status = "FAIL", 1


def read_keys(path):
    """Return a file of `key=value` lines as a dict."""
    with open(path, encoding="utf-8") as f:
        return dict(ln.partition("=")[::2] for ln in f.read().splitlines())


def option(launch, name):
    """Return the value after an option of a launch field, or None."""
    words = launch.split()
    return words[words.index(name) + 1] if name in words[:-1] else None


class Leg:
    """One leg's log, parsed: its present traces, its dumps and the exit counters."""

    def __init__(self, name, path, row):
        """Read a leg directory and refuse a leg that is not this row's own whole run.

        Leg B, the build under test, fails by an error exit; any other leg is
        only the thing compared with, so without it nothing was judged.
        """
        self.name, self.path, self.row = name, path, row
        try:
            with open(os.path.join(path, "run.log"), errors="replace") as f:
                self.lines = f.read().splitlines()
            with open(os.path.join(path, "rc")) as f:
                rc = int(f.read())
            leg = read_keys(os.path.join(path, "leg"))
        except (OSError, ValueError) as e:
            raise Vacuous("setup", f"{name}: the leg did not run ({e})")
        want = {"run": row["run"], "leg": name, "build": row[f"{name.lower()}_build"]}
        for key, value in want.items():
            if leg.get(key) != value:
                raise Vacuous("record", f"{name}: the leg's {key} is {leg.get(key)}, not {value}")
        if rc != 0:
            raise (Failed if name == "B" else Vacuous)("exited", f"{name}: the run exited {rc}")
        self.others = int(leg.get("others", 0))
        self.presents, self.dumps, self.traces = [], [], []
        self.parse()
        self.whole()
        self.identity()

    def parse(self):
        """Pair each dump with the present traced directly before it; a present serves one dump."""
        fresh = None
        for ln in self.lines:
            if ln.startswith("[present] "):
                fresh = PRESENT.match(ln)
                if not fresh:
                    raise Vacuous("trace", f"{self.name}: a [present] line cannot be read")
                self.presents.append(fresh)
            elif ln.startswith("[pt-dump] seq="):
                hit = DUMP.match(ln)
                if not hit:
                    raise Vacuous("trace", f"{self.name}: a [pt-dump] line cannot be read")
                self.dumps.append(hit)
                self.traces.append(fresh)
                fresh = None

    def whole(self):
        """The run reached its frame limit, closed its log, and traced every present it counted."""
        end = self.last(END)
        if end is None or CLOSED not in self.lines:
            raise Vacuous("ended", f"{self.name}: the log ends before the run does")
        if end != ("frame-limit", self.row["limit"]):
            raise Vacuous("ended", f"{self.name}: the run ended by {end[0]} at key {end[1]}, "
                                   f"not by the frame limit {self.row['limit']}")
        if [int(p["n"]) for p in self.presents] != list(range(1, len(self.presents) + 1)):
            raise Vacuous("trace", f"{self.name}: the [present] lines leave out a present")
        self.census = {m[1]: (int(m[2]), int(m[3])) for m in map(CENSUS.search, self.lines) if m}
        for kind in KINDS:
            counted, traced = self.census.get(kind, (0, 0))[0], sum(p["kind"] == kind for p in self.presents)
            if counted != traced:
                raise Vacuous("trace", f"{self.name}: {traced} {kind} present(s) traced, {counted} counted")

    def identity(self):
        """The log is that of the row's game, module, mods, level and movie."""
        launch = self.row["launch"]
        game = (self.last(IDENTIFIED) or ("none",))[0]
        if game != self.row["game"]:
            raise Vacuous("identity", f"{self.name}: the run identified {game}, not {self.row['game']}")
        module, want = self.last(MODULE), self.row[f"{self.name.lower()}_module"]
        if (module and os.path.realpath(module[0])) != (os.path.realpath(want) if want else None):
            raise Vacuous("identity", f"{self.name}: the run attached {module and module[0]}, not {want or 'no module'}")
        named = sorted(filter(None, (option(launch, "--mods") or "").split(",")))
        loaded = sorted(m[1] for m in map(MOD.search, self.lines) if m)
        if loaded != named:
            raise Vacuous("mods", f"{self.name}: loaded {','.join(loaded) or 'no mod'}, not {','.join(named) or 'none'}")
        movie, want = self.last(MOVIE), option(launch, "--bk2")
        if (movie and movie[0]) != want:
            raise Vacuous("identity", f"{self.name}: the run replayed {movie and movie[0]}, not {want or 'no movie'}")
        self.level = (self.last(LEVEL) or (None,))[0]
        if (self.level is None) != (option(launch, "--skip-to-level") is None):
            raise Vacuous("identity", f"{self.name}: the level loader took {self.level or 'no level'}")

    def last(self, rx):
        """Return the groups of the last line a pattern is found in, or None."""
        hit = None
        for ln in self.lines:
            m = rx.search(ln)
            hit = m.groups() if m else hit
        return hit

    def need(self, rx, what, cause):
        """Return last(rx), or refuse the leg as vacuous for a cause when the line is absent."""
        got = self.last(rx)
        if got is None:
            raise Vacuous(cause, f"{self.name}: no {what} line")
        return got

    def check_dumps(self):
        """The leg dumped consecutive presents from the row's first VBL on, each under its own trace."""
        count, first = int(self.row["count"]), int(self.row["first"])
        if len(self.dumps) != count:
            raise Vacuous("count", f"{self.name}: {len(self.dumps)} image(s), {count} asked")
        for d, p in zip(self.dumps, self.traces):
            if p is None:
                raise Vacuous("trace", f"{self.name}: the image of VBL {d['vbl']} has no [present] line of its own")
            # PsyCross's picture is traced at the VBL it is shown; the native
            # scene it stands beside keeps the VBL of its last capture.
            same = p["now"] == d["vbl"] if d["arm"] == "psycross" else (p["vbl"], p["stamp"]) == (d["vbl"], d["stamp"])
            if not same or p["arm"] != d["arm"]:
                raise Vacuous("trace", f"{self.name}: the image of VBL {d['vbl']} follows the trace of another present")
        order = [int(p["n"]) for p in self.traces]
        if order != list(range(order[0], order[0] + count)) or not first <= int(self.dumps[0]["vbl"]) <= first + 4:
            raise Vacuous("trace", f"{self.name}: the images are not {count} presents in a row from VBL {first} on")

    def images(self):
        """Return the dumped images; each is this leg's own file, of the traced size and the window's, and holds a picture."""
        size = next((t.partition("=")[2] for t in self.row["want"].split() if t.startswith("resized=")),
                    option(self.row["launch"], "--window"))
        out = []
        for d, p in zip(self.dumps, self.traces):
            if os.path.dirname(os.path.realpath(d["path"])) != os.path.realpath(self.path):
                raise Vacuous("record", f"{self.name}: the image of VBL {d['vbl']} is not in the leg's own directory")
            try:
                img = np.asarray(Image.open(d["path"]).convert("RGB"))
            except (OSError, SyntaxError) as e:
                raise Vacuous("record", f"{self.name}: the image of VBL {d['vbl']} cannot be read ({e})")
            got = f"{img.shape[1]}x{img.shape[0]}"
            if got != f"{p['w']}x{p['h']}" or got != size:
                raise Vacuous("size", f"{self.name}: the image of VBL {d['vbl']} is {got}, the present "
                                      f"{p['w']}x{p['h']}, the row's window {size}")
            out.append(img)
        if len({os.path.realpath(d["path"]) for d in self.dumps}) != len(self.dumps):
            raise Vacuous("record", f"{self.name}: two presents name one image")
        return out


def want_arm(leg, value):
    """Every dumped present composed through the named arm."""
    got = sorted({d["arm"] for d in leg.dumps})
    if got != [value]:
        raise Vacuous("arm", f"{leg.name}: arm {','.join(got) or 'none'}, not {value}")
    return value


def want_shows(leg, value):
    """Every dumped present shows the named content."""
    got = sorted({p["shows"] for p in leg.traces})
    if got != [value]:
        raise Vacuous("shows", f"{leg.name}: shows {','.join(got) or 'none'}, not {value}")
    return value


def want_wide(leg, _value):
    """The live layout widens above 1."""
    wf = float(leg.need(EXIT_WF, "render-res exit", "wide")[0])
    if wf <= 1.0:
        raise Vacuous("wide", f"{leg.name}: widen {wf:.4f}, not above 1")
    return f"{wf:.4f}"


def want_resized(leg, value):
    """The swapchain was made again after its first use; images() holds the images to the new size."""
    n = int(leg.need(REMADE, "swapchain census", "resized")[0])
    if n <= 0:
        raise Vacuous("resized", f"{leg.name}: the swapchain was never made again")
    return f"{value}/{n}"


def want_cache(leg, _value):
    """Every dumped present draws retained terrain sectors."""
    low = min(int(p["tc"]) for p in leg.traces)
    if low <= 0:
        raise Vacuous("cache", f"{leg.name}: a dumped present drew no retained sector")
    return str(low)


def want_precompile(leg, _value):
    """The boot precompile installed pipelines."""
    n = int(leg.need(PRECOMPILE, "precompile", "precompile")[0])
    if n <= 0:
        raise Vacuous("precompile", f"{leg.name}: the precompile installed nothing")
    return str(n)


def want_overlays(leg, _value):
    """Each chrome text block published glyphs."""
    best = {}
    for m in filter(None, map(GLYPHS.match, leg.lines)):
        best[m.group(1)] = max(best.get(m.group(1), 0), int(m.group(2)))
    for name in ("perf", "menu", "osd", "version"):
        if best.get(name, 0) <= 0:
            raise Vacuous("overlays", f"{leg.name}: the {name} block published no glyph")
    return ",".join(str(best[k]) for k in ("perf", "menu", "osd", "version"))


def want_frozen(leg, _value):
    """Every dumped present holds the freeze bit and the run rendered a backdrop."""
    if not leg.dumps or not all(int(d["freeze"], 16) >> 31 for d in leg.dumps):
        raise Vacuous("frozen", f"{leg.name}: a dumped present draws no freeze backdrop")
    n = int(leg.need(BACKDROP, "freeze-bd", "frozen")[0])
    if n <= 0:
        raise Vacuous("frozen", f"{leg.name}: no backdrop was rendered")
    return str(n)


def want_log(leg, value):
    """The log holds the text (spaces written as `_`)."""
    text = value.replace("_", " ")
    n = sum(text in ln for ln in leg.lines)
    if not n:
        raise Vacuous("log", f"{leg.name}: no line holds '{text}'")
    return str(n)


# token: (its rule, the values it takes: a tuple, str for any text, None for none)
WANTS = {"arm": (want_arm, ARM_NAMES), "shows": (want_shows, SHOWS_NAMES), "wide": (want_wide, None),
         "resized": (want_resized, str), "cache": (want_cache, None), "precompile": (want_precompile, None),
         "overlays": (want_overlays, None), "frozen": (want_frozen, None), "log": (want_log, str)}
# Tokens another rule reads: kind of row, values.
OTHER = {"still": ("inline", None), "differs": ("inline", str), "staged": ("eager", None), "unstaged": ("eager", None)}


def engaged(legs, tokens):
    """Run every engagement token of the row on each leg; return the figures, A/B where the legs give two."""
    out = []
    for tok in tokens:
        key, _, value = tok.partition("=")
        if key in OTHER:
            continue
        got = [WANTS[key][0](leg, value) for leg in legs]
        out.append(f"{key}{'[' + value + ']' if key == 'log' else ''}={'/'.join(dict.fromkeys(got))}")
        if key == "cache":
            per_leg = [[p["tc"] for p in leg.traces] for leg in legs]
            if per_leg[0] != per_leg[-1]:
                raise Vacuous("cache", "the legs drew unlike numbers of retained sectors: A %s, B %s"
                              % tuple(",".join(t) for t in per_leg))
    return out


def differing(x, y):
    """Return how many pixels of two images differ, -1 for unlike sizes."""
    return -1 if x.shape != y.shape else int((x != y).any(axis=2).sum())


def common_share(img):
    """Return the share of an image its commonest colour covers."""
    packed = img.astype(np.uint32) @ np.array([1 << 16, 1 << 8, 1], np.uint32)
    return np.unique(packed, return_counts=True)[1].max() / packed.size


def against_ref(images, dumps, ref):
    """Return the least pixels a leg's images differ by from the reference row's at the same VBLs."""
    ref.check_dumps()
    if [d["vbl"] for d in ref.dumps] != [d["vbl"] for d in dumps]:
        raise Vacuous("differs", "the differs= row dumped other VBLs")
    low = min(differing(x, y) for x, y in zip(images, ref.images()))
    if low <= 0:
        raise Vacuous("differs", "an image equals the differs= row's, so the row's option drew nothing" if low == 0
                      else "the differs= row has another image size")
    return low


def judge_inline(a, b, tokens, ref):
    """Compare two inline legs present by present; return the figures of a pass."""
    for leg in (a, b):
        leg.check_dumps()
    figures = engaged((a, b), tokens)
    if a.level != b.level:
        raise Vacuous("identity", f"the level loader took {a.level} in A, {b.level} in B")
    seen = [[(d["stamp"], d["vbl"]) for d in leg.dumps] for leg in (a, b)]
    if seen[0] != seen[1]:
        raise Failed("scenes", "the legs presented different scenes: A %s, B %s" % tuple(
            ",".join(vbl for _stamp, vbl in s) for s in seen))
    A, B = a.images(), b.images()
    if any(os.path.samefile(x["path"], y["path"]) for x, y in zip(a.dumps, b.dumps)):
        raise Vacuous("record", "the legs share an image file")
    share = [common_share(img) for img in A]
    if max(share) > BLANK_SHARE:
        k = share.index(max(share))
        raise Vacuous("blank", f"A: one colour covers {100 * share[k]:.1f}% of the image of VBL {a.dumps[k]['vbl']}")
    moves = min((differing(x, y) for x, y in zip(A, A[1:])), default=0)
    if moves == 0 and "still" not in tokens:
        raise Vacuous("moves", "two dumped presents of one leg are equal, so a repeated image would pass")
    if any(t.startswith("differs=") for t in tokens):
        if ref is None:
            raise Vacuous("differs", "the differs= row did not run")
        figures.append(f"differs={against_ref(A, a.dumps, ref)}")
    diffs = [differing(x, y) for x, y in zip(A, B)]
    figures.insert(0, f"pictures={len(A)}")
    figures.append(f"moves={moves} drawn={100 * (1 - max(share)):.0f}%")
    if any(diffs):
        k = next(i for i, n in enumerate(diffs) if n)
        raise Failed("pixels", f"{sum(1 for n in diffs if n)} of {len(A)} images differ, the first at VBL "
                               f"{a.dumps[k]['vbl']} by {diffs[k]} px ({' '.join(figures)})")
    return figures


def judge_eager(b, tokens):
    """Check an eager leg's engagement and its ownership rules; return the figures of a pass."""
    if not any("eager: engaged" in ln for ln in b.lines):
        raise Vacuous("eager", "eager production never engaged")
    (canon, canon_scene), (inter, inter_scene) = (b.census.get(k, (0, 0)) for k in ("canonical", "intermediate"))
    presented = int(b.need(RING, "scene-ring", "ring")[1])
    spans = int(b.need(SPANS, "eager span", "ring")[0])
    if presented != canon + inter:
        raise Vacuous("ring", f"the ring presented {presented} slot(s), the census counts {canon + inter}")
    _arms, stage, chain = b.need(ARMS, "compose-arms", "trace")
    stage, chain = int(stage), int(chain)
    if stage + chain != len(b.presents):
        raise Vacuous("trace", f"{len(b.presents)} present(s) traced, {stage + chain} ended")
    compared, short = map(int, b.need(AUDIT, "ring-audit", "audit")) if canon else (0, 0)
    if compared != canon:
        raise Vacuous("audit", f"the ring audit compared {compared} of {canon} canonical present(s)")
    seam = int((b.last(FENCE) or ("0",))[0]) + sum("SEAM: " in ln for ln in b.lines)
    counts = (f"canonical={canon} intermediate={inter} spans={spans} stage={stage} swapchain={chain} "
              f"audited={compared} short={short} seam={seam} others={b.others}%")
    if seam:
        raise Failed("seam", f"{seam} device call(s) off the display's owner ({counts})")
    if short:
        raise Failed("short", f"{short} present(s) drew less than their scene held ({counts})")
    # Too few presents carry no verdict. A build that presents none at all is
    # its own doing; a machine other programs hold can make them few.
    if 2 * canon < spans or 4 * inter < spans or spans == 0:
        raise (Busy("load", f"other programs held the machine ({counts})") if canon and b.others >= BUSY_OTHERS
               else Vacuous("ring", f"too few presents for {spans} eager span(s) ({counts})"))
    if 2 * canon_scene < canon or 2 * inter_scene < inter:
        raise Vacuous("shows", f"scenes shown: {canon_scene} of {canon} canonical, {inter_scene} of {inter} intermediate")
    if "staged" in tokens and stage == 0:
        raise Vacuous("stage", f"no present ended in a stage image ({counts})")
    if "unstaged" in tokens and stage > 0:
        raise Vacuous("stage", f"presents ended in a stage image: {stage}")
    return ["pictures=0 (counts only)"] + engaged((b,), tokens) + [counts]


def token_errors(kind, tokens):
    """Yield the mistakes of a row's <want> field."""
    keys = [t.partition("=")[0] for t in tokens]
    for tok, key in zip(tokens, keys):
        value = tok.partition("=")[2] if "=" in tok else None
        if key in OTHER:
            of, takes = OTHER[key]
        elif key in WANTS:
            of, takes = ("any" if key == "log" else "inline"), WANTS[key][1]
        else:
            yield f"unknown token '{tok}'"
            continue
        if of not in ("any", kind):
            yield f"'{tok}' is no token of an {kind} row"
        if (takes is None and value is not None) or (takes is not None and not value) or (
                isinstance(takes, tuple) and value not in takes):
            yield f"'{tok}' has a wrong value"
        if key != "log" and keys.count(key) > 1:
            yield f"'{key}' stands twice"
    owed = {"inline": [("arm",), ("shows",)], "eager": [("staged", "unstaged")]}[kind]
    for one_of in owed:
        if not set(one_of) & set(keys):
            yield f"no {' or '.join(one_of)} token"


def launch_errors(launch, binaries):
    """Yield the mistakes of a row's launch field, a variable no build reads among them."""
    words = launch.split()
    if not re.fullmatch(r"\d+x\d+", option(launch, "--window") or ""):
        yield "no --window WxH"
    for w in words:
        key = w.partition("=")[0]
        if w.startswith("--"):
            if key in HARNESS_FLAGS:
                yield f"{key} is the harness's own"
            if words.count(w) > 1:
                yield f"{w} stands twice"
        elif "=" in w:
            if key in HARNESS_ENV:
                yield f"{key} is the harness's own"
            elif not all(key.encode() + b"\0" in blob or b'"%s"' % key.encode() in blob for blob in binaries):
                yield f"{key} is read by no code of a build under test"


def manifest_rows(path):
    """Return a manifest's rows as lists of stripped fields."""
    with open(path, encoding="utf-8") as f:
        lines = [ln.strip() for ln in f]
    return [[c.strip() for c in ln.split("|")] for ln in lines if ln and not ln.startswith("#")]


def row_errors(fields, earlier, binaries):
    """Yield the mistakes of one manifest row; earlier maps the rows above it to their fields."""
    if len(fields) != 7:
        yield f"{len(fields)} fields, not 7"
        return
    name, kind, first, count, limit, want, launch = fields
    if not re.fullmatch(r"[\w-]+", name):
        yield "a row name is letters, digits, _ and -"
    if name in earlier:
        yield "a second row of this name"
    if kind not in ("inline", "eager"):
        yield f"leg '{kind}' is neither inline nor eager"
        return
    tokens = want.split()
    numbers = [limit] + ([first, count] if kind == "inline" else [])
    if not all(re.fullmatch(r"[1-9]\d*", n) for n in numbers) or (kind == "eager" and (first, count) != ("-", "-")):
        yield "a VBL, count or limit that is no number"
    elif kind == "inline" and int(count) < 2 and "still" not in tokens:
        yield "one image shows no movement: ask for two or say still"
    yield from token_errors(kind, tokens)
    yield from launch_errors(launch, binaries)
    for tok in tokens:
        key, _, other = tok.partition("=")
        if key != "differs":
            continue
        ref = earlier.get(other)
        if ref is None or ref[1] != "inline":
            yield f"'{tok}' names no inline row above it"
        elif ref[2:4] != fields[2:4] or option(ref[6], "--window") != option(launch, "--window"):
            yield f"'{tok}' names a row of other VBLs or another window"


def check_manifest(path, chosen, leg, binaries):
    """Print every mistake of a manifest and of a selection from it; return the exit status."""
    rows, earlier, errors = manifest_rows(path), {}, []
    for fields in rows:
        errors += [f"row {fields[0]}: {e}" for e in row_errors(fields, earlier, binaries)]
        earlier[fields[0]] = fields
    for name in chosen:
        if name not in earlier:
            errors.append(f"--filter names no row: {name}")
        elif leg and earlier[name][1] != leg:
            errors.append(f"--filter names a row --leg={leg} leaves out: {name}")
    for e in errors:
        print(f"live-present: {path}: {e}")
    if errors:
        return 1
    picked = [n for n, f in earlier.items() if (not chosen or n in chosen) and leg in ("", f[1])]
    named = {t.partition("=")[2] for n in picked for t in earlier[n][5].split() if t.startswith("differs=")}
    print("refs=" + ",".join(n for n in earlier if n in named and n not in picked))
    return 0


def main(argv=None):
    """Parse the arguments, judge the row and print its verdict."""
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=("inline", "eager", "manifest"))
    ap.add_argument("--row")
    ap.add_argument("--ref-row")
    ap.add_argument("--ref")
    ap.add_argument("--filter", default="")
    ap.add_argument("--leg", default="")
    ap.add_argument("--bin", action="append", default=[])
    ap.add_argument("paths", nargs="+")
    args = ap.parse_args(argv)
    if args.what == "manifest":
        blobs = []
        for path in args.bin:
            with open(path, "rb") as f:
                blobs.append(f.read())
        return check_manifest(args.paths[0], [n for n in args.filter.split(",") if n], args.leg, blobs)
    row = read_keys(args.row)
    tokens = row["want"].split()
    try:
        if args.what == "inline":
            ref = Leg("A", args.ref, read_keys(args.ref_row)) if args.ref else None
            figures = judge_inline(Leg("A", args.paths[0], row), Leg("B", args.paths[1], row), tokens, ref)
        else:
            figures = judge_eager(Leg("B", args.paths[0], row), tokens)
    except Refused as e:
        print(f"verdict={e.verdict} cause={e.cause} reason={e}")
        return e.status
    print(f"verdict=PASS {' '.join(figures)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
