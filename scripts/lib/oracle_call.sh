#!/usr/bin/env bash
# scripts/lib/oracle_call.sh - calls the oracle gate for a short run.
#
#   scripts/lib/oracle_call.sh VBLS [GATE ARGUMENT...]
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
[[ $# -ge 1 && "$1" =~ ^[1-9][0-9]*$ ]] || { echo "usage: $0 VBLS [GATE ARGUMENT...]" >&2; exit 2; }
_vbls="$1"; shift
"$(dirname "${BASH_SOURCE[0]}")/../../tests/harness/check_psx_oracle.sh" --truncate "$_vbls" "$@"
_code=$?
case "$_code" in
    4) exit 0 ;;
    0) echo "[oracle-call] the run reached the golden's end within $_vbls VBLs; a short run was expected" >&2; exit 2 ;;
    *) exit "$_code" ;;
esac
