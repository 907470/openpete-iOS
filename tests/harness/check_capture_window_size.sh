#!/usr/bin/env bash
# check_capture_window_size.sh - a widened capture is the same picture whatever
# the size of the window it is taken in.
#
# An intermediate capture composes its picture at the reference height and the
# aspect's width, 853x448 at 16:9. The key-contest images it reads are made for
# the window and the reference picture; where neither is as wide, a capture that
# did not ask for its own size would be drawn with the keys of a narrower
# picture: walls and ground missing, and no keys past their edge.
#
# Two live legs of one intermediate capture at 16:9, one game process at a time
# on a private Xvfb display: window 640x360, narrower than the capture, and
# 1280x720. OPENPETE_TERRAIN_KEY_DBG names the extent of each key pass.
#
# PASS: both pictures are equal in every pixel. FAIL: they are not, or a leg
# ends with another exit code than 0. VACUOUS (exit 3): the small leg's live
# presents had keys as wide as the capture.
#
#   tests/harness/check_capture_window_size.sh [--game SLUG] [--build-dir=DIR] [--out=DIR]
#
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (no binary, disc or xvfb-run).
# About 1 minute on an idle machine.
set -u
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

OUT=""
pg_only "--game: --game= --build-dir= --out=" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
[[ -x "$PG_BIN" ]] || { echo "capture-window: SKIP (no binary at $PG_BIN)"; exit 64; }
[[ -f "$PG_DISC" ]] || { echo "capture-window: SKIP (no disc at $PG_DISC)"; exit 64; }
op_xvfb_prefix capture-window 1600x1200
case "$GAME" in   # a VBL of play with terrain across the view
    spyro-1) LEVEL=artisans AT=1850;;
    spyro-2) LEVEL=summer_forest AT=1480;;
    *)       LEVEL=sunrise_spring AT=1700;;
esac
[[ -n "$OUT" ]] || OUT="$(cd "$(op_sandbox_run_root)" && pwd)/capture-window-$GAME"

for win in 640x360 1280x720; do
    op_leg "$OUT/$win" live --env OPENPETE_TERRAIN_KEY_DBG=1 -- --renderer vk --window "$win" \
        --aspect 16:9 --lod original --render-fps 0 --vsync 0 --osd off --perf-stats off --no-card \
        --skip-to-level "$LEVEL" --screenshot-native-only --screenshot-intermediate-on-frame "$AT" \
        --screenshot-output "$OUT/$win/shot-{n}.png" --frame-limit "$((AT + 10))"
    [[ "$(cat "$OUT/$win/rc")" == 0 ]] || { echo "[capture-window] game=$GAME verdict=FAIL reason=$win: exit $(cat "$OUT/$win/rc")"; exit 1; }
done
live="$(grep -aoE "keypass f=[0-9]+\] vw=[0-9]+ vh=360" "$OUT/640x360/run.log" | grep -oE 'vw=[0-9]+' | sort -u | tr '\n' ' ')"
[[ "$live" == "vw=640 " ]] || { echo "[capture-window] game=$GAME verdict=VACUOUS reason=key passes of the small window: ${live:-none}"; exit 3; }
d="$(op_px_diff "$OUT/640x360/shot-$AT-vk.png" "$OUT/1280x720/shot-$AT-vk.png")"
[[ "$d" == 0 ]] && v=PASS || v=FAIL
echo "[capture-window] game=$GAME verdict=$v differing pixels: $d"
[[ $v == PASS ]]
