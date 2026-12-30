#!/usr/bin/env bash
# scripts/lib/oracle_plain.sh - judges a --psxtrace-verify run made without
# the gate, as a package's own program is run.
#
#   scripts/lib/oracle_plain.sh GAME PROGRAM GOLDEN EXIT_CODE LOG
#
# PROGRAM is the file whose digest the verdict names: openpete, or openpete.exe,
# which was given the golden's Windows path (wslpath -w of its real path). The
# gate's own hooks are off in such a run: no GTE row, no native feed, and no
# list of tolerated differences, so a difference the game's list holds is
# neither compared nor refused; the verdict line says so.
# A recipe with REFERENCE_CLOCK=1 owes the clock replay: the run was given
# OPENPETE_PSXTRACE_CLOCK_REPLAY=1, through WSLENV where it was a Windows one, and
# this script must not find it in its own environment. It starts no program itself,
# it judges a run that is over (wslenv-guard: no-launch).
# The golden, the record count, the verifier, the schedule, the replay's stored
# numbers, the regions and the music are held as in the gate, by the same
# program (tools/oracle_verdict.py). Run from the checkout's root in the
# environment the run had; exits with the verdict's code, so 0 is a full PASS.
set -euo pipefail
[[ $# -eq 5 ]] || { echo "usage: $0 GAME PROGRAM GOLDEN EXIT_CODE LOG" >&2; exit 2; }
wrong() { printf '[psx-oracle] %s\n[psx-oracle] verdict: FAIL (not judged)\n' "$1" >&2; exit 2; }
# shellcheck source=scripts/lib/oracle_inputs.sh
source scripts/lib/oracle_inputs.sh
_game="$1" _program="$2" _golden="$3" _code="$4" _log="$5"
FRAMES="" ANCHOR_PC="" MODE_RT_CLEARED_MIN="" READS_RT_CLEAR_MAX="" CONSTANT_REGIONS_REASON="" REFERENCE=earlier REFERENCE_CLOCK="" CARD1_FIXTURE="" MOVIE="" REPLAY="" CAPTURE_ARGS=()
declare -A CONSTANT_REGION_REASON=()
[[ -f "games/$_game/oracle.conf" ]] || wrong "no recipe: games/$_game/oracle.conf"
# shellcheck disable=SC1090
source "games/$_game/oracle.conf"
# shellcheck source=scripts/lib/reference.sh
source scripts/lib/reference.sh
op_reference "$REFERENCE" || wrong "the recipe names the reference '$REFERENCE'"
DISC="${OPENPETE_DISC:-$DISC}"
op_oracle_environment
op_golden_accepted "$_game" "$_golden" || wrong "golden $_golden is not the one that was captured"
op_module_digests "$_program" "$_log"
# A package builds its module on first boot, so none lies beside the program.
[[ "$MODULE" != - ]] || MODULE="$MODULE_RAN"
WITH+=("no list: tolerated differences are not compared")
_constants="$(for _r in "${!CONSTANT_REGION_REASON[@]}"; do printf '%s\t%s\n' "$_r" "${CONSTANT_REGION_REASON[$_r]}"; done |
    python3 -c 'import json, sys; print(json.dumps(dict(l.rstrip("\n").split("\t", 1) for l in sys.stdin)))')"
_lines() { python3 -c 'import json, sys; print(json.dumps([l for l in sys.stdin.read().split("\n") if l]))'; }
_schedule=0; [[ -f "$_golden.vsync" ]] && _schedule=1
_boot_waits=0; [[ ! -f "$_golden.vsync" ]] || _boot_waits="$(awk '$1 ~ /^[0-9]+$/ && $2 == 0 && $3 >= 0 { n++ } END { print n + 0 }' "$_golden.vsync")"
_memory=0; [[ -f "$_golden.mem" ]] && _memory=1
_clock=0 _timing=stock
[[ "$REFERENCE_CLOCK" != 1 ]] || { _clock=1 _timing=clock; WITH+=("OPENPETE_PSXTRACE_CLOCK_REPLAY=1"); }
if [[ "$REFERENCE" != earlier ]]; then
    _replay="$REFERENCE/$(basename "$_golden" .bin)"
else
    _replay="$(python3 tools/oracle_goldens.py name "$_game" "$_golden")"
fi
_dir="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-plain.XXXXXX")"
trap 'rm -rf "${_dir:?}"' EXIT
python3 tools/oracle_verdict.py expect "$_dir/expect.json" \
    game="$_game" golden="$_golden" opened="$(op_program_path "$_program" "$_golden")" golden_build="$(python3 -m tools.psxtrace_format info "$_golden" | sed -n 's/^scm_hash=//p')" \
    reference="$REFERENCE" reference_id="$REF_ID" records="${FRAMES:-20000}" truncate=0 reach=0 exit_code="$_code" \
    binary="$(sha256sum < "$_program" | cut -c1-64)" module="$MODULE" module_ran="$MODULE_RAN" disc="$(python3 tools/oracle_goldens.py disc "$DISC")" \
    gte=0 tolerated=- clock=$_clock replay="${REPLAY:-games/$_game/manifest/replay.txt}:${_replay#"$_game"/} $_timing" load_windows=0 schedule="$_schedule" boot_waits="$_boot_waits" memory="$_memory" \
    windowed=0 mods=0 ram_guard=0 reextract=0 native_feed=0 terrain_cache=0 sector_filled=- runahead=0 scan_watch=0 ident_audit=0 card_left=- card_reference=- \
    music_rt_cleared_min="${MODE_RT_CLEARED_MIN:--1}" music_rt_clear_max="${READS_RT_CLEAR_MAX:--1}" \
    constant_regions="$_constants" constant_reason="${CONSTANT_REGIONS_REASON:--}" \
    allowed="$(printf '%s\n' "${ALLOWED[@]}" | _lines)" with="$(printf '%s\n' "${WITH[@]}" | _lines)" || exit 2
python3 tools/oracle_verdict.py judge "$_dir/expect.json" "$_log"
