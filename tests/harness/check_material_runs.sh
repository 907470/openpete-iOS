#!/usr/bin/env bash
# A material's runs under the texture filter: what they read of the pixel
# itself (a model face's texel at op_uv_exact(), and globals initialised before
# op_material() runs), a run that returns no number, and a model material's runs
# that would lie below texel 0.
#
# Under the texture filter op_material() runs once per filter tap, on that
# tap's texel. The texel a model material reads at op_uv_exact() must be the same
# in every run, so that it stays hard, and a global of the material must hold
# the pixel's own position, whether a filter is on or not. A run whose division
# gives no number is black at its texel, as without a filter, and must not
# spoil the pixels its weight reaches. A tap of a model face can lie at texel -1;
# its run reads texel 0 instead, so a material sees no coordinate below 0.
#
# mods/mat-fx-runs on the Artisans hub, cache forced on, terrain alone drawn.
# Legs, a shader and its params.x:
#   texel    the texel at the pixel's position, nearest: the picture nan and the
#            stripes are held against
#   global   stripes at a global initialised from op_uv(), at nearest and bilinear
#   inside   stripes at op_uv() read in op_material(), nearest
#   exact    stripes at op_uv_exact(), bilinear
#   nan      a colour of at most 0.6, no number at dark texels, at nearest and
#            bilinear
# Three on Spyro in the same place, he alone drawn:
#   hard     the Modding pages' example, at nearest and bilinear
#   soft     the control: the run's own texel, bilinear
# Three more, bilinear, on Spyro with everything drawn:
#   below    magenta where an earlier run of the pixel lay below 0
#   texel0   the control: a run on texel 0 counts as one below 0
#   edge     magenta where the pixel itself lies in the first half texel, the
#            one place where a tap can lie below 0
# Pass: hard bilinear equals hard nearest but for the last bit of a weighted
# mean (at most MAXROUND pixels, by one level); global nearest equals inside
# nearest; global bilinear equals exact bilinear; no pixel of nan bilinear is
# brighter than its material can make it, but for those that nearest shows so
# too, where no terrain lies, and no more of them are black than at nearest;
# below marks no pixel. Engagement: soft differs from hard nearest by more than
# one level on at least MINEDGE pixels, so his faces are filtered; the stripes
# cover at least a twentieth of the picture; nan at nearest
# blackens at least 100 pixels texel shows; edge and texel0 mark at least
# MINBELOW pixels each, so faces whose taps can lie below 0 are in view and a
# marked run shows.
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

MINEDGE="${MINEDGE:-500}" MAXROUND="${MAXROUND:-10}" MINBELOW="${MINBELOW:-10}"
WORK="${OUT:-${TMPDIR:-/tmp}/openpete-matruns.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# leg <tag> <shader> <params.x> <filter> [paths]: one capture at $WORK/<tag>-vk.png, its log beside it. The terrain's
# material, or Spyro's for below.frag and when paths, the ones drawn, are named; under the filter his module is the filtered twin.
leg() {
    local tag="$1" md="$WORK/mods-$1" channel=terrain module=terrain
    local -a view=(--freecam-pose "pos=(84992, 45582, 9948) yaw=1024 pitch=160" --lod extended --render-paths terrain)
    if [ "$2" = below ] || [ -n "${5:-}" ]; then
        channel=player module=filt view=(--freecam-pose "pos=(84992, 46135, 9816) yaw=1024 pitch=160" --lod original ${5:+--render-paths "$5"})
        [ "$4" = nearest ] && module=
    fi
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-runs "$md/mat-fx-runs"
    rm -rf "${md:?}/mat-fx-runs/.build"
    echo mat-fx-runs > "$md/enabled.txt"
    sed -i "s#^frag .*#frag    = \"shaders/$2.frag\"#; s#^channel .*#channel = \"$channel\"#; s#^params .*#params  = [$3.0, 0.0, 0.0, 0.0]#" "$md/mat-fx-runs/mod.toml"
    rm -f "$WORK/$tag-vk.png" "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$4" \
        --skip-to-level artisans "${view[@]}" --screenshot-native-only --screenshot-on-frame 1900 \
        --screenshot-output "$WORK/$tag.png" --frame-limit 1910 \
        || { echo "[matruns] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return; }
    if ! grep -q "mat-fx-runs: .*$2.frag${module:+.$module} compiled" "$WORK/$tag.log"; then
        echo "[matruns] FAIL: $tag: the material's $module module did not compile"; fail=1
    fi
}
leg texel-off  hard 0 nearest
leg global-off own  0 nearest
leg inside-off own  1 nearest
leg global-on  own  0 bilinear
leg exact-on   own  2 bilinear
leg nan-off    nan  0 nearest
leg nan-on     nan  0 bilinear
leg hard-off   hard 0 nearest  spyro
leg hard-on    hard 0 bilinear spyro
leg soft-on    hard 1 bilinear spyro
leg below-on   below 0 bilinear
leg texel0-on  below 1 bilinear
leg edge-on    below 2 bilinear
[ "$fail" = 0 ] || { echo "[matruns] $GAME FAIL"; exit 1; }

python3 - "$WORK" "$MINEDGE" "$MAXROUND" "$MINBELOW" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w, edge, most, below = sys.argv[1], *(int(a) for a in sys.argv[2:5])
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
equal("hard-on", "hard-off", "Spyro from the texel at op_uv_exact(), filter on against off", most)
equal("global-off", "inside-off", "a global from op_uv() against op_uv(), filter off")
equal("global-on", "exact-on", "a global from op_uv() against op_uv_exact(), filter on")
d("nan-on", "nan-off"), d("inside-off", "texel-off")
bright = {k: im[k].max(axis=2) > 0.6 * 255 + 1 for k in ("nan-on", "nan-off")}
over, none = int((bright["nan-on"] & ~bright["nan-off"]).sum()), int(bright["nan-off"].sum())
black = {k: (im[k].max(axis=2) == 0) for k in ("nan-on", "nan-off", "texel-off")}
dark = int((black["nan-off"] & ~black["texel-off"]).sum())
print(f"[matruns]   no number at dark texels: {over} px too bright, {int(black['nan-on'].sum())} black against {int(black['nan-off'].sum())} at nearest, {dark} of them by the material; {none} px too bright at nearest too, without terrain")
if none * 2 > bright["nan-off"].size:
    print("[matruns] FAIL: VACUOUS: most of the picture is without terrain"); bad = True
if over or black["nan-on"].sum() > black["nan-off"].sum():
    print("[matruns] FAIL: a run that is no number spoils pixels beside its texel"); bad = True
if dark < 100:
    print("[matruns] FAIL: VACUOUS: no dark texel in view"); bad = True
eng, stripes = int((d("soft-on", "hard-off") > 1).sum()), d("inside-off", "texel-off")
print(f"[matruns]   control, the run's own texel: {eng} px differ (engagement, at least {edge}); stripes on {int((stripes > 32).sum())} px")
if eng < edge or (stripes > 32).sum() * 20 < stripes.size:
    print("[matruns] FAIL: VACUOUS: the filter reached too little of Spyro, or no stripes"); bad = True
d("below-on", "texel0-on"), d("below-on", "edge-on")
marked = {k: int(((im[k][..., 0] > 200) & (im[k][..., 1] < 60) & (im[k][..., 2] > 200)).sum()) for k in ("below-on", "texel0-on", "edge-on")}
print(f"[matruns]   runs below texel 0: {marked['below-on']} px marked; control, texel 0 taken for one: {marked['texel0-on']} px, "
      f"pixels in the first half texel: {marked['edge-on']} px (engagement, at least {below} each)")
if marked["below-on"]:
    print("[matruns] FAIL: a material sees a coordinate below 0"); bad = True
if min(marked["texel0-on"], marked["edge-on"]) < below:
    print("[matruns] FAIL: VACUOUS: no face with a tap below 0 in view, or the material cannot show one"); bad = True
sys.exit(1 if bad else 0)
PY
[ "$fail" = 0 ] && echo "[matruns] $GAME PASS" || echo "[matruns] $GAME FAIL"
exit "$fail"
