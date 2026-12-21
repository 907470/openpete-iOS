#!/usr/bin/env bash
# win_shot.sh <game> <tag> <variant> <pin A|B> <keys> [-- extra exe args]
# One headless run of the Windows exe staged in TF_V/app (winlib.sh) on the
# Windows GPU through the leg runner TEXFILTER_WIN_LEG, inside a shared hold on the timing lock.
# OPENPETE_TEXFILTER=<variant> (0 = nearest); --resolution 2560x1440 headless
# capture, per feed key a native screenshot <out>/<tag>-<key>-vk.png (capture
# extent) and <tag>-<key>-base.png (the 2560x1440 base,
# OPENPETE_RENDER_RES_DUMP_BASE=1; --aspect ASPECT, default 16:9, so it is
# undistorted). <out> is $OUTROOT/<game>, OUTROOT defaulting to
# $TF_OUT/views/windows-<pin> (lib.sh). Pins: --no-config --vibration 0
# --texture-mapping perspective --vertex-precision subpixel --dither 0
# --raster-quantize 0 --ssaa 1; A --lod original --fog original, B --lod
# extended --fog per-pixel. No OPENPETE_TERRAIN_CACHE_FORCE: the cache comes
# up on its own on the GPU or the log says it did not. SECS bounds the leg
# (default 900 s).
# Outputs are removed before the run and asserted after it. Shots land in
# the sandbox root TF_V/sbx/shots and are moved to <out> with the leg's
# .out, .log and .verdict.
# sandbox-guard: OPENPETE_SANDBOX exported below as a Windows-local root
# input-lock-guard: windows exe launched with --input-lock (added by the leg runner)
# xvfb-guard: windows-only
set -u
GAME="${1:?game}"; TAG="${2:?tag}"; VAR="${3:?variant}"; PIN="${4:?pin}"; KEYS="${5:?keys}"; shift 5
[[ "${1:-}" == "--" ]] && shift
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
# shellcheck source=tools/texfilter/winlib.sh
source "$TF_DIR/winlib.sh"
tf_win_init || exit 1
disc="$(tf_win_disc "$GAME")" || exit 64
OUT="${OUTROOT:-$TF_OUT/views/windows-$PIN}/$GAME"
V="$TF_V"; VW="$TF_VW"
export OPENPETE_SANDBOX="$V/sbx"
export OPENPETE_VIBRATION=0
case "$PIN" in
    A) pin=(--lod original --fog original) ;;
    B) pin=(--lod extended --fog per-pixel) ;;
    *) echo "win_shot: pin A or B" >&2; exit 64 ;;
esac
mkdir -p "$OUT" "$V/sbx/shots" "$V/out"
for k in ${KEYS//,/ }; do
    rm -f "${OUT:?}/${TAG:?}-${k}-vk.png" "${V:?}/sbx/shots/${GAME:?}-${TAG:?}-${k}-vk.png" \
          "${OUT:?}/${TAG:?}-${k}-base.png" "${V:?}/sbx/shots/${GAME:?}-${TAG:?}-${k}-base.png"
done
rm -f "${V:?}/out/${GAME:?}-${TAG:?}".out "${V:?}/out/${GAME:?}-${TAG:?}".log "${V:?}/out/${GAME:?}-${TAG:?}".verdict
rm -f "${OUT:?}/${TAG:?}".out "${OUT:?}/${TAG:?}".log "${OUT:?}/${TAG:?}".verdict
last="${KEYS##*,}"
python3 "$TF_REPO/scripts/bench/timing_lock.py" shared --label texfilter-winshot -- \
  bash "$TF_WINLEG" --app "$V/app" --out "$V/out" --tag "$GAME-$TAG" --secs "${SECS:-900}" \
    --env "OPENPETE_TEXFILTER=$VAR" --env OPENPETE_RENDER_RES_DUMP_BASE=1 -- \
    --game "$GAME" --disc "$disc" --no-config --headless --mute 1 --renderer vk \
    --resolution 2560x1440 --aspect "${ASPECT:-16:9}" --screenshot-native-only \
    --texture-mapping perspective --vertex-precision subpixel --dither 0 --raster-quantize 0 --ssaa 1 \
    "${pin[@]}" --screenshot-on-frame "$KEYS" \
    --screenshot-output "$VW\\sbx\\shots\\$GAME-$TAG-{n}.png" --frame-limit "$((last + 2))" "$@"
rc=$?
n=0; miss=0
for k in ${KEYS//,/ }; do
    f="$V/sbx/shots/$GAME-$TAG-$k-vk.png"
    fb="$V/sbx/shots/$GAME-$TAG-$k-base.png"
    if [[ -s "$f" && -s "$fb" ]]; then mv "$f" "$OUT/$TAG-$k-vk.png"; mv "$fb" "$OUT/$TAG-$k-base.png"; n=$((n + 1)); else miss=$((miss + 1)); fi
done
for x in out log verdict; do [[ -e "$V/out/$GAME-$TAG.$x" ]] && mv "$V/out/$GAME-$TAG.$x" "$OUT/$TAG.$x"; done
sed -i 's/\r$//' "$OUT/$TAG.out" 2>/dev/null
echo "win_shot $GAME $TAG var=$VAR pin=$PIN: rc=$rc shots=$n missing=$miss"
[[ $rc -eq 0 && $miss -eq 0 ]]
