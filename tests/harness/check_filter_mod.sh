#!/usr/bin/env bash
# A mod's texture filter draws what the engine's own does: mods/filter-example,
# whose text is the engine's bilinear, against --texture-filter bilinear, 0
# pixels, in every stage of the engine that draws a filtered face, on the
# retained ground, on a mod's material and on two combined ones.
#
# A row is a view with the stages it shows. Its legs:
#   own     the engine's bilinear
#   mod     mods/filter-example
#   moved   the same mod with one of its four texels taken from the place beside
#   number  the same text with an int, a float and a bool of the mod's settings
#           in it: it is the engine's bilinear for the values in config.toml, and
#           neither for the defaults nor for zeros. The mobys have a second
#           filter of the same file with the defaults
#   literal two files in its place, with those values written in
#   <stage> the example's text everywhere but in that stage, which gets the
#           moved one (OPENPETE_FILTER_STAGE_PLANT); `material` is every stage
#           that a mod's material brings
# Pass: mod = own and number = literal to the byte, in every row. literal differs
# from own where the second filter is seen, which it has to be in one row at least.
# Engagement: moved, and each stage's leg, differ from own. A stage without such
# a pixel was not looked at, and the row is VACUOUS.
#
# The mods' folder is one for the whole check, so that the modules are compiled
# once.
#
# Usage: tests/harness/check_filter_mod.sh [--game SLUG] [--row NAME]... [--out DIR] [--list]
# Exit: 0 pass, 1 failures, 3 vacuous, 64 skip (no binary, disc or PIL).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" LIST=0 ONLY=() ARGS=()
pg_only "--game: --game= --out: --row: --list" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --row) ONLY+=("$2"); shift 2 ;;
        --list) LIST=1; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"

# name | VBL | stages, without .frag.spv, or `material` | mods beside the filter | environment | arguments
case "$GAME" in
    spyro-1) ROWS=(
        "ground|1900|terrain terrain_nofold||OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level artisans"
        "walked|1900|psx_scene_key||OPENPETE_TERRAIN_CACHE_FORCE=0|--skip-to-level artisans"
        "statue|1900|psx_scene_key_actor_snap|||--skip-to-level artisans --freecam-pose 'pos=(84992, 50334, 9661) yaw=1024 pitch=113'"
        "near|1900|psx_scene_key_shell_snap|||--skip-to-level artisans --freecam-pose 'pos=(84992, 47700, 9750) yaw=3072 pitch=154'"
        "statue-plain|1900|psx_scene_key_actor||OPENPETE_MOBY_SNAP=0|--skip-to-level artisans --freecam-pose 'pos=(84992, 50334, 9661) yaw=1024 pitch=113'"
        "near-plain|1900|psx_scene_key_shell||OPENPETE_MOBY_SNAP=0|--skip-to-level artisans --freecam-pose 'pos=(84992, 47700, 9750) yaw=3072 pitch=154'"
        "shadow|1900|shadow_decal_tex|||--skip-to-level town_square"
        "material|1900|material|mat-chain-a mat-chain-ter-a|OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level artisans"
        "chain|1900|material|mat-chain-a mat-chain-b mat-chain-ter-a mat-chain-ter-b|OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level artisans"
    ) ;;
    spyro-2) ROWS=(
        "ground|2600|terrain shadow_decal_tex||OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level glimmer"
        "shadow-near|2600|shadow_decal_tex|||--skip-to-level glimmer --freecam-pose 'pos=(67410, 35580, 10700) yaw=1336 pitch=512'"
        "portal|2600|psx_scene_key psx_scene_key_rim|||--skip-to-level autumn_plains --freecam-pose 'pos=(90130, 56523, 28297) yaw=1024 pitch=160'"
        "scene|2600|psx_scene||OPENPETE_MOBY_SHADOW_DECAL=0|--skip-to-level mystic_marsh"
        "cover|6973|psx_scene_cover|||"
        "chain|2600|material|mat-chain-a mat-chain-b mat-chain-ter-a mat-chain-ter-b|OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level glimmer"
    ) ;;
    spyro-3) ROWS=(
        "ground|1900|terrain||OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level sunrise_spring"
        "cover|1900|psx_scene_key_cover||OPENPETE_TERRAIN_CACHE_FORCE=0|--skip-to-level sunrise_spring"
        "pickup|1900|psx_scene_key psx_scene_key_snapb|||--skip-to-level seashell_shore"
        "shadow|1900|shadow_decal_tex|||--skip-to-level sunny_villa"
        "chain|1900|material|mat-chain-a mat-chain-b mat-chain-ter-a mat-chain-ter-b|OPENPETE_TERRAIN_CACHE_FORCE=1|--skip-to-level sunrise_spring"
    ) ;;
    *) echo "[filter-mod] SKIP: no views for $GAME"; exit 64 ;;
esac
if [ "$LIST" = 1 ]; then printf '%s\n' "${ROWS[@]%%|*}"; exit 0; fi
[ -x "$PG_BIN" ] || { echo "[filter-mod] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-mod] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-mod] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-mod.$$}"
MODS="$WORK/mods"
rm -rf "${WORK:?}/mods"
mkdir -p "$MODS"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT

for m in filter-example mat-chain-a mat-chain-b mat-chain-ter-a mat-chain-ter-b; do
    cp -r "mods/$m" "$MODS/$m"
    rm -rf "${MODS:?}/$m/.build"
done
# The fixtures halve a colour, and half of a full 1.0 is 127.5 levels: which way
# that rounds hangs on the last bit of the sum over the texels, also from pixel to
# pixel of the engine's own picture. Four tenths leave no such tie.
sed -i '/^params/s/0\.5/0.4/' "$MODS"/mat-chain-*/mod.toml
[ "$(cat "$MODS"/mat-chain-*/mod.toml | grep -c '^params.*0\.4')" = 4 ] || { echo "[filter-mod] FAIL: a fixture has other params"; exit 1; }
# The moved text, by itself as a mod's only filter and beside the example's. It
# has to be in use to be in the table, so the tracers have it.
moved_text() { sed 's/at\[1\] = ivec2(1, 0)/at[1] = ivec2(0, 0)/' "$MODS/filter-example/shaders/smooth.glsl"; }
for id in filter-moved filter-both; do
    cp -r "$MODS/filter-example" "$MODS/$id"
    sed -i "s/^id .*/id = \"$id\"/; s/^name    = .*/name = \"$id\"/; s/^label = .*/label = \"$id\"/" "$MODS/$id/mod.toml"
done
moved_text > "$MODS/filter-moved/shaders/smooth.glsl"
moved_text > "$MODS/filter-both/shaders/moved.glsl"
cat >> "$MODS/filter-both/mod.toml" <<'EOF'
tracer = "moved"

[[filter]]
name      = "moved"
shader    = "shaders/moved.glsl"
footprint = "2x2"
picks     = 4
sees      = "nothing"
EOF
cmp -s "$MODS/filter-moved/shaders/smooth.glsl" "$MODS/filter-example/shaders/smooth.glsl" &&
    { echo "[filter-mod] FAIL: the moved text is the example's"; exit 1; }

# The example's text with numbers. At the defaults a texel is taken from the
# place beside, a weight is halved and another one left out.
cp -r "$MODS/filter-example" "$MODS/filter-number"
sed -i 's/^id .*/id = "filter-number"/; s/^name    = .*/name = "filter-number"/; s/^label = .*/label = "filter-num"/' "$MODS/filter-number/mod.toml"
sed 's/at\[1\] = ivec2(1, 0)/at[1] = ivec2(beside, 0)/; s/w\[3\] = f\.x \* f\.y/w[3] = f.x * f.y * whole/; s/w\[2\] = (1\.0 - f\.x) \* f\.y/w[2] = third ? (1.0 - f.x) * f.y : 0.0/' \
    "$MODS/filter-example/shaders/smooth.glsl" > "$MODS/filter-number/shaders/smooth.glsl"
[ "$(grep -cE 'beside|whole|third' "$MODS/filter-number/shaders/smooth.glsl")" = 3 ] || { echo "[filter-mod] FAIL: the example's text has another form"; exit 1; }
python3 - "$MODS/filter-number/mod.toml" <<'PY' || { echo "[filter-mod] FAIL: the example's manifest has another form"; exit 1; }
import re
import sys
path = sys.argv[1]
text = open(path).read()
block = re.search(r'^\[\[filter\]\]\n(?:(?!\[).*\n)*', text, re.M)[0].rstrip("\n") + "\n"
name = re.search(r'^name\s*=\s*"(\w+)"', block, re.M)[1]
def rows(group):
    return "".join('[[config]]\nkey = "%s.%s"\ntype = "%s"\n%s\n\n' % (group, *r) for r in (
        ("beside", "int", "default = 0\nmin = 0\nmax = 1"), ("whole", "float", "default = 0.5\nmin = 0.0\nmax = 1.0"), ("third", "bool", "default = false")))
def reads(group):
    return "params = { " + ", ".join('%s = "%s.%s"' % (n, group, n) for n in ("whole", "beside", "third")) + " }\n\n"
other = re.sub(r'^name\s*=.*$', 'name = "other"', block, flags=re.M)
text = text.replace(block, rows("a") + rows("b") + block + reads("a") + other + reads("b"), 1).rstrip("\n") + '\nmoby = "other"\n'
assert name != "other" and re.search(r"^\[texture_filter\.channels\][^\[]*\Z", text, re.M)
open(path, "w").write(text)
PY
printf '[a]\nbeside = 1\nwhole = 1.0\nthird = true\n' > "$MODS/filter-number/config.toml"
cp -r "$MODS/filter-both" "$MODS/filter-literal"
sed -i 's/^label = .*/label = "literal"/; s/"filter-both"/"filter-literal"/; s/^tracer = "moved"/moby = "moved"/' "$MODS/filter-literal/mod.toml"
sed 's/ivec2(beside, 0)/ivec2(0, 0)/; s/ \* whole/ * 0.5/; s/third ? (1\.0 - f\.x) \* f\.y : 0\.0/0.0/' "$MODS/filter-number/shaders/smooth.glsl" > "$MODS/filter-literal/shaders/moved.glsl"
! grep -E 'beside|whole|third' "$MODS/filter-literal/shaders/moved.glsl" && grep -q '^moby = "moved"' "$MODS/filter-literal/mod.toml" || { echo "[filter-mod] FAIL: a number is left in the text without numbers"; exit 1; }

# What a run is claimed at (scripts/lib/mem_claim.sh), above its class: the
# driver compiles inside the game, and the software device keeps what it built
# for each filter.
MIB=1500 MIB_GROUND=5100 MIB_MATERIAL=8700      # the others on the retained ground

fail=0 rows=0 vacuous=0 second=0

# leg <row> <tag> <filter> <mods> <VBL> <env> <args>: the picture at $WORK/<row>.<tag>-vk.png, the log beside it.
leg() {
    local row="$1" tag="$2" filter="$3" mods="$4" vbl="$5" env="$6" args="$7"
    local -a argv=()
    eval "argv=($args)"
    { echo filter-example; echo filter-moved; echo filter-both; echo filter-number; echo filter-literal; [ -z "$mods" ] || tr ' ' '\n' <<< "$mods"; } > "$MODS/enabled.txt"
    # shellcheck disable=SC2206  # words of a table of this file
    local -a PG_CAPTURE_ENV=($env)
    local PG_CAPTURE_TIMEOUT=1800 mib="$MIB" rc=0
    [[ "$env" != *CACHE_FORCE=1* ]] || { mib="$MIB_GROUND"; [ -z "$mods" ] || mib="$MIB_MATERIAL"; }
    op_mem_claim "$mib" "a game with a mod's filter" || exit $?
    pg_capture "$WORK/$row.$tag.log" "$WORK/$row.$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$MODS" --texture-filter "$filter" --texture-mapping perspective \
        --lod extended "${argv[@]+"${argv[@]}"}" --screenshot-native-only --screenshot-on-frame "$vbl" \
        --screenshot-output "$WORK/$row.$tag.png" --frame-limit $((vbl + 9)) || rc=1
    op_mem_release
    [ "$rc" = 0 ] ||
        { echo "[filter-mod] FAIL: $row: $tag: the run failed (log $WORK/$row.$tag.log)"; fail=1; return 1; }
    if [ "$filter" != bilinear ] && ! grep -q 'texture-filter -> .*mod filter' "$WORK/$row.$tag.log"; then
        echo "[filter-mod] FAIL: $row: $tag: the mod's filter was never drawn (log $WORK/$row.$tag.log)"; fail=1; return 1
    fi
    if [ "$filter" != bilinear ] && ! grep -q "texture filter table [0-9]*: $filter " "$WORK/$row.$tag.log"; then
        echo "[filter-mod] FAIL: $row: $tag: the log is not of $filter (log $WORK/$row.$tag.log)"; fail=1; return 1
    fi
}

# px <row> <a> <b>: the pixels that differ.
px() {
    python3 - "$WORK/$1.$2-vk.png" "$WORK/$1.$3-vk.png" <<'PY'
import sys
import numpy as np
from PIL import Image
a, b = (np.asarray(Image.open(p).convert("RGB")).astype(int) for p in sys.argv[1:])
print(int((np.abs(a - b).max(axis=2) > 0).sum()) if a.shape == b.shape else -1)
PY
}

for r in "${ROWS[@]}"; do
    IFS='|' read -r name vbl stages mods env args <<< "$r"
    if [ ${#ONLY[@]} -gt 0 ] && [[ " ${ONLY[*]} " != *" $name "* ]]; then continue; fi
    rows=$((rows + 1))
    leg "$name" own bilinear "$mods" "$vbl" "$env" "$args" &&
        leg "$name" mod mod:filter-example "$mods" "$vbl" "$env" "$args" &&
        leg "$name" moved mod:filter-moved "$mods" "$vbl" "$env" "$args" &&
        leg "$name" number mod:filter-number "$mods" "$vbl" "$env" "$args" &&
        leg "$name" literal mod:filter-literal "$mods" "$vbl" "$env" "$args" || { fail=1; continue; }
    d="$(px "$name" own mod)" m="$(px "$name" own moved)" u="$(px "$name" literal number)"
    second=$((second + $(px "$name" own literal)))
    [ "$u" = 0 ] || { echo "[filter-mod]   FAIL $name: $u px between the filters with their numbers written in and those that read them"; fail=1; }
    say="" before=""
    for s in $stages; do
        plant="$s.frag.spv"
        [ "$s" = material ] && plant=material
        leg "$name" "$s" mod:filter-both "$mods" "$vbl" "$env OPENPETE_FILTER_STAGE_PLANT=$plant" "$args" || { fail=1; continue 2; }
        n="$(px "$name" own "$s")"
        say+=", $s $n"
        [ "$n" -gt 0 ] || { say+=" (not seen)"; vacuous=1; }
        if [ -n "$before" ] && [ "$(px "$name" "$before" "$s")" = 0 ]; then
            echo "[filter-mod] FAIL: $name: the moved text in $s alone and in $before alone is one picture"; fail=1
        fi
        before="$s"
    done
    [ "$m" -gt 0 ] || vacuous=1
    if [ "$d" = 0 ]; then echo "[filter-mod]   ok   $name: 0 px; a texel moved changes $m$say"
    else echo "[filter-mod]   FAIL $name: $d px between the mod's bilinear and the engine's; a texel moved changes $m$say"; fail=1; fi
done
[ "$rows" -gt 0 ] || { echo "[filter-mod] $GAME: VACUOUS: no row was run"; exit 3; }
[ "$fail" = 0 ] || { echo "[filter-mod] $GAME: FAIL"; exit 1; }
[ "$second" -gt 0 ] || { echo "[filter-mod] $GAME: VACUOUS: the second filter of one text was seen in no row"; exit 3; }
[ "$vacuous" = 0 ] || { echo "[filter-mod] $GAME: VACUOUS: a stage without a pixel of its own"; exit 3; }
echo "[filter-mod] $GAME: PASS, $rows row(s)"
