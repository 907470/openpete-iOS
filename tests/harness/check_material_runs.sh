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
# One more on Spyro starts at nearest:
#   include  hard.frag with its example in an included file, which is edited once
#            the material is compiled; the filter goes on after that
# and one ships the module include compiled, without its source, and only loads:
#   prebuilt the log names it as a material the filter does not reach; with its
#            channel turned to terrain it warns of the cached ground too, and on
#            Spyro it does not
# Four at nearest on Spyro alone, of a material with specialization constants
# whose ids its contract does not declare, though engine stages do:
#   ids      magenta where one of them lost its default
#   ids-pre  the same as a prebuilt module, without its source
#   ids-none the same material without the constants
#   ids-lost the control: magenta everywhere
# Six more of it, bilinear: ids-on, ids-pre-on (a prebuilt stays unfiltered) and
# none-on on Spyro; ids-ter, none-ter and lost-ter on the terrain of the cache.
# The engine compiles the filter into one module with the material's source there,
# where an id that both declare is an error.
# Pass: hard bilinear equals hard nearest but for the last bit of a weighted
# mean (at most MAXROUND pixels, by one level); global nearest equals inside
# nearest; global bilinear equals exact bilinear; no pixel of nan bilinear is
# brighter than its material can make it, but for those that nearest shows so
# too, where no terrain lies, and no more of them are black than at nearest;
# below marks no pixel; include's filtered module is refused, since it would hold
# the edited text beside a nearest one of the text before (the log's warning);
# ids, ids-pre and ids-pre-on equal ids-none, ids-on equals none-on and ids-ter
# none-ter.
# Engagement: soft differs from hard nearest by more than
# one level on at least MINEDGE pixels, so his faces are filtered; the stripes
# cover at least a twentieth of the picture; nan at nearest
# blackens at least 100 pixels texel shows; edge and texel0 mark at least
# MINBELOW pixels each, so faces whose taps can lie below 0 are in view and a
# marked run shows; ids-lost differs from ids-none, none-on from
# ids-none and lost-ter from none-ter on at least MINEDGE pixels.
#
# Usage: tests/harness/check_material_runs.sh [--game spyro-1] [--out DIR]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" ARGS=()
pg_only "--game: --game= --out:" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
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

# module_of <mod dir> <shader>: the stock module in the mod's compile cache, 16 digits after the shader's name.
module_of() {
    local -a at=("$1/.build/shaders/shaders_$2.frag."????????????????.spv)
    [ ${#at[@]} = 1 ] && [ -e "${at[0]}" ] || { echo "[matruns] ERROR: ${#at[@]} modules for $2 in $1" >&2; return 1; }
    printf '%s\n' "${at[0]}"
}
# as_prebuilt <shaders dir> <shader>: its source replaced by the module the leg "ids" compiled, with prebuilt_leg's sidecar, which any material's
# module takes.
as_prebuilt() {
    rm -f "${1:?}/$2.frag"
    cp "$(module_of "$WORK/mods-ids/mat-fx-runs" "$2")" "$1/$2.frag.spv"
    cp "$WORK/mods-prebuilt/mat-fx-runs/shaders/hard.frag.spv.ihash" "$1/$2.frag.spv.ihash"
}
# without_ids <shaders dir> <shader>: its specialization constants turned into plain ones.
without_ids() { sed -i 's/^layout(constant_id = [0-9]*) //' "$1/$2.frag"; }

# leg <tag> <shader> <params.x> <filter> [paths] [edit]: one capture at $WORK/<tag>-vk.png, its log beside it. The terrain's
# material, or Spyro's for below.frag and when paths, the ones drawn, are named; under the filter his module is the filtered twin.
# edit, a function above, changes the shader before the run.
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
    [ "${6:-}" = "" ] || "$6" "$md/mat-fx-runs/shaders" "$2"
    rm -f "$WORK/$tag-vk.png" "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$4" \
        --skip-to-level artisans "${view[@]}" --screenshot-native-only --screenshot-on-frame 1900 \
        --screenshot-output "$WORK/$tag.png" --frame-limit 1910 \
        || { echo "[matruns] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return; }
    if [ "${6:-}" = as_prebuilt ]; then
        grep -qa "$2.frag: prebuilt .spv accepted" "$WORK/$tag.log" \
            || { echo "[matruns] FAIL: $tag: the prebuilt module was not accepted"; fail=1; }
    elif ! grep -q "mat-fx-runs: .*$2.frag${module:+.$module} compiled" "$WORK/$tag.log"; then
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
# include_leg: the include edited between the material's compile and the filter's first use.
include_leg() {
    local log="$WORK/include.log" md="$WORK/mods-include" pid edited=0
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-runs "$md/mat-fx-runs"
    rm -rf "${md:?}/mat-fx-runs/.build"
    echo mat-fx-runs > "$md/enabled.txt"
    local sh="$md/mat-fx-runs/shaders"
    sed -n '/^vec4 op_material/,$p' "$sh/hard.frag" > "$sh/body.glsl"
    sed -i '/^vec4 op_material/,$d' "$sh/hard.frag"
    echo '#include "body.glsl"' >> "$sh/hard.frag"
    sed -i 's#^frag .*#frag    = "shaders/hard.frag"#; s#^channel .*#channel = "player"#' "$md/mat-fx-runs/mod.toml"
    rm -f "$log"
    # Beside the run, for as long as it lasts, since its start may wait for a timing window: the edit follows the last of the
    # four modules the material compiles.
    ( while kill -0 $$ 2>/dev/null; do
          compgen -G "$md/mat-fx-runs/.build/shaders/shaders_hard.frag.actor.*.hash" >/dev/null && { echo "// edited" >> "$sh/body.glsl"; exit; }
          sleep 0.05
      done ) &
    pid=$!
    local -a PG_CAPTURE_ENV=(OPENPETE_LIVE_SWITCH=1800:texture-filter=1)
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$log" "$WORK/include-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter nearest --skip-to-level artisans \
        --lod original --render-paths spyro --screenshot-native-only --screenshot-on-frame 1900 \
        --screenshot-output "$WORK/include.png" --frame-limit 1910 \
        || { echo "[matruns] FAIL: include: run failed (log $log)"; fail=1; }
    kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
    grep -q '^// edited' "$sh/body.glsl" && edited=1
    if [ "$edited" = 0 ] || ! grep -qa 'texture-filter -> bilinear' "$log"; then
        echo "[matruns] FAIL: VACUOUS: include: edited $edited, or the filter was not switched on (log $log)"; fail=1
    elif ! grep -qa 'mat-fx-runs: shader shaders/hard.frag: the source or an include changed' "$log"; then
        echo "[matruns] FAIL: include: a filtered module was built from the edited include (log $log)"; fail=1
    else
        echo "[matruns]   include: the filtered module of an edited include is refused"
    fi
}
include_leg

# prebuilt_run <log> <mods dir>: a short run with the prebuilt module.
prebuilt_run() {
    rm -f "$1"
    local PG_CAPTURE_TIMEOUT=300
    pg_capture "$1" "" -- --mute 1 --vibration 0 --no-card --mods-dir "$2" --frame-limit 60 \
        || { echo "[matruns] FAIL: prebuilt: run failed (log $1)"; fail=1; }
}
# prebuilt_leg: the plain module include compiled, as a mod ships one: beside a missing source, with the interface hash the
# engine names when it refuses the module without one.
prebuilt_leg() {
    local log="$WORK/prebuilt.log" bare="$WORK/prebuilt-bare.log" md="$WORK/mods-prebuilt" sh
    rm -rf "${md:?}"
    cp -r "$WORK/mods-include" "$md"
    sh="$md/mat-fx-runs/shaders"
    mv "$(module_of "$md/mat-fx-runs" hard)" "$sh/hard.frag.spv"
    rm -rf "${md:?}/mat-fx-runs/.build" "${sh:?}/hard.frag"
    prebuilt_run "$bare" "$md"
    if grep -qa 'hard.frag: prebuilt .spv accepted' "$bare"; then
        echo "[matruns] FAIL: prebuilt: the module was accepted without a sidecar (log $bare)"; fail=1
    fi
    grep -aoE "shaders/hard.frag: no source .* hash for it is [0-9a-f]{64}" "$bare" | sed 's/.* //;q' >"$sh/hard.frag.spv.ihash"
    prebuilt_run "$log" "$md"
    if ! grep -qa 'hard.frag: prebuilt .spv accepted' "$log"; then
        echo "[matruns] FAIL: VACUOUS: prebuilt: the module was not accepted (log $log)"; fail=1
    elif ! grep -qa 'material with prebuilt frag shaders/hard.frag: the texture filter does not reach it' "$log"; then
        echo "[matruns] FAIL: prebuilt: the log does not name the material the filter leaves out (log $log)"; fail=1
    else
        echo "[matruns]   prebuilt: the log names the material the filter leaves out"
    fi
    local ground="hard.frag: it is not drawn on the ground while the terrain cache is on" tlog="$WORK/prebuilt-terrain.log"
    rm -rf "${md:?}-terrain"
    cp -r "$md" "$md-terrain"
    sed -i 's#^channel .*#channel = "terrain"#' "$md-terrain/mat-fx-runs/mod.toml"
    prebuilt_run "$tlog" "$md-terrain"
    if ! grep -qaF "$ground" "$tlog"; then
        echo "[matruns] FAIL: prebuilt: no warning of the cached ground on a terrain material (log $tlog)"; fail=1
    elif grep -qaF "$ground" "$log"; then
        echo "[matruns] FAIL: prebuilt: a warning of the cached ground on a material of Spyro (log $log)"; fail=1
    else
        echo "[matruns]   prebuilt: the log warns of the cached ground on terrain alone"
    fi
}
prebuilt_leg
leg ids        ids 0 nearest spyro
leg ids-pre    ids 0 nearest spyro as_prebuilt
leg ids-none   ids 0 nearest spyro without_ids
leg ids-lost   ids 1 nearest spyro
leg ids-on     ids 0 bilinear spyro
leg ids-pre-on ids 0 bilinear spyro as_prebuilt
leg none-on    ids 0 bilinear spyro without_ids
leg ids-ter    ids 0 bilinear
leg none-ter   ids 0 bilinear "" without_ids
leg lost-ter   ids 1 bilinear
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
for k, none in (("ids", "ids-none"), ("ids-pre", "ids-none"), ("ids-pre-on", "ids-none"), ("ids-on", "none-on"), ("ids-ter", "none-ter")):
    equal(k, none, f"a material's own constants against none, {k}")
lost = [int((d(a, b) > least).sum()) for a, b, least in (("ids-lost", "ids-none", 32), ("lost-ter", "none-ter", 32), ("none-on", "ids-none", 1))]
print(f"[matruns]   controls, a constant that lost its default on Spyro and on the terrain, and the filter: {lost} px differ (engagement, at least {edge} each)")
if min(lost) < edge:
    print("[matruns] FAIL: VACUOUS: the material of the constants drew nothing"); bad = True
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
