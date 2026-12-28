#!/usr/bin/env bash
# scripts/lib/oracle_call.sh - calls the oracle gate for a short run.
#
#   scripts/lib/oracle_call.sh VBLS [GATE ARGUMENT...]
#   scripts/lib/oracle_call.sh --findings [FILE...]
#
# The second form prints, of the gate's output in FILE or on stdin, every finding
# of the judge, why nothing ran, and the verdict: what a harness shows when its
# oracle run is not what it wants.
#
# Runs tests/harness/check_psx_oracle.sh --truncate VBLS with the arguments,
# passes its output through and exits 0 only when the gate's own exit code is
# 4: it was asked for a short run, compared what the run reached, every check
# such a run owes ran, and nothing was found. The gate's other codes come
# through as they are, so a skip stays a skip; a run that reached the golden's
# end before VBLS (0) is a failure here, since it is not the short run the
# caller set up.
#
# A caller decides on the exit code, never on text in the output: the
# verifier's lines are printed before the gate has judged.
set -uo pipefail
if [[ "${1:-}" == --findings ]]; then
    shift
    # A run that never started has no findings: the gate says why on the line before its verdict.
    awk '/^\[psx-oracle\] / {
             if ($2 == "verdict:" && /not run|SKIP/ && last != "") print substr(last, 1, 400)
             if ($2 == "FAIL" || $2 == "VACUOUS" || $2 == "verdict:") { print substr($0, 1, 400); said = 1 }
             last = $0
         }
         END { if (!said) print "[psx-oracle] the output holds no finding and no verdict" }' "$@"
    exit 0
fi
[[ $# -ge 1 && "$1" =~ ^[1-9][0-9]*$ ]] || { echo "usage: $0 VBLS [GATE ARGUMENT...] | --findings [FILE...]" >&2; exit 2; }
_vbls="$1"; shift
"$(dirname "${BASH_SOURCE[0]}")/../../tests/harness/check_psx_oracle.sh" --truncate "$_vbls" "$@"
_code=$?
case "$_code" in
    4) exit 0 ;;
    0) echo "[oracle-call] the run reached the golden's end within $_vbls VBLs; a short run was expected" >&2; exit 2 ;;
    *) exit "$_code" ;;
esac
