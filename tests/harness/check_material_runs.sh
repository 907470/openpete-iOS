#!/usr/bin/env bash
# A terrain material's runs under the texture filter: what they read of the
# pixel itself (the texel it shows without a filter, and globals initialised
# before op_material() runs), and a run that returns no number.
#
# Under the texture filter op_material() runs once per filter tap, on that
# tap's texel. Past a tile's edge the tap is the neighbouring tile's texel,
# under that tile's page and CLUT. op_psx_texel_exact() must still return the
# pixel's own texel in every run, and a global of the material must hold the
# pixel's own position, whether a filter is on or not. A run whose division
# gives no number is black at its texel, as without a filter, and must not
# spoil the pixels its weight reaches.
#
# mods/mat-fx-runs on the Artisans hub, cache forced on, terrain alone drawn.
# Legs, a shader and its params.x:
#   hard     the Modding pages' example, at nearest and bilinear
#   run      the control: the texel at the pixel's position in the page of
#            the run's texel, bilinear
#   global   stripes at a global initialised from op_uv(), at nearest and bilinear
#   inside   stripes at op_uv() read in op_material(), nearest
#   exact    stripes at op_uv_exact(), bilinear
#   nan      a colour of at most 0.6, no number at dark texels, at nearest and
#            bilinear
# Pass: hard bilinear equals hard nearest but for the last bit of a weighted
# mean (at most MAXROUND pixels, by one level); global nearest equals inside
# nearest; global bilinear equals exact bilinear; no pixel of nan bilinear is
# brighter than its material can make it, and no more of them are black than
# at nearest. Engagement: run differs from
# hard nearest by more than one level on at least MINEDGE pixels, so taps on
# other tiles' pages are in view; the stripes cover at least a twentieth of the
# picture; nan at nearest blackens at least 100 pixels hard shows.
#
# Usage: tests/harness/check_material_runs.sh [--game spyro-1] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 64
[ "$GAME" = spyro-1 ] || { echo "[matruns] SKIP: no view for $GAME"; exit 64; }
pg_resolve "$GAME"
[ -x "$PG_BIN" ] || { echo "[matruns] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[matruns] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[matruns] SKIP: PIL or numpy unavailable"; exit 64; }

MINEDGE="${MINEDGE:-500}" MAXROUND="${MAXROUND:-10}"
WORK="${OUT:-${TMPDIR:-/tmp}/openpete-matruns.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# leg <tag> <shader> <params.x> <filter>: one capture at $WORK/<tag>-vk.png, its log beside it.
leg() {
    local tag="$1" md="$WORK/mods-$1"
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-runs "$md/mat-fx-runs"
    rm -rf "${md:?}/mat-fx-runs/.build"
    echo mat-fx-runs > "$md/enabled.txt"
    sed -i "s#^frag .*#frag    = \"shaders/$2.frag\"#; s#^params .*#params  = [$3.0, 0.0, 0.0, 0.0]#" "$md/mat-fx-runs/mod.toml"
    rm -f "$WORK/$tag-vk.png" "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1)
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$4" \
        --skip-to-level artisans --freecam-pose "pos=(84992, 45582, 9948) yaw=1024 pitch=160" \
        --lod extended --render-paths terrain --screenshot-native-only --screenshot-on-frame 1900 \
        --screenshot-output "$WORK/$tag.png" --frame-limit 1910 \
        || { echo "[matruns] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return; }
    if ! grep -q "mat-fx-runs: .*$2.frag.terrain compiled" "$WORK/$tag.log"; then
        echo "[matruns] FAIL: $tag: the material's terrain module did not compile"; fail=1
    fi
}
leg hard-off   hard 0 nearest
leg hard-on    hard 0 bilinear
leg run-on     run  0 bilinear
leg global-off own  0 nearest
leg inside-off own  1 nearest
leg global-on  own  0 bilinear
leg exact-on   own  2 bilinear
leg nan-off    nan  0 nearest
leg nan-on     nan  0 bilinear
[ "$fail" = 0 ] || { echo "[matruns] $GAME FAIL"; exit 1; }

python3 - "$WORK" "$MINEDGE" "$MAXROUND" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w, edge, most = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
im = {}
def d(a, b):
    for k in (a, b):
        if k not in im:
            im[k] = np.asarray(Image.open(f"{w}/{k}-vk.png").convert("RGB")).astype(int)
    return np.abs(im[a] - im[b]).max(axis=2)
bad = False
def equal(a, b, what, most=0):
    global bad
    e = d(a, b)
    print(f"[matruns]   {what}: {int((e > 0).sum())} px differ, max {e.max()}")
    if (e > 0).sum() > most or e.max() > (1 if most else 0):
        print(f"[matruns] FAIL: {what}"); bad = True
equal("hard-on", "hard-off", "the pixel's own texel, filter on against off", most)
equal("global-off", "inside-off", "a global from op_uv() against op_uv(), filter off")
equal("global-on", "exact-on", "a global from op_uv() against op_uv_exact(), filter on")
d("nan-on", "nan-off")
over = int((im["nan-on"].max(axis=2) > 0.6 * 255 + 1).sum())
black = {k: (im[k].max(axis=2) == 0) for k in ("nan-on", "nan-off", "hard-off")}
dark = int((black["nan-off"] & ~black["hard-off"]).sum())
print(f"[matruns]   no number at dark texels: {over} px too bright, {int(black['nan-on'].sum())} black against {int(black['nan-off'].sum())} at nearest, {dark} of them by the material")
if over or black["nan-on"].sum() > black["nan-off"].sum():
    print("[matruns] FAIL: a run that is no number spoils pixels beside its texel"); bad = True
if dark < 100:
    print("[matruns] FAIL: VACUOUS: no dark texel in view"); bad = True
eng, stripes = int((d("run-on", "hard-off") > 1).sum()), d("inside-off", "hard-off")
print(f"[matruns]   control, the run's page: {eng} px differ (engagement, at least {edge}); stripes on {int((stripes > 32).sum())} px")
if eng < edge or (stripes > 32).sum() * 20 < stripes.size:
    print("[matruns] FAIL: VACUOUS: too few taps on another tile's page, or no stripes"); bad = True
sys.exit(1 if bad else 0)
PY
[ "$fail" = 0 ] && echo "[matruns] $GAME PASS" || echo "[matruns] $GAME FAIL"
exit "$fail"
