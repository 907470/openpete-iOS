#!/usr/bin/env bash
# Material distance-fade contract: the engine fades a mod material's result,
# so a material loses no fog it never knew about.
#
# The fog band's contract, under the texture filter: a present between two ticks
# mixes two CLUT rows on a moby whose fog row changed in the tick, and a material
# that returns base draws there what the engine draws.
#
# mods/mat-fx-fog claims every moby. Nine legs per row, at a heavy-fog pose
# under extended LOD, and three in the band:
#   stock     no mod: what the engine draws
#   base      the material returns base
#   modulate  the material returns op_psx_modulate(op_psx_texel(op_uv()),
#             op_color()), the stock shading written by hand
#   stockC    the material returns op_color() under OPENPETE_HFOG_FLAT_RGB=C:
#             every faded world moby corner carries the colour C before the
#             engine's per-corner fade, so this is the stock fade of C
#   flatC     the material returns C under the same variable
#   stockF, baseF, modulateF  the first three under --texture-filter bilinear
#   hardF     as modulateF with the texel at op_uv_exact(), one texel in every
#             run of the filter: the control
#   stockB, baseB  the first two under --texture-filter bilinear, captured half a
#             tick on (--screenshot-intermediate-on-frame), the one kind of
#             present that has the band
#   bandB     C where the band cuts a texel's colour at 1 in either row, nearest:
#             the pixels where a bound met at the wrong place shows
# Pass: base and modulate equal stock at every pixel (MAXPASS levels per
# channel, default 0), and baseF and modulateF equal stockF within MAXFILT
# (default 1: the engine blends their results where it blends stock's texels);
# |flatC - stockC| is at most MAXFLAT (the per-pixel
# fade against the per-corner one) over the pixels the fade moved, and every
# such pixel the stock fade drew as the fog colour, flatC draws within
# MAXFLAT of it. Engagement: the pixels the fade moved (stockC differs from
# both stock and C); 0 refuses. hardF must differ from stockF on at least
# MINHARD pixels, else the filter reached no moby and the row refuses. baseB
# equals stockB within MAXFILT over all captures; bandB marks at least the
# row's number of pixels in them (band_args), else the row refuses.
#
# Rows: Spyro 1 beast_makers and Spyro 2 mystic_marsh at a pose whose
# mobys span the fade band; Spyro 3 harbor_speedway at its spawn view. Few
# textured moby pixels lie in them, so the legs under the filter have a view of
# their own (filter_args): the spawn views of Spyro 1 artisans and Spyro 3
# sunrise_spring, and for Spyro 2 a pose near two mobys in the fog of
# mystic_marsh. The legs in the band run a movie in which mobys cross a fog row,
# at VBLs where bright ones do.
# Usage: tests/harness/check_material_fog.sh [--game spyro-1|spyro-2|spyro-3] [--out DIR]
# Exit: 0 pass, 1 fail (a run that exits nonzero included), 64 skip (no binary,
# disc or PIL).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

GAMES=(spyro-1 spyro-2 spyro-3)
OUT=""
while [ $# -gt 0 ]; do
    case "$1" in
        --game) GAMES=("$2"); shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        *) echo "usage: $0 [--game G] [--out DIR]"; exit 2 ;;
    esac
done
for g in "${GAMES[@]}"; do pg_parse_game --game "$g" >/dev/null || exit 2; done
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[matfog] SKIP: PIL or numpy unavailable"; exit 64; }
WORK="${OUT:-${TMPDIR:-/tmp}/openpete-matfog.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT

FLAT_RGB=0x783CC8          # C = (200, 60, 120), 0x00BBGGRR
FLAT_F="0.78431, 0.23529, 0.47059"
MAXPASS="${MAXPASS:-0}" MAXFLAT="${MAXFLAT:-1}" MAXFILT="${MAXFILT:-1}" MINHARD="${MINHARD:-500}"

row_args() {   # game -> level|pose|vbl
    case "$1" in
        spyro-1) echo "beast_makers|pos=(91882, 121695, 19026) yaw=1256 pitch=7|2600" ;;
        spyro-2) echo "mystic_marsh|pos=(69053, 80629, 20029) yaw=-1425 pitch=28|2600" ;;
        spyro-3) echo "harbor_speedway||2600" ;;
    esac
}

filter_args() {   # game -> level|pose|vbl of the legs under the texture filter
    case "$1" in
        spyro-1) echo "artisans||1900" ;;
        spyro-2) echo "mystic_marsh|pos=(66456, 76954, 18829) yaw=-1425 pitch=200|2600" ;;
        spyro-3) echo "sunrise_spring||1900" ;;
    esac
}

band_args() {   # game -> movie|vbls|pixels the band must cut, of the legs in the fog band
    case "$1" in
        spyro-1) echo "chest-destruction.bk2|1700,1716,1732,1796,2052|500" ;;
        spyro-2) echo "summer-forest-camera-pan.bk2|2614,2616,2618,2620,2622,2624,2626|40" ;;
        spyro-3) echo "bentleys-outpost-walk-scan.bk2|2040|500" ;;
    esac
}

# mods_dir <dir> <mode or ->: a mods directory with the fixture in that mode, or an empty one.
mods_dir() {
    local md="$1"
    rm -rf "${md:?}"
    mkdir -p "$md"
    : > "$md/enabled.txt"
    [ "$2" = - ] && return
    cp -r mods/mat-fx-fog "$md/"
    rm -rf "${md:?}/mat-fx-fog/.build"
    echo mat-fx-fog > "$md/enabled.txt"
    sed -i "s/^params  = .*/params  = [$2.0, $FLAT_F]/" "$md/mat-fx-fog/mod.toml"
}

# leg <game> <name> <mode or -> <flat 0|1> [texture filter]: one capture at
# $WORK/<game>-<name>-vk.png, its log beside it. Fails when the run exits
# nonzero or leaves any number of pictures but that one.
leg() {
    local g="$1" name="$2" mode="$3" flat="$4" filter="${5:-nearest}" level pose shot md
    IFS='|' read -r level pose shot <<< "$(row_args "$g")"
    [ "$filter" = nearest ] || IFS='|' read -r level pose shot <<< "$(filter_args "$g")"
    md="$WORK/$g-$name-mods"
    mods_dir "$md" "$mode"
    rm -f "$WORK/$g-$name-"*.png "$WORK/$g-$name.log"
    local -a posearg=()
    [ -n "$pose" ] && posearg=(--freecam-pose "$pose")
    local -a PG_CAPTURE_ENV=() shots
    [ "$flat" = 1 ] && PG_CAPTURE_ENV=("OPENPETE_HFOG_FLAT_RGB=$FLAT_RGB")
    local PG_CAPTURE_TIMEOUT=600
    pg_capture "$WORK/$g-$name.log" "$WORK/$g-$name-vk.png" -- \
        --renderer vk --aspect 4:3 --lod extended \
        --no-card --mute 1 --vibration 0 --texture-filter "$filter" \
        --skip-to-level "$level" "${posearg[@]}" \
        --screenshot-native-only --screenshot-on-frame "$shot" \
        --screenshot-output "$WORK/$g-$name.png" --frame-limit $((shot + 10)) \
        --mods-dir "$md" || { echo "[matfog] FAIL: $g $name: run failed (log $WORK/$g-$name.log)"; return 1; }
    shots=("$WORK/$g-$name-"*.png)
    [ "${#shots[@]}" = 1 ] || { echo "[matfog] FAIL: $g $name wrote ${#shots[@]} pictures, not one"; return 1; }
}

# band_leg <game> <name> <mode or -> <texture filter>: the captures between two
# ticks at $WORK/<game>-<name>.<VBL>-vk.png, one a VBL of band_args.
band_leg() {
    local g="$1" name="$2" movie vbls out md="$WORK/$1-$2-mods"
    IFS='|' read -r movie vbls _ <<< "$(band_args "$g")"
    mods_dir "$md" "$3"
    out="$(sed "s#\([0-9]\+\)#$WORK/$g-$name.\1-vk.png#g" <<< "$vbls")"
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$g-$name.log" "$out" -- \
        --renderer vk --aspect 4:3 --no-card --mute 1 --vibration 0 --texture-filter "$4" \
        --bk2 "$PG_BK2_DIR/$movie" --screenshot-native-only --screenshot-intermediate-on-frame "$vbls" \
        --screenshot-output "$WORK/$g-$name.{n}.png" --frame-limit $((${vbls##*,} + 4)) \
        --mods-dir "$md" || { echo "[matfog] FAIL: $g $name: run failed (log $WORK/$g-$name.log)"; return 1; }
}

fail=0
for g in "${GAMES[@]}"; do
    pg_resolve "$g"
    [ -x "$PG_BIN" ] || { echo "[matfog] SKIP: no binary at $PG_BIN"; exit 64; }
    [ -f "$PG_DISC" ] || { echo "[matfog] SKIP: no disc at $PG_DISC"; exit 64; }
    gfail=0
    for spec in stock:-:0 base:0:0 modulate:1:0 stockC:3:1 flatC:2:1 \
                stockF:-:0:bilinear baseF:0:0:bilinear modulateF:1:0:bilinear hardF:4:0:bilinear; do
        IFS=: read -r name mode flat filter <<< "$spec"
        leg "$g" "$name" "$mode" "$flat" "${filter:-nearest}" || gfail=1
    done
    band_leg "$g" stockB - bilinear && band_leg "$g" baseB 0 bilinear && band_leg "$g" bandB 5 nearest || gfail=1
    if [ "$gfail" != 0 ]; then fail=1; continue; fi
    band=1
    python3 - "$WORK/$g" "$g" "$MAXFILT" "$(band_args "$g" | cut -d"|" -f3)" <<'PY' || band=0
import glob
import sys
import numpy as np
from PIL import Image
w, g, most, least = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
load = lambda p: np.asarray(Image.open(p).convert("RGB")).astype(int)
over = cut = hit = low = high = 0
for p in sorted(glob.glob(f"{w}-stockB.*-vk.png")):
    d = load(p.replace("-stockB.", "-baseB.")) - load(p)
    mark = np.all(load(p.replace("-stockB.", "-bandB.")) == (200, 60, 120), axis=2)
    bad = np.abs(d).max(axis=2) > most
    over, cut, hit = over + int(bad.sum()), cut + int(mark.sum()), hit + int((bad & mark).sum())
    low, high = min(low, int(d.min())), max(high, int(d.max()))
print(f"[matfog] {g}: baseB vs stockB, fog band between two ticks: {over} px over {most} ({low} to {high} levels), "
      f"{hit} of them where the band cuts a colour; it does on {cut} px, at least {least} asked")
if cut < least:
    print(f"[matfog] {g}: VACUOUS: too few pixels whose colour the band cuts")
sys.exit(1 if over or cut < least else 0)
PY
    python3 - "$WORK" "$g" "$MAXPASS" "$MAXFLAT" "$MAXFILT" "$MINHARD" "$band" <<'PY' || fail=1
import sys
import numpy as np
from PIL import Image
w, g, maxpass, maxflat = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
im = {k: np.asarray(Image.open(f"{w}/{g}-{k}-vk.png").convert("RGB")).astype(int)
      for k in ("stock", "base", "modulate", "stockC", "flatC", "stockF", "baseF", "modulateF", "hardF")}
maxfilt, minhard = int(sys.argv[5]), int(sys.argv[6])
C = np.array([200, 60, 120])
ok = sys.argv[7] == "1"   # the legs in the fog band
for k, ref in (("base", "stock"), ("modulate", "stock"), ("baseF", "stockF"), ("modulateF", "stockF")):
    d = np.abs(im[k] - im[ref]).max(axis=2)
    bound = maxpass if ref == "stock" else maxfilt
    n = int((d > bound).sum())
    print(f"[matfog] {g}: {k} vs {ref}: {int((d > 0).sum())} px differ, max {d.max()} levels; "
          f"over {bound}: {n}")
    ok &= n == 0
hard = int((np.abs(im["hardF"] - im["stockF"]).max(axis=2) > maxfilt).sum())
print(f"[matfog] {g}: hardF vs stockF (control): {hard} px differ by more, at least {minhard} asked")
if hard < minhard:
    print(f"[matfog] {g}: VACUOUS: the texture filter reached too few moby pixels"); ok = False
cover = np.all(im["flatC"] == C, axis=2) | np.any(im["flatC"] != im["stock"], axis=2)
moved = cover & np.any(im["stockC"] != C, axis=2)
d = np.abs(im["flatC"] - im["stockC"]).max(axis=2)
cols, counts = np.unique(im["stockC"][moved], axis=0, return_counts=True) if moved.any() else (np.zeros((1, 3), int), np.zeros(1, int))
T = cols[np.argmax(counts)]
full = moved & np.all(im["stockC"] == T, axis=2)
print(f"[matfog] {g}: fade engaged on {int(moved.sum())} px (fog colour {tuple(int(x) for x in T)} on {int(full.sum())}); "
      f"|flatC - stockC| max {d[moved].max() if moved.any() else 0}, mean {d[moved].mean() if moved.any() else 0:.3f}; "
      f"at full fog max {d[full].max() if full.any() else 0}")
if not moved.any():
    print(f"[matfog] {g}: VACUOUS: the fade moved no pixel"); ok = False
else:
    ok &= d[moved].max() <= maxflat and (not full.any() or d[full].max() <= maxflat)
print(f"[matfog] {g}: {'PASS' if ok else 'FAIL'} (pass-through max {maxpass}, flat max {maxflat}{'' if sys.argv[7] == '1' else '; the fog band legs failed'})")
sys.exit(0 if ok else 1)
PY
done
exit "$fail"
