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

# ft_game <arguments of run_game> - a run, its exit code behind its log.
ft_game() {
    run_game "$@"
    ft_end $?
}

# ft_end <code> - the line that says how a run ended; a log without it, or with
# another code than 0, is of a run that shows nothing.
ft_end() { echo "[ft-run] ended: $1"; }

# ft_ended <log text> - whether the run came to its own end.
ft_ended() { [ "$(printf '%s\n' "$1" | sed -n 's/^\[ft-run\] ended: //p')" = 0 ]; }

# ft_leg <label> <want> <log text> - PASS when the run came to its end and its tables are the wanted ones.
ft_leg() {
    local got; got="$(printf '%s\n' "$3" | ft_tables)"
    if ! ft_ended "$3"; then bad "$1: the run did not come to its end: $(printf '%s\n' "$3" | grep '^\[ft-run\]' || echo 'no exit code')"
    elif [ "$got" = "$2" ]; then ok "$1"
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
    out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter "mod:$id")"
    ft_leg "$id is drawn from the start" "mod:$id $FT_ON" "$out"
    ft_early "$id" "$out"
done

say "texture filters: switched off and on, a reload, a config load without one"
out="$(OPENPETE_MODS_TOGGLE='20:ft-code:0,40:ft-code:1' OPENPETE_MODS_CFG_APPLY='60:ft-code:n=1' \
       ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-code)"
ft_leg "off, on, reloaded" "mod:ft-code $FT_ON
mod:ft-code $FT_NONE, SWITCHED OFF
mod:ft-code $FT_ON
mod:ft-code $FT_ON" "$out"
out="$(OPENPETE_MODS_CFG_APPLY='60:ft-plain:n=1' ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-plain)"
ft_leg "an Apply to a mod without C changes no table" "mod:ft-plain $FT_ON" "$out"

say "texture filters: a mod that is not there, is not in the list, is of another game"
other=spyro-1; [ "$PG_GAME" != spyro-1 ] || other=spyro-2
ft_mod "$ft" ft-other "$other"
ft_mod "$ft" ft-idle
for leg in "ft-gone:NOT INSTALLED" "ft-idle:SWITCHED OFF" "ft-other:NOT FOR THIS GAME"; do
    out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter "mod:${leg%%:*}")"
    ft_leg "${leg%%:*}: ${leg#*:}" "mod:${leg%%:*} $FT_NONE, ${leg#*:}" "$out"
done
ft_mod "$ft" ft-alone
sed -i 's/^sim_mutative/deps = ["ft-gone"]\n&/' "$ft/ft-alone/mod.toml"
echo ft-alone > "$ft/enabled.txt"
out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-alone)"
ft_leg "a mod whose dependency is missing: NOT LOADED" "mod:ft-alone $FT_NONE, NOT LOADED" "$out"
mkdir -p "$WORK/filters-none"
out="$(ft_game "$WORK/filters-none" "$FT_FRAMES" --texture-filter mod:ft-gone)"
ft_leg "a run without any mod" "mod:ft-gone $FT_NONE, NOT INSTALLED" "$out"
ft_early "a run without any mod" "$out"

say "texture filters: a mistake in the file, and one in the manifest"
ft_mod "$ft" ft-wrong
printf 'void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = fwidth(f.x);\n}\n' > "$ft/ft-wrong/shaders/soft.glsl"
ft_mod "$ft" ft-typo
sed -i 's/^terrain = /ground = /' "$ft/ft-typo/mod.toml"
printf 'ft-wrong\nft-typo\n' > "$ft/enabled.txt"
out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-wrong)"
ft_leg "ft-wrong: SHADER ERROR" "mod:ft-wrong $FT_NONE, SHADER ERROR" "$out"
n="$(printf '%s\n' "$out" | grep -c 'ft-wrong/shaders/soft.glsl:3: .*fwidth')"
if [ "$n" = 1 ] && grep -q '^shaders/soft.glsl:3: .*fwidth' "$ft/ft-wrong/.build/shaders/shaders_soft.glsl.log"; then
    ok "one line in the log with the file, the line and the reason, and the same in .build/shaders"
else
    bad "$n line(s) name shaders/soft.glsl:3"
fi
n="$(printf '%s\n' "$out" | grep -c 'ft-typo/mod.toml: .*there is no channel "ground"')"
if [ "$n" = 1 ]; then ok "one line for a manifest with a mistake"; else bad "$n line(s) name the channel \"ground\""; fi
out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-typo)"
ft_leg "ft-typo: NO FILTER, refused" "mod:ft-typo $FT_NONE, NO FILTER (its manifest was refused, as the log says above)" "$out"
sed -i '/^\[\[filter/,$d' "$ft/ft-typo/mod.toml"
out="$(ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-typo)"
ft_leg "a mod without filters: NO FILTER" "mod:ft-typo $FT_NONE, NO FILTER (its manifest has no [texture_filter])" "$out"
ft_mod "$ft" ft-half
ft_c "$ft" ft-half
sed -i 's/return 0;/return api->config_int(self, "n", 0) != 0;/' "$ft/ft-half/src/m.c"
echo ft-half > "$ft/enabled.txt"
out="$(OPENPETE_MODS_CFG_APPLY='40:ft-half:n=1' ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-half)"
ft_leg "a reload whose entry fails: NO FILTER" "mod:ft-half $FT_ON
mod:ft-half $FT_NONE, NO FILTER (its load did not finish, as the log says above)" "$out"

say "texture filters: what a start has checked the next one knows"
fa="$WORK/filters-again"
ft_mod "$fa" ft-plain
ft_mod "$fa" ft-wrong
sed -i 's/w\[0\] = 1.0;/w[0] = fwidth(f.x);/' "$fa/ft-wrong/shaders/soft.glsl"
printf 'ft-plain\nft-wrong\n' > "$fa/enabled.txt"
# ft_again <what> <want> - a start whose two filter files were <want>: how many were checked, taken from the disk, and handed to glslang.
ft_again() {
    out="$(OPENPETE_LOG=mods:debug ft_game "$fa" 100 --texture-filter mod:ft-plain)"
    local got; got="$(printf '%s\n' "$out" | sed -n 's/.*texture filter files so far: //p' | tail -1)"
    case "$got" in
        $2) ok "$1: $got" ;;
        *) bad "$1: $got" ;;
    esac
    ft_leg "$1: the table" "mod:ft-plain $FT_ON" "$out"
    n="$(printf '%s\n' "$out" | grep -c 'ft-wrong/shaders/soft.glsl:3: .*fwidth')"
    [ "$n" = 1 ] || bad "$1: the refusal is logged $n times"
}
ft_again "the first start" "2 checked, 0 remembered; [1-9]*"
ft_again "the second start" "0 checked, 2 remembered; 0 text(s) given to glslang"
echo '// a remark' >> "$fa/ft-plain/shaders/soft.glsl"
ft_again "one file edited" "1 checked, 1 remembered; [1-9]*"
sed -i 's/^picks = 1$/picks = 2/' "$fa/ft-plain/mod.toml"
ft_again "one key of a manifest changed" "1 checked, 1 remembered; [1-9]*"
n="$(find "$fa/ft-plain/.build/shaders" -name '*.filter' | wc -l)"
if [ "$n" = 1 ]; then ok "the old result is gone"; else bad "$n results of one filter"; fi
for f in "$fa"/ft-*/.build/shaders/*.filter; do truncate -s -1 "$f"; done
ft_again "both results cut" "2 checked, 0 remembered; [1-9]*"
rm -f "${fa:?}"/ft-*/.build/shaders/*.filter
export OPENPETE_WRITE_FAIL=.filter
ft_again "no result can be written" "2 checked, 0 remembered; [1-9]*"
ft_again "nor was one" "2 checked, 0 remembered; [1-9]*"
unset OPENPETE_WRITE_FAIL

say "texture filters: chosen in play, one mod after another, and under a pause"
printf 'ft-plain\nft-code\n' > "$ft/enabled.txt"
out="$(OPENPETE_LIVE_SWITCH='60:texture_filter=mod:ft-plain,90:texture_filter=mod:ft-code,120:texture_filter=nearest,150:texture_filter=mod:ft-gone' \
       ft_game "$ft" "$FT_FRAMES" --texture-filter bilinear)"
ft_leg "bilinear, one mod, the other, nearest, a mod that is not there" "mod:ft-plain $FT_ON
mod:ft-code $FT_ON
nearest
mod:ft-gone $FT_NONE, NOT INSTALLED" "$out"
out="$(OPENPETE_PAUSE_AT_VBL=$((120 + KEY0)),60,0 OPENPETE_LIVE_SWITCH='p20:texture_filter=mod:ft-code' ft_game "$ft" "$FT_FRAMES")"
got="$(printf '%s\n' "$out" | grep -oE 'frame-step: (paused|resumed)|texture filter table 1: mod:ft-code' | sort -u | paste -sd, -)"
order="$(printf '%s\n' "$out" | grep -oE 'frame-step: (paused|resumed)|texture filter table' | paste -sd, -)"
if ft_ended "$out" && [ "$order" = "frame-step: paused,texture filter table,frame-step: resumed" ]; then ok "chosen under a pause, the table is made under it"
else bad "a choice under a pause: $order ($got)"; fi

# ft-self chooses itself in its entry and in its toggle hook, and logs what the
# row offers. Its entry's write counts at the start of the game alone: at a
# first enable in play a mod is on only after its entry, and the hook writes.
# ft_self <dir> <id> - give a mod that code.
ft_self() {
    mkdir -p "$1/$2/src"
    cat > "$1/$2/src/m.c" <<'EOF'
#include <openpete_mod_api.h>
static const openpete_mod_api_t* A;
static openpete_mod_t* S;
static void choose(const char* where) {
    char all[400] = "", one[80];
    const openpete_mod_hc_t h = A->host_control_find(S, "texture_filter");
    const int rc = A->host_control_set_str(S, h, "mod:ft-self");
    int n = 0;
    for (int i = 0; A->host_control_token(S, h, i, one, sizeof one) >= 0; i++)
        for (int c = 0; n < 398 && (c == 0 || one[c - 1]); c++) all[n++] = one[c] ? one[c] : ' ';
    all[n] = 0;
    A->log(S, OP_MOD_LOG_INFO, "choose in the %s: %d, offered: %s", where, rc, all);
}
static void toggled(CPUState* cpu, int on) {
    (void)cpu;
    if (on) choose("hook");
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    A = api;
    S = self;
    choose("entry");
    return api->register_toggle_hook(self, toggled);
}
EOF
}

say "texture filters: a mod that chooses itself"
ft_mod "$ft" ft-self
ft_self "$ft" ft-self
printf 'ft-plain\nft-self\n' > "$ft/enabled.txt"
out="$(OPENPETE_MODS_TOGGLE='60:ft-self:0,90:ft-self:1' ft_game "$ft" "$FT_FRAMES" --texture-filter mod:ft-plain)"
ft_leg "it stands from its entry, the player's own comes back while it is off" "mod:ft-plain $FT_ON
mod:ft-self $FT_ON
mod:ft-self $FT_NONE, SWITCHED OFF
mod:ft-plain $FT_ON
mod:ft-self $FT_ON" "$out"
if printf '%s\n' "$out" | grep -q 'choose in the hook: 0, offered: nearest bilinear sharp-bilinear jinc2 xbr mod:ft-plain $'; then
    ok "host control offers the built-ins and the mods that are on"
else
    bad "offered: $(printf '%s\n' "$out" | grep -o 'choose in the .*')"
fi

# ft-set gives its channels filters from its C code. It counts the camera
# updates in a mutable arena block, so the count goes back with the game, and
# sets its values anew at each of them.
# ft_set <dir> <id> - give a mod that code and a second filter, "wide".
ft_set() {
    mkdir -p "$1/$2/src"
    sed -i 's/^sim_mutative = false$/&\nstate = "none"\nrunahead = "host-fx"/; s/^\[texture_filter\]$/[[filter]]\nname = "wide"\nshader = "shaders\/soft.glsl"\nfootprint = "2x2"\npicks = 2\nsees = "nothing"\n&/' "$1/$2/mod.toml"
    cat > "$1/$2/src/m.c" <<'EOF'
#include <openpete_mod_api.h>
#include <stddef.h>
static const openpete_mod_api_t* A;
static openpete_mod_t* S;
static uint32_t* n;
static void on_tick(CPUState* cpu) {
    const uint32_t at = ++*n;
    int rc = 0, no;
    rc |= A->texture_filter_set(S, OP_CHAN_MOBY, at >= 40 && at < 160 ? "wide" : NULL);
    rc |= A->texture_filter_set(S, OP_CHAN_TERRAIN, at >= 80 && at < 160 ? "none" : NULL);
    rc |= A->texture_filter_set(S, -1, at >= 80 && at < 120 ? "soft" : NULL);
    no = A->texture_filter_set(S, OP_CHAN_SKY, "soft") + A->texture_filter_set(S, 99, "soft") + A->texture_filter_set(S, OP_CHAN_MOBY, "gone");
    if (at == 1) A->log(S, OP_MOD_LOG_INFO, "filters set: %d, refused: %d", rc, no);
    if (at == 40) A->log(S, OP_MOD_LOG_INFO, "the count is 40");
    A->base(cpu);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    void* host = 0;
    A = api;
    S = self;
    if (!api->guest_alloc(self, 64, 16, 0, &host)) return -1;
    n = (uint32_t*)host;
#if OPENPETE_GAME_SPYRO1
    return api->override_name(self, "CameraUpdate", on_tick);
#elif OPENPETE_GAME_SPYRO2
    return api->override_addr(self, 0x8001D87Cu, on_tick);
#else
    return api->override_addr(self, 0x8001204Cu, on_tick);
#endif
}
EOF
}

say "texture filters: set by a mod's code, tick by tick"
ft_mod "$ft" ft-set
ft_set "$ft" ft-set
echo ft-set > "$ft/enabled.txt"
FT_REST_OF="flame=nearest particle=nearest shadow=nearest tracer=nearest"
ft_a="mod:ft-set $FT_ON"
ft_b="mod:ft-set terrain=soft player=nearest moby=wide $FT_REST_OF"
ft_c="mod:ft-set terrain=nearest player=soft moby=wide flame=soft particle=soft shadow=soft tracer=soft"
ft_d="mod:ft-set terrain=nearest player=nearest moby=wide $FT_REST_OF"
FT_SET="$ft_a
$ft_b
$ft_c
$ft_d
$ft_a"
out="$(ft_game "$ft" 2300 --texture-filter mod:ft-set --skip-to-level 10)"
ft_leg "the values of one tick make one table, and the manifest's come back" "$FT_SET" "$out"
if printf '%s\n' "$out" | grep -q 'filters set: 0, refused: -3'; then ok "the sky, a channel that is none and a name that is none are refused"
else bad "what was refused: $(printf '%s\n' "$out" | grep -o 'filters set: .*' | head -1)"; fi
n="$(printf '%s\n' "$out" | grep -c 'texture_filter_set refused')"
if [ "$n" = 3 ]; then ok "a mistake made at every tick is logged once"; else bad "$n lines about refused calls"; fi
if [ "$PG_GAME" = spyro-1 ]; then
    out="$(ft_game "$ft" 2300 --texture-filter mod:ft-set --skip-to-level 10 --runahead 2)"
    if printf '%s\n' "$out" | grep -q 'runahead: armed'; then ft_leg "under runahead" "$FT_SET" "$out"
    else bad "under runahead: it never armed"; fi
    # The mod reaches 40 in the ticks that are run ahead first: the table waits for the last time.
    order="$(printf '%s\n' "$out" | grep -oE 'the count is 40|texture filter table 2' | uniq | paste -sd, -)"
    if [ "$order" = "the count is 40,texture filter table 2" ]; then ok "a value set in a tick that is run ahead makes no table"
    else bad "tables and ticks under runahead: $order"; fi
    out="$(OPENPETE_REWIND_HOLD_PHASE=10 ft_game "$ft" 3400 --texture-filter mod:ft-set --skip-to-level 10 --rewind 30 --rewind-hold 2200:40)"
    printf '%s\n' "$out" > "$WORK/ft-rewind.log"
    ft_leg "rewound" "$FT_SET" "$out"
fi

# ft_keys <file> <key...> - keys for a run, one after another.
ft_keys() {
    local out="$1" k f=300; shift
    for k; do printf '%s keydown %s\n%s keyup %s\n' "$f" "$k" $((f + 4)) "$k"; f=$((f + 8)); done > "$out"
}

# ft_menu <dir> <file> <id> - a run on a config file whose [saved] zone chooses
# mod <id>, with the settings menu opened on it: TEX FILTER is looked at, then
# stepped when a fourth argument says so, else FOV is, which writes the file.
ft_menu() {
    local d="$1" cfg="$2" id="$3" step="${4:-}" k
    rm -f "$cfg" "$WORK/ft-menu.txt" "$WORK/ft-menu.log"
    printf 'fov = 0\n\n# >>> openpete managed settings - written by the in-game menus <<<\n[saved]\ntexture_filter = "mod:%s"\n' "$id" > "$cfg"
    local -a keys=(Escape Down Down Down)
    [ -n "$step" ] || keys+=(Right)
    keys+=(Down Down Down Down Down Down Down)
    for k in $step; do keys+=("$k"); done
    keys+=(Escape)
    ft_keys "$WORK/ft-menu.txt" "${keys[@]}"
    local root; root="$(op_sandbox_run_root)" && op_sandbox_xdg "$root" &&
    op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$root" OPENPETE_CARD_DIR="$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_MOUSE_INJECT="$WORK/ft-menu.txt" timeout -k 10 300 "$BIN" --game "$PG_GAME" --headless --config "$cfg" \
        --disc "$DISC" --disc-cache 0 --renderer vk --no-card --mute 1 --vibration 0 --mods-dir "$d" \
        --frame-limit $((600 + KEY0)) > "$WORK/ft-menu.log" 2>&1
    ft_end $? >> "$WORK/ft-menu.log"
}

say "texture filters: the saved choice and the menu row, whatever becomes of the mod"
printf 'ft-plain\nft-wrong\n' > "$ft/enabled.txt"
for id in ft-plain ft-gone ft-idle ft-other ft-wrong; do
    ft_menu "$ft" "$WORK/ft-menu.toml" "$id"
    want="$(printf '%s' "$id" | tr '[:lower:]' '[:upper:]')"
    seen="$(sed -n 's/.*menu: cursor: \[TEX FILTER\] = //p' "$WORK/ft-menu.log" | head -1)"
    if ft_ended "$(cat "$WORK/ft-menu.log")" && [ "${seen/-/ }" = "${want/-/ }" ] && grep -q '^fov = ' <(sed -n '/openpete managed/,$p' "$WORK/ft-menu.toml") &&
       grep -qx "texture_filter = \"mod:$id\"" "$WORK/ft-menu.toml"; then
        ok "$id: the row shows $seen, and the file keeps it beside a new field of view"
    else
        bad "$id: the row shows \"$seen\" (see $WORK/ft-menu.log), the file: $(sed -n '/^\[saved\]/,$p' "$WORK/ft-menu.toml" | paste -sd' ' -)"
    fi
done
ft_menu "$ft" "$WORK/ft-menu.toml" ft-gone "Right Right Right Right Right Right Right Right Left"
seen="$(sed -n 's/.*menu: set: \[TEX FILTER\] = //p' "$WORK/ft-menu.log" | paste -sd, -)"
if ft_ended "$(cat "$WORK/ft-menu.log")" && [ "${seen//-/ }" = "NEAREST,BILINEAR,SHARP BILINEAR,JINC2,XBR,FT PLAIN,FT WRONG,NEAREST,FT WRONG" ]; then
    ok "the row steps through the built-ins and the mods that are on; the missing mod leaves it with the first step"
else
    bad "the row stepped through $seen"
fi
if grep -qx 'texture_filter = "mod:ft-wrong"' "$WORK/ft-menu.toml"; then ok "the last step is saved"
else bad "saved: $(grep texture_filter "$WORK/ft-menu.toml")"; fi

say "texture filters: OPENPETE_TEXFILTER over a saved choice that goes through a table"
# ft_over <log> [NAME=VALUE]: a run with xbr in its config file, and one picture.
ft_over() {
    local log="$1" cfg="$WORK/ft-over.toml" root; shift
    printf '[saved]\ntexture_filter = "xbr"\n' > "$cfg"
    root="$(op_sandbox_run_root)" && op_sandbox_xdg "$root" &&
    op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$root" OPENPETE_CARD_DIR="$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" "$@" \
        timeout -k 10 300 "$BIN" --game "$PG_GAME" --headless --config "$cfg" --disc "$DISC" --disc-cache 0 --renderer vk --no-card \
        --mute 1 --vibration 0 --screenshot-native-only --screenshot-on-frame $((600 + KEY0)) --screenshot-output "$WORK/ft-over.png" \
        --frame-limit $((610 + KEY0)) > "$log" 2>&1
    ft_end $? >> "$log"
}
ft_over "$WORK/ft-over.log"
ft_over "$WORK/ft-over-named.log" OPENPETE_TEXFILTER=bilinear
if ft_ended "$(cat "$WORK/ft-over.log")" && grep -q 'texture-filter -> mod filter' "$WORK/ft-over.log"; then ok "the saved xbr is drawn"
else bad "the saved xbr was not drawn (see $WORK/ft-over.log)"; fi
if ft_ended "$(cat "$WORK/ft-over-named.log")" && grep -q 'native: texture-filter: bilinear' "$WORK/ft-over-named.log" && ! grep -q 'texture-filter -> ' "$WORK/ft-over-named.log"; then
    ok "the variable's bilinear is drawn in its place"
else bad "the variable did not outrank the file (see $WORK/ft-over-named.log)"; fi

say "texture filters: a filter that the last run stopped with"
# ft_marked <log> <frames> <env...> - a run in a sandbox whose state directory holds a mark, with the options in FT_ARGS.
FT_ARGS=(--no-config)
FT_STATE="$WORK/ft-state"
ft_marked() {
    local log="$1" frames="$2" rc; shift 2
    op_sandbox_xdg "$FT_STATE" &&
    op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$FT_STATE" OPENPETE_CARD_DIR="$FT_STATE/cards" "${OP_SANDBOX_XDG_ENV[@]}" "$@" \
        timeout -k 10 300 "$BIN" --game "$PG_GAME" --headless "${FT_ARGS[@]}" --disc "$DISC" --disc-cache 0 --no-card --mute 1 \
        --vibration 0 --mods-dir "$ft" --texture-filter mod:ft-plain --frame-limit "$frames" > "$log" 2>&1
    rc=$?
    ft_end "$rc" >> "$log"
    return "$rc"
}
rm -rf "${FT_STATE:?}"
FT_MARK="$FT_STATE/state/openpete/texture-filter.mark"
echo ft-plain > "$ft/enabled.txt"
ft_marked "$WORK/ft-mark.log" 100 OPENPETE_LOG=mods:debug
ft_leg "no mark: drawn" "mod:ft-plain $FT_ON" "$(cat "$WORK/ft-mark.log")"
if [ -e "$FT_MARK" ]; then bad "a run without a renderer left a mark"; else ok "a run without a renderer leaves no mark"; fi
key="$(sed -n 's/.*texture filter "soft" has the key \([0-9a-f]\{64\}\)$/\1/p' "$WORK/ft-mark.log" | head -1)"
mkdir -p "${FT_MARK%/*}"
echo "new $key" > "$FT_MARK"
ft_marked "$WORK/ft-mark.log" $((400 + KEY0)) OPENPETE_LIVE_SWITCH='60:texture_filter=nearest,90:texture_filter=mod:ft-plain'
ft_leg "a mark: nearest, also when the player steps away and back" \
    "mod:ft-plain $FT_NONE, STOPPED THE GAME
nearest
mod:ft-plain $FT_NONE, STOPPED THE GAME" "$(cat "$WORK/ft-mark.log")"
if grep -q "$key" "$FT_MARK"; then ok "the mark stays"; else bad "a choice of the player's took the mark away"; fi
# ft_press <what> <keys> <want> - the menu on TEX FILTER with a mark, and one or more keys.
ft_press() {
    # shellcheck disable=SC2086   # a list of keys
    ft_keys "$WORK/ft-menu.txt" Escape Down Down Down Down Down Down Down Down Down Down $2 Escape
    ft_marked "$WORK/ft-mark.log" $((600 + KEY0)) OPENPETE_MOUSE_INJECT="$WORK/ft-menu.txt"
    ft_leg "$1" "mod:ft-plain $FT_NONE, STOPPED THE GAME$3" "$(cat "$WORK/ft-mark.log")"
    if grep -q "$key" "$FT_MARK"; then ok "$1: in the file until it is drawn"; else bad "$1: the mark is gone"; fi
}
FT_ARGS=(--no-config --renderer vk)
ft_press "Enter on the row lets it draw" Return "
mod:ft-plain $FT_ON"
ft_press "Right on the row steps past it" Right "
nearest"
ft_press "Enter on the row below does not let it draw" "Down Return" ""
if grep -q 'menu: cursor: \[SHADOWS\]' "$WORK/ft-mark.log"; then ok "the cursor was on SHADOWS"; else bad "the cursor never came to SHADOWS"; fi
printf '[keys.host]\nmenu_right = "Right,Return"\n' > "$WORK/ft-keys.toml"
FT_ARGS=(--config "$WORK/ft-keys.toml" --renderer vk)
ft_press "a key that is both, as Cross is, lets it draw and does not step" Return "
mod:ft-plain $FT_ON"
FT_ARGS=(--no-config)
# The line is on the disk before the graphics driver sees the filter: a run that
# ends between the two, without a word, leaves it, and the next start draws
# without the filter. One that draws it to an orderly end leaves none.
rm -f "${FT_MARK:?}"
FT_ARGS=(--no-config --renderer vk --screenshot-native-only --screenshot-on-frame $((60 + KEY0)) --screenshot-output "$WORK/ft-stop.png")
ft_marked "$WORK/ft-mark.log" $((70 + KEY0)) OPENPETE_FILTER_STOP_PLANT=table
rc=$?
if [ "$rc" = 137 ] && grep -qx "new $key" "$FT_MARK"; then ok "stopped at the first compile: the line is there"
else bad "stopped at the first compile: exit $rc, the file holds: $(cat "$FT_MARK" 2>&1)"; fi
FT_ARGS=(--no-config)
ft_marked "$WORK/ft-mark.log" 100
ft_leg "the start after it" "mod:ft-plain $FT_NONE, STOPPED THE GAME" "$(cat "$WORK/ft-mark.log")"
rm -f "${FT_MARK:?}"
FT_ARGS=(--no-config --renderer vk --screenshot-native-only --screenshot-on-frame $((60 + KEY0)) --screenshot-output "$WORK/ft-stop.png")
ft_marked "$WORK/ft-mark.log" $((70 + KEY0))
if ft_ended "$(cat "$WORK/ft-mark.log")" && grep -q 'texture-filter -> .*mod filter' "$WORK/ft-mark.log" && [ ! -e "$FT_MARK" ]; then ok "drawn to an orderly end: no line"
else bad "drawn to an orderly end: the file holds: $(cat "$FT_MARK" 2>&1), or the filter was not drawn"; fi
FT_ARGS=(--no-config)
echo "new $key" > "$FT_MARK"
echo ft-self > "$ft/enabled.txt"
ft_marked "$WORK/ft-mark.log" 100
ft_leg "a mod that chooses itself does not take its mark away" "mod:ft-self $FT_NONE, STOPPED THE GAME" \
    "$(sed '/table [0-9]*: mod:ft-plain/d' "$WORK/ft-mark.log")"
rm -f "${FT_MARK:?}"

# A boot-disabled mod is loaded in a windowed run alone; it is entered at its
# first enable, which waits for the prepare worker to check its file.
say "texture filters: enabled in play for the first time"
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
if ! op_xvfb_set 1024x768; then
    echo "[modtest] texture filters, first enable: SKIP ($OP_XVFB_WHY)"
    bad "the legs of a first enable did not run"
else
    fp="$WORK/filters-play"
    # ft_play <id> <choice> - a windowed run in which mod <id> is enabled at tick 40.
    ft_play() {
        rm -f "${WORK:?}/ft-play.log"
        local root; root="$(op_sandbox_run_root)" && op_sandbox_xdg "$root" &&
        op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$root" OPENPETE_CARD_DIR="$root/cards" \
            "${OP_SANDBOX_XDG_ENV[@]}" OPENPETE_MODS_TOGGLE="40:$1:1" \
            timeout -k 10 300 "${OP_XVFB[@]}" \
            "$BIN" --game "$PG_GAME" --no-config --disc "$DISC" --disc-cache 0 --no-card --mute 1 \
                --input-lock --vibration 0 --renderer vk --frame-limit $((600 + KEY0)) \
                --mods-dir "$fp" --texture-filter "$2" > "$WORK/ft-play.log" 2>&1
        ft_end $? >> "$WORK/ft-play.log"
    }
    ft_mod "$fp" ft-plain
    ft_mod "$fp" ft-code
    ft_c "$fp" ft-code
    : > "$fp/enabled.txt"
    for id in ft-plain ft-code; do
        ft_play "$id" "mod:$id"
        ft_leg "$id: SWITCHED OFF until it is enabled, drawn from then on" "mod:$id $FT_NONE, SWITCHED OFF
mod:$id $FT_ON" "$(cat "$WORK/ft-play.log")"
        if grep -q "live toggle: \"$id\" waits for its shader compile on the prepare worker" "$WORK/ft-play.log" &&
           grep -q "$id entered after its off-thread prepare" "$WORK/ft-play.log"; then
            ok "$id: its file was checked on the prepare worker"
        else
            bad "$id: the prepare worker did not check its file (see $WORK/ft-play.log)"
        fi
    done
    ft_mod "$fp" ft-self
    ft_self "$fp" ft-self
    ft_play ft-self nearest
    ft_leg "ft-self: chosen by its toggle hook at its first enable" "mod:ft-self $FT_ON" "$(cat "$WORK/ft-play.log")"
    got="$(sed -n 's/.*choose in the \([a-z]*\): \(-*[0-9]*\),.*/\1 \2/p' "$WORK/ft-play.log" | paste -sd, -)"
    if [ "$got" = "entry -1,hook 0" ]; then ok "at a first enable the entry's write is refused and the hook's is taken"
    else bad "the writes at a first enable: $got"; fi
fi
