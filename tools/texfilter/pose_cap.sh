#!/usr/bin/env bash
# pose_cap.sh BINDIR DEST TAG [VIEW...] - fixed views at pin sets A and B,
# llvmpipe, terrain cache forced, headless, under nice -n 10, one game
# process at a time inside the flock CAP_LOCK names (default
# $TF_OUT/game.lock), each launch only once `free -g` shows at least 5 GB available.
#   view  game     keys
#   s2    spyro-2  2473 (Winter Tundra freecam pose)
#   s2a   spyro-2  21920
#   s1    spyro-1  13178,14638
#   s3    spyro-3  3360,5280,28800,44000
#   p1-p10 freecam poses (pose_view below): p1-p3 Spyro 1, p4-p7 Spyro 2,
#         p8-p10 Spyro 3; c1-c3 near-ground poses (cell records); each key is
#         distinct so shots do not collide.
# Default views: s2 s2a s1. CAP_ENV holds extra VAR=VAL words added to every
# run (OPENPETE_TEXFILTER stays unset unless given); CAP_ARGS extra run
# arguments. PINS (default "A B").
# Shots: DEST/<pin>/<TAG>-<key>-vk.png, logs DEST/<pin>/<TAG>-<view>.log;
# written first under $TF_OUT/capw/<TAG> (a sandboxed run refuses an output
# inside the real data directory) and copied to DEST at the end.
# The outputs of the selected views are removed before the run and asserted
# after; every log must report tercache bakes > 0. The closing line (missing
# shots, logs without bakes) is appended to DEST/<TAG>.summary.
set -u
BINDIR="$1"; DEST="$2"; TAG="$3"; shift 3
VIEWSEL=("$@"); [[ ${#VIEWSEL[@]} -eq 0 ]] && VIEWSEL=(s2 s2a s1)
read -ra EXTRA <<<"${CAP_ENV:-}"
read -ra XARGS <<<"${CAP_ARGS:-}"   # extra run arguments (e.g. --render-paths terrain)
PINSEL=(${PINS:-A B})
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
cd "$TF_REPO" || exit 1
OUT="$TF_OUT/capw/$TAG"
mkdir -p "$TF_OUT"
LOCK="${CAP_LOCK:-$TF_OUT/game.lock}"   # one process per lock
source scripts/lib/swrender.sh
sw_render_env
declare -A DISC=([spyro-1]=games/spyro-1/spyro-1/build/SCUS-94228.cue
                 [spyro-2]=games/spyro-2/spyro-2/build/SCUS-94425.cue
                 [spyro-3]=games/spyro-3/spyro-3/build/SCUS-94467.cue)
declare -A VGAME=([s2]=spyro-2 [s2a]=spyro-2 [s1]=spyro-1 [s3]=spyro-3)
declare -A VKEYS=([s2]=2473 [s2a]=21920 [s1]=13178,14638 [s3]=3360,5280,28800,44000)
POSE="pos=(62567, 63592, 27636) yaw=756 pitch=97"
# Freecam pose views, one shot each at the
# key given; the shot is named by the view (<TAG>-<view number>0000<key>).
declare -A PLEVEL PPOSE
pose_view() { VGAME[$1]=$2; PLEVEL[$1]=$3; PPOSE[$1]=$4; VKEYS[$1]=$5; }
pose_view p1 spyro-1 beast_makers "pos=(148149, 179144, 19417) yaw=2326 pitch=105" 1900
pose_view p2 spyro-1 misty_bog "pos=(75971, 146432, 15000) yaw=3072 pitch=120" 1901
pose_view p3 spyro-1 toasty "pos=(92116, 101099, 17370) yaw=6207 pitch=111" 1902
pose_view p4 spyro-2 winter_tundra "pos=(51217, 30497, 40037) yaw=752 pitch=160" 2470
pose_view p5 spyro-2 sunny_beach "pos=(30097, 21908, 44979) yaw=523 pitch=226" 2471
pose_view p6 spyro-2 metropolis "pos=(115904, 59478, 40916) yaw=1696 pitch=160" 2472
pose_view p7 spyro-2 winter_tundra "pos=(62567, 63592, 27636) yaw=756 pitch=97" 2474
pose_view p8 spyro-3 sunrise_spring "pos=(26088, 46942, 20298) yaw=1150 pitch=-84" 2475
pose_view p9 spyro-3 spooky_swamp "pos=(35818, 17779, 16172) yaw=1021 pitch=297" 2476
pose_view p10 spyro-3 lost_fleet:1 "pos=(21472, 54568, 36864) yaw=123 pitch=179 roll=-1" 2477
# Near-ground poses that draw the cell records: c1, c2 Spyro 1 4x4 cells
# (freecam-corpus rows "2x2/4x4 tier switch" and "4x4 near-cell floor"),
# c3 Spyro 3 split-triangle records.
pose_view c1 spyro-1 artisans "pos=(84319, 31822, 11248) yaw=-3051 pitch=992" 1903
pose_view c2 spyro-1 artisans "pos=(85572, 29197, 10208) yaw=2061 pitch=446" 1904
pose_view c3 spyro-3 sunrise_spring "pos=(45559, 29220, 16378) yaw=1474 pitch=379" 2478
for pin in "${PINSEL[@]}"; do
  mkdir -p "$OUT/$pin"
  for view in "${VIEWSEL[@]}"; do
    for k in ${VKEYS[$view]//,/ }; do rm -f "${OUT:?}/$pin/${TAG:?}-$k-vk.png" "${DEST:?}/$pin/${TAG:?}-$k-vk.png"; done
    rm -f "${OUT:?}/$pin/${TAG:?}-$view.log" "${DEST:?}/$pin/${TAG:?}-$view.log"
  done
  rm -f "${OUT:?}/$pin/${TAG:?}-rc.log" "${DEST:?}/$pin/${TAG:?}-rc.log"
done
mem_wait() {  # until at least 5 GB available
  while :; do
    local av; av=$(free -g | awk '/^Mem:/ {print $7}')
    (( av >= 5 )) && return 0
    echo "mem_wait: available ${av} GB" >&2; sleep 120
  done
}
run_one() {  # pin view
  local pin="$1" view="$2" game="${VGAME[$2]}" keys="${VKEYS[$2]}"
  local pf=(--lod extended --fog per-pixel)
  [[ "$pin" == A ]] && pf=(--lod original --fog original)
  local extra=()
  [[ "$view" == s2 ]] && extra=(--skip-to-level winter_tundra --freecam-pose "$POSE")
  if [[ -n "${PLEVEL[$view]:-}" ]]; then
    local lv="${PLEVEL[$view]}"
    if [[ "$lv" == *:* ]]; then extra=(--skip-to-area "$lv"); else extra=(--skip-to-level "$lv"); fi
    extra+=(--freecam-pose "${PPOSE[$view]}")
  fi
  local last="${keys##*,}"
  local root; root="$(op_sandbox_run_root)" || return 1
  flock "$LOCK" bash -c 'av=$(free -g | awk "/^Mem:/ {print \$7}"); (( av >= 5 )) || exit 75; exec "$@"' _ \
    scripts/lib/mem_claim.sh env OPENPETE_SANDBOX="$root" OPENPETE_VIBRATION=0 OPENPETE_TERRAIN_CACHE_FORCE=1 \
    "${EXTRA[@]}" timeout -k 10 2400 nice -n 10 "$BINDIR/openpete" --game "$game" --headless \
    --no-config --disc "${DISC[$game]}" --disc-cache 0 --renderer vk --mute 1 --no-card \
    --vibration 0 --texture-mapping perspective --vertex-precision subpixel --dither 0 \
    --raster-quantize 0 --ssaa 1 "${pf[@]}" --screenshot-native-only \
    --screenshot-on-frame "$keys" --screenshot-output "$OUT/$pin/${TAG}-{n}.png" \
    --frame-limit "$((last + 2))" "${extra[@]}" "${XARGS[@]}" >"$OUT/$pin/${TAG}-$view.log" 2>&1
  local rc=$?
  echo "$pin $view rc=$rc" >>"$OUT/$pin/${TAG}-rc.log"
  rm -rf -- "${root:?}"
  return $rc
}
for pin in "${PINSEL[@]}"; do
  for view in "${VIEWSEL[@]}"; do
    for try in 1 2 3 4 5 6; do
      mem_wait
      run_one "$pin" "$view"; rc=$?
      [[ $rc -ne 75 ]] && break
      sleep 60
    done
  done
done
miss=0; nobake=0
for pin in "${PINSEL[@]}"; do
  for view in "${VIEWSEL[@]}"; do
    for k in ${VKEYS[$view]//,/ }; do [[ -s "$OUT/$pin/${TAG}-$k-vk.png" ]] || { echo "missing $pin $k"; miss=$((miss + 1)); }; done
    f="$OUT/$pin/${TAG}-$view.log"
    b=$(grep -o 'tercache: bakes=[0-9]*' "$f" | tail -1)
    echo "$pin $view ${b:-NO-TERCACHE-LINE}"
    [[ "${b#tercache: bakes=}" =~ ^[1-9] ]] || nobake=$((nobake + 1))
  done
done
echo "cap $TAG views=${VIEWSEL[*]} pins=${PINSEL[*]} env=${EXTRA[*]}: missing=$miss nobake=$nobake" | tee -a "$OUT/${TAG}.summary"
# Copy out this run's captures and logs only: OUT keeps earlier runs' views
# of the same tag, which a tally of DEST would otherwise read.
mkdir -p "$DEST"
cp -a "$OUT/${TAG}.summary" "$DEST/"
for pin in "${PINSEL[@]}"; do
  mkdir -p "$DEST/$pin"
  cp -a "$OUT/$pin/${TAG}-rc.log" "$DEST/$pin/"
  for view in "${VIEWSEL[@]}"; do
    for k in ${VKEYS[$view]//,/ }; do
      [[ -e "$OUT/$pin/${TAG}-$k-vk.png" ]] && cp -a "$OUT/$pin/${TAG}-$k-vk.png" "$DEST/$pin/"
    done
    [[ -e "$OUT/$pin/${TAG}-$view.log" ]] && cp -a "$OUT/$pin/${TAG}-$view.log" "$DEST/$pin/"
  done
done
[[ $miss -eq 0 && $nobake -eq 0 ]]
