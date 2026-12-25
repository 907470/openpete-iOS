#!/usr/bin/env python3
"""Unit test of tests/harness/live_present_judge.py: each engagement token, each eager rule and the image comparison refuse a leg that breaks them, on synthetic legs.

usage: test_live_present_judge.py
Exit 0 when every case gives its verdict, 1 otherwise.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

JUDGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "live_present_judge.py")
WANT = "arm=direct shows=scene wide cache precompile overlays frozen log=mods_loaded"
INLINE = """[mods] mods loaded
precompile: installed 4 lazy slots (0 mod postfx passes)
[text-glyph vbl=1] consumer=perf verts=30 glyph_verts=30 source=disc
[text-glyph vbl=1] consumer=menu verts=30 glyph_verts=30 source=disc
[text-glyph vbl=1] consumer=osd verts=30 glyph_verts=30 source=disc
[text-glyph vbl=1] consumer=version verts=30 glyph_verts=30 source=disc
"""
TRACE = ("[present] #{k} kind=inline shows=scene frame={f} stamp={f:08x} n=10 tc=5 alpha=0.0000 paired=0 "
         "8x8 fe=0 now={f} world=10 twod=0 clear=00000000 hold=-1 arm=direct\n"
         "[pt-dump] seq={k} kind=inline stamp={f:08x} frame={f} freeze=80000000 tri=10 target=0.000ms "
         "alpha=0.0000 paired=0 arm=direct -> {p}\n")
TAIL = "[render-res] why=exit value=window B=8x8 T=8x8 V=0,0,8x8 C=8x8 wf=1.5000 wf'=1.5000 crop=0.000\n[freeze-bd] rendered=1 edges=1\n"
EAGER = """  1.0 [info ] eager: engaged
  2.0 [info ] scene-ring: 90 scene(s) published, 80 presented, 0 superseded unpresented, 0 refused (ring full)
  2.0 [info ] present-census: canonical: 30 frame(s): 30 scene
  2.0 [info ] present-census: intermediate: 50 frame(s): 50 scene
  2.0 [info ] present-census: compose arms: psycross=0 direct=80 ssaa=0 base=0 base-ssaa=0; ends: stage=60 swapchain=20
  2.0 [info ] ring-audit: 30 canonical present(s) compared, 0 drew a path short of its scene
"""


def image(seed):
    """Return a small image that depends on the seed."""
    return np.random.default_rng(seed).integers(0, 255, (8, 8, 3), dtype=np.uint8)


def write_leg(path, log, rc=0):
    """Write a leg directory: its log and its exit status."""
    os.makedirs(path, exist_ok=True)
    with open(os.path.join(path, "run.log"), "w") as f:
        f.write(log)
    with open(os.path.join(path, "rc"), "w") as f:
        f.write(str(rc))


def inline_leg(path, seeds=(1, 2, 3), first=100, edit=None, rc=0, flat=False):
    """Write an inline leg of one image per seed, its log passed through edit."""
    os.makedirs(path, exist_ok=True)
    log = INLINE
    for k, seed in enumerate(seeds):
        p = os.path.join(path, f"p{k}.png")
        Image.fromarray(np.zeros((8, 8, 3), np.uint8) if flat else image(seed)).save(p)
        log += TRACE.format(k=k, f=first + 2 * k, p=p)
    log += TAIL
    write_leg(path, edit(log) if edit else log, rc)


def verdict(args):
    """Run the judge; return (its verdict, its line)."""
    r = subprocess.run([sys.executable, JUDGE] + args, capture_output=True, text=True)
    line = r.stdout.strip()
    word = line.partition(" ")[0].replace("verdict=", "")
    want_rc = {"PASS": 0, "FAIL": 1, "VACUOUS": 3}.get(word, -1)
    return (word if r.returncode == want_rc else f"rc{r.returncode}"), line + r.stderr


def swap(old, new):
    """Return an edit that replaces a text the log must hold."""
    def edit(log):
        assert old in log, old
        return log.replace(old, new)
    return edit


INLINE_CASES = [
    # name, wanted verdict, leg B's keyword arguments
    ("equal", "PASS", {}),
    ("one image differs", "FAIL", {"seeds": (1, 2, 4)}),
    ("other scenes", "FAIL", {"first": 102}),
    ("crashed", "FAIL", {"rc": 139}),
    ("an image short", "VACUOUS", {"seeds": (1, 2)}),
    ("another arm", "VACUOUS", {"edit": swap("paired=0 arm=direct ->", "paired=0 arm=ssaa ->")}),
    ("the framebuffer shown", "VACUOUS", {"edit": swap("shows=scene", "shows=vram-fb")}),
    ("widen 1", "VACUOUS", {"edit": swap(" wf=1.5000", " wf=1.0000")}),
    ("no retained sector", "VACUOUS", {"edit": swap(" tc=5 ", " tc=0 ")}),
    ("nothing precompiled", "VACUOUS", {"edit": swap("installed 4 lazy", "installed 0 lazy")}),
    ("no precompile line", "VACUOUS", {"edit": swap("precompile: installed", "precompile off")}),
    ("no freeze bit", "VACUOUS", {"edit": swap("freeze=80000000", "freeze=00000000")}),
    ("no backdrop", "VACUOUS", {"edit": swap("rendered=1 ", "rendered=0 ")}),
    ("no log text", "VACUOUS", {"edit": swap("mods loaded", "none")}),
] + [(f"no {c} glyphs", "VACUOUS", {"edit": swap(f"consumer={c} verts=30", f"consumer={c} verts=0")})
     for c in ("perf", "menu", "osd", "version")]

EAGER_CASES = [
    ("clean", "PASS", "staged", lambda s: s),
    ("never engaged", "VACUOUS", "staged", swap("eager: engaged", "eager: off")),
    ("no in-between scene", "VACUOUS", "staged", swap("intermediate: 50 frame", "intermediate: 0 frame")),
    ("no slot presented", "VACUOUS", "staged", swap("80 presented", "0 presented")),
    ("no stage image", "VACUOUS", "staged", swap("stage=60 swapchain=20", "stage=0 swapchain=80")),
    ("a stage image", "VACUOUS", "unstaged", lambda s: s),
    ("no stage image, unstaged", "PASS", "unstaged", swap("stage=60 swapchain=20", "stage=0 swapchain=80")),
    ("nothing audited", "VACUOUS", "staged", swap("30 canonical present(s) compared", "0 canonical present(s) compared")),
    ("a short present", "FAIL", "staged", swap("0 drew a path short", "2 drew a path short")),
    ("a call off the owner", "FAIL", "staged", lambda s: s + "[rhi/vk] SEAM: begin_frame on thread 2 but\n"),
]


def main():
    """Run every case; return the exit status."""
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        a, b = os.path.join(tmp, "a"), os.path.join(tmp, "b")
        inline_leg(a)
        cases = []
        for name, want, kw in INLINE_CASES:
            inline_leg(b, **kw)
            cases.append((name, want, verdict(["inline", "--count", "3", "--want", WANT, a, b])))
        for name, kw in (("a flat image", {"flat": True}), ("a repeated image", {"seeds": (1, 1, 1)})):
            inline_leg(a, **kw)
            inline_leg(b, **kw)
            cases.append((name, "VACUOUS", verdict(["inline", "--count", "3", "--want", WANT, a, b])))
        cases.append(("a repeated image, still", "PASS",
                      verdict(["inline", "--count", "3", "--want", WANT + " still", a, b])))
        inline_leg(a, rc=66)
        inline_leg(b)
        cases.append(("the other build crashed", "VACUOUS",
                      verdict(["inline", "--count", "3", "--want", WANT, a, b])))
        inline_leg(a)
        ref = os.path.join(tmp, "ref")
        for name, want, kw in (("the option drew", "PASS", {"seeds": (7, 8, 9)}),
                               ("the option drew nothing", "VACUOUS", {}),
                               ("one image without the option", "VACUOUS", {"seeds": (7, 2, 9)}),
                               ("a reference of other VBLs", "VACUOUS", {"first": 102, "seeds": (7, 8, 9)})):
            inline_leg(ref, **kw)
            cases.append((name, want, verdict(["inline", "--count", "3", "--want", WANT + " differs=x",
                                               "--ref", ref, a, b])))
        for name, want, tokens, edit in EAGER_CASES:
            write_leg(b, edit(EAGER))
            cases.append((name, want, verdict(["eager", "--want", tokens, b])))
    for name, want, (got, line) in cases:
        if got != want:
            bad += 1
            print(f"FAIL {name}: want {want}, got {got}: {line}")
    print(f"test_live_present_judge: {len(cases)} cases, {bad} wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
