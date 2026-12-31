#!/usr/bin/env bash
# check_runahead_ident.sh - the runahead prediction contract, checked on pixels.
#
# --runahead N presents the game state N ticks (2N VBLs) ahead of the
# committed timeline: it saves the committed tick, speculates 2N VBLs (each
# with its movie row under --bk2), lets the interp captures snapshot that
# led state, and rolls the guest back before anything else observes RAM. The contract that makes the
# feature correct is that the led present is the picture the run would have
# produced 2N VBLs later without runahead, exactly:
#
#   capture at VBL V under --runahead N  ==  capture at VBL V+2N without it
#
# Any canonical presentation latch written during a speculative tick breaks
# it. Such a latch holds one tick's bytes addressed off another tick's
# primitive buffer, and the sub-tick replay decodes the mismatch as geometry.
#
# The comparand was calibrated on the Spyro 1 control row: the led capture at
# VBL 1828 is pixel-identical to the unaccelerated capture at 1832, and to no
# other VBL in 1824..1834 (the neighbouring ticks differ by ten thousand
# pixels). Headless presents one canonical picture per tick, so both members
# of a tick's VBL pair carry the same image.
#
# Per row of games/<slug>/corpus/runahead-corpus.manifest
# (bk2 | vbl | depth | deferral | card | rex | spec | lead, the last five
# optional), two headless replays of the movie:
#   (a) --runahead <depth>, native capture at <vbl>;
#   (b) no runahead, native captures at <vbl> and <vbl> + 2*<depth>.
# Statistic: the number of differing pixels and the worst channel difference
# of (a) against (b)'s later capture.
#
# Lead stop: where gameplay ends (a menu opens, a dialogue starts) the lead
# stops, and from the first committed tick that no speculation follows the
# present shows the committed timeline. A row whose lead field is 0 is such a
# tick: its comparand is (b)'s capture at <vbl> itself, and its 2D hashes are
# those of that capture. Its rex field must be -: the re-extract pair compares
# against <vbl> + 2*<depth>. The engagement below still requires (b)'s two
# captures to differ, so the row tells the committed picture from the led one.
# An empty lead field is 2*<depth>; any other value is a FAIL.
#
# Discarded lead: a speculation that leaves gameplay is rolled back and its
# tick is not presented; the last led image stays on screen until the
# committed timeline passes it. A capture whose VBL falls in such a hold is
# taken at the first present after it. At the hold's first VBL that is the
# picture 2N VBLs later, so the row leaves the lead field empty, and a present
# made from the discarded lead fails it.
#
# Pass criterion: 0 differing pixels. The contract is exact, so there is no
# tolerance; a row that does not meet it names a latch written under
# speculation.
#
# Predictions: the runahead leg runs under OPENPETE_RA_PREDICT_CHECK=1, which
# hashes the guest state at each speculation's end and compares it with the
# committed tick that reaches the same VBL. Statistic: mismatch; pass
# criterion 0. A mismatch is a speculative tick that did something the
# committed tick did not, such as a host-side one-shot spent on a tick that
# was rolled back.
#
# Engagement: the runahead leg must log `armed: leading presentation
# by` and must retire a nonzero number of predictions (checked), and leg (b)'s
# two captures must differ (led_diffpx > 0). The last makes the pixel
# criterion a test of the lead: a capture that nothing led shows the picture at
# <vbl>, which is then not the one at <vbl> + 2*<depth>, whether a speculation
# left gameplay or was adopted earlier in the run or not. A row that misses one
# of these is VACUOUS.
#
# Order of the verdict: a card difference and a prediction mismatch are FAIL on
# any row, whatever else is unengaged; VACUOUS comes next; the remaining
# criteria are judged on an engaged row.
#
# Re-extract leg: a second pair of replays captures the same two VBLs through
# the sub-tick re-extract (--screenshot-intermediate-on-frame, alpha 0.5),
# the path every windowed present takes. It replays the producer captures the
# canonical epoch holds fresh, so a speculative tick that moves the epoch or
# leaves a capture set behind drops or duplicates geometry there while the
# canonical capture above stays exact. Statistic: rex_diffpx, the differing
# pixels of the two re-extract captures; pass criterion 0. Engagement: both
# legs log a bracketed intermediate (`bracketed=1`), and the canonical leg's
# OPENPETE_SCENE_SIG census shows actor and player triangles (A>0, P>0);
# otherwise the row is VACUOUS. The runahead leg's census is printed beside it.
# The presented camera rides the committed timeline under runahead, so the
# re-extract pair is exact only where the camera holds across the 2N window;
# a row whose sixth manifest field (rex) is `-` skips the pair
# (rex_diffpx=-), and its comment names the reason. A rex field of `2d` runs
# the pair and judges only its 2D hashes (rex_hud_eq, below): rex_diffpx is
# printed, not judged, for a row whose re-extract differs outside the 2D
# layer through a defect the row's comment names.
#
# 2D layer: every leg runs with OPENPETE_SCENE_POS_SIG=1, and the HUD,
# HUD_PANEL and OVERLAY position hashes of the captured scene (the last
# `[scene-pos]` line of the leg's own kind: CANON for the canonical pair, inter
# for the re-extract pair) must be equal between the runahead and the
# unaccelerated leg. The 2D layer is fed from the game's ordering-table
# primitives rather than re-extracted, so a led present that keeps the
# committed tick's 2D shows it N ticks late; where those primitives draw off
# screen the pixel statistics cannot see it, the hashes can. Statistic:
# hud_eq (and rex_hud_eq), 1 when equal; pass criterion 1. A leg with no
# `[scene-pos]` line is VACUOUS.
#
# Deferral: the runahead leg's `deferred to a final yield:` line is printed
# per row; its `runahead:` part counts the speculation snapshots owed to a
# later yield (the tick's draw first seen below an intermediate yield of its
# wait) and the rollbacks whose speculation ended below one. A run without
# the line is FAIL. A row whose deferral field is `>0` FAILs when both runahead
# counts are zero: its intermediate yields (a mode-2 tick's VSync(2), an
# emitted site, the spin tick) never met a snapshot request.
#
# Card: a row whose card field is `blank` runs both legs with a scratch copy of
# a blank formatted card (tests/harness/make_full_card.py) in slot 1 and slot 2
# empty (the game's --no-card boot flag dropped). `blank+<bk2>@<limit>` first
# replays that movie on it, without runahead, to VBL <limit>, and gives the
# legs the card it leaves; a prepared card equal to the blank one is a FAIL. Frame writes under speculation
# change the in-memory card and suppress only the disk write, so the card
# the runahead leg leaves on disk must be byte-identical to the canonical
# leg's (same frame limit), and differ from the card the legs started on: a
# run that committed no card write is VACUOUS. The row prints the committed
# card bytes changed and the speculative writes suppressed. A row whose spec
# field is `>0` is VACUOUS when no speculative write was suppressed.
#
# Verdict line, one per row:
#   [runahead-ident] game=<g> row=<bk2>@<vbl> depth=<n> lead=<n> diffpx=<n>
#                    maxabs=<n> led_diffpx=<n> rex_diffpx=<n> hud_eq=<0|1>
#                    rex_hud_eq=<0|1|-> checked=<n> mismatch=<n>
#                    ra_deferred=<owed>/<rollbacks> verdict=PASS|FAIL|VACUOUS
#
# Sweep (--sweep): the rows above look at one present each and skip the
# re-extract pair where the camera moves, so a latch that is wrong only on some
# ticks, or only at another depth, passes them. The sweep compares every tick of
# a window instead. Per row of games/<slug>/corpus/runahead-sweep.manifest
# (bk2 | first vbl | ticks | depths | launch, the last optional: ENV=VALUE and
# arguments for every leg) one replay without runahead and one per
# depth re-extract each tick at alpha 0.25, 0.5 and 0.75; runahead_sweep.py
# compares the pictures at 0.5 and the scene censuses at all three. Both legs
# run with OPENPETE_RA_CAM_COMMIT=0, which leaves the led camera in the ring, so
# a led tick equals the tick it leads to whatever the camera does, and with
# OPENPETE_RA_REBASE=0, which keeps Spyro 1 from rebasing that camera on an
# input edge. --runahead is capped at 3, so no deeper lead exists. Pass
# criterion: no differing pixel, triangle count or position on any tick.
#   [runahead-sweep] game=<g> row=<bk2>@<vbl> depth=<n> ticks=<n> led=<n>
#                    joins=<n> bracketed=<n> control_differs=<n> diff_ticks=<n>
#                    diff_pictures=<n> maxpx=<n> verdict=PASS|FAIL|VACUOUS
#
# Usage: tests/harness/check_runahead_ident.sh [--game SLUG] [--filter SUBSTR]
#                                        [--sweep] [--build-dir=DIR] [--help]
# Exit 0 PASS, 1 FAIL/VACUOUS or a missing corpus manifest (the message names
# the path), 64 SKIP (binary, disc, bk2, python3 or PIL missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

FILTER="" SWEEP=0
pg_only "--game: --game= --build-dir= --filter: --sweep -h --help" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --sweep) SWEEP=1;;
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        -h|--help) sed -n '2,/^set -u/{/^#/p}' "$0"; exit 0;;
    esac
done
# --filter takes its value as the next argument.
prev=""
for a in "$@"; do
    [[ "$prev" == "--filter" ]] && FILTER="$a"
    prev="$a"
done

GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"

MANIFEST="$(pg_corpus_manifest "$GAME" "runahead-$([[ $SWEEP = 1 ]] && echo sweep || echo corpus).manifest")"
pg_manifest "$MANIFEST" pipe
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] || { echo "runahead-ident: SKIP (binary or disc missing)"; exit 64; }
python3 -c 'import PIL' 2>/dev/null || { echo "runahead-ident: SKIP (python3 or PIL missing)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/runahead-ident/$GAME"
mkdir -p "$OUT"

# png_diff A B: prints the differing pixel count and the worst channel
# difference of two captures (a size mismatch counts every pixel of both).
png_diff() {
    python3 - "$1" "$2" <<'PYEOF'
import sys
from PIL import Image, ImageChops
A = Image.open(sys.argv[1]).convert("RGB")
B = Image.open(sys.argv[2]).convert("RGB")
if A.size != B.size:
    print(A.size[0] * A.size[1] + B.size[0] * B.size[1], 255)
    raise SystemExit
d = ImageChops.difference(A, B)
if d.getbbox() is None:
    print(0, 0)
    raise SystemExit
bands = d.split()
mx = max(b.getextrema()[1] for b in bands)
n = sum(1 for px in d.getdata() if px != (0, 0, 0))
print(n, mx)
PYEOF
}

# hud_pos LOG LEG [FIRST]: prints the HUD, HUD_PANEL and OVERLAY fields of the
# log's last [scene-pos] line labelled LEG (CANON or inter), or of its first
# when FIRST is 0, or nothing without one.
hud_pos() {
    local pick=(tail -1); [[ "${3:-}" == 0 ]] && pick=(head -1)
    grep "^\[scene-pos\] .* leg=$2 " "$1" | "${pick[@]}" |
        grep -o ' \(HUD\|HUD_PANEL\|OVERLAY\)=[0-9a-f]*/[0-9]*' | tr -d '\n'
}

# scene_sig LOG: prints the A= and P= counts of the log's last [scene-sig]
# line, or "0 0" without one.
scene_sig() {
    local l
    l="$(grep -o 'A=[0-9]* S=[0-9]* P=[0-9]*' "$1" | tail -1)"
    local a="${l#A=}"; a="${a%% *}"
    local p="${l##*P=}"
    echo "${a:-0} ${p:-0}"
}

# prep_card SPEC TAG: sets FX to the card a row's legs start on: a blank
# formatted one, written to $OUT/TAG-blank.mcr, or, for blank+<bk2>@<limit>, the
# card that movie leaves on a copy of it, written to $OUT/TAG-prep.mcr. Returns
# 1 with a message when there is no such card.
prep_card() {
    local spec="$1" tag="$2"
    [[ "${spec%%+*}" == blank ]] || { echo "no card is called ${spec%%+*}"; return 1; }
    FX="$OUT/$tag-blank.mcr"
    rm -f "${OUT:?}/$tag-blank.mcr"
    python3 tests/harness/make_full_card.py - "$FX" 0 || { echo "no blank card $FX"; return 1; }
    [[ "$spec" == *+* ]] || return 0
    local movie="${spec#*+}" made="$OUT/$tag-prep.mcr" t
    local limit="${movie##*@}"; movie="${movie%@*}"
    rm -f "${OUT:?}/$tag-prep.mcr" "${OUT:?}/$tag-prep.mcr.modset"
    cp "$FX" "$made" || { echo "no scratch card $made"; return 1; }
    local -a saved=("${PG_RUN_ARGS[@]}") PG_CAPTURE_ENV=()
    PG_RUN_ARGS=()
    for t in "${saved[@]}"; do [[ "$t" == --no-card ]] || PG_RUN_ARGS+=("$t"); done
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$OUT/$tag-prep.log" "" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 \
        --bk2 "$PG_BK2_DIR/$movie" --card1 "$made" --no-card2 --frame-limit "$limit"
    local rc=$?
    PG_RUN_ARGS=("${saved[@]}")
    [[ $rc -eq 0 ]] || { echo "card movie $movie failed, see $OUT/$tag-prep.log"; return 1; }
    cmp -s "$FX" "$made" && { echo "card movie $movie wrote nothing to the card"; return 1; }
    FX="$made"
}

# sweep_leg PREFIX MOVIE LAST TARGETS [run args...]: one replay of a sweep row,
# its captures, log and loop trace under PREFIX.
sweep_leg() {
    local pre="$1" movie="$2" last="$3" targets="$4"; shift 4
    rm -f "${pre:?}.lt" "${pre:?}"-*-vk.png
    PG_CAPTURE_ENV=(OPENPETE_SCENE_SIG=1 OPENPETE_SCENE_POS_SIG=1
                    OPENPETE_RA_CAM_COMMIT=0 OPENPETE_RA_REBASE=0
                    OPENPETE_INTERMEDIATE_PRE_ALPHA=0.25,0.75 OPENPETE_INTERMEDIATE_ALPHA=0.5
                    "OPENPETE_LOOP_TRACE=$(realpath -m -- "$pre.lt")" ${ROW_ENV[@]+"${ROW_ENV[@]}"})
    PG_CAPTURE_TIMEOUT=1800
    pg_capture "$pre.log" "" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 --bk2 "$movie" ${ROW_ARGS[@]+"${ROW_ARGS[@]}"} "$@" \
        --screenshot-native-only --screenshot-intermediate-on-frame "$targets" \
        --screenshot-output "$pre-{n}.png" --frame-limit "$((last + 12))"
}

# sweep: every row of the sweep manifest; returns 0 when all pass.
sweep() {
    local bk2 first ticks depths launch d bad=0 n=0 maxd pre head out
    while IFS='|' read -r bk2 first ticks depths launch; do
        bk2="${bk2// /}"; first="${first// /}"; ticks="${ticks// /}"
        [[ -z "$bk2" || "$bk2" == \#* ]] && continue
        [[ -n "$FILTER" && "$bk2@$first" != *"$FILTER"* ]] && continue
        head="[runahead-sweep] game=$GAME row=$bk2@$first"
        [[ -f "$PG_BK2_DIR/$bk2" ]] || { echo "$head SKIP (no such bk2)"; continue; }
        n=$((n + 1)); maxd=0
        pg_split_launch "$launch"
        for d in $depths; do [[ $d -gt $maxd ]] && maxd=$d; done
        pre="$OUT/sweep-$n-${bk2%.bk2}-$first"
        if ! sweep_leg "$pre-ref" "$PG_BK2_DIR/$bk2" $((first + 2 * (ticks + maxd))) \
                "$(python3 tests/harness/runahead_sweep.py targets "$first" $((ticks + maxd)))"; then
            echo "$head FAIL (reference run, see $pre-ref.log)"; bad=1; continue
        fi
        for d in $depths; do
            if ! sweep_leg "$pre-ra$d" "$PG_BK2_DIR/$bk2" $((first + 2 * ticks)) \
                    "$(python3 tests/harness/runahead_sweep.py targets "$first" "$ticks")" --runahead "$d"; then
                echo "$head depth=$d FAIL (run, see $pre-ra$d.log)"; bad=1; continue
            fi
            out="$(python3 tests/harness/runahead_sweep.py compare "$pre-ref" "$pre-ra$d" "$d")" || bad=1
            echo "$head depth=$d ${out:-FAIL (no comparison)}"
        done
    done < "$MANIFEST"
    [[ $n -gt 0 ]] || { echo "[runahead-sweep] game=$GAME VACUOUS: no row ran (filter '$FILTER')"; return 1; }
    echo "[runahead-sweep] game=$GAME rows=$n verdict=$([[ $bad -eq 0 ]] && echo PASS || echo FAIL)"
    return $bad
}
if [[ $SWEEP = 1 ]]; then sweep; exit $?; fi

fail=0
rows=0
while IFS='|' read -r bk2 vbl depth want_def card rex want_spec lead; do
    bk2="${bk2// /}"; vbl="${vbl// /}"; depth="${depth// /}"; want_def="${want_def//[[:space:]]/}"
    card="${card//[[:space:]]/}"; rex="${rex//[[:space:]]/}"
    want_spec="${want_spec//[[:space:]]/}"; lead="${lead//[[:space:]]/}"
    [[ -z "$bk2" || "$bk2" == \#* ]] && continue
    [[ -n "$FILTER" && "$bk2" != *"$FILTER"* ]] && continue
    MOVIE="$PG_BK2_DIR/$bk2"
    if [[ ! -f "$MOVIE" ]]; then
        echo "[runahead-ident] game=$GAME row=$bk2@$vbl SKIP (no such bk2)"
        continue
    fi
    rows=$((rows + 1))
    led=$((vbl + 2 * depth))
    lead="${lead:-$((2 * depth))}"
    if [[ "$lead" != 0 && "$lead" != $((2 * depth)) ]] || [[ "$lead" == 0 && "$rex" != - ]]; then
        echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL (lead field $lead: 0 with rex -, or 2*depth)"
        fail=1; continue
    fi
    tag="${bk2%.bk2}"
    RA_LOG="$OUT/$tag-ra.log"; RA_PNG="$OUT/$tag-ra-$vbl-vk.png"
    CN_LOG="$OUT/$tag-canon.log"; CN_PNG="$OUT/$tag-canon-$led-vk.png"
    CV_PNG="$OUT/$tag-canon-$vbl-vk.png"   # the canonical picture the lead must not show

    # A card row: each leg its own scratch copy of the fixture, deleted first.
    local_run_args=("${PG_RUN_ARGS[@]}")
    RA_CARD_ARGS=(); CN_CARD_ARGS=(); FX=""
    if [[ -n "$card" && "$card" != - ]]; then
        prep_card "$card" "$tag" > "$OUT/$tag-prep.msg" ||
            { echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL ($(<"$OUT/$tag-prep.msg"))"; fail=1; continue; }
        local_run_args=()
        for t in "${PG_RUN_ARGS[@]}"; do [[ "$t" == --no-card ]] || local_run_args+=("$t"); done
        rm -f "${OUT:?}/$tag-ra.mcr" "${OUT:?}/$tag-ra.mcr.modset" \
              "${OUT:?}/$tag-canon.mcr" "${OUT:?}/$tag-canon.mcr.modset"
        cp "$FX" "$OUT/$tag-ra.mcr"; cp "$FX" "$OUT/$tag-canon.mcr"
        RA_CARD_ARGS=(--card1 "$OUT/$tag-ra.mcr" --no-card2)
        CN_CARD_ARGS=(--card1 "$OUT/$tag-canon.mcr" --no-card2)
    fi
    saved_run_args=("${PG_RUN_ARGS[@]}")
    PG_RUN_ARGS=("${local_run_args[@]}")

    PG_CAPTURE_ENV=(OPENPETE_RA_PREDICT_CHECK=1 OPENPETE_SCENE_POS_SIG=1)
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$RA_LOG" "$RA_PNG" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 \
        --bk2 "$MOVIE" --runahead "$depth" "${RA_CARD_ARGS[@]}" \
        --screenshot-native-only --screenshot-on-frame "$vbl" \
        --screenshot-output "$OUT/$tag-ra-{n}.png" \
        --frame-limit $((led + 30)) \
        || { echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL (runahead run, see $RA_LOG)"; fail=1; PG_RUN_ARGS=("${saved_run_args[@]}"); continue; }

    PG_CAPTURE_ENV=(OPENPETE_SCENE_POS_SIG=1)
    pg_capture "$CN_LOG" "$CV_PNG,$CN_PNG" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 \
        --bk2 "$MOVIE" "${CN_CARD_ARGS[@]}" \
        --screenshot-native-only --screenshot-on-frame "$vbl,$led" \
        --screenshot-output "$OUT/$tag-canon-{n}.png" \
        --frame-limit $((led + 30)) \
        || { echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL (canonical run, see $CN_LOG)"; fail=1; PG_RUN_ARGS=("${saved_run_args[@]}"); continue; }

    # The re-extract pair: the same two VBLs through the sub-tick re-extract.
    # A card row replays on its own fresh copies of the fixture, since the
    # movie's menus depend on the card.
    RXR_LOG="$OUT/$tag-ra-rex.log"; RXR_PNG="$OUT/$tag-ra-rex-$vbl-vk.png"
    RXC_LOG="$OUT/$tag-canon-rex.log"; RXC_PNG="$OUT/$tag-canon-rex-$led-vk.png"
    if [[ "$rex" != - ]]; then
        if [[ -n "$FX" ]]; then
            rm -f "${OUT:?}/$tag-ra-rex.mcr" "${OUT:?}/$tag-ra-rex.mcr.modset" \
                  "${OUT:?}/$tag-canon-rex.mcr" "${OUT:?}/$tag-canon-rex.mcr.modset"
            cp "$FX" "$OUT/$tag-ra-rex.mcr"; cp "$FX" "$OUT/$tag-canon-rex.mcr"
            RA_CARD_ARGS=(--card1 "$OUT/$tag-ra-rex.mcr" --no-card2)
            CN_CARD_ARGS=(--card1 "$OUT/$tag-canon-rex.mcr" --no-card2)
        fi
        PG_CAPTURE_ENV=(OPENPETE_SCENE_SIG=1 OPENPETE_SCENE_POS_SIG=1 OPENPETE_INTERMEDIATE_ALPHA=0.5)
        pg_capture "$RXR_LOG" "$RXR_PNG" -- \
            --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 \
            --bk2 "$MOVIE" --runahead "$depth" "${RA_CARD_ARGS[@]}" \
            --screenshot-native-only --screenshot-intermediate-on-frame "$vbl" \
            --screenshot-output "$OUT/$tag-ra-rex-{n}.png" \
            --frame-limit $((led + 30)) \
            || { echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL (runahead re-extract run, see $RXR_LOG)"; fail=1; PG_CAPTURE_ENV=(); PG_RUN_ARGS=("${saved_run_args[@]}"); continue; }
        pg_capture "$RXC_LOG" "$RXC_PNG" -- \
            --renderer vk --mute 1 --aspect 4:3 --lod original --vsync 0 \
            --bk2 "$MOVIE" "${CN_CARD_ARGS[@]}" \
            --screenshot-native-only --screenshot-intermediate-on-frame "$led" \
            --screenshot-output "$OUT/$tag-canon-rex-{n}.png" \
            --frame-limit $((led + 30)) \
            || { echo "[runahead-ident] game=$GAME row=$bk2@$vbl FAIL (canonical re-extract run, see $RXC_LOG)"; fail=1; PG_CAPTURE_ENV=(); PG_RUN_ARGS=("${saved_run_args[@]}"); continue; }
        PG_CAPTURE_ENV=()
    fi
    PG_RUN_ARGS=("${saved_run_args[@]}")

    armed=0
    grep -q 'armed: leading presentation by' "$RA_LOG" && armed=1
    read -r checked mismatch < <(sed -n \
        's/^\[ra-predict\] checked=\([0-9]*\) mismatch=\([0-9]*\) .*/\1 \2/p' "$RA_LOG" | tail -1)
    checked="${checked:-0}"; mismatch="${mismatch:-0}"

    CMP_PNG="$CN_PNG"; [[ "$lead" == 0 ]] && CMP_PNG="$CV_PNG"
    read -r diffpx maxabs < <(png_diff "$CMP_PNG" "$RA_PNG")
    read -r led_diffpx _ < <(png_diff "$CV_PNG" "$CN_PNG")
    hud_ra="$(hud_pos "$RA_LOG" CANON)"; hud_cn="$(hud_pos "$CN_LOG" CANON "$lead")"
    hud_eng=1; hud_eq=1
    [[ -n "$hud_ra" && -n "$hud_cn" ]] || hud_eng=0
    [[ "$hud_ra" == "$hud_cn" ]] || hud_eq=0
    rex_diffpx=0; rex_eng=1; rex_hud_eq=-
    if [[ "$rex" != - ]]; then
        read -r rex_diffpx _ < <(png_diff "$RXC_PNG" "$RXR_PNG")
        grep -q 'wrote intermediate .*bracketed=1' "$RXR_LOG" || rex_eng=0
        grep -q 'wrote intermediate .*bracketed=1' "$RXC_LOG" || rex_eng=0
        read -r rxc_a rxc_p < <(scene_sig "$RXC_LOG")
        read -r rxr_a rxr_p < <(scene_sig "$RXR_LOG")
        rhud_ra="$(hud_pos "$RXR_LOG" inter)"; rhud_cn="$(hud_pos "$RXC_LOG" inter)"
        [[ -n "$rhud_ra" && -n "$rhud_cn" ]] || rex_eng=0
        rex_hud_eq=1; [[ "$rhud_ra" == "$rhud_cn" ]] || rex_hud_eq=0
        [[ "$rxc_a" -gt 0 && "$rxc_p" -gt 0 ]] || rex_eng=0
        echo "[runahead-ident] game=$GAME row=$bk2@$vbl re-extract scene census:" \
             "runahead A=$rxr_a P=$rxr_p canonical A=$rxc_a P=$rxc_p engaged=$rex_eng"
    else
        rex_diffpx=-
    fi

    def_line="$(grep -o 'deferred to a final yield: .*' "$RA_LOG" | tail -1)"
    ra_owed="$(sed -n 's/.*runahead: \([0-9]*\) snapshot.*/\1/p' <<<"$def_line")"
    ra_rb="$(sed -n 's/.*, \([0-9]*\) rollback.*/\1/p' <<<"$def_line")"
    echo "[runahead-ident] game=$GAME row=$bk2@$vbl ${def_line:-no deferral line}"

    card_ok=1; card_eng=1; spec_wr=0
    if [[ -n "$FX" ]]; then
        card_changed=$(cmp -l "$FX" "$OUT/$tag-canon.mcr" 2>/dev/null | wc -l)
        spec_wr=$(grep -c 'flush during speculative tick suppressed' "$RA_LOG")
        cmp -s "$OUT/$tag-ra.mcr" "$OUT/$tag-canon.mcr" || card_ok=0
        [[ "$card_changed" -gt 0 ]] || card_eng=0
        [[ "$want_spec" == ">0" && "$spec_wr" -eq 0 ]] && card_eng=0
        echo "[runahead-ident] game=$GAME row=$bk2@$vbl card=$card committed_bytes_changed=$card_changed" \
             "speculative_writes_suppressed=$spec_wr card_runahead_eq_canonical=$card_ok"
    fi

    verdict=PASS
    if [[ $card_ok -eq 0 || "$mismatch" -gt 0 ]]; then
        verdict=FAIL; fail=1
    elif [[ $armed -eq 0 || "$checked" -eq 0 || "$led_diffpx" -eq 0 || $card_eng -eq 0 || $rex_eng -eq 0 || $hud_eng -eq 0 ]]; then
        verdict=VACUOUS; fail=1
    elif [[ "$diffpx" -ne 0 || ( "$rex" != 2d && "$rex_diffpx" != - && "$rex_diffpx" -ne 0 ) ||
            $hud_eq -eq 0 || "$rex_hud_eq" == 0 ]]; then
        verdict=FAIL; fail=1
    elif [[ -z "$ra_owed" || -z "$ra_rb" ]]; then
        verdict=FAIL; fail=1
        echo "[runahead-ident]   no runahead deferral count in $RA_LOG"
    elif [[ "$want_def" == ">0" && $((ra_owed + ra_rb)) -eq 0 ]]; then
        verdict=FAIL; fail=1
        echo "[runahead-ident]   deferral field >0, runahead deferred nothing"
    fi
    echo "[runahead-ident] game=$GAME row=$bk2@$vbl depth=$depth lead=$lead diffpx=$diffpx" \
         "maxabs=$maxabs led_diffpx=$led_diffpx rex_diffpx=$rex_diffpx hud_eq=$hud_eq rex_hud_eq=$rex_hud_eq" \
         "checked=$checked mismatch=$mismatch ra_deferred=${ra_owed:-?}/${ra_rb:-?} verdict=$verdict"
    [[ "$verdict" == VACUOUS ]] && echo "[runahead-ident]   armed=$armed checked=$checked led_diffpx=$led_diffpx" \
        "card_engaged=$card_eng rex_engaged=$rex_eng hud_engaged=$hud_eng ($RA_LOG)"
    [[ "$mismatch" -gt 0 ]] && grep -m3 '^\[ra-predict\] MISMATCH' "$RA_LOG" | sed 's/^/[runahead-ident]   /'
    [[ $card_ok -eq 0 ]] && echo "[runahead-ident]   cards differ: $OUT/$tag-ra.mcr vs $OUT/$tag-canon.mcr," \
        "$(cmp -l "$OUT/$tag-ra.mcr" "$OUT/$tag-canon.mcr" 2>/dev/null | wc -l) byte(s)"
    [[ $hud_eq -eq 0 ]] && echo "[runahead-ident]   2D canonical: runahead$hud_ra vs$hud_cn"
    [[ "$rex_hud_eq" == 0 ]] && echo "[runahead-ident]   2D re-extract: runahead$rhud_ra vs$rhud_cn"
    [[ "$verdict" == FAIL ]] && echo "[runahead-ident]   led $RA_PNG vs $CMP_PNG; re-extract $RXR_PNG vs $RXC_PNG"
done < "$MANIFEST"

if [[ $rows -eq 0 ]]; then
    echo "[runahead-ident] game=$GAME VACUOUS: no row ran (filter '$FILTER')"
    exit 1
fi
echo "[runahead-ident] game=$GAME rows=$rows verdict=$([[ $fail -eq 0 ]] && echo PASS || echo FAIL)"
exit $fail
