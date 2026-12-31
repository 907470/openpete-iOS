#!/usr/bin/env bash
# check_shadow_player_weight.sh - the player's smooth shadow darkens the ground
# about as much as the game's own.
#
# The smooth shadow is projected down onto the ground that is drawn, over a limited
# depth. Where the drawn ground lies deeper than that below the ground the game
# found, it draws nothing, while the fan is drawn on its own surface.
#
# Input: games/<slug>/corpus/shadow-player-weight-corpus.manifest, rows
#   <bk2> | <vbl>[,<vbl>...]
# of tick presents.
#
# Three runs per row: without the player's shadow (OPENPETE_SHADOW_PLAYER=0),
# with the fan and with the smooth outline (--shadow-quality classic, high). A
# shadow's weight is the sum over all pixels and channels of what it takes from
# the picture without it. Per VBL (shadow_player_weight.py):
#   - the fan's weight is at least FLOOR (else VACUOUS);
#   - the smooth shadow's weight lies between LEAST and MOST times the fan's.
#
# Usage: tests/harness/check_shadow_player_weight.sh [--game SLUG] [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, VACUOUS, an incomplete capture or a missing corpus
# manifest, 64 SKIP (binary, disc, bk2, python3, numpy or Pillow missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

pg_only "--game: --game= --build-dir=" "$@" || exit 2
for a in "$@"; do
    case "$a" in --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";; esac
done
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"

FLOOR=20000 LEAST=0.7 MOST=1.4
MANIFEST="$(pg_corpus_manifest "$GAME" shadow-player-weight-corpus.manifest)"
pg_manifest "$MANIFEST" line
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "shadow-player-weight: SKIP (binary or disc missing)"; exit 64; }
python3 -c 'import numpy, PIL' 2>/dev/null ||
    { echo "shadow-player-weight: SKIP (python3, numpy or Pillow missing)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/shadow-player-weight/$GAME"
mkdir -p "$OUT"

# $1: off, classic or high; $2: the row's tag; $3: its movie; $4: its VBLs.
run_leg() {
    local dir="$OUT/$2-$1" last="${4##*,}"
    mkdir -p "$dir"
    find "${dir:?}" -maxdepth 1 -name '*.png' -delete
    local quality="$1" player=1
    [[ "$1" != off ]] || { quality=classic; player=0; }
    PG_CAPTURE_ENV=(OPENPETE_SHADOW_PLAYER="$player")
    PG_CAPTURE_TIMEOUT=600
    pg_capture "$dir.log" "$dir/$last-vk.png" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original --shadow-quality "$quality" \
        --bk2 "$3" --screenshot-native-only --screenshot-on-frame "$4" \
        --screenshot-output "$dir/{n}.png" --frame-limit $((last + 3))
}

fail=0 rows=0
while IFS= read -r line; do
    line="${line%%#*}"
    [[ -n "${line// /}" ]] || continue
    IFS='|' read -r bk2 vbls <<<"$line"
    bk2="${bk2// /}"; vbls="${vbls// /}"
    movie="$PG_BK2_DIR/$bk2" tag="${bk2%.bk2}"
    [[ -f "$movie" ]] || { echo "shadow-player-weight: SKIP ($movie missing)"; exit 64; }
    rows=$((rows + 1)) rc=0
    for leg in off classic high; do
        run_leg "$leg" "$tag" "$movie" "$vbls" </dev/null || rc=$?
    done
    if (( rc )); then
        echo "shadow-player-weight: FAIL (row $bk2: capture incomplete, rc=$rc; see $OUT)"
        fail=1; continue
    fi
    python3 tests/harness/shadow_player_weight.py "$GAME" "$bk2" "$vbls" "$OUT/$tag" \
        "$FLOOR" "$LEAST" "$MOST" || fail=1
done <"$MANIFEST"

if (( rows == 0 )); then
    echo "shadow-player-weight: FAIL ($MANIFEST has no rows)"; exit 1
fi
exit $fail
