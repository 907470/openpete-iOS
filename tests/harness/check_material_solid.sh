#!/usr/bin/env bash
# A material that paints one colour over transparent texels draws the same
# with the texture filter on as off.
#
# op_material() runs once per filter tap and the engine blends the results, so
# a transparent texel fades a face only when the material leaves it open. An
# engine that took the fade from the texture instead would darken a painted
# face along every border between solid and transparent texels.
#
# mods/mat-fx-solid paints every channel, so that little art is left in the
# picture that the filter could change by itself. Its colour depends on the
# depth: one colour everywhere, averaged with itself, would hide the coverage
# of a (B+F)/2 face. Four cases, all on Spyro 2:
#   terrain-add  winter_tundra at its waterfall: additive terrain with holes,
#                where an engine that scales a painted colour by the texture's
#                coverage fails on tens of thousands of pixels
#   terrain-avg  the same view, every tile set to (B+F)/2 by
#                mods/terrain-texture-probe (reblend = 0)
#   model-add    the attract demo at VBL 4040: additive bubbles with holes
#   model-avg    the same VBL, see-through model faces set to (B+F)/2 by
#                mods/model-texture-probe (reblend = 0)
# and four legs a case: solid (transparent texels painted) and holes (left
# open on the case's own channel, terrain or moby, painted on every other),
# each under --texture-filter nearest and bilinear.
# Pass: solid bilinear equals solid nearest at every pixel of the picture; a
# surface that lost the material shows its art, which the filter changes.
# Engagement: holes bilinear differs from holes nearest on at least MINHOLES
# pixels, where the filter reads solid and transparent texels of that channel
# together; the case's own module compiled (solid.frag for terrain, its
# filtered twin for models, never the shadow's), and a pipeline of the case's
# surface and blend mode was made with it under the filter; the probe logged
# the blend mode it set.
#
# Usage: tests/harness/check_material_solid.sh [--game spyro-2] [--case NAME] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" CASES=(terrain-add terrain-avg model-add model-avg) ARGS=(--game spyro-2)
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --case) CASES=("$2"); shift 2 ;;
        --game) ARGS=(--game "$2"); shift 2 ;;
        *) echo "usage: $0 [--game spyro-2] [--case NAME] [--out DIR]"; exit 64 ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]}")" || exit 64
[ "$GAME" = spyro-2 ] || { echo "[matsolid] SKIP: no view for $GAME"; exit 64; }
pg_resolve "$GAME"
[ -x "$PG_BIN" ] || { echo "[matsolid] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[matsolid] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[matsolid] SKIP: PIL or numpy unavailable"; exit 64; }

MINHOLES="${MINHOLES:-500}"
WORK="${OUT:-${TMPDIR:-/tmp}/openpete-matsolid.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# drawn <case>: the log lines that show the case's surface drawn by the filtered material, one pattern a line:
# its module, then a pipeline by its site, filter word (constant 10) and blend mode.
drawn() {
    case "$1" in
        terrain-*) echo 'mat-fx-solid: .*shaders/solid\.frag\.terrain compiled' ;;
        model-*)   echo 'mat-fx-solid: .*shaders/solid\.frag\.filt compiled' ;;
    esac
    case "$1" in
        terrain-add) echo 'site=terrain_material .* fs=\(words\)/.* fs\.spec=([0-9:]*,)*10:2 .*blend=2/' ;;
        terrain-avg) echo 'site=terrain_material .* fs=\(words\)/.* fs\.spec=([0-9:]*,)*10:2 .*blend=1/' ;;
        model-add)   echo 'site=mod_material .* fs=\(words\)/.* fs\.spec=([0-9:]*,)*10:519 .*blend=2/' ;;
        model-avg)   echo 'site=mod_material .* fs=\(words\)/.* fs\.spec=([0-9:]*,)*10:263 .*blend=1/' ;;
    esac
}

# leg <case> <solid|holes> <filter>: one capture at $WORK/<case>-<look>-<filter>-vk.png, its log beside it.
leg() {
    local tag="$1-$2-$3" md probe="" frame channel=moby line
    local -a view mods=(mat-fx-solid)
    case "$1" in
        terrain-*) channel=terrain frame=2473 view=(--skip-to-level winter_tundra
                       --freecam-pose "pos=(62567, 63592, 27636) yaw=756 pitch=97") ;;
        model-*)   frame=4040 view=() ;;
        *) echo "[matsolid] SKIP: no case $1"; exit 64 ;;
    esac
    case "$1" in
        terrain-avg) probe=terrain-texture-probe ;;
        model-avg)   probe=model-texture-probe ;;
    esac
    [ -n "$probe" ] && mods+=("$probe")
    md="$WORK/mods-$tag"
    rm -rf "${md:?}"
    mkdir -p "$md"
    for m in "${mods[@]}"; do
        cp -r "mods/$m" "$md/$m"
        rm -rf "${md:?}/${m:?}/.build"
        echo "$m" >> "$md/enabled.txt"
    done
    [ "$2" = holes ] && sed -i "/^channel = \"$channel\"/,/^params/s/^\(params .*\), 0\.0\]/\1, 1.0]/" "$md/mat-fx-solid/mod.toml"
    [ -n "$probe" ] && printf 'reblend = 0\nregister = false\n' > "$md/$probe/config.toml"
    rm -f "$WORK/$tag-vk.png" "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$3" \
        "${view[@]}" --screenshot-native-only --screenshot-on-frame "$frame" \
        --screenshot-output "$WORK/$tag.png" --frame-limit $((frame + 10)) \
        || { echo "[matsolid] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return; }
    if [ -n "$probe" ] && ! grep -q "$probe: [1-9][0-9]* .* take blend mode 0" "$WORK/$tag.log"; then
        echo "[matsolid] FAIL: $tag: $probe set no blend mode"; fail=1
    fi
    [ "$3" = bilinear ] || return
    while read -r line; do
        grep -qaE "$line" "$WORK/$tag.log" && continue
        echo "[matsolid] FAIL: $tag: the filtered material did not draw the case's surface: no line $line"; fail=1
    done < <(drawn "$1")
}

for c in "${CASES[@]}"; do
    for look in solid holes; do
        for f in nearest bilinear; do leg "$c" "$look" "$f"; done
    done
done
[ "$fail" = 0 ] || exit 1

python3 - "$WORK" "$MINHOLES" "${CASES[@]}" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w, least, bad = sys.argv[1], int(sys.argv[2]), False
im = lambda t: np.asarray(Image.open(f"{w}/{t}-vk.png").convert("RGB")).astype(int)
for c in sys.argv[3:]:
    d = {k: np.abs(im(f"{c}-{k}-bilinear") - im(f"{c}-{k}-nearest")).max(axis=2) for k in ("solid", "holes")}
    n, eng = int((d["solid"] > 0).sum()), int((d["holes"] > 0).sum())
    print(f"[matsolid]   {c}: painted over the holes, filter on against off: {n} px differ, max {d['solid'].max()}; "
          f"holes left open: {eng} px (engagement, at least {least})")
    if n:
        print(f"[matsolid] FAIL: {c}: the filter changes what the material painted, or art shows that it did not paint"); bad = True
    if eng < least:
        print(f"[matsolid] FAIL: {c}: VACUOUS: the filter read too few solid and transparent texels together"); bad = True
sys.exit(1 if bad else 0)
PY
[ "$fail" = 0 ] && echo "[matsolid] $GAME PASS" || echo "[matsolid] $GAME FAIL"
exit "$fail"
