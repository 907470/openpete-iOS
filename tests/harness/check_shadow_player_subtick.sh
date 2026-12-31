#!/usr/bin/env bash
# check_shadow_player_subtick.sh - sub-tick pose of the player's ground shadow.
#
# An intermediate present at VBL F shows the player between the tick before
# (alpha 0) and the current one (alpha 1), and his shadow has to stand in the
# same pose: its turn, its rim heights and its silhouette. A shadow whose
# pose steps with the tick shows the current tick's fan at every alpha.
#
# Instrument (stderr), OPENPETE_SHADOW_PLAYER_TRACE=1:
#   [shadow-fan f=<VBL>] leg=canon|inter mask=<hex> shrunk=<0|1> yaw=<e>
#                        body=<e> p=<x>,<y>,<up>;... (16 points)
# read back from the block the feed hands the renderer. The points are world
# offsets from the fan's anchor, so neither the camera's nor the player's
# travel is in them. yaw is the horizontal direction of point 0 and body the
# avatar's shown yaw, in 256ths of a turn. The tick presents at F-3 and F-1
# are the ends of the interval the present at F stands in.
#   [shadow-ground f=<VBL>] leg= fan= gap= opaque= lies= points=<n>
# tells on how many of its points that fan lies on see-through ground (ice).
#
# Input: games/<slug>/corpus/shadow-player-subtick-corpus.manifest, rows
#   <bk2> | <lo>-<hi> | turns=<n> snaps=<n> [ground=<n>]
# The span holds intermediate-present VBLs, two apart. A leg turns when the
# avatar's yaw differs by TURN or more between its two ticks. turns is the
# floor on their number: below it the row is VACUOUS. snaps is the exact
# number of legs across which the three-quarter scale changes. ground is the
# floor on the legs whose two ticks both lie on see-through ground.
#
# Three runs per row, at alpha 0, 0.5 and 1. Per leg:
#   start     alpha 0: every ring point within LIMIT world units of F-3's
#   end       alpha 1: every ring point equals F-1's as printed
#   between   alpha 0.5: the yaw within YAWTOL of the middle of the fan's own
#             two ticks, and each point's length within LIMIT of the mean of
#             its two ends. On a leg whose fan and avatar turn alike from tick
#             to tick (tied) the yaw is held to the avatar's shown yaw too;
#             in the air the game gives the shadow a turn of its own
#   ground    on a leg whose two ticks lie on see-through ground, the present
#             lies on it at every alpha
# A snap leg is a case of its own: the game changes the scale at once, so the
# newer tick's scale stands at every alpha. Its start and between comparisons
# take F-3's points at the newer scale.
#
# --quality=high draws the fan with its smooth outline (--shadow-quality high) and
# judges that in place of the ring, from the line's " edge=" field: the map from the
# ground to the outline's plane and the sixteen radii its curve runs over. A radius
# along its own direction, taken back to the ground, is a point of the outline. Per
# leg:
#   fit       on both ticks: every point within LIMIT of the printed ring's
#   start     alpha 0: every point within LIMIT of F-3's
#   even      alpha 0.5: every radius the mean of its two ticks', within 0.01
#   half      alpha 0.5: every point within HALFTOL of the ring's shown at alpha
#             0.5. The two are turned differently, so they differ
#   end       alpha 1: every point F-1's
# On a snap leg F-3's points and radii are taken at the newer scale. What the curve
# does between the points is shadow_outline_test's.
#
# Verdict line per row:
#   [shadow-player-subtick] game=<g> bk2=<b> legs=<n> turning=<n> tied=<n> snaps=<n>
#       ground=<n> start=<units> between=<units> yaw=<e> end=<units> verdict=PASS|FAIL
#   with quality=high after bk2, and fit, start, even, half, end
#
# Usage: tests/harness/check_shadow_player_subtick.sh [--game SLUG]
#          [--build-dir=DIR] [--quality=high]
# Exit 0 PASS, 1 FAIL, VACUOUS or a missing corpus manifest, 64 SKIP (binary,
# disc, bk2 or python3 missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

QUALITY=classic
pg_only "--game: --game= --build-dir= --quality=" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --quality=classic|--quality=high) QUALITY="${a#--quality=}";;
        --quality*) echo "shadow-player-subtick: --quality=classic or --quality=high" >&2; exit 2;;
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
    esac
done

GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"

LIMIT=1.0 YAWTOL=0.25 TURN=2
HALF=()   # HALFTOL, given to the judge for the smooth outline alone
[[ "$QUALITY" == classic ]] || HALF=(4.0)
MANIFEST="$(pg_corpus_manifest "$GAME" shadow-player-subtick-corpus.manifest)"
pg_manifest "$MANIFEST" line
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "shadow-player-subtick: SKIP (binary or disc missing)"; exit 64; }
python3 -c '' 2>/dev/null || { echo "shadow-player-subtick: SKIP (python3 missing)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/shadow-player-subtick/$GAME"
[[ "$QUALITY" == classic ]] || OUT+="-$QUALITY"
mkdir -p "$OUT"

# One run of a row at one alpha. The screenshots are the capture requests that
# make the intermediate presents exist headless; the last one is asserted.
run_alpha() {
    local alpha="$1" tag="$2" movie="$3" vbls="$4" last="$5"
    local dir="$OUT/$tag-a$alpha"
    mkdir -p "$dir"
    find "${dir:?}" -maxdepth 1 -name '*.png' -delete
    PG_CAPTURE_ENV=(OPENPETE_SHADOW_PLAYER_TRACE=1 OPENPETE_INTERMEDIATE_ALPHA="$alpha")
    PG_CAPTURE_TIMEOUT=600
    pg_capture "$OUT/$tag-a$alpha.log" "$dir/i__$last-vk.png" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --shadow-quality "$QUALITY" \
        --bk2 "$movie" --screenshot-native-only \
        --screenshot-intermediate-on-frame "$vbls" \
        --screenshot-output "$dir/i__{n}.png" \
        --frame-limit $((last + 10))
}

fail=0 rows=0
while IFS= read -r line; do
    line="${line%%#*}"
    [[ -n "${line// /}" ]] || continue
    IFS='|' read -r bk2 span keys <<<"$line"
    bk2="${bk2// /}"; span="${span// /}"
    movie="$PG_BK2_DIR/$bk2"
    [[ -f "$movie" ]] || { echo "shadow-player-subtick: SKIP ($movie missing)"; exit 64; }
    rows=$((rows + 1))
    lo="${span%-*}" hi="${span#*-}" tag="${bk2%.bk2}-${span%-*}" vbls=""
    if (( (hi - lo) % 2 != 0 || hi < lo + 2 )); then
        echo "shadow-player-subtick: FAIL (row $bk2: span $span is not lo-hi with hi = lo + 2k)"; exit 1
    fi
    for ((f = lo; f <= hi; f += 2)); do vbls+="${vbls:+,}$f"; done
    rc=0
    for alpha in 0 0.5 1; do
        run_alpha "$alpha" "$tag" "$movie" "$vbls" "$hi" </dev/null || rc=$?
    done
    if (( rc )); then
        echo "shadow-player-subtick: FAIL (row $bk2: capture incomplete, rc=$rc; see $OUT)"
        fail=1; continue
    fi
    python3 tests/harness/shadow_player_subtick.py "$GAME" "$bk2" "$lo" "$hi" "$keys" \
        "$LIMIT" "$YAWTOL" "$TURN" "$OUT/$tag-a0.log" "$OUT/$tag-a0.5.log" "$OUT/$tag-a1.log" "${HALF[@]}" || fail=1
done <"$MANIFEST"

if (( rows == 0 )); then
    echo "shadow-player-subtick: FAIL ($MANIFEST has no rows)"; exit 1
fi
exit $fail
