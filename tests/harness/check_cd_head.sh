#!/usr/bin/env bash
# check_cd_head.sh - the CD drive head as the guest reads it (CdlGetlocP) and
# as the XA decoder delivers it, against the double-speed drive rate of
# 150 sectors per second = 37609/15000 LBA per VBL.
#
# Row getlocp/<game> (spyro-2, spyro-3): openpete replays the first 8000 VBLs
# of the attract demo's golden on ares (tests/harness/check_psx_oracle.sh with
# the recipe games/<game>/reference-ares/oracle.conf) and says at every
# position query of the game where its own head stands
# (OPENPETE_GETLOCP_AB); tools/getlocp_check.py compares that with the
# reference's recorded answers. Pass: openpete replayed every answer the
# recording has up to there, and in every streaming run the distance of the two
# heads, each at the VBLANK of its own answer, stays within 1 LBA of the run's
# middle once both have left the start. Control: the
# same with openpete's way stretched to 5/2 LBA per VBL, 60 VBLs to the second,
# must fail. Engagement: at least three runs. A golden that is missing, cut or
# of another build fails the row, since the gate refuses it.
#
# Not judged, an open finding: how long a seek takes before the run. openpete's
# time is a formula fitted to an earlier reference; ares differs from it in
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
# Verdict line per row: [cd-head] <row> <instrument verdict line>.
# Usage: tests/harness/check_cd_head.sh [--build-dir=DIR]
# Exit 0 PASS, 2 FAIL (a missing golden and a row that was skipped beside one
# that ran included), 64 SKIP (no row ran: binary or discs missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        *) echo "check_cd_head: unknown argument $a" >&2; exit 64;;
    esac
done

ROOT="${PG_BUILD_DIR:-build/linux-release}/cd-head"
mkdir -p "$ROOT"
ran=0 failed=0 skipped=0

# getlocp GAME: replay, control, comparison; says one verdict line.
getlocp() {
    local game="$1" out="$ROOT/getlocp-$1" records rc cdirq line
    rm -f "$out".*
    pg_resolve "$game"
    OPENPETE_BIN="$PG_BIN" OPENPETE_GETLOCP_AB=1 OPENPETE_ORACLE_LOG="$out.log" OPENPETE_ORACLE_RESULT="$out.json" \
        tests/harness/check_psx_oracle.sh --game "$game" --recipe "games/$game/reference-ares/oracle.conf" --truncate 8000 >"$out.gate" 2>&1
    rc=$?
    if (( rc != 4 )); then
        echo "[cd-head] getlocp/$game verdict=FAIL: the replay ended with $rc: $(tail -n 1 "$out.gate")"
        return 1
    fi
    records="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["records"])' "$out.json")"
    # shellcheck disable=SC1090
    cdirq="$(source "games/$game/reference-ares/oracle.conf" && echo "$GOLDEN").cdirq"
    if python3 tools/getlocp_check.py "$cdirq" "$out.log" --records "$records" --rate 5/2 --tag "$game" >"$out.control" 2>&1 ||
        ! grep -q '^\[getlocp\].* not_replayed=0 over=[1-9].* verdict=FAIL$' "$out.control"; then
        echo "[cd-head] getlocp/$game verdict=FAIL: the control with a wrong rate did not fail by it (see $out.control)"
        return 1
    fi
    python3 tools/getlocp_check.py "$cdirq" "$out.log" --records "$records" --tag "$game" >"$out.txt" 2>&1
    rc=$?
    line="$(grep '^\[getlocp\]' "$out.txt" | tail -n 1)"
    echo "[cd-head] getlocp/${line:-$game verdict=FAIL: nothing from the instrument (see $out.txt)}"
    [[ "$rc" == 0 && "$line" == *" verdict=PASS" ]]
}

for game in spyro-2 spyro-3; do
    pg_resolve "$game"
    if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
        echo "[cd-head] getlocp/$game SKIP (binary or disc missing)"
        skipped=$((skipped + 1))
        continue
    fi
    ran=$((ran + 1))
    getlocp "$game" || failed=$((failed + 1))
done

pg_resolve spyro-2
out="$ROOT/xa-spyro-2"
mkdir -p "$out"
rm -f "$out/run.log" "$out/xa.log" "$out/check.txt"
if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
    echo "[cd-head] xa/spyro-2 SKIP (binary or disc missing)"
    skipped=$((skipped + 1))
else
    ran=$((ran + 1))
    PG_CAPTURE_ENV=("OPENPETE_XA_LOG=$out/xa.log")
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$out/run.log" "$out/xa.log" -- \
        --mute 1 --mods "" --frame-limit 3973 </dev/null
    rc=$?
    if (( rc )); then
        echo "[cd-head] xa/spyro-2 verdict=FAIL: run exited $rc (see $out/run.log)"
        failed=$((failed + 1))
    else
        python3 tools/xa_head_check.py "$out/xa.log" --tag spyro-2 >"$out/check.txt" 2>&1
        crc=$?
        line="$(grep '^\[xa-head\]' "$out/check.txt" | tail -n 1)"
        line="${line#\[xa-head\] }"
        echo "[cd-head] xa/${line:-spyro-2 verdict=FAIL: no verdict from the instrument (see $out/check.txt)}"
        [[ "$crc" == 0 && "$line" == *" verdict=PASS" ]] || failed=$((failed + 1))
    fi
fi

verdict=PASS
(( failed || skipped )) && verdict=FAIL
(( ran == 0 )) && verdict=SKIP
echo "[cd-head] rows ran=$ran failed=$failed skipped=$skipped verdict=$verdict"
case "$verdict" in PASS) exit 0 ;; SKIP) exit 64 ;; *) exit 2 ;; esac
