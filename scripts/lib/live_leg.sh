#!/usr/bin/env bash
#
# live_leg.sh - one movie or level run of a harness that compares live
# presents, with the image comparison such harnesses share. SOURCED after
# scripts/lib/game.sh, xvfb.sh and sandbox.sh.
#
#   op_leg DIR headless|live [--env K=V]... -- ARGS...
#       Run LEG_BIN (default PG_BIN) on PG_DISC into DIR: DIR is deleted and
#       made again, the log is DIR/run.log and the exit status DIR/rc. A live
#       leg runs under OP_XVFB with --input-lock and --background 1. Each run
#       boots in its own sandbox root, so two legs at once share no card or
#       savestate. Returns 1 when the run wrote no log.
#   op_px_diff A B [LEVEL]
#       Print the pixels of two PNGs that differ by more than LEVEL (default
#       0) in any of R, G and B, or "missing" or "shape".
#
# LEG_RUNTIME (--max-runtime-seconds, default 840) and LEG_TIMEOUT (the outer
# `timeout`, default 900) bound a run.

op_leg() {
    local dir="$1" mode="$2" rc=0 root; shift 2
    local -a env=()
    while [[ "${1:-}" == --env ]]; do env+=("$2"); shift 2; done
    [[ "${1:-}" == -- ]] && shift
    rm -rf "${dir:?}"; mkdir -p "$dir"
    root="$(op_sandbox_run_root)" || return 1
    local -a cmd=(env OPENPETE_VIBRATION=0 "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards"
                  "${env[@]}")
    if [[ "$mode" == headless ]]; then
        cmd+=(timeout -k 10 "${LEG_TIMEOUT:-900}" "${LEG_BIN:-$PG_BIN}" --headless)
    else
        cmd+=("${OP_XVFB[@]}" timeout -k 10 "${LEG_TIMEOUT:-900}" "${LEG_BIN:-$PG_BIN}"
              --input-lock --background 1)
    fi
    # stdin is closed: a row loop reads its manifest on its own stdin.
    op_own_run "${cmd[@]}" --no-config --disc "$PG_DISC" --disc-cache 0 --mute 1 --vibration 0 \
        "${PG_RUN_ARGS[@]}" --max-runtime-seconds "${LEG_RUNTIME:-840}" "$@" \
        </dev/null >"$dir/run.log" 2>&1 || rc=$?
    echo "$rc" >"$dir/rc"
    rm -rf "${root:?}"
    [[ -s "$dir/run.log" ]]
}

op_px_diff() {
    python3 - "$1" "$2" "${3:-0}" <<'PY'
import os, sys
import numpy as np
from PIL import Image
a, b, lvl = sys.argv[1], sys.argv[2], int(sys.argv[3])
if not (os.path.isfile(a) and os.path.isfile(b)):
    print("missing"); sys.exit(0)
A = np.asarray(Image.open(a).convert("RGB")).astype(int)
B = np.asarray(Image.open(b).convert("RGB")).astype(int)
print("shape" if A.shape != B.shape else int((np.abs(A - B) > lvl).any(axis=2).sum()))
PY
}
