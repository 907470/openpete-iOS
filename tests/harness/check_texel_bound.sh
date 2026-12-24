#!/usr/bin/env bash
# The texel bound of model faces under --texture-filter bilinear, read off the
# picture: no filter tap shows a texel that is not the face's own art.
#
# A bilinear tap at the edge of a face's art lies on whatever texture memory
# holds beside it. The bound (core/rhi/shaders/psx_filter_scene.glsl
# op_sf_counts) gives such a tap no weight. check_material_fog.sh cannot see it
# missing: the engine's own shading and a material share it.
#
# Only see-through mobys are compared: tools/texfilter/scene_identity.py computes
# what their filtered pixels must be from the triangles drawn, their bound words
# and the texture memory, and compares the picture. Opaque mobys take their
# weights from the same function but are not compared, since the picture behind
# them cannot be had: a fault that reaches opaque faces alone passes here.
# Spyro 3's attract demo at VBL 5074, where the bound matters at 133 pixels.
# Legs:
#   bound   --texture-filter bilinear, with the triangles and the texture memory
#           of the VBL it shows
#   behind  OPENPETE_TEXFILTER=3sb, blended faces left out; the flag, typed,
#           would win over the variable, so this leg and the next two go without
#   hard    3su, blended faces at nearest coverage, which proves the
#           computation before bound is judged
#   free    3sf, the filter without the bound: the control
# Pass: no compared pixel of bound is over 2 of 255 off. Engagement, without
# which the run fails: at least MINPART (300) compared pixels whose taps are
# partly transparent; at least MINFREE (100) pixels where the computation with
# the bound and the one without it differ, and free misses at every one.
#
# Usage: tests/harness/check_texel_bound.sh [--game spyro-3] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" ARGS=(--game spyro-3)
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --game) ARGS=(--game "$2"); shift 2 ;;
        *) echo "usage: $0 [--game spyro-3] [--out DIR]"; exit 64 ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]}")" || exit 64
[ "$GAME" = spyro-3 ] || { echo "[texbound] SKIP: no view for $GAME"; exit 64; }
pg_resolve "$GAME"
[ -x "$PG_BIN" ] || { echo "[texbound] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[texbound] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[texbound] SKIP: PIL or numpy unavailable"; exit 64; }

MINPART="${MINPART:-300}" MINFREE="${MINFREE:-100}"
VBL=5074 KEY=5075          # the picture's VBL and the feed key its triangles carry
WORK="${OUT:-${TMPDIR:-/tmp}/openpete-texbound.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
rm -rf "${WORK:?}/tri" "${WORK:?}/mods"
rm -f "$WORK/vram.bin"
mkdir -p "$WORK/tri" "$WORK/mods"
: > "$WORK/mods/enabled.txt"
fail=0

# leg <tag> <bilinear or a form of OPENPETE_TEXFILTER> [KEY=VALUE...]: one capture at $WORK/<tag>-vk.png, its log beside it.
leg() {
    local tag="$1" form="$2" filter=(); shift 2
    if [ "$form" = bilinear ]; then filter=(--texture-filter bilinear); else set -- "OPENPETE_TEXFILTER=$form" "$@"; fi
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}" "$@")
    local PG_CAPTURE_TIMEOUT=1800
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --renderer vk --aspect 4:3 --lod original --mute 1 --vibration 0 --no-card \
        --mods-dir "$WORK/mods" "${filter[@]}" \
        --screenshot-native-only --screenshot-on-frame "$VBL" \
        --screenshot-output "$WORK/$tag.png" --frame-limit $((VBL + 10)) \
        || { echo "[texbound] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return; }
    [ "$form" = bilinear ] || grep -q "texture filter: $form (" "$WORK/$tag.log" ||
        { echo "[texbound] FAIL: $tag: the run did not take the form $form"; fail=1; }
}
leg bound bilinear "OPENPETE_TF_DUMP=$WORK/tri" "OPENPETE_TF_DUMP_KEYS=$KEY" "OPENPETE_VRAM_DUMP=$WORK/vram.bin"
leg behind 3sb
leg hard 3su
leg free 3sf
[ "$fail" = 0 ] || exit 1

if [ ! -s "$WORK/tri/tf-$KEY.tsv" ] || [ ! -s "$WORK/vram.bin" ]; then
    echo "[texbound] FAIL: the run wrote no triangles or no texture memory"; exit 1
fi
# judge <picture> [option...]: scene_identity.py on one leg, its lines indented.
judge() {
    local picture="$1" rc; shift
    python3 -B tools/texfilter/scene_identity.py "$WORK/tri/tf-$KEY.tsv" "$WORK/vram.bin" "$WORK/behind-vk.png" \
        "$WORK/hard-vk.png" "$WORK/$picture-vk.png" --cls moby --layers 8 --min "$MINPART" "$@" > "$WORK/judge-$picture.txt" 2>&1
    rc=$?
    grep -E "all:|partly covered:|control|nothing" "$WORK/judge-$picture.txt" | sed "s/^ */[texbound]   $picture: /"
    return $rc
}
judge bound || { echo "[texbound] FAIL: the filtered mobys are not what their own art gives"; fail=1; }
judge free --control free || { echo "[texbound] FAIL: VACUOUS: the picture without the bound passes"; fail=1; }
seen="$(grep -oE 'misses [0-9]+' "$WORK/judge-free.txt" | cut -d' ' -f2)"
[ "${seen:-0}" -ge "$MINFREE" ] || { echo "[texbound] FAIL: VACUOUS: the bound matters at ${seen:-0} pixels, at least $MINFREE asked"; fail=1; }
[ "$fail" = 0 ] && echo "[texbound] $GAME PASS" || echo "[texbound] $GAME FAIL"
exit "$fail"
