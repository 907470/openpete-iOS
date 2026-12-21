#!/usr/bin/env bash
# capture.sh <game> <outdir> <tag> <keys> <variant> <pinset A|B> [-- extra run args...]
# One headless run of the build in TF_BUILD_DIR (lib.sh) with
# OPENPETE_TEXFILTER=<variant>, a native screenshot <outdir>/<tag>-<key>-vk.png
# at each listed feed key (the attract demo unless the extra args pick a
# level or pose).
#   variant   OPENPETE_TEXFILTER value (0 = nearest; README lists the values);
#             u = the untextured mask capture (OPENPETE_TEXFILTER=0, --notex 1).
#   SCALE     capture extent multiplier OPENPETE_SHOT_SCALE (default 2:
#             1280x896; 1: 640x448).
#   CACHE     1 (default) sets OPENPETE_TERRAIN_CACHE_FORCE=1, which brings the
#             terrain cache up on llvmpipe (otherwise all terrain draws through
#             the CPU walk); 0 leaves the renderer's default.
#   STATE_IN  load this savestate at feed key STATE_LOAD_AT (default 2): the
#             fiber has to be parked at the state's site, which on Spyro 1
#             holds only once the game loop runs.
#   STATE_OUT, STATE_AT  save a savestate once the feed key reaches STATE_AT.
#   CAP_KEY=tick  keys are canonical ticks; CAP_LIMIT (feed key) ends the run.
#   CARD_DIR  a fixed card directory, so a state that holds a card loads in a
#             later run (the state names the card by path); CARD_SEED, when
#             it holds files, is copied over CARD_DIR before the run.
#   OPENPETE_TF_DUMP, OPENPETE_TF_DUMP_KEYS  passed to the run when set (the
#             moby triangle dump calib.py reads).
# Pins: --no-config and --headless (pg_capture), --vibration 0,
# --texture-mapping perspective, --vertex-precision subpixel, --dither 0,
# --raster-quantize 0, --ssaa 1; set A --lod original --fog original, set B
# --lod extended --fog per-pixel. Outputs (shots, the log, STATE_OUT) are
# removed before the run; every shot and STATE_OUT are asserted after it, and
# a STATE_IN run must log "savestate: loaded". Exit 0 only when the run
# exited 0 and nothing is missing.
set -u
GAME="${1:?game}"; OUT="${2:?outdir}"; TAG="${3:?tag}"; KEYS="${4:?keys}"
VAR="${5:?variant}"; PIN="${6:?pinset}"; shift 6
[[ "${1:-}" == "--" ]] && shift
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
case "$PIN" in
    A) pin=(--lod original --fog original) ;;
    B) pin=(--lod extended --fog per-pixel) ;;
    *) echo "capture: pin set A or B" >&2; exit 64 ;;
esac
extra=()
tf="$VAR"
if [[ "$VAR" == u ]]; then tf=0; extra+=(--notex 1); fi
cd "$TF_REPO" || exit 1
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
PG_BUILD_DIR="$TF_BUILD_DIR"
pg_resolve "$GAME" || exit 1
mkdir -p "$OUT"
for k in ${KEYS//,/ }; do rm -f "${OUT:?}/${TAG:?}-${k}-vk.png"; done
rm -f "${OUT:?}/${TAG:?}.log"
last="${KEYS##*,}"
keyflag=--screenshot-on-frame; limit="$((last + 2))"
if [[ "${CAP_KEY:-}" == tick ]]; then keyflag=--screenshot-on-tick; limit="${CAP_LIMIT:?}"; fi
if [[ -n "${STATE_IN:-}" ]]; then
    [[ -s "$STATE_IN" ]] || { echo "capture: no state $STATE_IN" >&2; exit 1; }
    extra+=(--state-load-on-frame "${STATE_LOAD_AT:-2}" --state-load-input "$STATE_IN")
fi
if [[ -n "${STATE_OUT:-}" ]]; then
    rm -f "${STATE_OUT:?}"
    extra+=(--state-save-on-frame "${STATE_AT:?}" --state-save-output "$STATE_OUT")
    (( limit < STATE_AT + 2 )) && limit=$((STATE_AT + 2))
fi
PG_CAPTURE_ENV=("OPENPETE_TEXFILTER=$tf" "OPENPETE_SHOT_SCALE=${SCALE:-2}")
[[ "${CACHE:-1}" == 1 ]] && PG_CAPTURE_ENV+=(OPENPETE_TERRAIN_CACHE_FORCE=1)
[[ -n "${OPENPETE_TF_DUMP:-}" ]] && PG_CAPTURE_ENV+=("OPENPETE_TF_DUMP=$OPENPETE_TF_DUMP")
[[ -n "${OPENPETE_TF_DUMP_KEYS:-}" ]] && PG_CAPTURE_ENV+=("OPENPETE_TF_DUMP_KEYS=$OPENPETE_TF_DUMP_KEYS")
if [[ -n "${CARD_DIR:-}" ]]; then
    mkdir -p "$CARD_DIR"
    if [[ -n "${CARD_SEED:-}" && -d "$CARD_SEED" ]] && compgen -G "$CARD_SEED/*" >/dev/null; then
        cp -f "$CARD_SEED"/* "$CARD_DIR"/ || exit 1
    fi
    PG_CAPTURE_ENV+=("OPENPETE_CARD_DIR=$CARD_DIR")
fi
PG_CAPTURE_TIMEOUT=3600
pg_capture "$OUT/$TAG.log" "" -- --renderer vk --screenshot-native-only \
    --vibration 0 --texture-mapping perspective --vertex-precision subpixel \
    --dither 0 --raster-quantize 0 --ssaa 1 "${pin[@]}" \
    "$keyflag" "$KEYS" --screenshot-output "$OUT/${TAG}-{n}.png" \
    --frame-limit "$limit" "${extra[@]}" "$@"
rc=$?
n=0; miss=0
for k in ${KEYS//,/ }; do
    if [[ -s "$OUT/${TAG}-${k}-vk.png" ]]; then n=$((n + 1)); else miss=$((miss + 1)); fi
done
st=ok
if [[ -n "${STATE_OUT:-}" && ! -s "$STATE_OUT" ]]; then st=missing; miss=$((miss + 1)); fi
if [[ -n "${STATE_IN:-}" ]] && ! grep -q "savestate: loaded" "$OUT/$TAG.log"; then st=not-loaded; miss=$((miss + 1)); fi
echo "capture $GAME $TAG var=$VAR pin=$PIN scale=${SCALE:-2} cache=${CACHE:-1}: rc=$rc shots=$n missing=$miss state=$st"
[[ $rc -eq 0 && $miss -eq 0 ]]
