#!/usr/bin/env bash
# check_terrain_store_reads.sh - the retained-terrain vertex stage reads the
# previous-tick store only for sectors its state draws.
#
# A terrain draw joins spans across small gaps and takes in every chunk that
# mixes tiers, so the vertex stage also runs on records of sectors the bound
# state does not draw. Such a sector's state words need not name a live store
# unit; a stage that reads the store through them before it tests the sector
# can read gigabytes past the buffer, which loses the device on some GPUs and
# goes unnoticed on the rest.
#
# Per row of games/<game>/corpus/terrain-store-reads.manifest, two headless
# captures on the software rasterizer. Both poison the colour-table and
# position-ring units of every undrawn sector slot of the bound state
# (native_terrain_cache.c tc_store_poison), and each vertex writes a
# store-read record, killed ones included: how many of its reads lay past
# the store, through which kind of unit, and whether its sector was drawn
# (terrain.vert PREV_W and rb_store).
#   shipped  OPENPETE_TERRAIN_STORE_CHECK=1, the shipped stages: expected 0
#            bad reads
#   control  OPENPETE_TERRAIN_STORE_CHECK=2, the same stages with the sector
#            test after the fetches (TERRAIN_FETCH_FIRST): expected nonzero,
#            the proof a read ahead of the test is seen
# A row is there for one kind, coltab or ring. It is engaged when the stage
# ran on undrawn records of that kind and the control made bad reads through
# it. The contract line counts the drawn sectors whose records read a colour
# table while their state names none: the stage draws those black instead of
# faulting, so nothing else would show them. Expected 0, engaged on a coltab
# row by the drawn colour-table sectors.
#
# The stage reads the store in one place, PREV_W; a read spelled around it
# would not be recorded, so any other read in terrain.vert fails the check.
#
# Usage:
#   tests/harness/check_terrain_store_reads.sh [--game SLUG] [--filter SUBSTR]
#       [--out DIR] [--build-dir=DIR]
# OPENPETE_SHADER_DIR=<dir of .spv> grades other stages than the embedded
# ones; the header line names it.
# Exit 0 PASS: every row passes and both kinds have a row. 1 FAIL: a bad read
# in a shipped arm, a drawn sector without its colour table, a read outside
# PREV_W, or a missing capture. 2 VACUOUS: a row not engaged for its kind, or
# a kind without a row. 64 SKIP (no manifest, binary, disc or numpy).
set -u

# Unattended launcher: every run this script starts is silenced.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

BUILD_DIR=build/linux-release
OUT="" FILTER=""
prev=""
pg_only "--game: --game= --build-dir= --out= --out: --filter= --filter:" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD_DIR="${a#*=}";;
        --out=*)       OUT="${a#*=}";;
        --filter=*)    FILTER="${a#*=}";;
    esac
    case "$prev" in
        --out) OUT="$a";; --filter) FILTER="$a";;
    esac
    prev="$a"
done

GAME="$(pg_parse_game "$@")" || exit 2
PG_BUILD_DIR="$BUILD_DIR"
pg_resolve "$GAME" || exit 64
MAN="$PG_CORPUS_DIR/terrain-store-reads.manifest"
TOOL=tools/terrain_readback.py
STAGE=core/rhi/shaders/terrain.vert
[[ -f "$MAN" ]] || { echo "store-reads: SKIP (no manifest at $MAN)"; exit 64; }
[[ -x "$PG_BIN"  ]] || { echo "store-reads: SKIP (no binary at $PG_BIN)"; exit 64; }
[[ -f "$PG_DISC" ]] || { echo "store-reads: SKIP (no disc at $PG_DISC)"; exit 64; }
python3 -c 'import numpy' 2>/dev/null || { echo "store-reads: SKIP (python3 or numpy missing)"; exit 64; }
[[ -n "$OUT" ]] || OUT="$BUILD_DIR/terrain-store-reads/$PG_GAME"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd -P)"

# Capture one arm of a row; pg_capture deletes the dump before the run and
# fails when the run wrote none.
leg() {  # tag level path vbl mode
    local tag="$1" level="$2" path="$3" vbl="$4" mode="$5"
    local -a PG_SKIP_ARGS=()
    pg_skip_args "$level"
    rm -f "${OUT:?}/$tag.png" "${OUT:?}/$tag-vk.png"
    # shellcheck disable=SC2034  # read by pg_capture
    PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_TERRAIN_STORE_CHECK=$mode")
    # shellcheck disable=SC2034  # read by pg_capture
    PG_CAPTURE_TIMEOUT=600
    pg_capture "$OUT/$tag.log" "$OUT/$tag-readback.bin" -- \
        --no-card --mute 1 --vibration 0 --mods "" --renderer vk --lod extended --aspect 4:3 \
        "${PG_SKIP_ARGS[@]}" --freecam-path "$path" \
        --screenshot-native-only --screenshot-on-frame "$vbl" --screenshot-output "$OUT/$tag.png" \
        --frame-limit $((vbl + 5)) --max-runtime-seconds 540
}

fail=0 vacuous=0 rows=0
echo "[store-reads] game=$PG_GAME manifest=$MAN stages=${OPENPETE_SHADER_DIR:-embedded}"
stray="$(grep -n 'prevRec\.' "$STAGE" | grep -vF -e '#define PREV_W(cls, i) prevRec.w[i]' \
    -e 'if (i < uint(prevRec.w.length())) return prevRec.w[i];')"
if [[ -n "$stray" ]]; then
    echo "[store-reads] FAIL $STAGE reads the store outside PREV_W:"
    echo "$stray"
    fail=1
fi

# The manifest is read into arrays before any run: a child that inherits the
# loop's stdin would eat the rows it has not reached yet.
LEVELS=(); PATHS=(); VBLS=(); KINDS=()
while IFS='|' read -r level path vbl kind _; do
    level="$(tr -d ' \t' <<<"$level")"
    [[ -z "$level" || "${level:0:1}" == "#" ]] && continue
    [[ -n "$FILTER" && "$level" != *"$FILTER"* ]] && continue
    LEVELS+=("$level")
    PATHS+=("$(sed 's/^[[:space:]]*//; s/[[:space:]]*$//' <<<"$path")")
    VBLS+=("$(tr -d ' \t' <<<"$vbl")")
    KINDS+=("$(tr -d ' \t' <<<"$kind")")
done < "$MAN"

for i in "${!LEVELS[@]}"; do
    row="${LEVELS[$i]}_${KINDS[$i]}"
    rows=$((rows + 1))
    ok=1
    leg "${row}__shipped" "${LEVELS[$i]}" "${PATHS[$i]}" "${VBLS[$i]}" 1 || ok=0
    leg "${row}__control" "${LEVELS[$i]}" "${PATHS[$i]}" "${VBLS[$i]}" 2 || ok=0
    if [[ $ok == 0 ]]; then
        echo "[store-reads] row=$row NO-CAPTURE (logs in $OUT)"
        fail=1
        continue
    fi
    python3 "$TOOL" store --row "$row" --kind "${KINDS[$i]}" \
        "$OUT/${row}__shipped-readback.bin" "$OUT/${row}__control-readback.bin"
    case $? in
        0) ;;
        2) vacuous=1;;
        *) fail=1;;
    esac
done
for kind in coltab ring; do
    [[ " ${KINDS[*]} " == *" $kind "* ]] && continue
    echo "[store-reads] kind=$kind has no row"
    vacuous=1
done

verdict=PASS rc=0
if   [[ $fail -ne 0 ]];    then verdict=FAIL rc=1
elif [[ $vacuous -ne 0 ]]; then verdict=VACUOUS rc=2
fi
echo "[store-reads] game=$PG_GAME rows=$rows verdict=$verdict"
exit $rc
