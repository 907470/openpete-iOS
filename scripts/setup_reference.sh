#!/usr/bin/env bash
# scripts/setup_reference.sh - fetch, patch and build the reference emulator
# that captures the oracle goldens.
#
# The reference is ares's PlayStation core at the commit in
# tools/reference/ares/COMMIT with tools/reference/ares/ares.patch applied:
# hooks for the recorder, and the pad, power-on RAM and projection changes
# docs/src/developer/psx-oracle.md lists. ares is under the ISC licence
# (tools/reference/ares/LICENSE). The checkout goes to
# third_party/reference/ares and is replaced when it is at another commit or
# carries another patch. The build runs in the developer image: directly when
# this script is already inside it, else through scripts/container.sh.
#
# Knob: OPENPETE_REFERENCE_URL, the repository to fetch from.
# Exit: 0 built; 1 a step failed; 64 a missing input.
set -euo pipefail
cd "$(dirname "$0")/.."
URL="${OPENPETE_REFERENCE_URL:-https://github.com/ares-emulator/ares.git}"
COMMIT="$(tr -d ' \n' < tools/reference/ares/COMMIT)"
[[ "$COMMIT" =~ ^[0-9a-f]{40}$ ]] || { echo "[setup-ref] tools/reference/ares/COMMIT holds no commit id" >&2; exit 64; }
PATCH="$PWD/tools/reference/ares/ares.patch"
SRC=third_party/reference/ares
STAMP="$COMMIT $(sha256sum < "$PATCH" | cut -c1-64)"

# The lock tools/reference/build.sh builds under: a fetch never replaces the
# checkout another run is compiling.
mkdir -p third_party/reference
exec 8> third_party/reference/build.lock
flock 8
if [[ "$(cat third_party/reference/ares.stamp 2>/dev/null || true)" != "$STAMP" ]]; then
    rm -rf third_party/reference/ares third_party/reference/ares.stamp
    mkdir -p "$SRC"
    git init -q "$SRC"
    echo "[setup-ref] fetching ares $COMMIT"
    git -C "$SRC" fetch -q --depth 1 "$URL" "$COMMIT"
    git -C "$SRC" checkout -q --detach FETCH_HEAD
    [[ "$(git -C "$SRC" rev-parse HEAD)" == "$COMMIT" ]] || { echo "[setup-ref] the fetched commit is not $COMMIT" >&2; exit 1; }
    git -C "$SRC" apply --whitespace=nowarn "$PATCH"
    echo "$STAMP" > third_party/reference/ares.stamp
fi
exec 8>&-
if [[ -d /opt/openpete-dev-image ]]; then
    tools/reference/build.sh
else
    scripts/container.sh reference
fi
