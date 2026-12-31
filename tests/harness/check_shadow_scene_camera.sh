#!/usr/bin/env bash
# check_shadow_scene_camera.sh - a shadow is drawn with the camera of its own scene.
#
# The shadow decals recover each ground pixel's world position from the depth
# pre-pass with the camera the scene was projected with. A present may compose
# a scene other than the one fed last: a delayed present composes the history.
# With the camera of the newest scene instead of its own, the shadow is
# recovered beside its place wherever the camera moves between the two.
#
# Rows: games/<slug>/corpus/shadow-scene-camera-corpus.manifest
#   <bk2> | <tick VBLs, comma separated>
# Four runs per row: live at every VBL - 2, and OPENPETE_NATIVE_SCENE_DELAY=1 at
# every VBL, which composes the scene of the tick before; each with the
# player's shadow and without it.
#
# PASS: at every VBL the delayed picture equals the live one two VBLs earlier.
# VACUOUS (exit 1): at some VBL the pictures without the shadow differ, the
# shadow changes fewer than MINPX pixels, or the camera stands still (the live
# pictures without the shadow are alike at VBL - 2 and VBL).
#
# Verdict line per VBL:
#   [shadow-scene-camera] game=<g> bk2=<b> vbl=<n> shadow_px=<n> off_px=<n> max=<n>
#
# Usage: tests/harness/check_shadow_scene_camera.sh [--game SLUG] [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL or VACUOUS, 64 SKIP (binary, disc, movie, PIL or numpy missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

pg_only "--game: --game= --build-dir=" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
T=shadow-scene-camera
MANIFEST="$(pg_corpus_manifest "$GAME" $T-corpus.manifest)"
pg_manifest "$MANIFEST" line
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] || { echo "$T: SKIP (binary or disc missing)"; exit 64; }
python3 -c 'import PIL, numpy' 2>/dev/null || { echo "$T: SKIP (no PIL or numpy)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/$T/$GAME"
mkdir -p "$OUT"

# leg DIR MOVIE VBLS DELAY SHADOW: one run, its pictures under DIR.
leg() {
    local dir="$1" last="${3##*,}"
    mkdir -p "$dir"
    find "${dir:?}" -maxdepth 1 -name '*.png' -delete
    PG_CAPTURE_ENV=(OPENPETE_NATIVE_SCENE_DELAY="$4" OPENPETE_SHADOW_PLAYER="$5")
    PG_CAPTURE_TIMEOUT=600
    pg_capture "$dir.log" "$dir/$last-vk.png" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --bk2 "$2" \
        --screenshot-native-only --screenshot-on-frame "$3" \
        --screenshot-output "$dir/{n}.png" --frame-limit $((last + 4))
}

fail=0 rows=0
while IFS= read -r line; do
    line="${line%%#*}"
    [[ -n "${line// /}" ]] || continue
    IFS='|' read -r bk2 vbls <<<"$line"
    bk2="${bk2// /}"; vbls="${vbls// /}"
    movie="$PG_BK2_DIR/$bk2"
    [[ -f "$movie" ]] || { echo "$T: SKIP ($movie missing)"; exit 64; }
    rows=$((rows + 1)) both="" rc=0
    for v in ${vbls//,/ }; do both+="${both:+,}$((v - 2)),$v"; done
    row="$OUT/${bk2%.bk2}"
    for shadow in 1 0; do
        leg "$row-live-s$shadow" "$movie" "$both" 0 "$shadow" </dev/null || rc=$?
        leg "$row-delayed-s$shadow" "$movie" "$vbls" 1 "$shadow" </dev/null || rc=$?
    done
    if (( rc )); then
        echo "$T: FAIL (row $bk2: capture incomplete, rc=$rc; see $OUT)"; fail=1; continue
    fi
    python3 - "$row" "$GAME" "$bk2" "$vbls" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
row, game, bk2, vbls = sys.argv[1:5]
MINPX = 100


def shot(leg, shadow, vbl):
    return np.asarray(Image.open(f"{row}-{leg}-s{shadow}/{vbl}-vk.png").convert("RGB")).astype(int)


def differ(a, b):
    d = np.abs(a - b).max(axis=2)
    return int((d > 0).sum()), int(d.max())


bad = False
for v in map(int, vbls.split(",")):
    live, bare = shot("live", 1, v - 2), shot("live", 0, v - 2)
    shadow = differ(live, bare)[0]
    off, most = differ(shot("delayed", 1, v), live)
    why = []
    if differ(shot("delayed", 0, v), bare)[0]:
        why.append("the scenes differ without the shadow")
    if shadow < MINPX:
        why.append(f"the shadow covers fewer than {MINPX} px")
    if not differ(shot("live", 0, v), bare)[0]:
        why.append("the camera stands still")
    verdict = "VACUOUS (" + "; ".join(why) + ")" if why else "FAIL" if off else "PASS"
    bad |= verdict != "PASS"
    print(f"[shadow-scene-camera] game={game} bk2={bk2} vbl={v} shadow_px={shadow} "
          f"off_px={off} max={most} verdict={verdict}")
sys.exit(bad)
PY
done <"$MANIFEST"
if (( rows == 0 )); then echo "$T: FAIL ($MANIFEST has no rows)"; exit 1; fi
exit $fail
