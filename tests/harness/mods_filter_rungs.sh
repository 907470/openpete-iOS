# shellcheck shell=bash
# mods_filter_rungs.sh - the filters section of check_mods.sh: a mod's texture
# filters over every way a mod comes in. SOURCED by tests/harness/check_mods.sh
# (helpers say/ok/bad, run_game, $WORK, $API_VER, $PG_GAME); every game.
#
# Each table that is put in force logs one line, "texture filter table N: ";
# a leg compares the lines of a run, in order, with a list written here.

# What the seven channels read when nothing but the ground has a filter.
FT_REST="player=nearest moby=nearest flame=nearest particle=nearest shadow=nearest tracer=nearest"
FT_NONE="terrain=nearest $FT_REST"

# ft_mod <dir> <id> [game...] - a mod whose filter "soft" is the ground's.
ft_mod() {
    local d="$1/$2" id="$2"; shift 2
    local games="" g
    for g in "${@:-$PG_GAME}"; do games="$games${games:+, }\"$g\""; done
    rm -rf "${d:?}"
    mkdir -p "$d/shaders"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = %s\ngame = [%s]\nsim_mutative = false\n' "$id" "$API_VER" "$games" > "$d/mod.toml"
    cat >> "$d/mod.toml" <<'EOF'
[[config]]
key = "n"
type = "int"
default = 0
[[filter]]
name = "soft"
shader = "shaders/soft.glsl"
footprint = "2x2"
picks = 1
sees = "nothing"
[texture_filter]
[texture_filter.channels]
terrain = "soft"
EOF
    cat > "$d/shaders/soft.glsl" <<'EOF'
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    w[0] = 1.0;
}
EOF
}

# ft_c <dir> <id> - give a mod C code that does nothing.
ft_c() {
    mkdir -p "$1/$2/src"
    cat > "$1/$2/src/m.c" <<'EOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "entered");
    return 0;
}
EOF
}

# ft_tables - the table lines of a log on stdin, without their numbers.
ft_tables() { sed -n 's/.*texture filter table [0-9]*: //p'; }

# ft_leg <label> <want> <log text> - PASS when the run's tables are the wanted ones.
ft_leg() {
    local got; got="$(printf '%s\n' "$3" | ft_tables)"
    if [ "$got" = "$2" ]; then ok "$1"
    else
        bad "$1"
        printf 'got:\n%s\nwant:\n%s\n' "$got" "$2" | sed 's/^/[modtest]     /'
    fi
}

# ft_early <what> <log> - the first table is made before the renderer is brought up.
ft_early() {
    local first; first="$(printf '%s\n' "$2" | grep -oE 'texture filter table|\] native: ' | head -1)"
    if [ "$first" = "texture filter table" ]; then ok "$1: its table is there before the renderer"
    else bad "$1: the renderer came up ahead of its table"; fi
}

FT_FRAMES=$((400 + KEY0))
FT_ON="terrain=soft $FT_REST"

say "texture filters: a mod without C and one with C, enabled at the start"
ft="$WORK/filters"
ft_mod "$ft" ft-plain
ft_mod "$ft" ft-code
ft_c "$ft" ft-code
printf 'ft-plain\nft-code\n' > "$ft/enabled.txt"
for id in ft-plain ft-code; do
    out="$(run_game "$ft" "$FT_FRAMES" --texture-filter "mod:$id")"
    ft_leg "$id is drawn from the start" "mod:$id $FT_ON" "$out"
    ft_early "$id" "$out"
done

say "texture filters: switched off and on, a reload, a config load without one"
out="$(OPENPETE_MODS_TOGGLE='20:ft-code:0,40:ft-code:1' OPENPETE_MODS_CFG_APPLY='60:ft-code:n=1' \
       run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-code)"
ft_leg "off, on, reloaded" "mod:ft-code $FT_ON
mod:ft-code $FT_NONE, SWITCHED OFF
mod:ft-code $FT_ON
mod:ft-code $FT_ON" "$out"
out="$(OPENPETE_MODS_CFG_APPLY='60:ft-plain:n=1' run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-plain)"
ft_leg "an Apply to a mod without C changes no table" "mod:ft-plain $FT_ON" "$out"

say "texture filters: a mod that is not there, is not in the list, is of another game"
other=spyro-1; [ "$PG_GAME" != spyro-1 ] || other=spyro-2
ft_mod "$ft" ft-other "$other"
ft_mod "$ft" ft-idle
for leg in "ft-gone:NOT INSTALLED" "ft-idle:SWITCHED OFF" "ft-other:NOT FOR THIS GAME"; do
    out="$(run_game "$ft" "$FT_FRAMES" --texture-filter "mod:${leg%%:*}")"
    ft_leg "${leg%%:*}: ${leg#*:}" "mod:${leg%%:*} $FT_NONE, ${leg#*:}" "$out"
done
ft_mod "$ft" ft-alone
sed -i 's/^sim_mutative/deps = ["ft-gone"]\n&/' "$ft/ft-alone/mod.toml"
echo ft-alone > "$ft/enabled.txt"
out="$(run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-alone)"
ft_leg "a mod whose dependency is missing: NOT LOADED" "mod:ft-alone $FT_NONE, NOT LOADED" "$out"
mkdir -p "$WORK/filters-none"
out="$(run_game "$WORK/filters-none" "$FT_FRAMES" --texture-filter mod:ft-gone)"
ft_leg "a run without any mod" "mod:ft-gone $FT_NONE, NOT INSTALLED" "$out"
ft_early "a run without any mod" "$out"

say "texture filters: a mistake in the file, and one in the manifest"
ft_mod "$ft" ft-wrong
printf 'void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = fwidth(f.x);\n}\n' > "$ft/ft-wrong/shaders/soft.glsl"
ft_mod "$ft" ft-typo
sed -i 's/^terrain = /ground = /' "$ft/ft-typo/mod.toml"
printf 'ft-wrong\nft-typo\n' > "$ft/enabled.txt"
out="$(run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-wrong)"
ft_leg "ft-wrong: SHADER ERROR" "mod:ft-wrong $FT_NONE, SHADER ERROR" "$out"
n="$(printf '%s\n' "$out" | grep -c 'ft-wrong/shaders/soft.glsl:3: .*fwidth')"
if [ "$n" = 1 ] && grep -q '^shaders/soft.glsl:3: .*fwidth' "$ft/ft-wrong/.build/shaders/shaders_soft.glsl.log"; then
    ok "one line in the log with the file, the line and the reason, and the same in .build/shaders"
else
    bad "$n line(s) name shaders/soft.glsl:3"
fi
n="$(printf '%s\n' "$out" | grep -c 'ft-typo/mod.toml: .*there is no channel "ground"')"
if [ "$n" = 1 ]; then ok "one line for a manifest with a mistake"; else bad "$n line(s) name the channel \"ground\""; fi
out="$(run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-typo)"
ft_leg "ft-typo: NO FILTER, refused" "mod:ft-typo $FT_NONE, NO FILTER (its manifest was refused, as the log says above)" "$out"
sed -i '/^\[\[filter/,$d' "$ft/ft-typo/mod.toml"
out="$(run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-typo)"
ft_leg "a mod without filters: NO FILTER" "mod:ft-typo $FT_NONE, NO FILTER (its manifest has no [texture_filter])" "$out"
ft_mod "$ft" ft-half
ft_c "$ft" ft-half
sed -i 's/return 0;/return api->config_int(self, "n", 0) != 0;/' "$ft/ft-half/src/m.c"
echo ft-half > "$ft/enabled.txt"
out="$(OPENPETE_MODS_CFG_APPLY='40:ft-half:n=1' run_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-half)"
ft_leg "a reload whose entry fails: NO FILTER" "mod:ft-half $FT_ON
mod:ft-half $FT_NONE, NO FILTER (its load did not finish, as the log says above)" "$out"

# A boot-disabled mod is loaded in a windowed run alone; it is entered at its
# first enable, which waits for the prepare worker to check its file.
say "texture filters: enabled in play for the first time"
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
if ! op_xvfb_set 1024x768; then
    echo "[modtest] texture filters, first enable: SKIP ($OP_XVFB_WHY)"
else
    fp="$WORK/filters-play"
    ft_mod "$fp" ft-plain
    ft_mod "$fp" ft-code
    ft_c "$fp" ft-code
    : > "$fp/enabled.txt"
    for id in ft-plain ft-code; do
        rm -f "${WORK:?}/ft-play.log"
        fp_root="$(op_sandbox_run_root)" && op_sandbox_xdg "$fp_root" &&
        op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$fp_root" OPENPETE_CARD_DIR="$fp_root/cards" \
            "${OP_SANDBOX_XDG_ENV[@]}" OPENPETE_MODS_TOGGLE="40:$id:1" \
            timeout -k 10 300 "${OP_XVFB[@]}" \
            "$BIN" --game "$PG_GAME" --no-config --disc "$DISC" --disc-cache 0 --no-card --mute 1 \
                --input-lock --vibration 0 --renderer vk --frame-limit $((600 + KEY0)) \
                --mods-dir "$fp" --texture-filter "mod:$id" > "$WORK/ft-play.log" 2>&1
        ft_leg "$id: SWITCHED OFF until it is enabled, drawn from then on" "mod:$id $FT_NONE, SWITCHED OFF
mod:$id $FT_ON" "$(cat "$WORK/ft-play.log")"
        if grep -q "live toggle: \"$id\" waits for its shader compile on the prepare worker" "$WORK/ft-play.log" &&
           grep -q "$id entered after its off-thread prepare" "$WORK/ft-play.log"; then
            ok "$id: its file was checked on the prepare worker"
        else
            bad "$id: the prepare worker did not check its file (see $WORK/ft-play.log)"
        fi
    done
fi
