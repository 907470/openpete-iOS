#!/usr/bin/env bash
# A mod material first drawn while the texture filter is off for a moment, in
# the middle of the rebuild that turns it on, is filtered once the filter is on.
#
# Turning the filter on requests a rebuild of the pipelines for it, and a
# material's pipeline can take part only when its description names its
# filtered module. Off and on again before the next present requests nothing:
# the rebuild in flight is already the right one. A pipeline made in between
# therefore has to go by the variant requested, not by the filter last chosen.
# OPENPETE_FILTER_FLIP_PLANT (native_render.c flip_plant_latch) makes that
# order without a second thread: on and off at the first capture, on again at
# the second. A headless run latches the filter at a capture alone, so what it
# composes in between is composed in the off moment.
#
# mods/mat-fx-fog (mode 0, the engine's own colour) on the mobys, mobys alone
# drawn and in one level only; three captures: ahead of that level, where the
# material matches nothing, and two in it, the last of which is judged.
# Legs:
#   near   the filter off throughout
#   on     the filter on throughout
#   flip   off at the start, then on, off and on again
# Pass: flip equals on at every pixel. Engagement: near differs from on on at
# least 500 pixels, and flip asked for material pipelines in the off moment.
#
# Usage: tests/harness/check_filter_flip.sh [--game spyro-1] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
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
    spyro-1) LEVEL=artisans LEVEL_ID=10 FRAME=1900 ;;
    *) echo "[filter-flip] SKIP: no level for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[filter-flip] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-flip] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-flip] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-flip.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0
LAST=$((FRAME + 2))

# leg <tag> <filter> [env]: three captures at $WORK/<tag>.<VBL>-vk.png, the log beside them.
leg() {
    local tag="$1" filter="$2" md="$WORK/mods-$1"
    shift 2
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-fog "$md/mat-fx-fog"
    rm -rf "${md:?}/mat-fx-fog/.build"
    sed -i "s/^channel = .*/&\nlevel   = $LEVEL_ID/" "$md/mat-fx-fog/mod.toml"
    echo mat-fx-fog > "$md/enabled.txt"
    rm -f "$WORK/$tag".*-vk.png "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=("$@")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag.$LAST-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$filter" \
        --skip-to-level "$LEVEL" --lod extended --render-paths moby --screenshot-native-only \
        --screenshot-on-frame "200,$FRAME,$LAST" \
        --screenshot-output "$WORK/$tag.{n}.png" --frame-limit $((LAST + 10)) ||
        { echo "[filter-flip] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; }
}
leg near nearest
leg on bilinear
leg flip nearest OPENPETE_FILTER_FLIP_PLANT=1
[ "$fail" = 0 ] || exit 1

plant="$(grep -a '^filter-flip-plant: ' "$WORK/flip.log")"
case "$plant" in
    *"step=3 made="[1-9]*) ;;
    *) echo "[filter-flip] FAIL: VACUOUS: no material pipeline was asked for in the off moment (${plant:-no plant line})"; fail=1 ;;
esac
python3 - "$WORK" "$LAST" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w, f = sys.argv[1:3]
near, on, flip = (np.asarray(Image.open(f"{w}/{t}.{f}-vk.png").convert("RGB")).astype(int) for t in ("near", "on", "flip"))
d = lambda a, b: np.abs(a - b).max(axis=2) > 0
eng, bad = d(near, on), d(flip, on)
print(f"[filter-flip]   filter off against on: {int(eng.sum())} px differ (engagement, at least 500); "
      f"flip against on: {int(bad.sum())}, of them {int((bad & ~d(flip, near)).sum())} as with the filter off")
if eng.sum() < 500:
    print("[filter-flip] FAIL: VACUOUS: the filter reached too few pixels"); sys.exit(1)
sys.exit(1 if bad.any() else 0)
PY
[ "$fail" = 0 ] && echo "[filter-flip] $GAME PASS" || echo "[filter-flip] $GAME FAIL"
exit "$fail"
