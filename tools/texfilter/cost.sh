#!/usr/bin/env bash
# cost.sh [--dry-run | --smoke]: the texel filter's fragment cost on the
# Windows GPU, one resumable windowed leg per pose, arm and repetition,
# through scripts/bench/preflight.py leg --class cost and the leg runner
# TEXFILTER_WIN_LEG (winlib.sh).
#
# Start it under the timing window:
#   python3 scripts/bench/timing_lock.py run --purpose texfilter-cost \
#       --hold-display -- bash tools/texfilter/cost.sh
#
# Exe: $TEXFILTER_WIN_BUILD, else this checkout's build/windows-mingw
# (openpete.exe and the DLLs), staged Windows-local in TF_V\app (winlib.sh); a leg refuses when the staged copy
# differs from the build tree: stage() compares once per invocation (a cmp over
# /mnt/c reads about 370 MB), and preflight --source-exe checks the exe per leg.
# Arms (TEXFILTER_ARMS, default "0 1t 3"): OPENPETE_TEXFILTER unset for arm 0
# (nearest), else set to the arm's name (README lists the names), forwarded
# by the leg runner's --env (WSLENV).
# Poses (pose_row): S2 skelos, S1 stone_hill top-down, S1 beast_makers fog,
# S1 misty_bog vista (minified terrain), S3 sunrise_spring top-down, S3 dino
# mines area 2; discs from tf_win_disc (winlib.sh).
# Flags: --window 2560x1440 --ssaa 1 (auto aspect, Hor+), --vsync 0
# --render-fps 10000, --no-config --mute 1, pins --texture-mapping
# perspective --vertex-precision subpixel --dither 0 --raster-quantize 0,
# --lod extended --fog per-pixel, --frame-limit FRAMES VBLs (default 3000,
# about 50 s), OPENPETE_GPU_TIMERS=1, a pace log; the leg runner adds
# --input-lock --vibration 0 --no-card --fullscreen 0 and
# OPENPETE_MSGBOX_SKIP=1. Sandbox: one Windows-local root TF_V\bsbx
# for every leg, so the pipeline cache stays warm after each arm's prime.
# Order: one unscored prime leg per arm at the first pose, then reps 1-3,
# each rep visiting every pose with the arm order rotated left by rep - 1.
# Legs with the default arms: 3 primes + 6 poses x 3 arms x 3 reps = 57.
# Resume: a leg whose <tag>.verdict exists in the results directory is
# skipped; a STOP file in its parent ends the run after the leg in flight. A
# preflight refusal on load or idle retries every 30 s, up to 40 times.
# Results: $TEXFILTER_BENCH, else ~/.local/share/openpete/bench/texfilter/res,
# <tag>.{pre,preflight,rec.json,out,log,verdict,oppl,perf.txt}; the STOP file
# and smoke/ sit in its parent. cost_table.py reads them.
# --dry-run prints each leg's command; --smoke runs each arm once headless
# (no window, no timing) at the first pose with a screenshot at VBL 2400 (in level) and reports the
# pixels differing from the nearest arm, so a constant that did not reach the
# exe fails before the window is taken.
# sandbox-guard: intentional OPENPETE_SANDBOX points into TF_V\bsbx (one Windows-local root for every leg)
# input-lock-guard: windows exe launched with --input-lock (added by the leg runner)
# xvfb-guard: windows-only
set -u
MODE="${1:-run}"
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
# shellcheck source=tools/texfilter/winlib.sh
source "$TF_DIR/winlib.sh"
tf_win_init || exit 1
WT=$TF_REPO
R=${TEXFILTER_BENCH:-${XDG_DATA_HOME:-$HOME/.local/share}/openpete/bench/texfilter/res}; B=$(dirname "$R")
W=$TF_WINLEG
V=$TF_V; VW=$TF_VW
SRC=${TEXFILTER_WIN_BUILD:-$WT/build/windows-mingw}
FRAMES=${FRAMES:-3000}; SECS=${SECS:-150}
# TEXFILTER_ARMS and TEXFILTER_REPS narrow the run (an A/B of two builds at
# one arm alternates invocations per repetition, each with its own
# TEXFILTER_WIN_ROOT, TEXFILTER_WIN_BUILD and TEXFILTER_BENCH).
read -r -a ARMS <<< "${TEXFILTER_ARMS:-0 1t 3}"
read -r -a REPS <<< "${TEXFILTER_REPS:-1 2 3}"
POSES=(skelos ctls1 bmfog mbvista ctls3 dm2)
# Every OPENPETE_* knob reaches the exe through the leg runner's --env; an inherited WSLENV list is cleared so no knob from the
# calling shell crosses into a leg.
export WSLENV=
# Silences the pad for every launch (the leg runner also passes --vibration 0).
export OPENPETE_VIBRATION=0
mkdir -p "$R" "$V/app" "$V/out" "$V/bsbx/pl"

# pose_row NAME: sets game, disc, lvl (array) and pose.
pose_row() {
    local d1 d2 d3
    d1="$(tf_win_disc spyro-1)"; d2="$(tf_win_disc spyro-2)"; d3="$(tf_win_disc spyro-3)"
    case $1 in
        skelos)  game=spyro-2; disc=$d2; lvl=(--skip-to-level skelos_badlands); pose="pos=(116034, 2704, 95746) yaw=1112 pitch=541";;
        ctls1)   game=spyro-1; disc=$d1; lvl=(--skip-to-level stone_hill);      pose="topdown";;
        bmfog)   game=spyro-1; disc=$d1; lvl=(--skip-to-level beast_makers);    pose="pos=(178888, 198598, 29311) yaw=2520 pitch=118";;
        mbvista) game=spyro-1; disc=$d1; lvl=(--skip-to-level misty_bog);       pose="pos=(75971, 146432, 15000) yaw=3072 pitch=120";;
        ctls3)   game=spyro-3; disc=$d3; lvl=(--skip-to-level sunrise_spring);  pose="topdown";;
        dm2)     game=spyro-3; disc=$d3; lvl=(--skip-to-area dino_mines:2);     pose="pos=(193476, 57000, 11500) yaw=1023 pitch=-1";;
        *) echo "texfilter-cost: no pose $1" >&2; exit 64;;
    esac
}

# stage: copy the build tree's exe and DLLs into the Windows-local app when they differ.
stage() {
    local m
    for m in openpete.exe spyro1-recomp.dll spyro2-recomp.dll spyro3-recomp.dll OpenAL32.dll; do
        [ -f "$SRC/$m" ] || { echo "texfilter-cost: no $SRC/$m"; exit 7; }
        cmp -s "$SRC/$m" "$V/app/$m" || cp "$SRC/$m" "$V/app/$m" || exit 7
    done
    echo "texfilter-cost: app exe sha $(sha256sum "$V/app/openpete.exe" | cut -c1-12), tree $(git -C "$WT" describe --always --dirty)"
}

# verify: refuse when the staged app differs from the build tree.
verify() {
    local m
    for m in openpete.exe spyro1-recomp.dll spyro2-recomp.dll spyro3-recomp.dll OpenAL32.dll; do
        cmp -s "$SRC/$m" "$V/app/$m" || { echo "texfilter-cost REFUSED: app/$m differs from the build tree"; exit 7; }
    done
}

# leg POSE ARM REP: one resumable windowed cost leg.
leg() {
    local p=$1 arm=$2 rep=$3 tag="$1-a$2-$3" m
    [ -e "$B/STOP" ] && { echo STOP; return 1; }
    [ -e "$R/$tag.verdict" ] && { echo "skip $tag"; return 0; }
    pose_row "$p"
    local envs=(--env OPENPETE_GPU_TIMERS=1 --env "OPENPETE_SANDBOX=$VW\\bsbx")
    [ "$arm" != 0 ] && envs+=(--env "OPENPETE_TEXFILTER=$arm")
    local run=(python3 "$WT/scripts/bench/preflight.py" leg --target windows --exe "$V/app/openpete.exe"
        --class cost --pixels 2560x1440 --source-exe "$SRC/openpete.exe" --accept windows-local
        --record "$R/$tag.rec.json" --log "$V/out/$tag.out" --expect-window 2560x1440 --
        bash "$W" --app "$V/app" --out "$V/out" --tag "$tag" --secs "$SECS" "${envs[@]}" --
        --game "$game" --no-config --mute 1 --disc "$disc" --renderer vk
        --window 2560x1440 --ssaa 1 --vsync 0 --render-fps 10000
        --texture-mapping perspective --vertex-precision subpixel --dither 0 --raster-quantize 0
        --lod extended --fog per-pixel "${lvl[@]}" --freecam-pose "$pose"
        --frame-limit "$FRAMES" --pace-log "$VW\\bsbx\\pl\\$tag.oppl")
    if [ "$MODE" = --dry-run ]; then printf '%q ' "${run[@]}"; echo; return 0; fi
    rm -f -- "${V:?}/out/${tag:?}".out "${V:?}/out/${tag:?}".log "${V:?}/out/${tag:?}".verdict "${V:?}/bsbx/pl/${tag:?}".oppl
    echo "=== $tag $(date -Is) linux load=$(cut -d' ' -f1-3 /proc/loadavg)" > "$R/$tag.pre"
    local try rc r
    for try in $(seq 1 40); do
        "${run[@]}" > "$R/$tag.preflight" 2>&1
        rc=$?
        r=$(grep -a "REFUSED" "$R/$tag.preflight" | head -1)
        if [ -n "$r" ] && [ ! -e "$V/out/$tag.verdict" ] && echo "$r" | grep -qE 'load-|idle-'; then
            echo "try $try refused: $r" >> "$R/$tag.pre"; sleep 30; continue
        fi
        break
    done
    echo "rc=$rc end $(date -Is)" >> "$R/$tag.pre"
    for m in out log verdict; do [ -e "$V/out/$tag.$m" ] && mv "$V/out/$tag.$m" "$R/"; done
    [ -e "$V/bsbx/pl/$tag.oppl" ] && mv "$V/bsbx/pl/$tag.oppl" "$R/"
    sed -i 's/\r$//' "$R/$tag.out" 2>/dev/null
    [ -s "$R/$tag.oppl" ] && python3 "$WT/tools/bugreport.py" perf "$R/$tag.oppl" > "$R/$tag.perf.txt" 2>&1
    echo "$tag rc=$rc $(cat "$R/$tag.verdict" 2>/dev/null)"
}

# smoke: each arm once headless at the first pose, screenshot compared with the nearest arm's.
smoke() {
    local S=$B/smoke arm f
    mkdir -p "$S" "$V/bsbx/smoke"
    pose_row "${POSES[0]}"
    for arm in "${ARMS[@]}"; do
        f="$V/bsbx/smoke/a$arm-2400-vk.png"
        rm -f -- "$f" "${S:?}/a$arm-2400-vk.png" "${S:?}/a$arm".out "${S:?}/a$arm".log "${S:?}/a$arm".verdict
        local envs=(--env "OPENPETE_SANDBOX=$VW\\bsbx")
        [ "$arm" != 0 ] && envs+=(--env "OPENPETE_TEXFILTER=$arm")
        python3 "$WT/scripts/bench/timing_lock.py" shared --label texfilter-win-smoke -- \
            bash "$W" --app "$V/app" --out "$S" --tag "a$arm" --secs 300 "${envs[@]}" -- \
            --game "$game" --no-config --headless --mute 1 --disc "$disc" --renderer vk \
            --resolution 2560x1440 --texture-mapping perspective --vertex-precision subpixel \
            --dither 0 --raster-quantize 0 --ssaa 1 --lod extended --fog per-pixel \
            "${lvl[@]}" --freecam-pose "$pose" --screenshot-on-frame 2400 --screenshot-native-only \
            --screenshot-output "$VW\\bsbx\\smoke\\a$arm-{n}.png" --frame-limit 2402 | tail -1
        [ -s "$f" ] && mv "$f" "$S/" || { echo "smoke a$arm: no screenshot"; return 1; }
    done
    python3 - "$S" "${ARMS[@]}" <<'EOF'
import sys
import numpy as np
from PIL import Image
d, arms = sys.argv[1], sys.argv[2:]
ref = np.asarray(Image.open(f"{d}/a0-2400-vk.png").convert("RGB")).astype(int)
bad = 0
for a in arms[1:]:
    m = np.abs(np.asarray(Image.open(f"{d}/a{a}-2400-vk.png").convert("RGB")).astype(int) - ref).max(axis=2)
    print(f"smoke arm {a}: {int((m > 0).sum())} px differ from nearest" + ("  FAILED" if not m.any() else ""))
    bad += not m.any()
sys.exit(1 if bad else 0)
EOF
}

case "$MODE" in
    --smoke) stage; smoke; exit;;
    --dry-run|run) ;;
    *) echo "usage: cost.sh [--dry-run | --smoke]" >&2; exit 64;;
esac
[ "$MODE" = run ] && { stage; verify; }
[ "${REPS[0]}" = 1 ] && for arm in "${ARMS[@]}"; do leg "${POSES[0]}" "$arm" prime || exit 1; done
for rep in "${REPS[@]}"; do
    k=$(( (rep - 1) % ${#ARMS[@]} ))
    order=("${ARMS[@]:k}" "${ARMS[@]:0:k}")
    for p in "${POSES[@]}"; do
        for arm in "${order[@]}"; do leg "$p" "$arm" "r$rep" || exit 1; done
    done
done
echo TEXFILTER-COST-DONE
