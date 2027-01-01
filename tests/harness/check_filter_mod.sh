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
#
# The row options is mods/filter-options, a leg for each thing that its player can
# set, each against a picture that something else draws: the engine's filters given
# to the surfaces by OPENPETE_FILTER_CHANNELS, mods/sharp-bilinear and
# mods/n64-three-point; at strength 0, the text with a 0 in place of the number,
# since any filter differs from no filter at a few edges of faces, past which it
# does not read. Pass: equal to the byte. In the leg back the ground is
# switched off and on again in the running game, which prepares nothing.
# Engagement: the pictures compared with differ from one another.
# Engagement: moved, and each stage's leg, differ from own. A stage without such
# a pixel was not looked at, and the row is VACUOUS.
#
# --builtin looks at the engine's own sharp-bilinear, jinc2 and xbr in the same
# rows, and at nothing else: each against its file in core/rhi/shaders as a mod's
# filter. The one draws with the modules that were compiled with openpete, the
# other with those its own glslang makes. Pass: equal to the byte; and where no
# material stands in the row, no mod is on in the built-in's leg and no text was
# compiled. Engagement: the three pictures differ from one another; each log
# names the filter's key as the one drawn, a run that ended at its limit, the
# ground baked where the row forces the retained ground, and the materials'
# pipelines with the filter and the combined module where the row has them.
#
# The mods' folder is one for the whole check, so that the modules are compiled
# once.
#
# Usage: tests/harness/check_filter_mod.sh [--game SLUG] [--row NAME]... [--builtin] [--out DIR] [--list]
# Exit: 0 pass, 1 failures, 3 vacuous, 64 skip (no binary, disc or PIL).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" LIST=0 BUILTIN=0 ONLY=() ARGS=()
pg_only "--game: --game= --out: --row: --list --builtin" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --row) ONLY+=("$2"); shift 2 ;;
        --list) LIST=1; shift ;;
        --builtin) BUILTIN=1; shift ;;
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
if [ "$LIST" = 1 ]; then printf '%s\n' "${ROWS[@]%%|*}" options; exit 0; fi
[ -x "$PG_BIN" ] || { echo "[filter-mod] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-mod] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-mod] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-mod.$$}"
MODS="$WORK/mods"
rm -rf "${WORK:?}/mods"
mkdir -p "$MODS"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT

for m in filter-example filter-options sharp-bilinear n64-three-point mat-chain-a mat-chain-b mat-chain-ter-a mat-chain-ter-b; do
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
    { [ "$BUILTIN" = 1 ] || printf '%s\n' filter-example filter-moved filter-both filter-number filter-literal; [ -z "$mods" ] || tr ' ' '\n' <<< "$mods"; } > "$MODS/enabled.txt"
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
    if [[ "$filter" == mod:* && "$tag" != off ]] && ! grep -q 'texture-filter -> .*mod filter' "$WORK/$row.$tag.log"; then
        echo "[filter-mod] FAIL: $row: $tag: the mod's filter was never drawn (log $WORK/$row.$tag.log)"; fail=1; return 1
    fi
    if [[ "$filter" == mod:* ]] && ! grep -q "texture filter table [0-9]*: $filter " "$WORK/$row.$tag.log"; then
        echo "[filter-mod] FAIL: $row: $tag: the log is not of $filter (log $WORK/$row.$tag.log)"; fail=1; return 1
    fi
}

# builtin_mod <filter> <footprint> <picks> <sees> [hold]: the mod own-<filter> of the engine's file of that filter, whose names lose the engine's prefix, which a mod's may not have.
builtin_mod() {
    local at="$MODS/own-$1"
    mkdir -p "$at/shaders"
    sed 's/\bop_flt_//g; s/\bOP_FLT_//g' "core/rhi/shaders/openpete_filter_${1//-/_}.glsl" > "$at/shaders/own.glsl"
    { printf '[mod]\nid = "own-%s"\nname = "own-%s"\nversion = "1"\ngame = ["%s"]\napi = 14\nstate = "none"\nrunahead = "pure"\nsim_mutative = false\n' "$1" "$1" "$GAME"
      printf '\n[[filter]]\nname = "own"\nshader = "shaders/own.glsl"\nfootprint = "%s"\npicks = %s\nsees = "%s"\n%s' "$2" "$3" "$4" "${5:+hold = $5
}"
      printf '\n[texture_filter]\nlabel = "own"\n\n[texture_filter.channels]\nany = "own"\n'; } > "$at/mod.toml"
}

# builtin_key <filter>: the first 8 digits of its key, by which a log names it.
builtin_key() { sed -nE "/\.builtin = \"$1\"/,/\.key/s/.*\.key = \"([0-9a-f]{8}).*/\1/p" core/mods/mod_filter_builtin.c | head -1; }

# engaged <name> <tag> <key or ""> <mods> <env>: whether the log of a leg shows the work its row is there for.
engaged() {
    local log="$WORK/$1.$2.log" why="" last
    last="$(grep -oE 'texture-filter -> (\w+:)?mod filter [0-9a-f]{8}' "$log" | tail -1)"
    [ -n "$last" ] && [[ -z "$3" || "$last" == *" $3" ]] || why="drawn last: ${last:-nothing}, not ${3:-the filter of a mod}"
    grep -q '^openpete-exit: reason=frame-limit ' "$log" || why="the run did not end at its limit"
    [[ "$5" != *CACHE_FORCE=1* ]] || grep -qE '^tercache: bakes=[1-9]' "$log" || why="the retained ground baked nothing"
    if [ -n "$4" ]; then
        grep -qE 'filtered materials at the end: [1-9][0-9]* form\(s\) of their pipelines draw the filter, 0 do not' "$log" || why="a material was drawn without the filter, or none was"
        [[ "$4" != *mat-chain-b* ]] || grep -qE 'material composition: combined module [0-9]+ installed' "$log" || why="no combined material was made"
    fi
    [ -z "$why" ] || { echo "[filter-mod]   $1: $2: not engaged: $why (log $log)"; vacuous=1; }
}

# builtin_row <name> <VBL> <mods> <env> <args>: one row of --builtin.
builtin_row() {
    local name="$1" vbl="$2" mods="$3" env="$4" args="$5" f n say="" log
    for f in sharp-bilinear jinc2 xbr; do
        leg "$name" "$f" "$f" "$mods" "$vbl" "$env" "$args" && leg "$name" "own-$f" "mod:own-$f" "$mods own-$f" "$vbl" "$env" "$args" || return 1
        log="$WORK/$name.$f.log"
        engaged "$name" "$f" "$(builtin_key "$f")" "$mods" "$env"
        engaged "$name" "own-$f" "" "$mods" "$env"
        grep -qE "texture filter table [0-9]+: $f on every surface\$" "$log" ||
            { echo "[filter-mod]   FAIL $name: $f was never drawn (log $log)"; fail=1; }
        if [ -z "$mods" ] && grep -q 'shader .* compiled (' "$log"; then echo "[filter-mod]   FAIL $name: $f compiled a text in the game (log $log)"; fail=1; fi
        n="$(px "$name" "$f" "own-$f")"
        say+=", $f $n"
        [ "$n" = 0 ] || { echo "[filter-mod]   FAIL $name: $f: $n px from its text as a mod's filter"; fail=1; }
    done
    for f in "sharp-bilinear jinc2" "sharp-bilinear xbr" "jinc2 xbr"; do
        # shellcheck disable=SC2086  # two words
        n="$(px "$name" $f)"
        say+=", ${f/ //} $n"
        [ "$n" -gt 0 ] || { say+=" (one picture)"; vacuous=1; }
    done
    echo "[filter-mod]        $name: px$say"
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

if [ "$BUILTIN" = 1 ]; then
    builtin_mod sharp-bilinear 2x2 4 nothing
    builtin_mod jinc2 4x4 16 texels 0.8
    builtin_mod xbr 5x5 3 texels
    for r in "${ROWS[@]}"; do
        IFS='|' read -r name vbl stages mods env args <<< "$r"
        if [ ${#ONLY[@]} -gt 0 ] && [[ " ${ONLY[*]} " != *" $name "* ]]; then continue; fi
        rows=$((rows + 1))
        builtin_row "$name" "$vbl" "$mods" "$env" "$args" || fail=1
    done
    [ "$rows" -gt 0 ] || { echo "[filter-mod] $GAME, built-in: VACUOUS: no row was run"; exit 3; }
    [ "$fail" = 0 ] || { echo "[filter-mod] $GAME, built-in: FAIL"; exit 1; }
    [ "$vacuous" = 0 ] || { echo "[filter-mod] $GAME, built-in: VACUOUS: two of the filters drew one picture, or a leg was not engaged"; exit 3; }
    echo "[filter-mod] $GAME, built-in: PASS, $rows row(s)"
    exit 0
fi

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

# set_options <look> <strength> <ground> <characters>: what the player of filter-options has set.
set_options() { printf '[look]\nstyle = "%s"\nstrength = %s\n\n[where]\nground = %s\ncharacters = %s\n' "$@" > "$MODS/filter-options/config.toml"; }

# options_row <VBL> <args> <off> <on>: the row of mods/filter-options, with the ticks of the leg back, ahead of the VBL.
options_row() {
    local vbl="$1" args="$2" a b n w say="" sets
    local beside="filter-options filter-zero sharp-bilinear n64-three-point"
    local mine=mod:filter-options on=OPENPETE_FILTER_CHANNELS
    set_options soft 1.0 true true
    # The look soft with its number written in, and without the settings and the code.
    mkdir -p "$MODS/filter-zero/shaders"
    sed 's/strength);/0.0);/' "$MODS/filter-options/shaders/soft.glsl" > "$MODS/filter-zero/shaders/smooth.glsl"
    sed 's/^id .*/id = "filter-zero"/; s/^name    = .*/name = "filter-zero"/; s/^label = .*/label = "zero"/' "$MODS/filter-example/mod.toml" > "$MODS/filter-zero/mod.toml"
    grep -q ', 0\.0);' "$MODS/filter-zero/shaders/smooth.glsl" || { echo "[filter-mod]   FAIL options: soft.glsl has another form"; return 1; }
    leg options own bilinear "$beside" "$vbl" "" "$args" &&
        leg options squares nearest "$beside" "$vbl" "" "$args" &&
        leg options own-ground nearest "$beside" "$vbl" "$on=terrain:bilinear" "$args" &&
        leg options own-rest nearest "$beside" "$vbl" "$on=any:bilinear,terrain:nearest" "$args" &&
        leg options own-sharp mod:sharp-bilinear "$beside" "$vbl" "" "$args" &&
        leg options own-n64 mod:n64-three-point "$beside" "$vbl" "" "$args" &&
        leg options own-zero mod:filter-zero "$beside" "$vbl" "" "$args" &&
        leg options soft "$mine" "$beside" "$vbl" "" "$args" || return 1
    leg options back "$mine" "$beside" "$vbl" "OPENPETE_MODS_CFG_APPLY=$3:filter-options:where.ground=0:p,$4:filter-options:where.ground=1:p" "$args" || return 1
    set_options soft 0.0 true true;    leg options zero "$mine" "$beside" "$vbl" "" "$args" || return 1
    set_options soft 1.0 true false;   leg options ground "$mine" "$beside" "$vbl" "" "$args" || return 1
    set_options soft 1.0 false true;   leg options rest "$mine" "$beside" "$vbl" "" "$args" || return 1
    set_options soft 1.0 false false;  leg options off "$mine" "$beside" "$vbl" "" "$args" || return 1
    set_options sharp 1.0 true true;   leg options sharp "$mine" "$beside" "$vbl" "" "$args" || return 1
    set_options n64 1.0 true true;     leg options n64 "$mine" "$beside" "$vbl" "" "$args" || return 1

    for w in "soft own" "back own" "zero own-zero" "ground own-ground" "rest own-rest" "off squares" "sharp own-sharp" "n64 own-n64"; do
        read -r a b <<< "$w"
        n="$(px options "$a" "$b")"
        [ "$n" = 0 ] || { echo "[filter-mod]   FAIL options: $a: $n px from $b"; fail=1; }
    done
    for w in "own squares" "own-ground own" "own-ground squares" "own-rest own" "own-rest squares" "own-ground own-rest" "own-sharp own" "own-sharp squares" "own-n64 own" "own-sharp own-n64" "own-zero own" "own-zero own-ground"; do
        read -r a b <<< "$w"
        n="$(px options "$a" "$b")"
        say+=", $a/$b $n"
        [ "$n" -gt 0 ] || { say+=" (one picture)"; vacuous=1; }
    done
    # Off and on: three tables, and as many texts and module sets as before them.
    sets="$(grep -c "texture filter table [0-9]*: $mine " "$WORK/options.back.log")"
    [ "$sets" -ge 3 ] || { echo "[filter-mod]   FAIL options: back: $sets table(s), so the ground was not switched off and on"; fail=1; }
    a="$(prepared soft)" b="$(prepared back)"
    [ -n "$a" ] && [ "$a" = "$b" ] || { echo "[filter-mod]   FAIL options: back: prepared '$b', without the switches '$a'"; fail=1; }
    ! grep -H "\[warn \] mod:filter-options" "$WORK"/options.*.log || { echo "[filter-mod]   FAIL options: the engine warns of the mod"; fail=1; }
    echo "[filter-mod]        options: looked at$say"
}

# prepared <leg>: how many module sets a run of the row options had prepared at its end.
prepared() { sed -n 's/.*texture-filter -> .*module sets prepared so far: \([0-9]*\).*/\1/p' "$WORK/options.$1.log" | tail -1; }

if [ ${#ONLY[@]} -eq 0 ] || [[ " ${ONLY[*]} " == *" options "* ]]; then
    rows=$((rows + 1)) before="$fail"
    case "$GAME" in
        spyro-1) options_row 1900 "--skip-to-level artisans" 700 800 ;;
        spyro-2) options_row 2600 "--skip-to-level glimmer" 700 800 ;;
        spyro-3) options_row 1900 "--skip-to-level sunrise_spring" 500 600 ;;
    esac || fail=1
    [ "$fail" != "$before" ] || echo "[filter-mod]   ok   options: every setting draws its own picture"
fi
[ "$rows" -gt 0 ] || { echo "[filter-mod] $GAME: VACUOUS: no row was run"; exit 3; }
[ "$fail" = 0 ] || { echo "[filter-mod] $GAME: FAIL"; exit 1; }
[ "$second" -gt 0 ] || [ "${ONLY[*]}" = options ] || { echo "[filter-mod] $GAME: VACUOUS: the second filter of one text was seen in no row"; exit 3; }
[ "$vacuous" = 0 ] || { echo "[filter-mod] $GAME: VACUOUS: a stage without a pixel of its own"; exit 3; }
echo "[filter-mod] $GAME: PASS, $rows row(s)"
