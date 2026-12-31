#!/usr/bin/env bash
# scripts/check_psx_oracle_all.sh - run every oracle recipe of every game
# (tests/harness/check_psx_oracle.sh --game SLUG --recipe R for each
# games/*/oracle*.conf) and print one table: row, verdict, records, GTE intervals
# and VBL deltas that differ, clock replay engagement; behind a row that is no
# PASS, why. The rows owed are those of tests/harness/oracle_owed.txt.
#
# Rows, from the recipe's file name: `demo` for oracle.conf, ROW for
# oracle-ROW.conf. Each replays the recorded VBLANK positions and libspu clocks
# (REFERENCE_CLOCK in the recipe); its clock column is `.vblpos` rows delivered,
# `.spuq` rows charged and `.spureg` rows charged. The caller's flags reach the
# demo rows only.
#
# Usage:
#   scripts/check_psx_oracle_all.sh [--windows-smoke [--truncate VBLS]] [-- <extra openpete flags>]
#
# OPENPETE_ORACLE_JOBS (default 3) caps the gates running at once.
#
# --windows-smoke: the demo row of every game on the Windows exe of
# build/windows-mingw (OPENPETE_WIN_BUILD; the gate forwards its knobs
# through WSLENV), stopped after 8000 VBLs (--truncate N changes it;
# about 3000 records per game, no level-load coverage; about a minute),
# two games at a time (OPENPETE_ORACLE_JOBS default 2). It catches a
# Windows-only divergence (host input, CRT or compiler differences) that the
# Linux gate cannot see; it is not the full gate. It exits 64 before starting anything while
# another job holds the timing window (scripts/bench/timing_lock.py), when an exe is
# missing, or when an openpete exe already runs on Windows (or tasklist.exe
# cannot tell). This script starts no exe itself: each row's
# tests/harness/check_psx_oracle.sh forwards every OPENPETE_* variable
# through WSLENV and checks each crossed (wslenv-guard: no-launch).
#
# Exit 0 when every row owed ran and passed (in the Windows smoke as a clean short
# run), 2 when any is red or has no result, or its golden, binary or disc is absent,
# 3 when any was VACUOUS and none failed. Under OPENPETE_ORACLE_REQUIRE=0 and in the
# Windows smoke an absence SKIPs the row: 64 when no row was red. The checks on the
# same goldens that this script does not run are named with the command for each: they
# are not part of the exit code. Logs: $OPENPETE_ORACLE_LOG_DIR/<game>.<row>.log
# (default a temporary directory, deleted on exit
# when no row is red; else its path is printed).
set -euo pipefail
cd "$(dirname "$0")/.."

WIN_SMOKE=0
TRUNCATE=0
if [[ "${1:-}" == -h || "${1:-}" == --help ]]; then
    sed -n '2,/^set -euo pipefail$/{/^#/s/^# \{0,1\}//p;}' scripts/check_psx_oracle_all.sh
    exit 0
fi
if [[ "${1:-}" == --windows-smoke ]]; then
    WIN_SMOKE=1 TRUNCATE=8000; shift
    if [[ "${1:-}" == --truncate ]]; then TRUNCATE="${2:?--truncate needs VBLs}"; shift 2; fi
fi
if [[ $# -gt 0 && "$1" != -- ]]; then
    echo "[psx-oracle-all] unknown argument $1 (--help lists them); openpete's own flags follow --" >&2
    exit 2
fi
# Each row is what its recipe and this script say, whatever the caller's shell
# holds: a knob of the gate there would change every row under its name.
for _k in $(compgen -e | grep '^OPENPETE_ORACLE_' | grep -vxE 'OPENPETE_ORACLE_(JOBS|LOG_DIR|REQUIRE)' || true); do
    echo "[psx-oracle-all] $_k is set in the environment; unset it: the rows are set up here" >&2
    exit 2
done
# Nor another program: which one ran would stand in no line of the table.
[[ -z "${OPENPETE_BIN:-}" ]] || (( WIN_SMOKE )) || { echo "[psx-oracle-all] OPENPETE_BIN is set in the environment; unset it: the table is of this tree's build" >&2; exit 2; }
# A row whose golden, binary or disc is absent fails the full table;
# OPENPETE_ORACLE_REQUIRE=0 lets it be skipped, with exit 64.
(( WIN_SMOKE )) || export OPENPETE_ORACLE_REQUIRE="${OPENPETE_ORACLE_REQUIRE:-1}"
PASSTHRU=("$@")
JOBS="${OPENPETE_ORACLE_JOBS:-$(( WIN_SMOKE ? 2 : 3 ))}"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || { echo "[psx-oracle-all] OPENPETE_ORACLE_JOBS=$JOBS is not a positive count" >&2; exit 2; }

# Open the run with the rows of the committed list; the tree has to have the same. The
# gate writes its verdict into the run's folder, and tools/oracle_rows.py makes of the
# results what this script returns.
owes=(gate,exit); (( ! WIN_SMOKE )) || owes=(gate=TRUNCATED,exit --row demo)
ROWS="$(python3 tools/oracle_rows.py open --listed recipe "${owes[@]}")" || exit 2
mapfile -t ROWS <<< "$ROWS"
RUN="${ROWS[0]}" ROWS=("${ROWS[@]:1}")
GAMES=()
for r in "${ROWS[@]}"; do [[ " ${GAMES[*]} " == *" ${r%%/*} "* ]] || GAMES+=("${r%%/*}"); done

# The Windows smoke's preconditions: no timing window open, every game's exe
# built, and no openpete process already on the Windows side.
declare -A WIN_BIN=()
if (( WIN_SMOKE )); then
    if ! _timing="$(python3 scripts/bench/timing_lock.py status)"; then
        echo "[psx-oracle-all] SKIP: $_timing (a timing run owns the machine)" >&2
        exit 64
    fi
    # shellcheck source=scripts/lib/wslenv.sh
    source scripts/lib/wslenv.sh
    for g in "${GAMES[@]}"; do
        WIN_BIN[$g]="$(win_tree_exe "${OPENPETE_WIN_BUILD:-build/windows-mingw}" "$g")"
        if [[ ! -f "${WIN_BIN[$g]}" ]]; then
            echo "[psx-oracle-all] SKIP: no Windows exe ${WIN_BIN[$g]} for $g" >&2
            exit 64
        fi
    done
    if ! _tl="$(tasklist.exe /FO CSV /NH 2>/dev/null | tr -d '\r')"; then
        echo "[psx-oracle-all] SKIP: tasklist.exe did not run; Windows-side openpete processes unchecked" >&2
        exit 64
    fi
    _busy="$(grep -oiE '^"openpete(-spyro[0-9])?\.exe","[0-9]+"' <<<"$_tl" || true)"
    if [[ -n "$_busy" ]]; then
        echo "[psx-oracle-all] SKIP: openpete already runs on Windows: $(tr '\n' ' ' <<<"$_busy")" >&2
        exit 64
    fi
    echo "[psx-oracle-all] windows smoke: demo rows, $TRUNCATE VBLs each, $JOBS at a time"
fi

if [[ -n "${OPENPETE_ORACLE_LOG_DIR:-}" ]]; then
    LOGDIR="$OPENPETE_ORACLE_LOG_DIR"; mkdir -p "$LOGDIR"
else
    LOGDIR="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-all.XXXXXX")"
    # drop_logs: delete the logs of a table without a red row, keep and name the others.
    drop_logs() {
        case $? in
            0|64) rm -rf "${LOGDIR:?}" ;;
            *) echo "[psx-oracle-all] logs kept: $LOGDIR" >&2 ;;
        esac
    }
    trap drop_logs EXIT
fi

# Run every row, at most JOBS gates at once.
play() {
    local g="$1" row="$2" log="$3" recipe=oracle.conf rc=0; shift 3
    [[ "$row" == demo ]] || recipe="oracle-$row.conf"
    env "OPENPETE_ORACLE_RESULT=$RUN/$g.$row.gate.json" "${env_args[@]}" tests/harness/check_psx_oracle.sh --game "$g" --recipe "games/$g/$recipe" "$@" >"$log" 2>&1 || rc=$?
    python3 tools/oracle_rows.py ran "$RUN" "$g/$row" "$rc" "$log" "games/$g/$recipe"
}
for r in "${ROWS[@]}"; do
    g="${r%%/*}" row="${r#*/}" env_args=() args=()
    (( ! WIN_SMOKE )) || env_args+=(OPENPETE_BIN="${WIN_BIN[$g]}") args+=(--truncate "$TRUNCATE")
    [[ "$row" != demo ]] || args+=("${PASSTHRU[@]}")
    rm -f "${LOGDIR:?}/${g:?}.${row:?}.log"
    while (( $(jobs -rp | wc -l) >= JOBS )); do wait -n || true; done
    play "$g" "$row" "$LOGDIR/$g.$row.log" "${args[@]}" &
done
wait
if (( ! WIN_SMOKE )); then
    echo
    echo "[psx-oracle-all] not run by this script:"
    for g in "${GAMES[@]}"; do
        list="games/$g/bk2/soak/sessions.txt"
        [[ -f "$list" ]] || continue
        echo "  $g play sessions: $(grep -cvE '^(#|$)' "$list") listed (tests/harness/soak_oracle.sh check --game $g --all)"
    done
    echo "  runahead, windowed, re-extract, RAM guard, VBL hold and load-window rows (ctest -L oracle)"
    echo "  each side's card commands, order and VBLANK, on the card rows' recordings, and the cards the games leave (ctest -L card), loop trace (ctest -L loop-trace), drive head (ctest -L cd), cutscene audio (ctest -R cutscene_audio)"
    echo "  the demos on openpete's own timing, against stored digests (ctest -L own-timing)"
fi
echo
python3 tools/oracle_rows.py close "$RUN" --table "$LOGDIR"
