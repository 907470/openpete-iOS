#!/usr/bin/env bash
# scripts/check_own_timing.sh - two programs play a game's attract demo on
# their own timing, and both have to reach the same gameplay state in every
# tick.
#
# Usage: scripts/check_own_timing.sh [--control] PROGRAM REFERENCE GAME [-- FLAG...]
#   PROGRAM    what is checked: a package's program, or a script that starts
#              it. A Windows exe (*.exe) runs through WSL.
#   REFERENCE  a build of the same commit, a *.csv that this script wrote with
#              OPENPETE_OWN_TIMING_KEEP on another machine, or the word `stored`:
#              games/<game>/manifest/own-timing.txt, by tools/own_timing.py.
#   GAME       spyro-1, spyro-2 or spyro-3
#   FLAG...    given to PROGRAM alone: whether a flag leaves the game as it is
#              where openpete's own timing runs, which the oracle's rows replace.
#
# A connected pad never reaches the game (--input-lock 1): it stores where a stick
# rests, and that differs from pad to pad.
#
# The oracle holds a program to the reference console with the console's
# clock put in place of its own (tests/harness/check_psx_oracle.sh). This run
# puts nothing in place: no recording is opened, and what a package changes
# against a plain build - another compiler for the game's module, other
# libraries, other options - shows in the first tick it touches.
#
# Instrument: --gameplay-hash-log, one row a wait for the VBLANK, with its count and a hash
# of each region of the oracle's manifest, to the VBLANK of the last record of
# the oracle's recording of the same demo. It does not see the sound, the GTE's commands
# or the order in which the disc is read.
#
# Pass: both programs end by themselves with code 0, both files hold the
# same rows, and they reach that VBLANK (DEMO_VBLS of the recipe
# games/<game>/oracle.conf); a shorter file proves nothing.
# On a difference the first row, its VBLANK and the regions are printed; against
# `stored`, the first thousand rows that differ and every region that does.
#
# --control: PROGRAM alone is sent to another level at wait 2000
# (OPENPETE_LEVELWARP_TEST), and the check passes only when the first row that
# differs is one of the ten after it. No difference, one elsewhere, a program
# that failed or an input that is missing are red like in any other run.
#
# Env:
#   OPENPETE_DISC             the disc image instead of the recipe's
#   OPENPETE_OWN_TIMING_KEEP  a directory for both files and logs, kept
# Exit: 0 equal (--control: different where it was planted), 2 anything else, 64 an
# input is missing.
set -euo pipefail
export OPENPETE_VIBRATION=0
cd "$(dirname "$0")/.."
# The player's memory cards are never opened: runs boot on scratch cards.
source scripts/lib/scratch_cards.sh
# shellcheck source=scripts/lib/mem_claim.sh
source scripts/lib/mem_claim.sh
# shellcheck source=scripts/lib/wslenv.sh
source scripts/lib/wslenv.sh
CONTROL=0
[[ "${1:-}" == --control ]] && { CONTROL=1; shift; }
FLAGS=()
[[ $# -lt 4 || "$4" != -- ]] || { FLAGS=("${@:5}"); set -- "$1" "$2" "$3"; }
[[ $# -eq 3 ]] || { sed -n '2,/^set -euo/s/^# \{0,1\}//p' "$0" | sed '$d' >&2; exit 64; }
OWN_PROGRAM="$1" OWN_REFERENCE="$2" GAME="$3"   # names no recipe sets
[[ "$GAME" =~ ^spyro-[123]$ && -f "games/$GAME/oracle.conf" ]] || { echo "[own-timing] no game $GAME" >&2; exit 64; }
DEMO_VBLS="" DISC="" RUN_ARGS=()
# shellcheck disable=SC1090
source "games/$GAME/oracle.conf"
[[ "$DEMO_VBLS" =~ ^[1-9][0-9]*$ ]] || { echo "[own-timing] the recipe of $GAME has no DEMO_VBLS" >&2; exit 2; }
DISC="${OPENPETE_DISC:-$DISC}"
STORED="games/$GAME/manifest/own-timing.txt" beside="$OWN_REFERENCE"
if [[ "$OWN_REFERENCE" == stored ]]; then
    (( ! CONTROL )) || { echo "[own-timing] --control needs a program or a file to compare with" >&2; exit 64; }
    beside="$STORED"
fi
for need in "$OWN_PROGRAM" "$beside" "$DISC"; do
    [[ -f "$need" ]] || { echo "[own-timing] SKIP: no $need" >&2; exit 64; }
done
OUT="${OPENPETE_OWN_TIMING_KEEP:-}"
if [[ -n "$OUT" ]]; then mkdir -p "$OUT"; else OUT="$(mktemp -d "${TMPDIR:-/tmp}/own-timing.XXXXXX")"; trap 'rm -rf "${OUT:?}"' EXIT; fi
OUT="$(cd "$OUT" && pwd)"

# play NAME PROGRAM [NAME=VALUE]: PROGRAM's demo into $OUT/NAME.csv and .log.
play() {
    local name="$1" program="$2" disc="$DISC" csv="$OUT/$1.csv" rc=0 flags=()
    [[ "$name" != program ]] || flags=("${FLAGS[@]}")
    rm -f "${csv:?}" "${OUT:?}/$name.log"
    if [[ "$program" == *.exe ]]; then
        disc="$(wslpath -w "$(realpath "$disc")")"
        csv="$(wslpath -w "$OUT")\\$name.csv"
    fi
    # Through WSL no OPENPETE_ variable reaches a Windows program by itself.
    # The helper adds the card and scratch folders, translated.
    wslenv_forward OPENPETE_VIBRATION=0 ${3:+"$3"}
    op_mem_run env "${WSLENV_ARGS[@]}" "$program" --headless --no-config --mute 1 --input-lock 1 --vibration 0 --disc "$disc" \
        "${RUN_ARGS[@]}" --frame-limit "$((DEMO_VBLS + 1))" --gameplay-hash-log "$csv" "${flags[@]}" >"$OUT/$name.log" 2>&1 </dev/null || rc=$?
    [[ $rc -eq 0 && -s "$OUT/$name.csv" ]] && return 0
    echo "[own-timing] $GAME verdict=FAIL: $program ended with code $rc" >&2
    tail -5 "$OUT/$name.log" >&2
    return 1
}
declare -A ELSEWHERE=([spyro-1]=dark_hollow [spyro-2]=glimmer [spyro-3]=molten_crater)
PLANTED=""
(( CONTROL )) && PLANTED="OPENPETE_LEVELWARP_TEST=2000:${ELSEWHERE[$GAME]}"
play program "$OWN_PROGRAM" "$PLANTED" || exit 2
if [[ "$OWN_REFERENCE" == stored ]]; then
    if said="$(python3 tools/own_timing.py show "$OUT/program.csv" "$STORED")"; then
        echo "[own-timing] $GAME verdict=PASS: $said"
        exit 0
    fi
    echo "[own-timing] $GAME verdict=FAIL: ${said:-the run or $STORED cannot be read}"
    exit 2
fi
if [[ "$OWN_REFERENCE" == *.csv ]]; then cp "$OWN_REFERENCE" "$OUT/reference.csv"; else play reference "$OWN_REFERENCE" || exit 2; fi

python3 - "$OUT/program.csv" "$OUT/reference.csv" "$GAME" "$DEMO_VBLS" "$CONTROL" <<'PY'
import csv, sys
a, b = (list(csv.reader(open(p, encoding="ascii"))) for p in sys.argv[1:3])
game, least, control = sys.argv[3], int(sys.argv[4]), sys.argv[5] == "1"
rows = (len(a) - 1, len(b) - 1)
last = int(a[-1][1]) if rows[0] else 0
def end(text):
    print(f"[own-timing] {game} rows={rows[0]}/{rows[1]} vblank={last} {text}")
    sys.exit(0 if text.startswith("verdict=PASS") else 2)
if a[0] != b[0]:
    end("verdict=FAIL: the two programs log other regions")
for x, y in zip(a[1:], b[1:]):
    if x != y:
        names = [n for n, p, q in zip(a[0], x, y) if p != q and n not in ("frame", "vbl", "fnv1a64")]
        there = control and 2000 < int(x[0]) <= 2010 and names
        end(f"verdict={'PASS: planted at 2000,' if there else 'FAIL:'} first difference at row {x[0]}, VBLANK {x[1]}/{y[1]}: {' '.join(names[:8]) or 'the VBLANK alone'}")
if control:
    end("verdict=FAIL: the planted difference is not there")
if rows[0] != rows[1]:
    end("verdict=FAIL: one program ran on past the other")
if last < least:
    end(f"verdict=FAIL: the run ends before the demo's last VBLANK, {least}")
end("verdict=PASS")
PY
