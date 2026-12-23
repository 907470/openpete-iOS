#!/usr/bin/env bash
# scripts/lib/oracle_plain.sh - judges a --psxtrace-verify run made without
# the gate, as a package's own program is run.
#
#   scripts/lib/oracle_plain.sh GAME PROGRAM GOLDEN EXIT_CODE LOG
#
# The gate's own hooks are off in such a run: no GTE row, no list of
# tolerated differences, no native feed. The golden, the record count, the
# verifier, the schedule, the regions and the music are held as in the gate,
# by the same program. Run from the checkout's root; exits with the verdict's
# code (tools/oracle_verdict.py), so 0 is a full PASS.
set -euo pipefail
[[ $# -eq 5 ]] || { echo "usage: $0 GAME PROGRAM GOLDEN EXIT_CODE LOG" >&2; exit 2; }
_game="$1" _program="$2" _golden="$3" _code="$4" _log="$5"
FRAMES="" MODE_RT_CLEARED_MIN="" READS_RT_CLEAR_MAX="" CONSTANT_REGIONS_REASON="" REFERENCE=earlier CARD1_FIXTURE="" MOVIE=""
declare -A CONSTANT_REGION_REASON=()
# shellcheck disable=SC1090
source "games/$_game/oracle.conf"
source scripts/lib/reference.sh
op_reference "$REFERENCE"
# The recording is the captured one: no other script looks at it here.
if [[ "$REF_CAPTURE" == never ]]; then
    _extra=()
    [[ -n "$CARD1_FIXTURE" && -f "$CARD1_FIXTURE" ]] && _extra+=("card=$CARD1_FIXTURE")
    [[ -n "$MOVIE" && -f "$MOVIE" ]] && _extra+=("movie=$MOVIE")
    python3 tools/oracle_goldens.py check "$_game" "$_golden" "${_extra[@]}" || exit 2
fi
_constants="$(for _r in "${!CONSTANT_REGION_REASON[@]}"; do printf '%s\t%s\n' "$_r" "${CONSTANT_REGION_REASON[$_r]}"; done |
    python3 -c 'import json, sys; print(json.dumps(dict(l.rstrip("\n").split("\t", 1) for l in sys.stdin)))')"
_filled=-; [[ "$_game" == spyro-1 ]] || _filled=walked
_schedule=0; [[ -f "$_golden.vsync" ]] && _schedule=1
_build="$(python3 -m tools.psxtrace_format info "$_golden" | sed -n 's/^scm_hash=//p')"
_disc="$(python3 tools/oracle_goldens.py disc "${OPENPETE_DISC:-$DISC}")"
_dir="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-plain.XXXXXX")"
trap 'rm -rf "${_dir:?}"' EXIT
python3 tools/oracle_verdict.py expect "$_dir/expect.json" \
    game="$_game" golden="$_golden" opened="$_golden" golden_build="$_build" reference="$REFERENCE" reference_id="$REF_ID" \
    records="${FRAMES:-20000}" truncate=0 reach=0 exit_code="$_code" binary="$(sha256sum < "$_program" | cut -c1-64)" disc="$_disc" \
    gte=0 tolerated=- clock=0 clock_counts=- load_windows=0 schedule="$_schedule" windowed=0 ram_guard=0 reextract=0 native_feed=0 \
    terrain_cache=0 sector_filled="$_filled" runahead=0 scan_watch=0 ident_audit=0 card_left=- card_reference=- \
    music_rt_cleared_min="${MODE_RT_CLEARED_MIN:--1}" music_rt_clear_max="${READS_RT_CLEAR_MAX:--1}" \
    constant_regions="$_constants" constant_reason="${CONSTANT_REGIONS_REASON:--}" allowed='[]' || exit 2
python3 tools/oracle_verdict.py judge "$_dir/expect.json" "$_log"
