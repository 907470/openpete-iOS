#!/usr/bin/env bash
# check_runahead_music.sh - a player hears the same music with runahead and without.
#
# Two headless runs of the game's attract demo, one without runahead and one
# under --runahead 3: Spyro 1 to VBLANK 20000, five tracks, or Spyro 2 to 10200,
# seven. Each writes its mix (OPENPETE_AUDIO_DUMP), and
# tests/harness/runahead_music.py requires that they are the same sample for
# sample. In Spyro 1 they may differ at four named places, of a VBLANK at most:
# there a speculation that left gameplay is adopted and the next track's start is
# held to the next committed tick. A speculation that reaches a track's first
# sector and leaves it in the SPU's CD input when it is rolled back brings the
# track in early and leaves a gap for each of its first sectors.
#
# Engagement: the run with runahead must have armed it and must have taken
# music back with a rollback at least once; the mix without runahead must hold
# three tracks and no gap. Otherwise the row is VACUOUS.
#
# Usage: tests/harness/check_runahead_music.sh [--game spyro-1|spyro-2]
#                                               [--build-dir=DIR] [--help]
# Exit 0 PASS, 1 FAIL or VACUOUS, 2 a wrong argument, 64 SKIP (binary, disc,
# python3 or numpy missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

GAME=spyro-1
while [[ $# -gt 0 ]]; do
    case "$1" in
        --game) GAME="${2:-}"; shift;;
        --build-dir=*) PG_BUILD_DIR="${1#--build-dir=}";;
        -h|--help) sed -n '2,/^set -u/{/^#/p}' "$0"; exit 0;;
        *) echo "runahead-music: unknown argument: $1" >&2; exit 2;;
    esac
    shift
done
case "$GAME" in
    spyro-1) LAST=20000;;
    spyro-2) LAST=10200;;
    *) echo "runahead-music: --game is spyro-1 or spyro-2, not '$GAME'" >&2; exit 2;;
esac
pg_resolve "$GAME"
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] || { echo "runahead-music: SKIP (binary or disc missing)"; exit 64; }
python3 -c 'import numpy' 2>/dev/null || { echo "runahead-music: SKIP (python3 or numpy missing)"; exit 64; }
python3 tests/harness/runahead_music.py --self-test > /dev/null || { echo "runahead-music: FAIL (the judge's self-test)"; exit 1; }

OUT="${PG_BUILD_DIR:-build/linux-release}/runahead-music/$GAME"
mkdir -p "$OUT"
PG_CAPTURE_TIMEOUT=1700
for depth in 0 3; do
    mix="$PWD/$OUT/depth-$depth.pcm"
    [[ "$OUT" = /* ]] && mix="$OUT/depth-$depth.pcm"
    PG_CAPTURE_ENV=("OPENPETE_AUDIO_DUMP=$mix")
    pg_capture "$OUT/depth-$depth.log" "$mix" -- --mods "" --frame-limit "$LAST" --runahead "$depth" ||
        { echo "runahead-music: FAIL (the run at depth $depth; see $OUT/depth-$depth.log)"; exit 1; }
done

line="$(python3 tests/harness/runahead_music.py "$GAME" "$OUT/depth-0.pcm" "$OUT/depth-3.pcm")"; rc=$?
taken="$(sed -n 's/.*music pushes taken back with a rollback: \([0-9]*\).*/\1/p' "$OUT/depth-3.log")"
if [[ $rc = 0 ]] && { [[ "${taken:-0}" = 0 ]] || ! grep -q 'armed: leading presentation by' "$OUT/depth-3.log"; }; then
    line="${line/verdict=PASS/verdict=VACUOUS}"
fi
echo "[runahead-music] game=$GAME depth=3 taken_back=${taken:--} $line"
rm -f "${OUT:?}/depth-0.pcm" "${OUT:?}/depth-3.pcm"
[[ "$line" == *verdict=PASS ]]
