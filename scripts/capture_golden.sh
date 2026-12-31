#!/usr/bin/env bash
# scripts/capture_golden.sh --game GAME --recipe RECIPE [--out PATH] - capture
# an oracle golden from the reference emulator (scripts/setup_reference.sh).
#
# The recipe names the reference (REFERENCE), the golden, the disc, the region
# manifest, the anchor and the recorder's options (CAPTURE_ARGS, the options of
# tools/reference/ares/host.cpp). The capture is written to a hidden directory
# beside the golden and moved into place with its manifest
# (tools/reference/golden_manifest.py) once complete, so a stopped capture
# leaves no golden. An existing golden is never replaced: --out names a file in
# a new folder. A finished folder may be made read-only (chmod u-w), so that no file in
# it is replaced or deleted by mistake; a capture into it is refused. A golden that lies where the recipe names it, under this checkout's
# tests/golden, gets its line in baselines/oracle/goldens.sha256, to be reviewed with
# the change that needed the capture; the gate takes no other recording. One made
# elsewhere, for a comparison, leaves the list alone.
#
# Inputs: OPENPETE_BIOS, the SCPH-1001 image (default
# .tools/pcsx-redux/scph1001.bin); OPENPETE_DISC in place of the recipe's.
# Exit: 0 captured; 1 the capture failed; 64 a missing or refused input.
set -euo pipefail
cd "$(dirname "$0")/.."
refuse() { echo "[capture-golden] refusing: $*" >&2; exit 64; }

GAME="" RECIPE="" OUT=""
while (( $# )); do
    case "$1" in
        --game) GAME="${2:?}"; shift 2 ;;
        --recipe) RECIPE="${2:?}"; shift 2 ;;
        --out) OUT="${2:?}"; shift 2 ;;
        *) refuse "unknown option $1" ;;
    esac
done
[[ -n "$GAME" && -f "$RECIPE" ]] || refuse "--game and an existing --recipe are required"
REFERENCE="" GOLDEN="" FRAMES="" DISC="" MANIFEST="" ANCHOR_PC="" CAPTURE_ARGS=()
# shellcheck disable=SC1090
source "$RECIPE"
OUT="${OUT:-$GOLDEN}"
DISC="${OPENPETE_DISC:-$DISC}"
BIOS="${OPENPETE_BIOS:-.tools/pcsx-redux/scph1001.bin}"
# shellcheck source=scripts/lib/reference.sh
source scripts/lib/reference.sh
op_reference "$REFERENCE" || exit 64
[[ -f "$BIOS" ]] || refuse "no SCPH-1001 BIOS at $BIOS (OPENPETE_BIOS)"
[[ -f "$DISC" ]] || refuse "no disc at $DISC (OPENPETE_DISC)"
[[ -d "$(dirname "$OUT")" ]] || mkdir -p "$(dirname "$OUT")"
# One capture into a folder at a time, held until this one ends: the files of
# two would mix.
exec 7< "$(dirname "$OUT")"
flock -n 7 || refuse "another capture into $(dirname "$OUT") is running"
[[ ! -e "$OUT" ]] || refuse "$OUT exists and is never replaced; name a file in a new folder with --out"
[[ -z "$(compgen -G "$OUT.*")" ]] || refuse "$OUT is gone but its sidecars are there, and none is replaced; name a file in a new folder with --out"
[[ -w "$(dirname "$OUT")" ]] || refuse "$(dirname "$OUT") is read-only, which keeps its goldens from being replaced; to add this one, chmod u+w the folder and chmod u-w it afterwards, or name a file in a new folder with --out"
BIN=third_party/reference/build/reference-capture
[[ -x "$BIN" ]] || refuse "$BIN is not built (scripts/setup_reference.sh)"
[[ "$("$BIN" --id)" == "$REF_ID" ]] || refuse "$BIN was built from other sources (id $("$BIN" --id), tree $REF_ID); run scripts/setup_reference.sh"

WORK="$(mktemp -d "$(dirname "$OUT")/.capture.XXXXXX")"
trap 'rm -rf "${WORK:?}"' EXIT
mkdir "$WORK/golden" "$WORK/in"
python3 tools/gen_state_regions.py --manifest "$MANIFEST" --out-flat "$WORK/in/regions.flat"
op_reference_lists "$GAME" "$WORK/in" "${CAPTURE_ARGS[@]}"
# The reference opens the track file by the name in the cue, openpete falls
# back to the one named like the cue: where the first is not there, the
# reference gets a link of that name beside a copy of the cue.
REF_DISC="$DISC"
TRACK="$(sed -n 's/^[[:space:]]*FILE "\(.*\)" BINARY.*/\1/p' "$DISC" | tr -d '\r')"
if [[ ! -f "$(dirname "$DISC")/$TRACK" ]]; then
    BESIDE="$(realpath "${DISC%.*}.bin")"
    [[ -f "$BESIDE" && -n "$TRACK" && "$TRACK" != *[/$'\n']* ]] || refuse "$DISC names '$TRACK', which is not there, and $BESIDE cannot stand in for it"
    mkdir "$WORK/in/disc"
    ln -s "$BESIDE" "$WORK/in/disc/$TRACK"
    REF_DISC="$WORK/in/disc/disc.cue"
    cp "$DISC" "$REF_DISC"
fi
LISTS=()
for f in "${REF_LISTS[@]}"; do LISTS+=(--list "$f"); done
LIST_ARGS=()
(( ${#REF_LISTS[@]} )) && LIST_ARGS=(--library-spans "${REF_LISTS[0]}" --self-entries "${REF_LISTS[1]}")
# shellcheck source=scripts/lib/timing_gate.sh
source scripts/lib/timing_gate.sh
op_timing_gate "capture $GAME"
NAME="$(basename "$OUT")"
# The card and the movie are read from copies taken now, and the manifest holds
# the copies' digests: the file a recipe names may change while the passes run.
RUN_WITH=("${CAPTURE_ARGS[@]}") TAKEN=()
for (( i = 0; i + 1 < ${#CAPTURE_ARGS[@]}; i++ )); do
    case "${CAPTURE_ARGS[i]}" in --card-import|--bk2) ;; *) continue ;; esac
    FROM="${CAPTURE_ARGS[i + 1]}" COPY="$WORK/in/taken${CAPTURE_ARGS[i]}"
    # A card the recipe can write is written here, as the gate does.
    [[ -f "$FROM" || "$FROM" != "${CARD1_FIXTURE:-}" ]] || ! declare -F card1_fixture_make >/dev/null || card1_fixture_make "$FROM"
    [[ -f "$FROM" ]] || refuse "${CAPTURE_ARGS[i]}: $FROM is not there"
    cp "$FROM" "$COPY"
    RUN_WITH[i + 1]="$COPY"
    TAKEN+=("--taken=${CAPTURE_ARGS[i]}=$COPY")
done
# A movie takes passes: each answers the pad by the VBLANK counts of the one
# before, until none was answered wrong (tools/reference/movie.hpp). Two are
# the rule; a game that takes another way for a wrong answer needs more.
COUNTS=()
[[ " ${CAPTURE_ARGS[*]} " != *" --bk2 "* ]] || COUNTS=(--bk2-counts "$WORK/in/counts.txt")
for pass in 1 2 3 4 5 6 7 8; do
    rc=0
    "$BIN" --bios "$BIOS" --disc "$REF_DISC" --out "$WORK/golden/$NAME" --regions "$WORK/in/regions.flat" --records "$FRAMES" \
        --anchor-pc "$ANCHOR_PC" "${LIST_ARGS[@]}" "${COUNTS[@]}" \
        "${RUN_WITH[@]}" > "$WORK/tty.txt" || rc=$?
    (( rc == 3 )) || break
    echo "[capture-golden] pass $pass answered some polls with another VBLANK's row; the next one goes by its counts"
done
(( rc == 0 )) || { echo "[capture-golden] the capture failed (exit $rc); guest output:" >&2; tail -5 "$WORK/tty.txt" >&2; exit 1; }
python3 tools/reference/golden_manifest.py write "$WORK/golden/$NAME" --reference "$REFERENCE" --id "$REF_ID" --game "$GAME" \
    --records "$FRAMES" --anchor-pc "$ANCHOR_PC" "${LISTS[@]}" "${TAKEN[@]}" --bios "$BIOS" --disc "$DISC" -- "${CAPTURE_ARGS[@]}"
[[ ! -e "$OUT" ]] || refuse "$OUT appeared during this capture (another one finished first); this one is dropped"
# The golden itself last: its presence is what says the capture is complete.
for f in "$WORK/golden/$NAME".*; do mv "$f" "$(dirname "$OUT")/"; done
mv "$WORK/golden/$NAME" "$OUT"
if [[ "$OUT" == "$GOLDEN" && "$OUT" == tests/golden/* ]]; then
    python3 tools/oracle_goldens.py pin "$GAME" "$OUT" baselines/oracle/goldens.sha256
    echo "[capture-golden] its line stands in baselines/oracle/goldens.sha256"
else
    echo "[capture-golden] $OUT is not this checkout's own golden of the recipe: no line was written for it, and the gate refuses it"
fi
echo "[capture-golden] $OUT: $FRAMES records from $REFERENCE $REF_ID"
