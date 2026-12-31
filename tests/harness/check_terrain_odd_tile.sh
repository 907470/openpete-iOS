#!/usr/bin/env bash
# A terrain tile whose art breaks the 32-texel layout: reported by name and
# drawn at the nearest texel under --texture-filter bilinear.
#
# The texel filter reads the 32-texel block that holds a tile, so a tile that
# starts on no multiple of 32 would lose part of its art. The bake marks such a
# tile (terrain.c tgpu_tile_odd) and the filter leaves it alone.
#
# mods/terrain-texture-probe moves the texel coordinates of the tile the pose's
# ground draws, 30 live ticks into the level. Legs, cache forced on, terrain
# alone drawn (a moby's colour can look like a census code):
#   plain    shift 32, nearest: another whole tile of the page
#   smooth   shift 32, bilinear: the control, a tile the filter serves
#   odd      shift 5, nearest
#   oddf     shift 5, bilinear
#   mark     as oddf under OPENPETE_TERRAIN_TEXCENSUS=1: per pixel whether the
#            face drawn has a texel bound, and whether its texel lies in it
#   area     the tile takes the probe's checker, an opaque mod texture, under
#            the same census: a mod texture has no code, so the pixels with a
#            code in mark and none here are where the planted tile's faces lie
#   walks    as smooth, the terrain drawn by the CPU walk (--terrain-cache 0)
#   walko    as oddf, drawn by the walk
#   walkn    as odd, drawn by the walk
#   stock    no mod: the attract loop through a demo and the load that ends it
#            (on Spyro 1 into the title screen), every native path on. The
#            title screen keeps the demo's scroll list, whose memory the game
#            has reused: this leg holds only while the reader of that list
#            tests that an entry lies in RAM, since a bad one reads as a
#            scroll of tile 0 and moves its art off the layout
# The faces of the planted tile are the pixels without a bound in mark, and
# they have to lie where area shows that tile: a filter that gives up on more
# than the tile leaves pixels without a bound elsewhere. A pixel
# the tile's own holes leave open belongs to the good tile behind it, so the
# pictures alone cannot tell them.
# Pass: no pixel without a bound lies outside the planted tile's faces; at
# every pixel without a bound oddf, walko and walkn equal odd, since the filter
# leaves the tile alone and no path moves its texel corners; no pixel the shift
# changes has a bound its texel lies outside of, which a face of the planted
# tile that skipped the rule would show (a good tile's face shows a few at its
# edges, by rounding); the log names the tile once a part, and names none at
# shift 32 or in stock. Engagement: stock baked terrain and ran to its end;
# at least 2000 pixels without a bound, and smooth and walks differ from
# plain on at least a tenth of them.
#
# Usage: tests/harness/check_terrain_odd_tile.sh [--game SLUG] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" ARGS=()
pg_only "--game: --game= --out:" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) SLOT=39 FRAME=1900 STOCK=7400
             POSE=(--skip-to-level artisans
                   --freecam-pose "pos=(84992, 45582, 9948) yaw=1024 pitch=160") ;;
    spyro-2) SLOT=22 FRAME=2473 STOCK=7900
             POSE=(--skip-to-level glimmer
                   --freecam-pose "pos=(30338, 87973, 7965) yaw=-194 pitch=52") ;;
    spyro-3) SLOT=16 FRAME=1900 STOCK=6600 POSE=(--skip-to-level sunrise_spring) ;;
    *) echo "[oddtile] SKIP: no pose for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[oddtile] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[oddtile] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[oddtile] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-oddtile.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# leg <tag> <shift, 0 for the checker> <filter> [env]: one capture at $WORK/<tag>-vk.png, its log beside it; a tag that starts with walk draws the terrain by the CPU walk.
leg() {
    local tag="$1" shift="$2" filter="$3" md="$WORK/mods-$1" checker=false
    local -a feed=()
    [ "$2" = 0 ] && checker=true
    [[ "$1" == walk* ]] && feed=(--terrain-cache 0)
    shift 3
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/terrain-texture-probe "$md/terrain-texture-probe"
    rm -rf "${md:?}/terrain-texture-probe/.build"
    echo terrain-texture-probe > "$md/enabled.txt"
    printf 'slot = %s\nshift = %s\nregister = %s\n' "$SLOT" "$shift" "$checker" > "$md/terrain-texture-probe/config.toml"
    rm -f "$WORK/$tag-vk.png" "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}" "$@")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$filter" \
        "${POSE[@]}" --lod extended --render-paths terrain --screenshot-native-only \
        --screenshot-on-frame "$FRAME" --screenshot-output "$WORK/$tag.png" \
        --frame-limit $((FRAME + 10)) "${feed[@]+"${feed[@]}"}" || { echo "[oddtile] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; }
}
leg plain 32 nearest
leg smooth 32 bilinear
leg odd 5 nearest
leg oddf 5 bilinear
leg mark 5 bilinear OPENPETE_TERRAIN_TEXCENSUS=1
leg area 0 bilinear OPENPETE_TERRAIN_TEXCENSUS=1
leg walks 32 bilinear
leg walko 5 bilinear
leg walkn 5 nearest

# stock: no capture, so OPENPETE_HEADLESS_NATIVE brings the renderer up.
rm -rf "${WORK:?}/mods-stock"
mkdir -p "$WORK/mods-stock"
: > "$WORK/mods-stock/enabled.txt"
PG_CAPTURE_ENV=(OPENPETE_HEADLESS_NATIVE=1 OPENPETE_TERRAIN_CACHE_FORCE=1
                "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}")
PG_CAPTURE_TIMEOUT=1800
pg_capture "$WORK/stock.log" "" -- --mute 1 --vibration 0 --no-card --renderer vk \
    --mods-dir "$WORK/mods-stock" --frame-limit "$STOCK" \
    || { echo "[oddtile] FAIL: stock: run failed (log $WORK/stock.log)"; fail=1; }
[ "$fail" = 0 ] || exit 1

for tag in plain smooth odd oddf mark area walks walko walkn; do
    n="$(grep -c "texture tile $SLOT (.*does not fill" "$WORK/$tag.log")"
    other="$(grep "texture tile .*does not fill" "$WORK/$tag.log" | grep -vc "texture tile $SLOT (")"
    dup="$(grep -o "level .* texture tile [0-9]* ([a-z ]*)" "$WORK/$tag.log" | sort | uniq -d | wc -l)"
    case "$tag" in odd|oddf|mark|walko|walkn) want=1 ;; *) want=0 ;; esac
    if [ "$other" != 0 ] || [ "$dup" != 0 ] || { [ "$want" = 1 ] && [ "$n" -lt 1 ]; } || { [ "$want" = 0 ] && [ "$n" != 0 ]; }; then
        echo "[oddtile] FAIL: $tag: tile $SLOT named $n time(s), other tiles $other, twice $dup"; fail=1
    else
        echo "[oddtile]   $tag: tile $SLOT named for $n part(s), no other tile"
    fi
done
if grep -q "tercache: bakes=[1-9]" "$WORK/stock.log"; then
    named="$(grep -o "level .* texture tile [0-9]* ([a-z ]*)" "$WORK/stock.log" | sort -u)"
    if [ -n "$named" ]; then
        echo "[oddtile] FAIL: stock: a tile of the game is named:"; sed 's/^/[oddtile]     /' <<< "$named"; fail=1
    else
        echo "[oddtile]   stock: no tile named to VBL $STOCK"
    fi
else
    echo "[oddtile] FAIL: VACUOUS: stock baked no terrain"; fail=1
fi
python3 - "$WORK" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w = sys.argv[1]
im = {k: np.asarray(Image.open(f"{w}/{k}-vk.png").convert("RGB")).astype(int) for k in ("plain", "smooth", "odd", "oddf", "mark", "area", "walks", "walko", "walkn")}
d = lambda a, b: np.abs(im[a] - im[b]).max(axis=2) > 0
# terrain_shade.glsl ter_tex_census: B is a check byte; R bit 0 the census ran, 1 no bound, 2 and 3 the texel outside it.
def coded(k):
    r, g, b = (im[k][..., i] for i in range(3))
    return (b == ((r * 37 + g * 11 + 90) & 255)) & ((r & 1) == 1)
r, census = im["mark"][..., 0], coded("mark")
free, out = census & ((r & 2) != 0), census & ((r & 2) == 0) & ((r & 12) != 0)
tile = census & ~coded("area")
stray = int((free & ~tile).sum())
print(f"[oddtile]   the tile's faces: {int(tile.sum())} of {int(census.sum())} terrain px; without a bound outside them: {stray}")
skip = out & d("odd", "plain")
eng, bad = int((free & d("smooth", "plain")).sum()), int((free & d("oddf", "odd")).sum())
print(f"[oddtile]   {int(free.sum())} px without a bound; filter off against on: shift 32 {eng} px differ (control), shift 5 {bad}; "
      f"{int(skip.sum())} px of the shifted tile with a bound that misses their texel ({int(out.sum())} on every face)")
weng, wbad, wnear = (int((free & d(a, b)).sum()) for a, b in (("walks", "plain"), ("walko", "odd"), ("walkn", "odd")))
print(f"[oddtile]   the CPU walk there: shift 32 {weng} px differ (control), shift 5 {wbad}, without the filter {wnear}")
if free.sum() < 2000 or min(eng, weng) * 10 < free.sum():
    print("[oddtile] FAIL: VACUOUS: too few of the tile's pixels, or the filter did not reach them at shift 32"); sys.exit(1)
if stray:
    print("[oddtile] FAIL: the filter leaves more alone than the planted tile")
sys.exit(1 if bad or wbad or wnear or stray or skip.any() else 0)
PY
[ "$fail" = 0 ] && echo "[oddtile] $GAME PASS" || echo "[oddtile] $GAME FAIL"
exit "$fail"
