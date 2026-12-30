#!/usr/bin/env bash
# check_cd_head.sh - the CD drive head as the guest reads it (CdlGetlocP) and
# as the XA decoder delivers it, against the double-speed drive rate of
# 150 sectors per second = 37609/15000 LBA per VBL.
#
# Row getlocp/<game> (every game): openpete replays the first 8000 VBLs
# of the attract demo's golden on ares (tests/harness/check_psx_oracle.sh with
# the recipe games/<game>/oracle.conf) and says at every
# position query of the game where its own head stands
# (OPENPETE_GETLOCP_AB); tools/getlocp_check.py compares that with the
# reference's recorded answers. Pass: openpete replayed every answer the
# recording has up to there, and in every streaming run the distance of the two
# heads, each at the VBLANK of its own answer, stays within 1 LBA of the run's
# middle once both have left the start. Control: the
# same with openpete's way stretched to 5/2 LBA per VBL, 60 VBLs to the second,
# must fail. Engagement: at least three runs. A golden that is cut or of another
# build fails the row, since the gate refuses it; without one the row was not run.
#
# Not judged, an open finding: how long a seek takes before the run. openpete's
# time is a formula fitted to the earlier reference; ares differs from it in
# both directions, on Spyro 3 openpete takes 397 to 440 ms where ares takes 272
# to 382 (20,000 to 80,000 LBA), on Spyro 1 551 where ares takes 781 to 787
# (80,000 to 160,000 LBA). Which is nearer to a console is not known
# (docs/src/developer/psx-oracle.md, "The drive's seek").
#
# Row xa/spyro-2: one headless boot run to --frame-limit 3973 under
# OPENPETE_XA_LOG (the decoder's next LBA once per VBL) and no audio dump:
# the decoder follows the drive head, so it advances whether or not any
# sink drains the render. tools/xa_head_check.py fits the head's LBA on VBL
# per stream segment of >= 1000 VBL (the title track, VBL ~1060-3250),
# skipping the first 120 VBL. Pass: slope within 0.0005 of 2.507267.
# Engagement: qualifying segments, nonzero.
#
# Verdict line per row: [cd-head] <row> verdict=<verdict>: <instrument line>.
# Usage: tests/harness/check_cd_head.sh [--build-dir=DIR]
# Exit (tools/oracle_rows.py): 0 every row passed, 2 FAIL or a row without a result,
# 3 VACUOUS, 64 SKIP (a binary, a disc or a golden missing, and none red).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        *) echo "check_cd_head: unknown argument $a" >&2; exit 2;;
    esac
done

ROOT="${PG_BUILD_DIR:-build/linux-release}/cd-head"
mkdir -p "$ROOT"
ORACLE_RUN="$(python3 tools/oracle_rows.py open spyro-1/getlocp:head spyro-2/getlocp:head spyro-3/getlocp:head spyro-2/xa:head)" || exit 2
# tell VERDICT TEXT: print the line of the row in progress (ORACLE_ROW) and tell its result.
tell() {
    echo "[cd-head] $ORACLE_ROW verdict=$1: $2"
    python3 tools/oracle_rows.py tell "$ORACLE_RUN" "$ORACLE_ROW" head "$1" "$2"
}

# getlocp GAME: replay, control, comparison; tells one verdict.
getlocp() {
    local game="$1" out="$ROOT/getlocp-$1" records rc cdirq line
    rm -f "$out".*
    pg_resolve "$game"
    OPENPETE_BIN="$PG_BIN" OPENPETE_GETLOCP_AB=1 OPENPETE_ORACLE_LOG="$out.log" OPENPETE_ORACLE_RESULT="$out.json" \
        tests/harness/check_psx_oracle.sh --game "$game" --recipe "games/$game/oracle.conf" --truncate 8000 >"$out.gate" 2>&1
    rc=$?
    case $rc in
        4) ;;
        64) tell SKIP "the replay was not run: $(grep -m1 '^\[psx-oracle\]' "$out.gate")"; return ;;
        *) tell FAIL "the replay ended with $rc: $(tail -n 1 "$out.gate")"; return ;;
    esac
    records="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["records"])' "$out.json")"
    # shellcheck disable=SC1090
    cdirq="$(source "games/$game/oracle.conf" && echo "$GOLDEN").cdirq"
    if python3 tools/getlocp_check.py "$cdirq" "$out.log" --records "$records" --rate 5/2 --tag "$game" >"$out.control" 2>&1 ||
        ! grep -q '^\[getlocp\].* not_replayed=0 over=[1-9].* verdict=FAIL$' "$out.control"; then
        tell FAIL "the control with a wrong rate did not fail by it (see $out.control)"
        return
    fi
    python3 tools/getlocp_check.py "$cdirq" "$out.log" --records "$records" --tag "$game" >"$out.txt" 2>&1
    rc=$?
    line="$(grep '^\[getlocp\]' "$out.txt" | tail -n 1)"
    if [[ "$rc" == 0 && "$line" == *" verdict=PASS" ]]; then tell PASS "$line"
    else tell FAIL "${line:-nothing from the instrument (see $out.txt)}"; fi
}

for game in spyro-1 spyro-2 spyro-3; do
    ORACLE_ROW="$game/getlocp"
    pg_resolve "$game"
    if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
        tell SKIP "binary or disc missing"
        continue
    fi
    getlocp "$game"
done

ORACLE_ROW=spyro-2/xa
pg_resolve spyro-2
out="$ROOT/xa-spyro-2"
mkdir -p "$out"
rm -f "$out/run.log" "$out/xa.log" "$out/check.txt"
if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
    tell SKIP "binary or disc missing"
else
    PG_CAPTURE_ENV=("OPENPETE_XA_LOG=$out/xa.log")
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$out/run.log" "$out/xa.log" -- \
        --mute 1 --mods "" --frame-limit 3973 </dev/null
    rc=$?
    if (( rc )); then
        tell FAIL "run exited $rc (see $out/run.log)"
    else
        python3 tools/xa_head_check.py "$out/xa.log" --tag spyro-2 >"$out/check.txt" 2>&1
        crc=$?
        line="$(grep '^\[xa-head\]' "$out/check.txt" | tail -n 1)"
        if [[ "$crc" == 0 && "$line" == *" verdict=PASS" ]]; then tell PASS "$line"
        else tell FAIL "${line:-no verdict from the instrument (see $out/check.txt)}"; fi
    fi
fi

python3 tools/oracle_rows.py close "$ORACLE_RUN"
