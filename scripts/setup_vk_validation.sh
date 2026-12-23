#!/usr/bin/env bash
# scripts/setup_vk_validation.sh - fetch the pinned Vulkan validation layer
# tests/harness/check_vk_validation.sh loads.
#
# A distribution's own layer can predate the extensions the renderer uses:
# Ubuntu 22.04 ships 1.3.204, which does not know
# VK_EXT_graphics_pipeline_library and dereferences the state pointers a
# library part legally leaves NULL. The pin is LunarG's Ubuntu 22.04 package
# of the 1.4.313 layer, by URL and sha256; the hash is checked before the
# archive is unpacked.
#
# Lands in .tools/vulkan-validation/ (gitignored) and nowhere else: no
# package is installed and no system or per-user Vulkan directory is
# written, so only a process given VK_LAYER_PATH sees this layer.
#
#   lib/libVkLayer_khronos_validation.so
#   explicit_layer.d/VkLayer_khronos_validation.json
#             the package's manifest with library_path made absolute: the
#             shipped bare file name resolves through the loader's library
#             search, which finds the system's layer first
#   copyright the package's licence file (Apache-2.0)
#   STAMP     the archive's sha256 and the library's, written last
#
# Idempotent: a current tree is verified and left alone; anything else is
# replaced. --check runs only that verification: exit 0 when the tree is
# current, 1 (naming what differs) when it is missing or stale, with no
# download. A .tools/ moved to another path reads as stale, since the
# manifest names the old one.
#
# .tools/ is the main checkout's, also from a linked worktree
# (scripts/lib/tools_dir.sh; OPENPETE_TOOLS_DIR overrides).
#
# Requires: curl, sha256sum, dpkg-deb, python3.
set -euo pipefail
cd "$(dirname "$0")/.."
# shellcheck source=scripts/lib/tools_dir.sh
source scripts/lib/tools_dir.sh
TOOLS=$(openpete_tools_dir .)
CHECK=0
case "${1:-}" in
    "") ;;
    --check) CHECK=1 ;;
    *) echo "usage: scripts/setup_vk_validation.sh [--check]" >&2; exit 64 ;;
esac

VERSION="1.4.313"
SHA256="1acc03ef2b13702e88b062c46afee2abd6ddea064c7d02c31458ce1d60036415"
URL="https://packages.lunarg.com/vulkan/${VERSION}/pool/main/v/vulkan-validationlayers/vulkan-validationlayers_${VERSION}.0~rc2-1lunarg22.04-1_amd64.deb"
DEST="$TOOLS/vulkan-validation"
SO="lib/libVkLayer_khronos_validation.so"
JSON="explicit_layer.d/VkLayer_khronos_validation.json"

say() { echo "[setup-vk-validation] $*"; }

# Print why DEST is not current, or nothing when it is.
stale_reason() {
    local f
    for f in "$SO" "$JSON" copyright STAMP; do
        [[ -f "$DEST/$f" ]] || { echo "$DEST/$f missing"; return; }
    done
    local so_sha
    so_sha="$(sha256sum "$DEST/$SO" | cut -d' ' -f1)"
    [[ "$(cat "$DEST/STAMP")" == "$SHA256 $so_sha" ]] ||
        { echo "$DEST/STAMP does not name the pinned archive and the library present"; return; }
    python3 -I - "$DEST/$JSON" "$DEST/$SO" "$VERSION" <<'PY' ||
import json, sys
try:
    layer = json.load(open(sys.argv[1]))["layer"]
    ok = layer["library_path"] == sys.argv[2] and layer["api_version"] == sys.argv[3]
except (ValueError, KeyError):
    ok = False
sys.exit(not ok)
PY
        echo "$DEST/$JSON does not name $DEST/$SO at version $VERSION"
}

why="$(stale_reason)"
if [[ -z "$why" ]]; then
    say "validation layer $VERSION already current in $DEST"
    exit 0
fi
if [[ $CHECK -eq 1 ]]; then
    say "$why" >&2
    exit 1
fi

for t in curl sha256sum dpkg-deb python3; do
    command -v "$t" >/dev/null || { say "$t not found" >&2; exit 1; }
done
say "$why"
mkdir -p "$TOOLS"
WORK="$(mktemp -d "$TOOLS/vulkan-validation.XXXXXX")"
trap 'rm -rf "${WORK:?}"' EXIT
say "downloading $(basename "$URL")"
curl --fail --retry 5 -L -sS -o "$WORK/layer.deb" "$URL"
echo "$SHA256  $WORK/layer.deb" | sha256sum -c --quiet - ||
    { say "refusing: the download's sha256 is not $SHA256" >&2; exit 1; }
dpkg-deb -x "$WORK/layer.deb" "$WORK/unpacked"

mkdir -p "$WORK/tree/lib" "$WORK/tree/explicit_layer.d"
cp "$WORK/unpacked/usr/lib/x86_64-linux-gnu/$(basename "$SO")" "$WORK/tree/$SO"
cp "$WORK/unpacked/usr/share/doc/vulkan-validationlayers/copyright" "$WORK/tree/copyright"
python3 -I - "$WORK/unpacked/usr/share/vulkan/$JSON" "$WORK/tree/$JSON" "$DEST/$SO" <<'PY'
import json, sys
src, dst, lib = sys.argv[1:]
manifest = json.load(open(src))
manifest["layer"]["library_path"] = lib
with open(dst, "w") as f:
    json.dump(manifest, f, indent=4)
    f.write("\n")
PY
echo "$SHA256 $(sha256sum "$WORK/tree/$SO" | cut -d' ' -f1)" >"$WORK/tree/STAMP"
rm -rf "${DEST:?}"
mv "$WORK/tree" "$DEST"

why="$(stale_reason)"
[[ -z "$why" ]] || { say "installed tree is not current: $why" >&2; exit 1; }
say "installed validation layer $VERSION in $DEST"
