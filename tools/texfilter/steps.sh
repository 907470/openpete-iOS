#!/usr/bin/env bash
# steps.sh <steps-file> [start-budget-s]: runs each line of the step file (a
# shell command; blank lines and lines starting with # are skipped) in order,
# each under its own `scripts/bench/timing_lock.py shared` hold and nice -n 10.
# A line that exits 0 is recorded in <steps-file>.done (its line number) and
# skipped on the next invocation, so an interrupted file resumes. With a
# budget, a new line starts only while fewer than that many seconds have
# passed since the start. Stops at the first failing line (exit 1).
# LOCK_LABEL names the hold (default texfilter).
set -u
F="${1:?steps file}"; B="${2:-}"
TF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TF_REPO="$(cd "$TF_DIR/../.." && pwd)"
D="$F.done"; touch "$D"
t0=$SECONDS; n=0
while IFS= read -r line; do
    n=$((n + 1))
    [[ -z "$line" || "$line" == \#* ]] && continue
    grep -qx "$n" "$D" && continue
    [[ -n "$B" ]] && (( SECONDS - t0 >= B )) && break
    echo "[$(date +%T)] $(basename "$F"):$n $line"
    if (cd "$TF_REPO" && python3 scripts/bench/timing_lock.py shared --label "${LOCK_LABEL:-texfilter}" -- \
            nice -n 10 bash -c "$line"); then
        echo "$n" >> "$D"
    else
        echo "[$(date +%T)] FAILED $(basename "$F"):$n"; exit 1
    fi
done < "$F"
echo "[$(date +%T)] $(basename "$F") stop ($(wc -l < "$D") done)"
