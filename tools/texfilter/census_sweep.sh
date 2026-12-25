#!/usr/bin/env bash
# census_sweep.sh GAME OUTROOT TARGET...  - one headless census run per target.
#
# Runs the build in TF_BUILD_DIR (lib.sh) with its census dump
# (README: OPENPETE_TEXCENSUS_DIR). TARGET is a level name (--skip-to-level),
# "area:<level>:<n>" or its directory spelling "area_<level>_<n>" (Spyro 3
# --skip-to-area), "attract" (boot with no input, the attract demos; the
# sprite census) or "list" (print the game's level table and exit).
# Each run writes OPENPETE_TEXCENSUS_DIR=OUTROOT/GAME/<target>/, removed
# before the run; a level run must produce a terrain-*.json and a
# models-*.json there, an attract run a sprites.tsv. Runs one game process
# at a time, sandboxed, silent, headless; exits 1 when any target is EMPTY. VBLS overrides the VBL limit
# (default 1500 per level, 8000 for attract; results/texel/ came from
# VBLS=4000 runs).
# Run each batch under `scripts/bench/timing_lock.py shared`.
set -uo pipefail
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
GAME="$1"; OUTROOT="$(realpath -m "$2")"; shift 2
cd "$TF_REPO" || exit 1
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
PG_BUILD_DIR="$TF_BUILD_DIR" pg_resolve "$GAME" >/dev/null || { echo "sweep: cannot resolve $GAME"; exit 64; }
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] || { echo "sweep: $PG_BIN or $PG_DISC missing"; exit 64; }
mkdir -p "$OUTROOT/$GAME"
empty=0
for t in "$@"; do
    [[ "$t" =~ ^area_(.+)_([0-9]+)$ ]] && t="area:${BASH_REMATCH[1]}:${BASH_REMATCH[2]}"
    if [[ "$t" == list ]]; then
        OPENPETE_SANDBOX="$(op_sandbox_run_root)" timeout -k 10 120 "$PG_BIN" --headless --no-config \
            --disc "$PG_DISC" "${PG_RUN_ARGS[@]}" --vibration 0 --mute 1 --no-card \
            --skip-to-level census_list --frame-limit 1 2>&1 |
            sed -nE 's/^ +([a-z0-9_]+) +\(([0-9]+)\)$/\1/p'
        continue
    fi
    name="${t//:/_}"
    d="$OUTROOT/$GAME/$name"
    rm -rf "${d:?}"
    mkdir -p "$d"
    boot=(); lim="${VBLS:-1500}"
    case "$t" in
        attract) lim="${VBLS:-8000}";;
        area:*)  boot=(--skip-to-area "${t#area:}");;
        *)       boot=(--skip-to-level "$t");;
    esac
    start=$(date +%s)
    OPENPETE_SANDBOX="$(op_sandbox_run_root)" OPENPETE_TEXCENSUS_DIR="$d" OPENPETE_HEADLESS_NATIVE=1 \
        op_mem_run timeout -k 10 600 "$PG_BIN" --headless --no-config --disc "$PG_DISC" "${PG_RUN_ARGS[@]}" \
        --vibration 0 --mute 1 --no-card --input-lock --renderer vk "${boot[@]}" --frame-limit "$lim" \
        >"$d/log.txt" 2>&1
    rc=$?
    nt=$(ls "$d"/terrain-*.json 2>/dev/null | wc -l)
    nm=$(ls "$d"/models-*.json 2>/dev/null | wc -l)
    ns=$( [[ -f "$d/sprites.tsv" ]] && grep -c . "$d/sprites.tsv" || echo 0)
    status=OK
    if [[ "$t" == attract ]]; then (( ns > 1 )) || status=EMPTY
    else (( nt > 0 && nm > 0 )) || status=EMPTY; fi
    [[ "$status" == OK ]] || empty=$((empty + 1))
    echo "sweep: $GAME $t rc=$rc terrain=$nt models=$nm sprite-rows=$ns $(( $(date +%s) - start ))s $status"
done
[[ $empty -eq 0 ]]
