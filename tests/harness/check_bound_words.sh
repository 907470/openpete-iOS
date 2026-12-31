#!/usr/bin/env bash
# A texel filter announced by another thread in the middle of a compose: the
# texel-bound words are written only into a run reserved for them.
#
# A compose reserves the words' host run for its scene and fills it after the
# scene is packed. rhi_announce_tex_forms runs on any thread, so the filter
# can turn on between the two; a compose that asked twice would skip the
# reserve and still write, past a run an earlier, smaller scene sized.
# OPENPETE_BOUND_WORDS_PLANT (native_render.c words_plant_before) makes that
# order without a thread, on every compose after the first.
#
# One headless run per leg, captures at a small scene and at a level with the
# terrain drawn uncached:
#   late   the announcement after the reserve: no compose writes words into a
#          run too small for them, and none is refused
#   force  the compose's answer turned over as well: cz_words_upload refuses,
#          and no compose overruns
# Engagement: at least one compose whose textured block exceeds the run
# (over), without which the leg fails as VACUOUS.
#
# Usage: tests/harness/check_bound_words.sh [--game SLUG] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary or disc).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" ARGS=()
pg_only "--game: --game= --out:" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans FRAME=1900 ;;
    spyro-2) LEVEL=glimmer FRAME=2473 ;;
    spyro-3) LEVEL=sunrise_spring FRAME=1900 ;;
    *) echo "[bound-words] SKIP: no level for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[bound-words] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[bound-words] SKIP: no disc at $PG_DISC"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-bound-words.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"' EXIT
fail=0

for leg in late force; do
    log="$WORK/$leg.log"
    PG_CAPTURE_ENV=("OPENPETE_BOUND_WORDS_PLANT=$leg")
    PG_CAPTURE_TIMEOUT=600
    pg_capture "$log" "" -- --mute 1 --vibration 0 --no-card --skip-to-level "$LEVEL" \
        --lod extended --terrain-cache 0 --screenshot-native-only \
        --screenshot-on-frame "200,$FRAME" --screenshot-output "$WORK/$leg.{n}.png" \
        --frame-limit $((FRAME + 10))
    rc=$?
    plant="$(grep -a '^bound-words-plant: ' "$log")"
    composes=0 over=0 overrun=0 refused=0
    [[ "$plant" =~ composes=([0-9]+)\ over=([0-9]+)\ overrun=([0-9]+) ]] &&
        { composes="${BASH_REMATCH[1]}" over="${BASH_REMATCH[2]}" overrun="${BASH_REMATCH[3]}"; }
    [[ "$(grep -a '^bound-words: ' "$log")" =~ refused=([0-9]+) ]] && refused="${BASH_REMATCH[1]}"
    want=0
    [ "$leg" = force ] && want="$over"
    why=""
    if [ "$rc" != 0 ]; then why="the run ended with rc $rc"
    elif [ "$over" = 0 ]; then why="VACUOUS: no scene exceeds the run the first compose sized"
    elif [ "$overrun" != 0 ]; then why="$overrun compose(s) wrote words past the run"
    elif [ "$refused" != "$want" ]; then why="$refused upload(s) refused, $want expected"
    fi
    echo "[bound-words] $GAME $leg: composes=$composes over=$over overrun=$overrun refused=$refused ${why:+FAIL: $why (log $log)}"
    [ -z "$why" ] || fail=1
done
[ "$fail" = 0 ] && echo "[bound-words] $GAME PASS" || echo "[bound-words] $GAME FAIL"
exit "$fail"
