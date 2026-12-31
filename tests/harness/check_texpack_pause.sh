#!/usr/bin/env bash
# check_texpack_pause.sh - a level's texture block keeps its texture-pack
# identity through a pause.
#
# A level's textures arrive as uploads of 512x256 halfwords, and a pack file
# or a dump row names them through the registry entry of that upload. The
# pause screens of Spyro 1 and Spyro 2 write over a part of the first block
# and write the saved bytes back in a rect of its own when they close.
#
# Two headless replays of the game's pause-unpause.bk2, one ended inside the
# first pause and one after it closed, each printing the registry at exit
# (OPENPETE_TEXPACK_DUMP_REGISTRY) and logging every VRAM write
# (OPENPETE_TEXPACK_CENSUS):
#   paused  the block's entry is live, with its overwritten part named.
#   after   the block's entry is live with the same hash, no part of it is
#           overwritten, and no other entry lies on it.
# Engagement: the paused log holds the pause's upload and no give-back, the
# after log both; a movie that no longer pauses there is a VACUOUS FAIL. A
# build whose registry drops an entry at its first partial overwrite holds
# no entry of the block in either run.
#
# Usage: tests/harness/check_texpack_pause.sh [--game SLUG]
# KEEP_OUT=1 keeps the run directory and prints its path.
# Exit: 0 pass, 1 failures, 64 skip (no binary, no disc, or a game without a row), 75 build lock.
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

pg_only "--game: --game=" "$@" || exit 2
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" texpack-pause || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

# PAUSED, AFTER: the VBL each run ends at. OVER: an upload only the pause
# makes. BACK: the upload that puts the saved bytes back.
ARGS=()
case "$GAME" in
    spyro-1) PAUSED=1710 AFTER=1790 OVER="load 576,0 64x224 " BACK="load 512,0 256x225 " ;;
    spyro-2) PAUSED=2100 AFTER=2250 OVER="load 512,128 192x64 " BACK="load 512,0 256x224 "
             ARGS=(--skip-to-level summer_forest) ;;
    *) echo "SKIP: no pause row for $GAME"; exit 64 ;;
esac

OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-texpack-pause.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT
PG_CAPTURE_TIMEOUT=900
PG_CAPTURE_ENV=(OPENPETE_HEADLESS_NATIVE=1 OPENPETE_TEXPACK_CENSUS=1 OPENPETE_TEXPACK_DUMP_REGISTRY=1)

fail=0
bad() { echo "$*"; fail=1; }

for leg in paused after; do
    [ "$leg" = paused ] && end=$PAUSED || end=$AFTER
    pg_capture "$OUT/$leg.log" "" -- --renderer vk --no-card --mute 1 "${ARGS[@]}" \
        --bk2 "games/$GAME/bk2/pause-unpause.bk2" --frame-limit "$end" ||
        { bad "$leg: run exited nonzero FAIL (see $OUT/$leg.log)"; continue; }
    over=$(grep -acF "$OVER" "$OUT/$leg.log")
    back=$(grep -acF "$BACK" "$OUT/$leg.log")
    want=0; [ "$leg" = after ] && want=1
    if [ "$over" -ne 1 ] || [ "$back" -ne "$want" ]; then
        bad "$leg: $over pause uploads (want 1), $back give-backs (want $want) VACUOUS FAIL"
        continue
    fi
    # The registry's entries at x 512 and up in the first block's rows.
    grep -aE '^\[texpack\] entry (5[1-9][0-9]|[6-9][0-9]{2}|10[0-9]{2}),([0-9]{1,2}|1[0-9]{2}|2[0-4][0-9]|25[0-5]) ' \
        "$OUT/$leg.log" > "$OUT/$leg.entries"
    block="$(grep -E '^\[texpack\] entry 512,0 512x256 ' "$OUT/$leg.entries")"
    n=$(wc -l < "$OUT/$leg.entries")
    if [ -z "$block" ]; then bad "$leg: no entry of the level block, $n others on it FAIL"; continue; fi
    printf '%s\n' "$block" | sed -n 's/.* thash=\([0-9a-f]*\).*/\1/p' > "$OUT/$leg.hash"
    if [ "$leg" = paused ]; then
        case "$block" in
            *" overwritten=512,"*) echo "paused: ${block#* } PASS" ;;
            *) bad "paused: ${block#* }: the pause's part is not named FAIL" ;;
        esac
    elif [ "$n" -ne 1 ] || [[ "$block" == *overwritten=* ]]; then
        bad "after: ${block#* }, $n entries on the block (want 1, whole) FAIL"
    elif ! cmp -s "$OUT/paused.hash" "$OUT/after.hash"; then
        bad "after: ${block#* }: not the hash the paused run holds FAIL"
    else
        echo "after: ${block#* } PASS"
    fi
done
[ $fail = 0 ] && echo "check_texpack_pause ($GAME): ALL PASS" || echo "check_texpack_pause ($GAME): FAIL"
exit $fail
