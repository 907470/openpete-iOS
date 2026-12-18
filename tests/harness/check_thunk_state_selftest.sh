#!/usr/bin/env bash
# tests/harness/check_thunk_state_selftest.sh - the PSYQ thunk latch pack's
# round trip on one game.
#
# Run: one headless boot under OPENPETE_THUNK_STATE_SELFTEST=1 with
# --no-card. At the game's first ResetGraph the pack is saved, every latch
# scrambled, saved again, the first image loaded and saved a third time;
# the process exits 0 on pass, 3 on failure.
#
# Pass criterion: exit 0 and the log line
#   thunk-state selftest: PASS (... scramble changed 54/54 fields, ...)
# 54 is the pack's 62 words less the version and the 7 reserved words; a
# field counts as changed only when the scramble altered it (words 55 and
# 58: every bit), so an unchanged field names a latch the round trip cannot
# see. A run that never reached the selftest prints no such line and fails.
#
# Usage: tests/harness/check_thunk_state_selftest.sh [--game SLUG]
#                                                    [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, 64 SKIP (binary or disc missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}" ;;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME" || exit 64
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" thunk-state-selftest || exit 75

if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

WANT="scramble changed 54/54 fields"
OUT="${TMPDIR:-/tmp}/openpete-thunk-state-selftest.$$"
mkdir -p "$OUT"
trap 'rm -rf "${OUT:?}"' EXIT
LOG="$OUT/run.log"

PG_CAPTURE_ENV=(OPENPETE_THUNK_STATE_SELFTEST=1)
PG_CAPTURE_TIMEOUT=300
pg_capture "$LOG" "" -- --no-card --mute 1 --frame-limit 600 </dev/null
rc=$?

line="$(grep -m1 'thunk-state selftest:' "$LOG")"
echo "[$PG_GAME] ${line:-no selftest line} (exit $rc)"
if [ "$rc" -ne 0 ] || [[ "$line" != *"thunk-state selftest: PASS"* ]] ||
   [[ "$line" != *"$WANT"* ]]; then
    echo "thunk-state selftest [$PG_GAME]: FAIL"
    tail -n 20 "$LOG"
    exit 1
fi
echo "thunk-state selftest [$PG_GAME]: PASS"
