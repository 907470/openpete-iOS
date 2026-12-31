#!/usr/bin/env bash
# check_live_freeze_backdrop.sh - the live freeze backdrop is the image
# of the last world present displayed, at every tick rate.
#
# Pause, the inventory and the level-exit screens draw the frozen world
# behind their panels from one backdrop image. The live present keeps the
# ring slot of the last world present it displayed (its re-extracted scene,
# alpha, compose inputs and retained-terrain state) and renders it into
# frozen_tex at the first present that is not a source, so the paused image
# is the last image the player saw, without the mod HUD or the chrome.
# Under eager presentation that present is usually a sub-tick re-extract,
# so the backdrop differs from the tick's own frame, which a headless
# capture renders (the canonical pin; the headless golden is unchanged).
#
# Input: games/<slug>/corpus/live-freeze-backdrop-corpus.manifest, rows
#   <bk2> | <frame-limit> | <dump VBL> | <pin VBL> | <launch tokens>
# The movie replays to the frame limit, past the VBL the freeze starts on.
# The dump VBL is a paused VBL: each live leg dumps frozen_tex at its first
# present at or after it (OPENPETE_PT_DUMP_FROZEN), and the headless leg
# captures it, rendering the canonical pin, extracted at the pin VBL, as
# bd-shot-f<pin>.png. Under OPENPETE_FREEZE_BD_DUMP each live leg copies
# every world present's scene-only image (after the scene draw, before the
# SCENE postfx point, the mod HUD and the chrome) and, at each backdrop
# render, writes the copy of the kept slot's present as bd-ref-f<VBL>.png and
# the render as bd-live-f<VBL>.png, VBL being that scene's extract VBL; the
# reference of a leg is its newest bd-ref at or before the dump VBL.
# Launch tokens follow the presentation corpus convention (KEY=VALUE with an
# upper-case key is an environment entry). A `--window WxH` token sets the
# row's window for every leg, headless included (default 640x448); a
# `--legs eager|inline|all` token picks the row's live legs: the eager legs
# and the control (eager, the default), the inline leg alone (inline), or
# both (all). A `--switch VBL` token adds the settings legs (switch_legs),
# whose hold VBL, a VBL of the movie, lies between the freeze's start and the
# dump; `--switch VBL:backdrop` where the game draws a copy of the level of
# its own over the backdrop, which no setting changes. `--moves`: see the pass
# criterion.
#
# Legs per row: one headless capture; one live leg per tick scale (default
# 0.25 0.5 1, --scales "A B ..."), Xvfb at the row's window (640x448 by
# default, the reference size, so the window picture and the backdrop share
# an extent), eager presentation (--render-fps 120 --vsync 0); the inline
# leg, the live leg at the first scale with --render-fps 0, where every
# present is inline, no ring slot is kept, and the backdrop is the render of
# the canonical pin, the scene the headless leg renders; and the control,
# the live leg at the first scale under OPENPETE_FREEZE_BD=0, which copies
# the finished picture of every world present (mod HUD included) into the
# backdrop.
#
# Pass criterion per eager leg: the frozen_tex dump at the dump VBL equals
# the leg's reference, 0 differing pixels, and bd-live of the same VBL
# equals it too. Engagement (refused as VACUOUS, never PASS): each eager leg
# logged `eager: engaged`, presented at least one intermediate scene, wrote
# a reference, and its `[freeze-bd]` line counts rendered >= 1 and
# displayed >= 1 (a render of a kept slot, not the canonical fallback). A leg
# that rendered the pin's scene and not its reference's fails, whatever the
# pictures: bd-live is named by the scene drawn. A `--moves` token says that
# the world moves up to the pin; the reference of at least one eager leg must
# then differ from bd-shot-f<pin> as well (tickn>0). Where the world stands still before
# the screen opens, a leg that keeps up ends on the pin's own picture, and
# only one too slow to show the last tick has another. Pass criterion of the inline leg: its frozen_tex
# dump and its bd-live-f<pin> each equal bd-shot-f<pin>, 0 differing pixels;
# engagement: its `[freeze-bd]` line counts rendered >= 1 and fallback >= 1
# (a render of the canonical pin). The control reports its frozen dump
# against its own reference (diff) for the record; it has no pass condition
# beyond producing both images (--no-control skips it).
#
# Verdict line per leg:
#   [live-freeze-bd] game=<g> bk2=<b> leg=<live-scale|inline-scale|control-scale> ref=f<VBL>
#                    diff=<px> render_diff=<px> tickn=<px> rendered=<n>
#                    displayed=<n> verdict=...
#
# Usage:
#   tests/harness/check_live_freeze_backdrop.sh [--game SLUG]
#       [--build-dir=DIR] [--filter=SUBSTR] [--out=DIR] [--scales "0.25 0.5 1"]
#       [--no-control]
# Exit 0 PASS, 1 FAIL or VACUOUS or a missing manifest, 64 SKIP (no
# xvfb-run, binary, disc or bk2).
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

# Unattended launcher: every run this script starts is silenced.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0

FILTER=""; OUT=""; SCALES="0.25 0.5 1"; CONTROL=1
prev=""
pg_only "--game: --game= --build-dir= --filter= --filter: --out= --out: --scales= --scales: --no-control" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --filter=*)    FILTER="${a#--filter=}";;
        --out=*)       OUT="${a#--out=}";;
        --scales=*)    SCALES="${a#--scales=}";;
        --no-control)  CONTROL=0;;
    esac
    case "$prev" in
        --filter) FILTER="$a";;
        --out)    OUT="$a";;
        --scales) SCALES="$a";;
    esac
    prev="$a"
done

GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"

WINDOW=640x448

MANIFEST="$(pg_corpus_manifest "$GAME" live-freeze-backdrop-corpus.manifest)"
pg_manifest "$MANIFEST" pipe
op_xvfb_prefix live-freeze-bd "$WINDOW"
[[ -x "$PG_BIN" ]] || { echo "live-freeze-bd: SKIP (no binary at $PG_BIN)"; exit 64; }
[[ -f "$PG_DISC" ]] || { echo "live-freeze-bd: SKIP (no disc at $PG_DISC)"; exit 64; }

[[ -n "$OUT" ]] || OUT="${PG_BUILD_DIR:-build/linux-release}/live-freeze-backdrop/$GAME"
mkdir -p "$OUT"

# One leg (scripts/lib/live_leg.sh).
run_leg() {  # dir movie flim dump mode(headless|live|inline) scale bd(1|0)
    local dir="$1" movie="$2" flim="$3" dump="$4" mode="$5" scale="$6" bd="$7" e
    local -a env=(--env OPENPETE_FREEZE_BD_DUMP="$dir")
    for e in "${ROW_ENV[@]}"; do env+=(--env "$e"); done
    local -a args=(--renderer vk --bk2 "$movie" --frame-limit "$flim" "${ROW_ARGS[@]}" --window "$ROW_WIN")
    if [[ "$mode" == headless ]]; then
        op_leg "$dir" headless "${env[@]}" -- "${args[@]}" --screenshot-native-only \
            --screenshot-on-frame "$dump" --screenshot-output "$dir/shot__{n}.png"
        return
    fi
    env+=(--env OPENPETE_FREEZE_BD="$bd" --env OPENPETE_PT_DUMP="$dump" --env OPENPETE_PT_DUMP_COUNT=1
          --env OPENPETE_PT_DUMP_FROZEN=1 --env OPENPETE_PT_DUMP_PATH="$dir")
    local -a pace=(--vsync 0 --render-fps 120)
    [[ "$mode" == inline ]] && pace=(--render-fps 0)
    op_leg "$dir" live "${env[@]}" -- "${args[@]}" "${pace[@]}" --tick-scale "$scale" --perf-stats off --osd off
}

# Settings changed behind the game's pause screen. Every leg presents inline,
# so its backdrop is the canonical pin, and holds the sim at VBL $5, inside the
# pause, for 400 repaints. `fresh` is launched with the settings, `switched`
# takes them during the hold, `stale` never does. Each trio runs twice at 16:9:
# as it is, and with one change to 4:3 at the end of the hold (resize), which
# draws the kept scene again whatever the settings did.
# PASS: switched equals fresh, 0 px, in the backdrop and in the finished
# picture. VACUOUS: stale equals fresh in either, the hold missed the pause, or
# the filter was not drawn before the sim went on. The ground's mesh is built
# for the texture mapping drawn, so the TEX MAPPING pair passes when switched lies
# closer to fresh than stale does, and so does the finished picture of a
# `:backdrop` row.
# One eager leg (eager_leg) turns the filter on alone: its backdrop is drawn
# again from the kept ring slot, and `bare` counts the slots that were fed
# without texel bounds, 0 wanted. Its ticks slow down to a twentieth ahead of
# the pin, so that a software device beside other work shows a scene of the
# draw the pause keeps.
switch_legs() {  # dir movie flim dump hold pin
    local dir="$1" movie="$2" flim="$3" dump="$4" hold="$5" pin="$6" r k d bad=0 verdict why
    local copied=0; [[ "$hold" == *:backdrop ]] && { copied=1; hold="${hold%:backdrop}"; }
    local -a args=("${ROW_ARGS[@]}" --aspect 16:9) envs=("${ROW_ENV[@]}") ROW_ARGS ROW_ENV
    local on="p20:texture-filter=1,p40:dither=1" size="p300:aspect=1"
    local -A set=([stale]="--texture-filter nearest --dither 0" [fresh]="--texture-filter bilinear --dither 1"
                  [switched]="--texture-filter nearest --dither 0"
                  [fresh-affine]="--texture-filter bilinear --dither 1 --texture-mapping affine"
                  [switched-affine]="--texture-filter nearest --dither 0 --texture-mapping perspective")
    for r in as-is resize; do
        for k in stale fresh switched fresh-affine switched-affine; do
            local plan=""
            [[ "$k" == switched* ]] && plan="$on"
            [[ "$k" == switched-affine ]] && plan+=",p60:texture-mapping=1"
            [[ "$r" == resize ]] && plan+="${plan:+,}$size"
            # shellcheck disable=SC2206  # the settings are split into words
            ROW_ARGS=("${args[@]}" ${set[$k]})
            ROW_ENV=("${envs[@]}" "OPENPETE_PAUSE_AT_VBL=$hold,400,0")
            [[ -n "$plan" ]] && ROW_ENV+=("OPENPETE_LIVE_SWITCH=$plan")
            run_leg "$dir/$r-$k" "$movie" "$flim" "$dump" inline 1 1 || echo "  leg $r-$k produced no log"
        done
        for k in "" -affine; do
            verdict=PASS; why=""
            local -a px=()
            for d in frozen picture; do
                px+=("$(op_px_diff "$(switch_pic "$dir/$r-switched$k" $d)" "$(switch_pic "$dir/$r-fresh$k" $d)")"
                     "$(op_px_diff "$(switch_pic "$dir/$r-stale" $d)" "$(switch_pic "$dir/$r-fresh$k" $d)")")
            done
            if ! switch_held "$dir/$r-switched$k/run.log" "$pin" "$dump"; then
                verdict=VACUOUS; why="the hold missed the pause or the filter was not drawn in it"
            elif ! [[ "${px[*]}" =~ ^[0-9]+(\ [0-9]+){3}$ ]]; then verdict=VACUOUS; why="an image is missing or of another size"
            elif (( px[1] == 0 || px[3] == 0 )); then verdict=VACUOUS; why="the settings change nothing here"
            elif [[ -z "$k" ]] && (( px[0] || (px[2] && !copied) )); then verdict=FAIL
            elif (( px[0] >= px[1] || px[2] >= px[3] )); then verdict=FAIL; fi
            [[ "$verdict" == PASS ]] || bad=1
            echo "[live-freeze-bd] game=$GAME leg=switch-$r$k backdrop=${px[0]} (stale ${px[1]}) picture=${px[2]}" \
                 "(stale ${px[3]}) rendered=$(bd_count "$dir/$r-switched$k/run.log" rendered) verdict=$verdict${why:+ reason=$why}"
        done
    done
    ROW_ARGS=("${args[@]}" --texture-filter nearest)
    ROW_ENV=("${envs[@]}" "OPENPETE_PAUSE_AT_VBL=$hold,400,0" "OPENPETE_LIVE_SWITCH=$((pin - 6)):tick_scale=0.05,p20:texture-filter=1")
    run_leg "$dir/eager-switched" "$movie" "$flim" "$dump" live 0.25 1 || echo "  leg eager-switched produced no log"
    eager_leg "$dir/eager-switched/run.log" "$pin" "$dump" || bad=1
    return "$bad"
}

# The verdict of the eager leg from its `[freeze-bd]` line. VACUOUS without
# eager presentation, the filter drawn in the hold, the `bare` field, or two
# renders of a kept slot (the pause's first and the one the filter asks for),
# and when the last world shown is older than the pin and the pin was drawn in
# its place (`fallback`): the slot is then of a tick of play, which has no
# bounds, and says nothing about the draw the pause keeps. FAIL for any other
# slot without bounds.
eager_leg() {  # log pin dump
    local log="$1" verdict=PASS why="" shown bare ref pinned
    ref="$(ref_vbl_of "$(dirname "$log")" "$3")"
    shown="$(bd_count "$log" displayed)"; bare="$(bd_count "$log" bare)"; pinned="$(bd_count "$log" fallback)"
    if ! grep -aq 'eager: engaged' "$log"; then verdict=VACUOUS; why="eager not engaged"
    elif ! switch_held "$log" "$2" "$3"; then verdict=VACUOUS; why="the hold missed the pause or the filter was not drawn in it"
    elif ! grep -aqE '^\[freeze-bd\] rendered=.* bare=[0-9]' "$log"; then verdict=VACUOUS; why="no bare count"
    elif (( ${ref:-0} < $2 && pinned >= bare )); then verdict=VACUOUS; why="the last world shown is of VBL ${ref:-none}, before the pin"
    elif (( bare )); then verdict=FAIL
    elif (( shown < 2 )); then verdict=VACUOUS; why="displayed=$shown"; fi
    echo "[live-freeze-bd] game=$GAME leg=switch-eager ref=f${ref:-none} displayed=$shown bare=$bare fallback=$pinned verdict=$verdict${why:+ reason=$why}"
    [[ "$verdict" == PASS ]]
}

# The backdrop (frozen) or the finished picture a leg dumped.
switch_pic() {
    if [[ "$2" == frozen ]]; then frozen_of "$1"
    else find "$1" -maxdepth 1 -name 'p*.png' ! -name '*.frozen.png' | sort | head -1; fi
}

# Whether the sim was held between the pin and the dump with the filter drawn before it went on.
switch_held() {  # log pin dump
    awk -v pin="$2" -v dump="$3" '
        match($0, /frame-step: paused at openpete_frame=[0-9]+/) {
            v = substr($0, RSTART, RLENGTH); sub(/.*=/, "", v); held = v + 0 > pin && v + 0 < dump }
        held && /texture-filter -> bilinear/ { drawn = 1 }
        /frame-step: resumed at/ { exit }
        END { exit !(held && drawn) }' "$1"
}

# The frozen_tex dump OPENPETE_PT_DUMP_FROZEN wrote in a leg directory.
frozen_of() { find "$1" -maxdepth 1 -name 'p*.png.frozen.png' | sort | head -1; }

# The newest bd-ref-f<VBL>.png at or before a VBL in a leg directory, as its VBL.
ref_vbl_of() {
    find "$1" -maxdepth 1 -name 'bd-ref-f*.png' -printf '%f\n' | sed 's/^bd-ref-f//; s/\.png$//' |
        awk -v lim="$2" '$1 <= lim' | sort -n | tail -1
}

# A `[freeze-bd]` counter from a leg log, 0 when absent.
bd_count() {
    local v
    v=$(grep -a '^\[freeze-bd\] rendered=' "$1" 2>/dev/null | tail -1 | grep -oE "(^|[] ])$2=[0-9]+" | cut -d= -f2)
    echo "${v:-0}"
}

rows=0; failed=0
while IFS='|' read -r bk2 flim dump pin launch; do
    bk2="${bk2//[[:space:]]/}"
    [[ -z "$bk2" || "${bk2:0:1}" == "#" ]] && continue
    flim="${flim//[[:space:]]/}"; dump="${dump//[[:space:]]/}"; pin="${pin//[[:space:]]/}"
    [[ -n "$FILTER" && "$bk2" != *"$FILTER"* ]] && continue
    movie="$PG_BK2_DIR/$bk2"
    [[ -f "$movie" ]] || { echo "live-freeze-bd: SKIP ($movie missing)"; exit 64; }
    rows=$((rows + 1))
    pg_split_launch "${launch:-}"
    # The harness's own tokens: the row's window and its leg set.
    ROW_WIN="$WINDOW"; ROW_LEGS=eager; ROW_SWITCH=""; ROW_MOVES=0; rest=(); next=""
    for t in "${ROW_ARGS[@]}"; do
        case "$next" in
            window) ROW_WIN="$t"; next=""; continue;;
            legs)   ROW_LEGS="$t"; next=""; continue;;
            switch) ROW_SWITCH="$t"; next=""; continue;;
        esac
        case "$t" in
            --window) next=window;;
            --legs)   next=legs;;
            --switch) next=switch;;
            --moves)  ROW_MOVES=1;;
            *)        rest+=("$t");;
        esac
    done
    ROW_ARGS=("${rest[@]}")
    tag="${bk2%.bk2}"
    hd="$OUT/$tag/headless"

    # The headless leg and the first live leg run side by side; the rest one
    # at a time, so at most two game processes run at once.
    legs=()
    if [[ "$ROW_LEGS" != inline ]]; then
        for s in $SCALES; do legs+=("live:$s:1"); done
    fi
    [[ "$ROW_LEGS" != eager ]] && legs+=("inline:${SCALES%% *}:1")
    (( CONTROL )) && [[ "$ROW_LEGS" != inline ]] && legs+=("control:${SCALES%% *}:0")
    run_leg "$hd" "$movie" "$flim" "$dump" headless 1 1 &
    hpid=$!
    first=1
    for l in "${legs[@]}"; do
        IFS=: read -r kind scale bd <<<"$l"
        d="$OUT/$tag/$kind-$scale"
        mode=live; [[ "$kind" == inline ]] && mode=inline
        run_leg "$d" "$movie" "$flim" "$dump" "$mode" "$scale" "$bd" || echo "  leg $d produced no log"
        if (( first )); then wait "$hpid"; first=0; fi
    done
    (( first )) && wait "$hpid"

    shot="$hd/bd-shot-f$pin.png"
    if [[ ! -f "$shot" ]]; then
        echo "[live-freeze-bd] game=$GAME bk2=$bk2 leg=headless verdict=VACUOUS reason=no bd-shot-f$pin.png (see $hd/run.log)"
        failed=$((failed + 1)); continue
    fi
    told=0
    for l in "${legs[@]}"; do
        IFS=: read -r kind scale bd <<<"$l"
        d="$OUT/$tag/$kind-$scale"
        log="$d/run.log"
        frz="$(frozen_of "$d")"
        rv="$(ref_vbl_of "$d" "$dump")"
        ref="$d/bd-ref-f${rv:-none}.png"
        diff="$(op_px_diff "${frz:-$d/none.png}" "$ref")"
        tickn="$(op_px_diff "$ref" "$shot")"
        rendered="$(bd_count "$log" rendered)"
        displayed="$(bd_count "$log" displayed)"
        fallback="$(bd_count "$log" fallback)"
        eager=$(grep -ac 'eager: engaged' "$log" 2>/dev/null)
        inter=$(grep -aoE '[0-9]+ intermediate scene\(s\) presented' "$log" 2>/dev/null | tail -1 | cut -d' ' -f1)
        inter="${inter:-0}"
        verdict=PASS; why=""; rdiff="-"
        if [[ "$kind" == control ]]; then
            if ! [[ "$diff" =~ ^[0-9]+$ ]]; then verdict=VACUOUS; why="frozen dump or reference $diff"; fi
        elif [[ "$kind" == inline ]]; then
            # The reference is the headless render of the same pin.
            rv="$pin"; tickn="-"
            diff="$(op_px_diff "${frz:-$d/none.png}" "$shot")"
            rdiff="$(op_px_diff "$d/bd-live-f$pin.png" "$shot")"
            if (( rendered == 0 || fallback == 0 )); then verdict=VACUOUS; why="rendered=$rendered fallback=$fallback"
            elif ! [[ "$diff" =~ ^[0-9]+$ && "$rdiff" =~ ^[0-9]+$ ]]; then verdict=VACUOUS; why="dump $diff/$rdiff"
            elif (( diff != 0 || rdiff != 0 )); then verdict=FAIL; fi
        else
            rdiff="$(op_px_diff "$d/bd-live-f${rv:-none}.png" "$ref")"
            if (( eager == 0 || inter == 0 )); then verdict=VACUOUS; why="eager not engaged (engaged=$eager intermediates=$inter)"
            elif (( rendered == 0 || displayed == 0 )); then verdict=VACUOUS; why="rendered=$rendered displayed=$displayed"
            elif [[ -f "$ref" && ! -f "$d/bd-live-f$rv.png" && -f "$d/bd-live-f$pin.png" ]]; then verdict=FAIL; why="the pin's scene was drawn, not f$rv"
            elif ! [[ "$diff" =~ ^[0-9]+$ && "$rdiff" =~ ^[0-9]+$ ]]; then verdict=VACUOUS; why="dump $diff/$rdiff"
            elif (( diff != 0 || rdiff != 0 )); then verdict=FAIL; fi
            [[ "$tickn" =~ ^[1-9][0-9]*$ ]] && told=$((told + 1))
        fi
        [[ "$verdict" == PASS ]] || failed=$((failed + 1))
        echo "[live-freeze-bd] game=$GAME bk2=$bk2 leg=$kind-$scale ref=f${rv:-none} diff=$diff render_diff=$rdiff" \
             "tickn=$tickn rendered=$rendered displayed=$displayed intermediates=$inter verdict=$verdict${why:+ reason=$why}"
    done
    if [[ -n "$ROW_SWITCH" ]]; then
        switch_legs "$OUT/$tag" "$movie" "$flim" "$dump" "$ROW_SWITCH" "$pin" || failed=$((failed + 1))
    fi
    if (( ROW_MOVES && told == 0 )); then
        echo "[live-freeze-bd] game=$GAME bk2=$bk2 verdict=VACUOUS reason=no live reference differs from bd-shot-f$pin.png"
        failed=$((failed + 1))
    fi
done <"$MANIFEST"

echo "[live-freeze-bd] game=$GAME rows=$rows failed=$failed"
if (( rows == 0 )); then
    echo "live-freeze-bd: FAIL ($MANIFEST has no selected rows)"; exit 1
fi
(( failed )) && exit 1
exit 0
