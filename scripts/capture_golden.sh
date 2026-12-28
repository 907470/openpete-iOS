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
# a new folder.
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
REFERENCE=earlier GOLDEN="" FRAMES="" DISC="" MANIFEST="" ANCHOR_PC="" CAPTURE_ARGS=()
# shellcheck disable=SC1090
source "$RECIPE"
OUT="${OUT:-$GOLDEN}"
DISC="${OPENPETE_DISC:-$DISC}"
BIOS="${OPENPETE_BIOS:-.tools/pcsx-redux/scph1001.bin}"
# shellcheck source=scripts/lib/reference.sh
source scripts/lib/reference.sh
op_reference "$REFERENCE" || exit 64
[[ "$REF_CAPTURE" == yes ]] || refuse "goldens of reference '$REFERENCE' cannot be captured any more"
[[ -f "$BIOS" ]] || refuse "no SCPH-1001 BIOS at $BIOS (OPENPETE_BIOS)"
[[ -f "$DISC" ]] || refuse "no disc at $DISC (OPENPETE_DISC)"
[[ ! -e "$OUT" ]] || refuse "$OUT exists and is never replaced; name a file in a new folder with --out"
[[ -z "$(compgen -G "$OUT.*")" ]] || refuse "$OUT is gone but its sidecars are there, and none is replaced; name a file in a new folder with --out"
BIN=third_party/reference/build/reference-capture
[[ -x "$BIN" ]] || refuse "$BIN is not built (scripts/setup_reference.sh)"
[[ "$("$BIN" --id)" == "$REF_ID" ]] || refuse "$BIN was built from other sources (id $("$BIN" --id), tree $REF_ID); run scripts/setup_reference.sh"

mkdir -p "$(dirname "$OUT")"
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
"$BIN" --bios "$BIOS" --disc "$REF_DISC" --out "$WORK/golden/$NAME" --regions "$WORK/in/regions.flat" --records "$FRAMES" \
    --anchor-pc "$ANCHOR_PC" "${LIST_ARGS[@]}" \
    "${CAPTURE_ARGS[@]}" > "$WORK/tty.txt" || { echo "[capture-golden] the capture failed; guest output:" >&2; tail -5 "$WORK/tty.txt" >&2; exit 1; }
python3 tools/reference/golden_manifest.py write "$WORK/golden/$NAME" --reference "$REFERENCE" --id "$REF_ID" --game "$GAME" \
    --records "$FRAMES" --anchor-pc "$ANCHOR_PC" "${LISTS[@]}" --bios "$BIOS" --disc "$DISC" -- "${CAPTURE_ARGS[@]}"
[[ ! -e "$OUT" ]] || refuse "$OUT appeared during this capture (another one finished first); this one is dropped"
# The golden itself last: its presence is what says the capture is complete.
for f in "$WORK/golden/$NAME".*; do mv "$f" "$(dirname "$OUT")/"; done
mv "$WORK/golden/$NAME" "$OUT"
echo "[capture-golden] $OUT: $FRAMES records from $REFERENCE $REF_ID"
