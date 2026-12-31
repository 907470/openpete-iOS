#!/usr/bin/env bash
# check_freeze_backdrop_late.sh - the backdrop behind the pause menu waits for
# no compile.
#
# A mod's material, a tint of every moby, comes on a few ticks before the menu
# opens, while every compile takes HELD ms (OPENPETE_VK_FAULT=compile:MS), and
# the sim is held under the open menu (OPENPETE_PAUSE_AT_VBL) until they are
# back. Each leg is a windowed run on a private Xvfb display that presents
# inline, and dumps one picture. Pass, in every game: no synchronous wait on a
# compile, neither in a render of the backdrop nor in the picture of a
# framebuffer copy, and 0 px where two pictures are to be equal. The longest
# render is printed and not judged, since a busy machine stretches it.
#
# Spyro 1 draws the backdrop. Its pictures are the backdrop's own.
#   plain   without the mod, after the hold
#   ready   the mod, no compile held back, after the hold
#   early   compiles held back, as the menu opens: equals plain
#   late    the same, after the hold: equals ready
# Spyro 2 copies the frame, shrinks it and shows it beside the guidebook, a
# copy that stands until the game goes on.
#   plain, ready, early: as above
#   late    the same, after the hold, compiles back: equals plain, since the
#           small view keeps its picture and the book shows nothing the material changes
# Spyro 3's pause menu lies over the live world. Its Options page copies a
# window of the last world frame and lays it over the backdrop, in its place,
# so the two have to agree.
#   plain   without the mod, Options open
#   early   compiles held back, Options open: equals plain
#   late    the same, after the hold, compiles back: still equals plain
#   ready   the mod on and compiled before Options opens: nothing missing in
#           the copy, no present holds the backdrop back
#   closed  compiles back under Options, dumped once the page is closed:
#           equals closed-ready, the same without the delay
#   menu    compiles held back, the pause menu before Options: equals
#           menu-plain, and takes no copy
# Engagement: a pipeline was missing where one is held back, no compile was back
# at the end of an early leg and every one at the end of a late leg, and ready
# differs from plain.
#
# Usage: tests/harness/check_freeze_backdrop_late.sh [--game SLUG] [--build-dir=DIR] [--out=DIR]
# Without --game all three games run. Exit: 0 pass, 1 failures, 3 vacuous, 64
# skip (no Xvfb, binary, disc, movie, PIL or numpy).
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
# shellcheck source=scripts/lib/live_leg.sh
source scripts/lib/live_leg.sh
export OPENPETE_VIBRATION=0
T=freeze-bd-late
# A tint of every moby that joins no combined module: the pipelines of one are
# asked for while the material is still off.
MOD=mat-chain-ref2

OUT="" GAMES=(spyro-1 spyro-2 spyro-3)
while [[ $# -gt 0 ]]; do
    a="$1"; shift
    case "$a" in
        --game)        GAMES=("${1:?}"); shift;;
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
        *) echo "$T: unknown argument $a" >&2; exit 2;;
    esac
done
for g in "${GAMES[@]}"; do pg_parse_game --game "$g" >/dev/null || exit 2; done
python3 -c "import PIL, numpy" 2>/dev/null || { echo "$T: SKIP (no PIL or numpy)"; exit 64; }

# leg NAME MODS DUMP REPAINTS FAULT ON: one run of MOVIE into DIR/NAME, the
# material coming on at tick ON.
leg() {
    local dir="$DIR/$1"
    op_leg "$dir" live --env OPENPETE_PRECOMPILE_FORCE=0 --env "OPENPETE_PAUSE_AT_VBL=$HOLD,$4,0" \
        --env "OPENPETE_MODS_TOGGLE=0:$MOD:0,1:$MOD:0,$6:$MOD:1" --env "OPENPETE_VK_FAULT=$5" \
        --env "OPENPETE_PT_DUMP=$3" --env OPENPETE_PT_DUMP_COUNT=1 --env OPENPETE_PT_DUMP_FROZEN=1 \
        --env "OPENPETE_PT_DUMP_PATH=$dir" -- --renderer vk --bk2 "$MOVIE" --frame-limit "$LIMIT" --aspect 4:3 \
        --no-card --lod original --window "$WINDOW" --render-fps 0 --perf-stats off --osd off --mods-dir "$DIR/mods/$2" \
        ${LEVEL:+--skip-to-level "$LEVEL"}
}

# The legs of one game. HOLD, LIMIT and the movie's keys count the movie's VBLs,
# the dumps the VBL a scene was extracted at, which trails them by 573 after
# --skip-to-level. HELD is many times what the ticks from the material's start
# to the dump take; the repaints of the hold, 16 ms each at the least, outlast
# it twice over.
legs_spyro_1() {
    # The pause starts at VBL 1669 with the scene of VBL 1667, which tick 1221 feeds.
    MOVIE="$PG_BK2_DIR/pause-unpause.bk2" LEVEL="" WINDOW=640x448 HOLD=1690 LIMIT=1730
    local on=1218 held=8000 paints=1000
    [[ -f "$MOVIE" ]] || return 64
    leg plain none 1700 1 "" $on
    leg ready tint 1700 $paints "" $on
    leg early tint 1680 1 "compile:$held" $on
    leg late tint 1700 $paints "compile:$held" $on
}
legs_spyro_2() {
    # Start at VBL 2023; the small view is copied at 2026 and the guidebook stands from 2090 on.
    MOVIE="$PG_BK2_DIR/pause-unpause.bk2" LEVEL=summer_forest WINDOW=640x432 HOLD=2110 LIMIT=2130
    local on=330 held=15000 paints=2000
    [[ -f "$MOVIE" ]] || return 64
    leg plain none 1545 1 "" $on
    leg ready tint 1545 1 "" $on
    leg early tint 1527 1 "compile:$held" $on
    leg early-plain none 1527 1 "" $on
    leg late tint 1545 $paints "compile:$held" $on
}
legs_spyro_3() {
    # Start 1629, Down twice, Cross 1686: the window is copied at VBL 1738 and
    # Options stands from 1745 on. Triangle closes it.
    MOVIE="$DIR/movie.bk2" LEVEL=sunrise_spring WINDOW=640x432 HOLD=1764 LIMIT=1860
    local on=81 held=15000 paints=2000
    python3 - "$MOVIE" "$LIMIT" <<'PY'
import sys
import zipfile

path, n = sys.argv[1], int(sys.argv[2]) + 10
held = {5: [1629], 1: [1654, 1669], 9: [1686], 7: [1790]}
key = ("LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|P1 RStick Y|P1 Up|P1 Down|"
       "P1 Left|P1 Right|P1 Select|P1 Start|P1 Square|P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|"
       "P1 L3|P1 R3|P1 MODE|")
rows = ["|    1,...|  128,  128,  128,  128," +
        "".join("X" if any(v <= i < v + 6 for v in held.get(b, ())) else "." for b in range(17)) + "|" for i in range(n)]
head = ("MovieVersion BizHawk v2.0\nAuthor openpete\nemuVersion openpete-bk2-record\nPlatform PSX\nCore Octoshock\n"
        "rerecordCount 0\nLoadDelay 66\nOpenpeteFeedKey vbl\n")
with zipfile.ZipFile(path, "w") as z:
    z.writestr("Header.txt", head)
    z.writestr("Input Log.txt", "[Input]\n" + key + "\n" + "\n".join(rows) + "\n")
PY
    leg plain none 1200 1 "" $on
    LIMIT=1770 leg early tint 1185 1 "compile:$held" $on
    leg early-plain none 1185 1 "" $on
    leg late tint 1200 $paints "compile:$held" $on
    leg ready tint 1200 1 "" 45
    leg closed tint 1270 $paints "compile:$held" $on
    leg closed-ready tint 1270 1 "" $on
    LIMIT=1700 leg menu tint 1107 1 "compile:$held" 45
    LIMIT=1700 leg menu-plain none 1107 1 "" 45
}

judge() {
    python3 - "$T $GAME" "$DIR" "$GAME" <<'PY'
import glob
import re
import sys

import numpy as np
from PIL import Image

t, out, game = sys.argv[1:]
bad, empty, pic = [], [], {}
# The pairs that have to be equal: a, b and what a difference says.
SAME = {
    "spyro-1": [("early", "plain", "the first backdrop is not the one without the material"),
                ("late", "ready", "the backdrop did not follow the compiles")],
    "spyro-2": [("early", "early-plain", "the first picture is not the one without the material"),
                ("late", "plain", "the small view did not stay as it was copied")],
    "spyro-3": [("early", "early-plain", "the first picture is not the one without the material"),
                ("late", "plain", "window and backdrop did not stay as they were"),
                ("closed", "closed-ready", "the closed page did not follow the compiles"),
                ("menu", "menu-plain", "the menu's picture is not the one without the material")],
}[game]
legs = sorted({x for a, b, _ in SAME for x in (a, b)} | {"plain", "ready"})
COPIES = game != "spyro-1"


def counts(log, tag):
    """Return the numbers of the last line with a tag in a run's log."""
    found = re.findall(rf"^\[{tag}\] (.*)$", log, re.M)
    return {k: float(v) for k, v in re.findall(r"(\w+)=([\d.]+)", found[-1])} if found else {}


for leg in legs:
    log = open(f"{out}/{leg}/run.log", errors="replace").read()
    rc = open(f"{out}/{leg}/rc").read().strip()
    back, copy = counts(log, "freeze-bd"), counts(log, "fbsnap-late")
    names = [p for p in sorted(glob.glob(f"{out}/{leg}/p*.png")) if p.endswith(".frozen.png") != COPIES]
    if rc != "0" or "waits" not in back or "waits" not in copy or not names:
        bad.append(f"{leg}: exit {rc}, {len(names)} picture(s), {'a' if copy else 'no'} count of copies")
        continue
    pic[leg] = np.asarray(Image.open(names[0]).convert("RGB")).astype(int)
    print(f"[{t}] {leg}: backdrop part={back['part']:.0f} waits={back['waits']:.0f} longest={back['ms_max']:.1f} ms; "
          f"copies part={copy['part']:.0f} waits={copy['waits']:.0f} held={copy['held']:.0f} longest={copy['ms_max']:.1f} ms")
    if back["waits"] + copy["waits"]:
        bad.append(f"{leg}: {back['waits'] + copy['waits']:.0f} wait(s) for a compile in the picture behind the menu")
    late = leg in ("early", "late", "closed")
    if late and not (copy if COPIES else back)["part"]:
        empty.append(f"{leg}: no pipeline was missing")
    out_at_end = re.search(r"; [1-9]\d* in flight at shutdown", log)
    if leg in ("early", "menu") and not out_at_end:
        empty.append(f"{leg}: the compiles were back before the end")
    if leg in ("late", "closed") and out_at_end:
        empty.append(f"{leg}: the compiles were not back at the end")
    if game == "spyro-3":
        if leg == "late" and not copy["held"]:
            empty.append("late: no present held the backdrop back")
        if leg in ("ready", "menu") and copy["part"] + copy["held"]:
            bad.append(f"{leg}: {copy['part']:.0f} copies wanted a pipeline, {copy['held']:.0f} presents held the backdrop back")


def px(a, b):
    """Return the pixels in which two legs' pictures differ, or -1 when one is missing or of another size."""
    if a not in pic or b not in pic or pic[a].shape != pic[b].shape:
        return -1
    return int((pic[a] != pic[b]).any(axis=2).sum())


seen = px("ready", "plain")
print(f"[{t}] ready against plain: {seen} px")
if seen <= 0:
    empty.append("the material changes nothing in the picture")
for a, b, says in SAME:
    n = px(a, b)
    print(f"[{t}] {a} against {b}: {n} px")
    if n:
        bad.append(f"{says} ({n} px)")
if bad:
    print(f"[{t}] FAIL: " + "; ".join(bad + empty) + f" (logs in {out})")
    sys.exit(1)
if empty:
    print(f"[{t}] VACUOUS: " + "; ".join(empty) + f" (logs in {out})")
    sys.exit(3)
print(f"[{t}] PASS")
PY
}

op_xvfb_prefix "$T" 640x448
OUT="${OUT:-${PG_BUILD_DIR:-build/linux-release}/freeze-backdrop-late}"
worst=0 ran=0
for GAME in "${GAMES[@]}"; do
    pg_resolve "$GAME"
    DIR="$OUT/$GAME"
    if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then echo "$T: $GAME: SKIP (binary or disc missing)"; continue; fi
    rm -rf "${DIR:?}/mods"
    mkdir -p "$DIR/mods/none" "$DIR/mods/tint"
    : >"$DIR/mods/none/enabled.txt"
    cp -r "mods/$MOD" "$DIR/mods/tint/$MOD"
    rm -rf "${DIR:?}/mods/tint/$MOD/.build"
    echo "$MOD" >"$DIR/mods/tint/enabled.txt"
    "legs_${GAME//-/_}"
    if [[ $? -eq 64 ]]; then echo "$T: $GAME: SKIP (movie missing)"; continue; fi
    judge; rc=$?
    ran=1
    # A failure outranks a vacuous game.
    [[ $rc -eq 0 || $worst -eq 1 ]] || worst=$rc
done
[[ $ran -eq 1 ]] || exit 64
exit "$worst"
