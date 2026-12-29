#!/usr/bin/env python3
"""Unit test of tests/harness/live_present_judge.py: each engagement token, each eager rule, the image comparison, the checks that a leg is this row's own whole run, and the manifest check refuse what breaks them, on made-up legs (live_present_fake.py).

usage: test_live_present_judge.py
Exit 0 when every case gives its verdict and its cause, 1 otherwise.
"""
import contextlib
import io
import os
import sys
import tempfile

import live_present_fake as fake
import live_present_judge as judge

ORDER = {"run": "1-1", "game": "spyro-1", "row": "x", "kind": "inline", "first": "100", "count": "4", "limit": "300",
         "want": "arm=direct shows=scene wide cache precompile overlays frozen log=armed_and_ready",
         "launch": "--window 48x32 --skip-to-level artisans --mods one,two --bk2 games/a.bk2",
         "a_build": "aaaa", "a_module": "/a/spyro1-recomp.so", "b_build": "bbbb", "b_module": "/b/spyro1-recomp.so"}
EAGER = {**ORDER, "kind": "eager", "first": "-", "count": "-", "want": "staged",
         "launch": "--window 48x32 --skip-to-level artisans"}
S = fake.SPOILS
swap = fake.swap

RESIZED = {**ORDER, "want": "arm=direct shows=scene resized=64x40"}
# name, wanted verdict and cause, the spoil of both legs
RESIZED_CASES = [
    ("resized", "PASS", None),
    ("the swapchain never made again", "VACUOUS resized", swap("census: 1 recreates", "census: 0 recreates")),
    ("images of the first size", "VACUOUS size", lambda r: (
        r.images.update({p: i[:32, :48] for p, i in r.images.items()}), r.swap(" 64x40 ", " 48x32 "))),
]
# name, wanted verdict and cause, the spoil of leg A, the spoil of leg B
INLINE_CASES = [
    ("equal", "PASS", None, None),
    ("half of each image one colour", "PASS", S["half blank"], S["half blank"]),
    ("one image differs in one pixel", "FAIL pixels", None, S["one pixel"]),
    ("other scenes", "FAIL scenes", None, swap("stamp=000000", "stamp=000001")),
    ("crashed", "FAIL exited", None, S["crashed"]),
    ("the other build crashed", "VACUOUS exited", S["crashed"], None),
    ("one image too few", "VACUOUS count", None, lambda r: r.lines.__delitem__(r.at("[pt-dump]")[-1])),
    ("another arm", "VACUOUS arm", None, swap("arm=direct", "arm=ssaa")),
    ("the framebuffer shown", "VACUOUS shows", None, swap("shows=scene", "shows=vram-fb")),
    ("widen 1", "VACUOUS wide", None, swap(" wf=1.5000", " wf=1.0000")),
    ("no retained sector", "VACUOUS cache", None, S["no sector"]),
    ("unlike numbers of retained sectors", "VACUOUS cache", None, S["fewer sectors"]),
    ("nothing precompiled", "VACUOUS precompile", None, swap("installed 4 lazy", "installed 0 lazy")),
    ("no precompile line", "VACUOUS precompile", None, swap("precompile: installed", "precompile off")),
    ("no freeze bit", "VACUOUS frozen", None, swap("freeze=80000000", "freeze=00000000")),
    ("no freeze field in three images", "VACUOUS trace", None, S["no freeze field"]),
    ("no backdrop", "VACUOUS frozen", None, swap("rendered=1 ", "rendered=0 ")),
    ("no log text", "VACUOUS log", None, swap("armed and ready", "none")),
    ("one colour in both legs", "VACUOUS blank", S["blank"], S["blank"]),
    ("a speck on one colour in both legs", "VACUOUS blank", S["nearly blank"], S["nearly blank"]),
    ("B names the images of A", "VACUOUS record", None, S["images of the other leg"]),
    ("A names the images of B", "VACUOUS record", S["images of the other leg"], None),
    ("B's images are links to A's", "VACUOUS record", None, S["linked images"]),
    ("every line names one image", "VACUOUS record", S["one file"], S["one file"]),
    ("an image was not written", "VACUOUS record", None, S["image gone"]),
    ("an image is cut short", "VACUOUS record", None, S["image torn"]),
    ("images smaller than the window", "VACUOUS size", S["resized"], S["resized"]),
    ("three images without their trace", "VACUOUS trace", None, S["traces left out"]),
    ("a present between the images", "VACUOUS trace", *[lambda r: (
        r.lines.insert(r.at("[pt-dump]")[1] + 1, r.lines[r.at("[pt-dump]")[1] - 1]), fake.number_presents(r))] * 2),
    ("the census counts more presents", "VACUOUS trace", None, swap("inline: 12 frame(s)", "inline: 13 frame(s)")),
    ("ended before its limit", "VACUOUS ended", None, S["short of the limit"]),
    ("ended by a quit", "VACUOUS ended", S["quit early"], S["quit early"]),
    ("the log ends early", "VACUOUS ended", None, S["log cut"]),
    ("another game", "VACUOUS identity", S["another game"], S["another game"]),
    ("another module", "VACUOUS identity", None, S["another module"]),
    ("another movie", "VACUOUS identity", S["another movie"], S["another movie"]),
    ("no movie", "VACUOUS identity", None, S["no movie"]),
    ("no level taken", "VACUOUS identity", S["no level"], S["no level"]),
    ("another level in one leg", "VACUOUS identity", None, S["another level"]),
    ("a mod in one leg alone", "VACUOUS mods", S["no mod"], None),
    ("a mod the row does not name", "VACUOUS mods", S["a mod too many"], S["a mod too many"]),
    ("a leg of another run", "VACUOUS record", None, S["another run"]),
    ("a leg of another build", "VACUOUS record", None, S["another build"]),
    ("leg A in B's place", "VACUOUS record", None, S["the other letter"]),
    ("no exit status", "VACUOUS setup", None, S["no rc"]),
    ("no record", "VACUOUS setup", None, S["no record"]),
    ("no log", "VACUOUS setup", S["no log"], None),
] + [(f"no {c} glyphs", "VACUOUS overlays", None, swap(f"consumer={c} verts=30", f"consumer={c} verts=0"))
     for c in ("perf", "menu", "osd", "version")]


def unstage(run):
    """No present ends in a stage image."""
    run.swap("stage=30 swapchain=1", "stage=0 swapchain=31")


# name, wanted verdict and cause, <want>, the spoil
EAGER_CASES = [
    ("clean", "PASS", "staged", None),
    ("never engaged", "VACUOUS eager", "staged", swap("eager: engaged", "eager: off")),
    ("no ring line", "VACUOUS ring", "staged", swap("scene-ring: ", "scene ring ")),
    ("no audit line", "VACUOUS audit", "staged", swap("ring-audit: ", "ring audit ")),
    ("one in-between scene of ten", "VACUOUS ring", "staged", S["few eager"]),
    ("one in-between scene of ten on a busy machine", "BUSY load", "staged",
     lambda r: (S["few eager"](r), r.record.update(others="60"))),
    ("no scene at all on a busy machine", "VACUOUS ring", "staged", lambda r: (
        r.lines.__setitem__(slice(None), [ln for ln in r.lines if "kind=canonical" not in ln and "kind=intermediate" not in ln]),
        fake.number_presents(r), r.swap("30 presented", "0 presented"), r.swap("stage=30 swapchain=1", "stage=0 swapchain=1"),
        r.record.update(others="60"))),
    ("a call off the owner on a busy machine", "FAIL seam", "staged", lambda r: (
        S["few eager"](r), r.lines.insert(9, "[rhi/vk] SEAM: begin_frame on thread 2 but"), r.record.update(others="60"))),
    ("the ring presented others than were counted", "VACUOUS ring", "staged", swap("30 presented", "12 presented")),
    ("no scene shown", "VACUOUS shows", "staged", swap("10 frame(s): 10 scene", "10 frame(s): 0 scene")),
    ("no stage image", "VACUOUS stage", "staged", unstage),
    ("a stage image", "VACUOUS stage", "unstaged", lambda r: r.swap("stage=0 swapchain=31", "stage=1 swapchain=30")),
    ("no stage image, unstaged", "PASS", "unstaged", None),
    ("presents that never ended", "VACUOUS trace", "staged", swap("stage=30 swapchain=1", "stage=30 swapchain=0")),
    ("nothing audited", "VACUOUS audit", "staged", swap("ring-audit: 10 ", "ring-audit: 0 ")),
    ("one present audited", "VACUOUS audit", "staged", S["audit of one"]),
    ("a short present", "FAIL short", "staged", swap("0 drew a path short", "2 drew a path short")),
    ("a call off the owner", "FAIL seam", "staged", lambda r: r.lines.insert(9, "[rhi/vk] SEAM: begin_frame on thread 2 but")),
    ("ended early", "VACUOUS ended", "staged", S["short of the limit"]),
    ("the log ends early", "VACUOUS ended", "staged", lambda r: r.lines.__delitem__(-1)),
    ("crashed", "FAIL exited", "staged", S["crashed"]),
    ("a leg of another run", "VACUOUS record", "staged", S["another run"]),
]

GOOD = "direct | inline | 100 | 4 | 300 | arm=direct shows=scene | --window 48x32"
# name, a text the refusal holds, the manifest's rows
MANIFEST_CASES = [
    ("one good row", None, [GOOD]),
    ("a good reference", None, [GOOD, "x | inline | 100 | 4 | 300 | arm=ssaa shows=scene differs=direct | --window 48x32 --ssaa 2"]),
    ("a known variable", None, [GOOD + " OPENPETE_HOLD=0"]),
    ("an unknown token", "unknown token 'wdie'", [GOOD.replace("shows=scene", "shows=scene wdie")]),
    ("a wrong arm", "'arm=dirct' has a wrong value", [GOOD.replace("arm=direct", "arm=dirct")]),
    ("a token without its value", "'shows' has a wrong value", [GOOD.replace("shows=scene", "shows")]),
    ("a value on a bare token", "'wide=1.5' has a wrong value", [GOOD.replace("shows=scene", "shows=scene wide=1.5")]),
    ("an empty log text", "'log=' has a wrong value", [GOOD.replace("shows=scene", "shows=scene log=")]),
    ("a token twice", "'shows' stands twice", [GOOD.replace("shows=scene", "shows=scene shows=vram-fb")]),
    ("no arm", "no arm token", [GOOD.replace("arm=direct ", "")]),
    ("no content", "no shows token", [GOOD.replace("shows=scene", "")]),
    ("a misspelt leg", "neither inline nor eager", [GOOD.replace("inline", "inlnie")]),
    ("an inline token on an eager row", "no token of an eager row", ["e | eager | - | - | 300 | staged differs=direct | --window 48x32"]),
    ("an eager row that claims nothing", "no staged or unstaged token", ["e | eager | - | - | 300 | | --window 48x32"]),
    ("a field too few", "6 fields, not 7", ["direct | inline | 100 | 4 | 300 | --window 48x32"]),
    ("no number", "is no number", [GOOD.replace("| 4 |", "| four |")]),
    ("one image", "one image shows no movement", [GOOD.replace("| 4 |", "| 1 |")]),
    ("one still image", None, [GOOD.replace("| 4 |", "| 1 |").replace("shows=scene", "shows=scene still")]),
    ("a second row of one name", "a second row of this name", [GOOD, GOOD]),
    ("a reference no row has", "names no inline row above it", [GOOD.replace("shows=scene", "shows=scene differs=direkt")]),
    ("a reference below its row", "names no inline row above it",
     [GOOD.replace("direct |", "x |").replace("shows=scene", "shows=scene differs=direct"), GOOD]),
    ("a reference at other VBLs", "other VBLs or another window",
     [GOOD, "x | inline | 102 | 4 | 300 | arm=direct shows=scene differs=direct | --window 48x32"]),
    ("a reference of another window", "other VBLs or another window",
     [GOOD, "x | inline | 100 | 4 | 300 | arm=direct shows=scene differs=direct | --window 64x32"]),
    ("no window", "no --window WxH", [GOOD.replace("--window 48x32", "")]),
    ("a misspelt variable", "OPENPETE_HOLDS is read by no code", [GOOD + " OPENPETE_HOLDS=0"]),
    ("a variable of the harness", "OPENPETE_PT_DUMP is the harness's own", [GOOD + " OPENPETE_PT_DUMP=7"]),
    ("an option of the harness", "--frame-limit is the harness's own", [GOOD + " --frame-limit 7"]),
    ("a chosen row that is not there", "--filter names no row: typo", [GOOD]),
    ("a chosen row of the other leg", "--leg=eager leaves out: direct", [GOOD]),
]


def verdict(argv):
    """Run the judge; return ('<verdict> <cause>' in agreement with its status, its output)."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = judge.main(argv)
    line = out.getvalue().strip()
    words = line.replace("verdict=", "").replace("cause=", "").split(" ")
    got = words[0] if words[0] == "PASS" else " ".join(words[:2])
    return (got if rc == {"PASS": 0, "FAIL": 1, "VACUOUS": 3, "BUSY": 75}.get(words[0]) else f"exit {rc}"), line


def write_order(path, order):
    """Write a row's order; return its path."""
    os.makedirs(path, exist_ok=True)
    with open(os.path.join(path, "row"), "w", encoding="utf-8") as f:
        f.writelines(f"{k}={v}\n" for k, v in order.items())
    return os.path.join(path, "row")


def leg(path, order, name, spoil=None, seed=0):
    """Write one leg below a row directory; return its directory."""
    run = fake.healthy(order, name, os.path.join(path, name.lower()), seed)
    if spoil:
        spoil(run)
    run.write()
    return run.path


def inline(path, order, spoil_a=None, spoil_b=None, ref=None):
    """Write an inline row and judge it."""
    row = write_order(path, order)
    dirs = [leg(path, order, "A", spoil_a), leg(path, order, "B", spoil_b)]
    return verdict(["inline", "--row", row] + (["--ref", ref[0], "--ref-row", ref[1]] if ref else []) + dirs)


def reference_cases(tmp):
    """Yield the cases of the differs= token."""
    order = {**ORDER, "want": ORDER["want"] + " differs=ref"}
    for i, (name, want, change, spoil, seed) in enumerate((
            ("the option drew", "PASS", {}, None, 5),
            ("the option drew nothing", "VACUOUS differs", {}, None, 0),
            ("one image without the option", "VACUOUS differs", {}, lambda r: r.images.update(
                {p: fake.picture("48x32", [0, 2]) for p in list(r.images)[2:3]}), 5),
            ("a reference of other VBLs", "VACUOUS differs", {"first": "102"}, None, 5),
            ("a reference of another run", "VACUOUS record", {}, S["another run"], 5),
            ("a reference that crashed", "VACUOUS exited", {}, S["crashed"], 5))):
        path = os.path.join(tmp, f"ref{i}")
        ref_order = {**ORDER, "row": "ref", **change}
        ref = leg(os.path.join(path, "ref"), ref_order, "A", spoil, seed), write_order(os.path.join(path, "ref"), ref_order)
        yield name, want, inline(os.path.join(path, "x"), order, ref=ref)
    yield "no reference ran", "VACUOUS differs", inline(os.path.join(tmp, "noref"), order)


def cases(tmp):
    """Yield (name, wanted, (got, output)) for every row case."""
    for i, (name, want, spoil_a, spoil_b) in enumerate(INLINE_CASES):
        yield name, want, inline(os.path.join(tmp, f"i{i}"), ORDER, spoil_a, spoil_b)
    for i, (name, want, spoil) in enumerate(RESIZED_CASES):
        yield name, want, inline(os.path.join(tmp, f"z{i}"), RESIZED, spoil, spoil)
    same = {**ORDER, "want": ORDER["want"] + " still"}
    yield "a repeated image, still", "PASS", inline(os.path.join(tmp, "still"), same)
    def repeat(run):
        run.images = {p: next(iter(run.images.values())) for p in run.images}
    yield "a repeated image", "VACUOUS moves", inline(os.path.join(tmp, "moves"), ORDER, repeat, repeat)
    plain = {**ORDER, "want": "arm=psycross shows=psycross-ref", "launch": "--window 48x32"}
    yield "PsyCross's picture", "PASS", inline(os.path.join(tmp, "psycross"), plain)
    yield from reference_cases(tmp)
    for i, (name, want, tokens, spoil) in enumerate(EAGER_CASES):
        order, path = {**EAGER, "want": tokens}, os.path.join(tmp, f"e{i}")
        row = write_order(path, order)
        yield f"eager: {name}", want, verdict(["eager", "--row", row, leg(path, order, "B", spoil)])


def manifest_cases(tmp):
    """Yield (name, wanted text, (exit status, output)) for every manifest case."""
    path, binary = os.path.join(tmp, "manifest"), os.path.join(tmp, "openpete")
    with open(binary, "wb") as f:
        f.write(b"\x7fELF\0OPENPETE_HOLD\0")
    for name, want, rows in MANIFEST_CASES:
        with open(path, "w", encoding="utf-8") as f:
            f.write("# a comment\n" + "\n".join(rows) + "\n")
        argv = ["manifest", "--bin", binary, path]
        argv += ["--filter=typo"] if "typo" in (want or "") else []
        argv += ["--filter=direct", "--leg=eager"] if "--leg" in (want or "") else []
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = judge.main(argv)
        yield f"manifest: {name}", want, (rc, out.getvalue())


def main():
    """Run every case; return the exit status."""
    bad = total = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, want, (got, line) in cases(tmp):
            total += 1
            if got != want:
                bad += 1
                print(f"FAIL {name}: want {want}, got {got}: {line}")
        for name, want, (rc, text) in manifest_cases(tmp):
            total += 1
            if (rc, text) != (0, "refs=\n") if want is None else rc != 1 or want not in text:
                bad += 1
                print(f"FAIL {name}: want {want}, got exit {rc}: {text.strip()}")
    print(f"test_live_present_judge: {total} cases, {bad} wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
