#!/usr/bin/env bash
# views.sh <linux|windows> <pin A|B> <view> <variant>...: fixed views, one
# run per texel filter, through capture.sh (linux: llvmpipe, terrain cache
# forced, 1280x896) or win_shot.sh (windows: the staged exe, 2560x1440).
# KEYS overrides a view's keys.
#   view  game     tag prefix  keys                     run args
#   s2    spyro-2  -           2473                     Winter Tundra freecam pose
#   s2a   spyro-2  a-          21920                    attract demo
#   s1    spyro-1  -           13178,14638              attract demo
#   s3    spyro-3  -           3360,5280,28800,44000    attract demo
#   s1w   spyro-1  -           2735                     attract demo
#   s3w   spyro-3  -           13600                    attract demo
# Captures: linux $TF_OUT/views/linux-<pin>/<game>/<prefix>v<variant>-<key>-vk.png;
# windows $TF_OUT/views/windows-<pin>/<game>/<prefix>v<variant>-<key>-{vk,base}.png
# with the leg's .out, .log and .verdict. A windows run whose .verdict exists
# is skipped (delete the verdict to rerun); a linux run always reruns.
# Stops at the first failed run.
set -u
PLAT="${1:?linux|windows}"; PIN="${2:?pin}"; VIEW="${3:?view}"; shift 3
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
POSE="pos=(62567, 63592, 27636) yaw=756 pitch=97"
pre=""; args=(); secs=900
case "$VIEW" in
    s2)  game=spyro-2; keys=2473; args=(--skip-to-level winter_tundra --freecam-pose "$POSE") ;;
    s2a) game=spyro-2; keys=21920; pre=a- ;;
    s1)  game=spyro-1; keys=13178,14638 ;;
    s3)  game=spyro-3; keys=3360,5280,28800,44000; secs=1500 ;;
    s1w) game=spyro-1; keys=2735 ;;
    s3w) game=spyro-3; keys=13600; secs=1500 ;;
    *) echo "views: no view $VIEW" >&2; exit 64 ;;
esac
keys="${KEYS:-$keys}"
for v in "$@"; do
    tag="${pre}v$v"
    case "$PLAT" in
        linux)
            bash "$TF_DIR/capture.sh" "$game" "$TF_OUT/views/linux-$PIN/$game" "$tag" "$keys" "$v" "$PIN" -- \
                "${args[@]}" || exit 1 ;;
        windows)
            if [[ -e "$TF_OUT/views/windows-$PIN/$game/$tag.verdict" ]]; then echo "skip $game $tag"; continue; fi
            SECS="$secs" bash "$TF_DIR/win_shot.sh" "$game" "$tag" "$v" "$PIN" "$keys" -- \
                "${args[@]}" || exit 1 ;;
        *) echo "views: linux or windows" >&2; exit 64 ;;
    esac
done
