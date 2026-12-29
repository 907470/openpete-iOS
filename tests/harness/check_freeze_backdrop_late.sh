#!/usr/bin/env bash
# check_freeze_backdrop_late.sh - the backdrop behind the pause menu waits for
# no compile.
#
# A Spyro 1 movie pauses the game a few ticks after a mod's material came on,
# while every compile takes 8 s (OPENPETE_VK_FAULT=compile:MS). The backdrop is
# drawn then with the pipelines there are, its mobys as without the material, and
# once more, under the open menu, when the compiles are back. The sim is held in
# the pause (OPENPETE_PAUSE_AT_VBL) until they are. Spyro 2 and 3 have no row: at
# their pause the game copies the picture it has drawn, and the capture that
# serves the copy (openpete_native_render_snapshot_fb_window) waits for the
# compiles before the backdrop is drawn, so no pipeline is missing by then.
#
# Legs, each a windowed run on a private Xvfb display that presents inline, so
# that the backdrop is the canonical pin, the same scene in every leg:
#   plain   without the mod, its backdrop dumped after the pause's hold
#   ready   the mod, no compile held back, dumped after the hold
#   early   the mod, compiles held back, dumped as the menu opens
#   late    the same, dumped after the hold
# Pass: no synchronous wait on a compile inside a render of the backdrop in
# any leg; early equals plain and late equals ready, 0 px. The longest render
# is printed and not judged, since a busy machine stretches it. Engagement:
# early and late drew a backdrop that wanted a pipeline, and ready differs from
# plain.
#
# Usage: tests/harness/check_freeze_backdrop_late.sh [--build-dir=DIR] [--out=DIR]
# Exit: 0 pass, 1 failures, 3 vacuous, 64 skip (no Xvfb, binary, disc, movie,
# PIL or numpy).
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

OUT=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
        *) echo "$T: unknown argument $a" >&2; exit 64;;
    esac
done
python3 -c "import PIL, numpy" 2>/dev/null || { echo "$T: SKIP (no PIL or numpy)"; exit 64; }
pg_resolve spyro-1
MOVIE="$PG_BK2_DIR/pause-unpause.bk2"
[[ -x "$PG_BIN" && -f "$PG_DISC" && -f "$MOVIE" ]] || { echo "$T: SKIP (Spyro 1 binary, disc or movie missing)"; exit 64; }
op_xvfb_prefix "$T" 640x448
OUT="${OUT:-${PG_BUILD_DIR:-build/linux-release}/freeze-backdrop-late}"
rm -rf "${OUT:?}/mods"
mkdir -p "$OUT/mods/none" "$OUT/mods/tint"
: >"$OUT/mods/none/enabled.txt"
cp -r "mods/$MOD" "$OUT/mods/tint/$MOD"
rm -rf "${OUT:?}/mods/tint/$MOD/.build"
echo "$MOD" >"$OUT/mods/tint/enabled.txt"

# The movie's pause starts at VBL 1669 with the scene of VBL 1667, which tick 1221
# feeds. The sim is held at VBL HOLD; the backdrops are dumped at the first
# present at or after EARLY and AFTER; the material comes on at tick ON.
HOLD=1690 EARLY=1680 AFTER=1700 LIMIT=1730 ON=1218
# Milliseconds a compile is held back, many times what the ticks from the
# material's start to the pause take, and the repaints of the hold, 16 ms each
# at the least, which outlast it twice over.
HELD=8000 REPAINTS=1000

# leg NAME MODS DUMP REPAINTS FAULT: one run into OUT/NAME.
leg() {
    local dir="$OUT/$1"
    op_leg "$dir" live --env OPENPETE_PRECOMPILE_FORCE=0 --env "OPENPETE_PAUSE_AT_VBL=$HOLD,$4,0" \
        --env "OPENPETE_MODS_TOGGLE=0:$MOD:0,1:$MOD:0,$ON:$MOD:1" --env "OPENPETE_VK_FAULT=$5" \
        --env "OPENPETE_PT_DUMP=$3" --env OPENPETE_PT_DUMP_COUNT=1 --env OPENPETE_PT_DUMP_FROZEN=1 \
        --env "OPENPETE_PT_DUMP_PATH=$dir" -- --renderer vk --bk2 "$MOVIE" --frame-limit "$LIMIT" --aspect 4:3 \
        --no-card --lod original --window 640x448 --render-fps 0 --perf-stats off --osd off --mods-dir "$OUT/mods/$2"
}
leg plain none "$AFTER" 1 ""
leg ready tint "$AFTER" "$REPAINTS" ""
leg early tint "$EARLY" 1 "compile:$HELD"
leg late tint "$AFTER" "$REPAINTS" "compile:$HELD"

python3 - "$T" "$OUT" <<'PY'
import glob
import re
import sys

import numpy as np
from PIL import Image

t, out = sys.argv[1:]
bad, empty, pic, line = [], [], {}, {}
for leg in ("plain", "ready", "early", "late"):
    log = open(f"{out}/{leg}/run.log", errors="replace").read()
    rc = open(f"{out}/{leg}/rc").read().strip()
    found = re.findall(r"^\[freeze-bd\] (rendered=.*)$", log, re.M)
    line[leg] = {k: float(v) for k, v in re.findall(r"(\w+)=([\d.]+)", found[-1])} if found else {}
    dumps = sorted(glob.glob(f"{out}/{leg}/p*.frozen.png"))
    if rc != "0" or "waits" not in line[leg] or not dumps:
        bad.append(f"{leg}: exit {rc}, {len(dumps)} backdrop(s), {'a' if found else 'no'} count of renders")
        continue
    pic[leg] = np.asarray(Image.open(dumps[0]).convert("RGB")).astype(int)
    n = line[leg]
    print(f"[{t}] {leg}: rendered={n['rendered']:.0f} part={n['part']:.0f} waits={n['waits']:.0f} longest={n['ms_max']:.1f} ms")
    if n["waits"]:
        bad.append(f"{leg}: {n['waits']:.0f} wait(s) for a compile inside a render")
    if leg in ("early", "late") and not n["part"]:
        empty.append(f"{leg}: no backdrop wanted a pipeline")


def px(a, b):
    """Return the pixels in which two legs' backdrops differ, or -1 when one is missing or of another size."""
    if a not in pic or b not in pic or pic[a].shape != pic[b].shape:
        return -1
    return int((pic[a] != pic[b]).any(axis=2).sum())


seen, early, late = px("ready", "plain"), px("early", "plain"), px("late", "ready")
print(f"[{t}] material={seen} px; as the menu opens, against the picture without it: {early} px; compiles back, against the picture with it: {late} px")
if early and line["early"].get("part"):
    bad.append(f"the first backdrop is not the one without the material ({early} px)")
if late:
    bad.append(f"the backdrop did not follow the compiles ({late} px)")
if seen <= 0:
    empty.append("the material changes nothing in the backdrop")
if bad:
    print(f"[{t}] FAIL: " + "; ".join(bad + empty) + f" (logs in {out})")
    sys.exit(1)
if empty:
    print(f"[{t}] VACUOUS: " + "; ".join(empty) + f" (logs in {out})")
    sys.exit(3)
print(f"[{t}] PASS")
PY
