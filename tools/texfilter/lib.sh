#!/usr/bin/env bash
# lib.sh - paths shared by the texfilter shell tools. SOURCED, not executed.
#
#   TF_DIR        this directory (tools/texfilter of the checkout)
#   TF_REPO       the checkout holding it (main checkout or worktree)
#   TF_OUT        the root for captures, states and scores:
#                 $TEXFILTER_OUT, else ${TMPDIR:-/tmp}/openpete-texfilter.
#                 The sandbox refuses a game run whose screenshot path
#                 lies inside the real data directory, so the default is
#                 outside it; copy results worth keeping from there.
#   TF_BUILD_DIR  the build directory of the binary under test:
#                 $TEXFILTER_BUILD_DIR, else $TF_REPO/build/linux-release
# Sourcing also sources scripts/lib/sandbox.sh, so every game run of a
# script that sources this file starts inside a scratch sandbox root, and
# exports OPENPETE_VIBRATION=0.
TF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TF_REPO="$(cd "$TF_DIR/../.." && pwd)"
TF_OUT="${TEXFILTER_OUT:-${TMPDIR:-/tmp}/openpete-texfilter}"
TF_BUILD_DIR="${TEXFILTER_BUILD_DIR:-$TF_REPO/build/linux-release}"
export OPENPETE_VIBRATION=0
# shellcheck source=scripts/lib/sandbox.sh
source "$TF_REPO/scripts/lib/sandbox.sh"
