#!/usr/bin/env python3
"""Judge one row of tests/harness/check_live_present_ab.sh from its legs' logs and images.

usage: live_present_judge.py inline --count N --want TOKENS [--ref DIR] A_DIR B_DIR
       live_present_judge.py eager --want TOKENS B_DIR

A leg directory holds run.log (OPENPETE_PRESENT_TRACE=1), rc and, for an
inline leg, the images OPENPETE_PT_DUMP wrote. The last line printed is
`verdict=PASS|FAIL|VACUOUS` with the figures it rests on; the exit status is
0, 1 or 3. The row's rules stand in the harness's header.
"""
import argparse
import os
import re
import sys

import numpy as np
from PIL import Image

DUMP = re.compile(r"^\[pt-dump\] seq=\d+ kind=(\w+) stamp=([0-9a-f]+) frame=(\d+) .*? arm=([\w-]+) -> (.+)$")
FREEZE = re.compile(r"^\[pt-dump\] .* freeze=([0-9a-f]+) .* -> ")
BACKDROP = re.compile(r"^\[freeze-bd\] rendered=(\d+)")
PRESENT = re.compile(r"^\[present\] #\d+ kind=(\w+) shows=([\w-]+) frame=(\d+) stamp=([0-9a-f]+) n=(-?\d+) tc=(\d+) .* arm=([\w-]+)$")
EXIT_WF = re.compile(r"^\[render-res\] why=exit .* wf=([\d.]+) ")
ARMS = re.compile(r"compose arms: (.*); ends: stage=(\d+) swapchain=(\d+)")
GLYPHS = re.compile(r"^\[text-glyph vbl=\d+\] consumer=(\w+) verts=(\d+)")
PRECOMPILE = re.compile(r"precompile: installed (\d+) lazy slots")
CENSUS = re.compile(r"present-census: (canonical|intermediate|inline): (\d+) frame")
RING = re.compile(r"scene-ring: (\d+) scene\(s\) published, (\d+) presented")
AUDIT = re.compile(r"ring-audit: (\d+) canonical present\(s\) compared, (\d+) drew a path short")
FENCE = re.compile(r"display-seam fence: (\d+) call")


class Vacuous(Exception):
    """A leg that did not reach what its row claims to judge."""


class Failed(Exception):
    """A leg that broke a rule of its row."""


class Leg:
    """One leg's log, parsed: dumps, their present traces and the exit counters."""

    def __init__(self, name, path):
        """Read a leg directory; a run that ended with an error is refused here.

        Leg B, the build under test, fails by it; any other leg is only the
        thing compared with, so without it nothing was judged.
        """
        self.name, self.path = name, path
        with open(os.path.join(path, "run.log"), errors="replace") as f:
            self.lines = f.read().splitlines()
        with open(os.path.join(path, "rc")) as f:
            rc = int(f.read())
        if rc != 0:
            raise (Failed if name == "B" else Vacuous)(f"{name}: the run exited {rc}")
        # The present's trace line is printed at its end, its dump line after it.
        self.dumps, self.traces, shown = [], [], None
        for ln in self.lines:
            shown = PRESENT.match(ln) or shown
            hit = DUMP.match(ln)
            if hit:
                self.dumps.append(hit.groups())
                self.traces.append(shown and shown.groups())

    def last(self, rx):
        """Return the groups of the last line a pattern is found in, or None."""
        hit = None
        for ln in self.lines:
            m = rx.search(ln)
            hit = m.groups() if m else hit
        return hit

    def need(self, rx, what):
        """Return last(rx), or refuse the leg as vacuous when the line is absent."""
        got = self.last(rx)
        if got is None:
            raise Vacuous(f"{self.name}: no {what} line")
        return got

    def traced(self):
        """Return the [present] record of every dumped present."""
        if not all(self.traces):
            raise Vacuous(f"{self.name}: a dumped present has no trace line")
        return self.traces


def want_arm(leg, value):
    """Every dumped present composed through the named arm."""
    got = sorted({d[3] for d in leg.dumps})
    if got != [value]:
        raise Vacuous(f"{leg.name}: arm {','.join(got) or 'none'}, not {value}")
    return f"arm={value}"


def want_shows(leg, value):
    """Every dumped present shows the named content."""
    got = sorted({p[1] for p in leg.traced()})
    if got != [value]:
        raise Vacuous(f"{leg.name}: shows {','.join(got) or 'none'}, not {value}")
    return f"shows={value}"


def want_wide(leg, _value):
    """The live layout widens above 1."""
    wf = float(leg.need(EXIT_WF, "render-res exit")[0])
    if wf <= 1.0:
        raise Vacuous(f"{leg.name}: widen {wf:.4f}, not above 1")
    return f"wf={wf:.4f}"


def want_cache(leg, _value):
    """Every dumped present draws retained terrain sectors."""
    low = min(int(p[5]) for p in leg.traced())
    if low <= 0:
        raise Vacuous(f"{leg.name}: a dumped present drew no retained sector")
    return f"retained={low}"


def want_precompile(leg, _value):
    """The boot precompile installed pipelines."""
    n = int(leg.need(PRECOMPILE, "precompile")[0])
    if n <= 0:
        raise Vacuous(f"{leg.name}: the precompile installed nothing")
    return f"precompiled={n}"


def want_overlays(leg, _value):
    """Each chrome text block published glyphs."""
    best = {}
    for m in filter(None, map(GLYPHS.match, leg.lines)):
        best[m.group(1)] = max(best.get(m.group(1), 0), int(m.group(2)))
    for name in ("perf", "menu", "osd", "version"):
        if best.get(name, 0) <= 0:
            raise Vacuous(f"{leg.name}: the {name} block published no glyph")
    return "glyphs=" + "/".join(str(best[k]) for k in ("perf", "menu", "osd", "version"))


def want_frozen(leg, _value):
    """Every dumped present holds the freeze bit and the run rendered a backdrop."""
    words = [int(m.group(1), 16) for m in map(FREEZE.match, leg.lines) if m]
    if not words or not all(w >> 31 for w in words):
        raise Vacuous(f"{leg.name}: a dumped present draws no freeze backdrop")
    n = int(leg.need(BACKDROP, "freeze-bd")[0])
    if n <= 0:
        raise Vacuous(f"{leg.name}: no backdrop was rendered")
    return f"backdrops={n}"


def want_log(leg, value):
    """The log holds the text (spaces written as `_`)."""
    text = value.replace("_", " ")
    n = sum(text in ln for ln in leg.lines)
    if not n:
        raise Vacuous(f"{leg.name}: no line holds '{text}'")
    return f"log[{value}]={n}"


WANTS = {"arm": want_arm, "shows": want_shows, "wide": want_wide, "cache": want_cache,
         "precompile": want_precompile, "overlays": want_overlays, "frozen": want_frozen, "log": want_log}


def engaged(leg, tokens):
    """Run every engagement token of the row on a leg; return the figures."""
    out = []
    for tok in tokens:
        key, _, value = tok.partition("=")
        if key in ("still", "differs"):
            continue
        if key not in WANTS:
            sys.exit(f"live_present_judge: unknown engagement token '{tok}'")
        out.append(WANTS[key](leg, value))
    return out


def pixels(path):
    """Return an image as an RGB array."""
    return np.asarray(Image.open(path).convert("RGB"))


def against_ref(images, dumps, ref):
    """Return the least pixels a leg's images differ by from the reference row's at the same VBLs."""
    if len(ref.dumps) != len(dumps) or [d[2] for d in ref.dumps] != [d[2] for d in dumps]:
        raise Vacuous("the differs= row dumped other VBLs")
    low = min(-1 if x.shape != y.shape else int((x != y).any(axis=2).sum())
              for x, y in zip(images, (pixels(d[4]) for d in ref.dumps)))
    if low <= 0:
        raise Vacuous("an image equals the differs= row's, so the row's option drew nothing" if low == 0
                      else "the differs= row has another image size")
    return low


def judge_inline(a, b, count, tokens, ref):
    """Compare two inline legs present by present; return the figures of a pass."""
    for leg in (a, b):
        if len(leg.dumps) != count:
            raise Vacuous(f"{leg.name}: {len(leg.dumps)} image(s), {count} asked")
    figures = engaged(a, tokens)
    figures = engaged(b, tokens) or figures
    if [d[1:3] for d in a.dumps] != [d[1:3] for d in b.dumps]:
        raise Failed("the legs presented different scenes: A %s, B %s" % (
            ",".join(d[2] for d in a.dumps), ",".join(d[2] for d in b.dumps)))
    A = [pixels(d[4]) for d in a.dumps]
    B = [pixels(d[4]) for d in b.dumps]
    for img, d in zip(A, a.dumps):
        if (img == img[0, 0]).all():
            raise Vacuous(f"A: the image of VBL {d[2]} is one flat colour")
    moves = min((int((x != y).any(axis=2).sum()) for x, y in zip(A, A[1:])), default=0)
    if moves == 0 and "still" not in tokens:
        raise Vacuous("two dumped presents of one leg are equal, so a repeated image would pass")
    if any(t.startswith("differs=") for t in tokens):
        figures.append(f"differs={against_ref(A, a.dumps, ref)}" if ref else "differs=unchecked")
    diffs = [-1 if x.shape != y.shape else int((x != y).any(axis=2).sum()) for x, y in zip(A, B)]
    figures.append(f"images={count} moves={moves}")
    if any(diffs):
        k = next(i for i, n in enumerate(diffs) if n)
        raise Failed(f"{sum(1 for n in diffs if n)} of {count} images differ, the first at VBL "
                     f"{a.dumps[k][2]} by {'its size' if diffs[k] < 0 else '%d px' % diffs[k]}"
                     f" ({' '.join(figures)})")
    return figures


def judge_eager(b, tokens):
    """Check an eager leg's engagement and its ownership rules; return the figures of a pass."""
    if not any("eager: engaged" in ln for ln in b.lines):
        raise Vacuous("eager production never engaged")
    kinds = dict(m.groups() for m in map(CENSUS.search, b.lines) if m)
    canon, inter = int(kinds.get("canonical", 0)), int(kinds.get("intermediate", 0))
    _published, presented = map(int, b.need(RING, "scene-ring"))
    if not (canon and inter and presented):
        raise Vacuous(f"ring slots presented={presented}, canonical={canon}, intermediate={inter}")
    _arms, stage, chain = b.need(ARMS, "compose-arms")
    stage, chain = int(stage), int(chain)
    if "staged" in tokens and stage == 0:
        raise Vacuous("no present ended in a stage image")
    if "unstaged" in tokens and (stage > 0 or canon + inter > chain):
        raise Vacuous(f"presents ended in a stage image: {stage}")
    compared, short = map(int, b.need(AUDIT, "ring-audit"))
    if compared == 0:
        raise Vacuous("the ring audit compared no present")
    seam = int((b.last(FENCE) or ("0",))[0]) + sum("SEAM: " in ln for ln in b.lines)
    rest = [t for t in tokens if t not in ("staged", "unstaged")]
    figures = engaged(b, rest) + [f"canonical={canon} intermediate={inter} stage={stage} swapchain={chain}",
                                  f"audited={compared} short={short} seam={seam}"]
    if seam:
        raise Failed(f"{seam} device call(s) off the display's owner ({' '.join(figures)})")
    if short:
        raise Failed(f"{short} present(s) drew less than their scene held ({' '.join(figures)})")
    return figures


def main():
    """Parse the arguments, judge the row and print its verdict."""
    ap = argparse.ArgumentParser()
    ap.add_argument("leg", choices=("inline", "eager"))
    ap.add_argument("--count", type=int, default=0)
    ap.add_argument("--want", default="")
    ap.add_argument("--ref", default="")
    ap.add_argument("dirs", nargs="+")
    args = ap.parse_args()
    tokens = args.want.split()
    try:
        if args.leg == "inline":
            figures = judge_inline(Leg("A", args.dirs[0]), Leg("B", args.dirs[1]), args.count, tokens,
                                   Leg("ref", args.ref) if args.ref else None)
        else:
            figures = judge_eager(Leg("B", args.dirs[0]), tokens)
    except Vacuous as e:
        print(f"verdict=VACUOUS reason={e}")
        return 3
    except Failed as e:
        print(f"verdict=FAIL reason={e}")
        return 1
    print(f"verdict=PASS {' '.join(figures)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
