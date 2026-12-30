# mods_prepare_lib.sh - what the two sections about a mod's prepare step share, sourced by each: copies of the fixture
# mods/prepare-probe, boots with and without a window on a store of their own, and the tests of a run's log and counters.
#
# Every leg reads the engine's `prepare counts:` line, so one whose step never
# ran fails.

# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh

PS="$WORK/prepare-step"
mkdir -p "$PS"

# ps_mods <name>: a mods directory of its own with an enabled copy of the fixture.
ps_mods() {
    PSM="$PS/$1/mods" PSR="$PS/$1/root" PSP="$PS/$1/mods/prepare-probe" PSL="$PS/$1/log"
    mkdir -p "$PSM" "$PSR"
    cp -r "$MODS_SRC/prepare-probe" "$PSM/"
    rm -rf "${PSP:?}/.build"
    echo prepare-probe > "$PSM/enabled.txt"
}
# ps_boot [VAR=value...]: one short headless boot on the leg's own store, with the options PS_ARGS; the log is $PSL.
PS_ARGS=()
ps_boot() {
    local PG_CAPTURE_TIMEOUT="${RUN_TIMEOUT:-300}"
    local -a PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$PSR" "OPENPETE_CARD_DIR=$PSR/cards" "$@")
    pg_capture "$PSL" "" -- --frame-limit "${PS_FRAMES:-12}" --mods-dir "$PSM" "${PS_ARGS[@]}"
}
# ps_count <name>: a counter of the last boot.
ps_count() { sed -n "s/.*prepare counts:.* $1=\([0-9]*\).*/\1/p" "$PSL" | tail -1; }
# ps_want <label> <name=value>...: the counters of the last boot.
ps_want() {
    local label="$1" miss="" c got; shift
    for c in "$@"; do
        got="$(ps_count "${c%%=*}")"
        [ "$got" = "${c#*=}" ] || miss="$miss ${c%%=*}=${got:-none} (want ${c#*=})"
    done
    if [ -z "$miss" ]; then ok "$label: $*"; else bad "$label:$miss"; cp "$PSL" "/tmp/prepare-step-failed.log" 2>/dev/null; fi
}
# ps_says / ps_silent <label> <regex>: a line of the last boot, and its absence.
ps_says()   { if grep -qE "$2" "$PSL"; then ok "$1"; else bad "$1: no line matches $2"; fi; }
ps_silent() { if grep -qE "$2" "$PSL"; then bad "$1: $(grep -m1 -E "$2" "$PSL")"; else ok "$1"; fi; }
# ps_store: the store directory of the fixture under the leg's root.
ps_store() { find "$PSR" -type d -path "*prepared/prepare-probe/$PG_GAME" | head -1; }
# ps_keep / ps_kept <label>: a card, a savestate, and every setting of the leg's mods stand as they did.
ps_files() { find "$PSR/cards" "$PSR/data/openpete/savestates" "$PSM" -type f ! -path '*/.build/*' -exec sha256sum {} + | sort; }
ps_keep() {
    mkdir -p "$PSR/cards" "$PSR/data/openpete/savestates"
    echo card > "$PSR/cards/$PG_GAME-1.mcd"; echo state > "$PSR/data/openpete/savestates/kept.state"
    PS_FILES="$(ps_files)"
}
ps_kept() {
    if [ "$(ps_files)" = "$PS_FILES" ]; then ok "$1: saves and settings are as they were"
    else bad "$1: $(diff <(echo "$PS_FILES") <(ps_files) | grep '^[<>]' | head -3 | tr '\n' ' ')"; fi
}
ps_gens()  { find "$(ps_store)" -mindepth 1 -maxdepth 1 -type d -name '*-[0-9]*' ! -name 'obj-*' -printf '%f\n' | sort; }
# ps_image: the sector image of the game's disc; a cue whose name stands for a renamed image has it beside it.
ps_image() {
    local bin; bin="$(sed -n 's/^FILE "\(.*\)".*/\1/p' "$DISC" | head -1)"
    bin="$(dirname "$DISC")/${bin%$'\r'}"
    [ -e "$bin" ] || bin="${DISC%.cue}.bin"
    printf '%s' "$bin"
}
# ps_mode <text>: the leg's gen.mode.
ps_mode() { printf '[gen]\nmode = "%s"\n' "$1" > "$PSP/config.toml"; }
# ps_crash_boot: a boot whose crash leaves no core (1 is the kernel's word for none, also with a handler that takes cores).
ps_crash_boot() { ( prlimit --pid "$BASHPID" --core=1:1; ps_boot "$@" ); }
PS_STOPPED='prepare-probe: stays off: its files could not be prepared: the game stopped while it made them, by a fault in the mod or because it was forced to close. To try again, switch the mod on \(off and on when it is on\)$'
# ps_wait <file glob>: wait up to 120 s for a file.
ps_wait() { local i; for ((i = 0; i < 1200; i++)); do compgen -G "$1" > /dev/null && return 0; sleep 0.1; done; return 1; }
# ps_window <gesture at the step> [flags...]: a windowed boot that makes the gesture 500 ms after the step's screen shows.
# none makes no gesture; click and west go through the launcher's scripted input, once the log shows that the step runs.
ps_window() {
    local at="prepare+500:$1" act="" watch=""
    case "$1" in none) at="" ;; click) at="" act="click=@skip.panel" ;; west) at="" act="pad=west" ;; esac
    shift
    mkdir -p "$PSR/gates"
    rm -f "${PSR:?}/gates/step"
    rm -f "${PSL:?}"
    op_sandbox_xdg "$PSR"
    if [ -n "$act" ]; then
        ( until grep -q 'prepare: run started' "$PSL" 2> /dev/null; do sleep 0.1; done; touch "$PSR/gates/step" ) & watch=$!
    fi
    op_mem_run env OPENPETE_VIBRATION=0 "OPENPETE_SANDBOX=$PSR" "OPENPETE_CARD_DIR=$PSR/cards" \
        "${OP_SANDBOX_XDG_ENV[@]}" "OPENPETE_LAUNCHER_QUIT_AT=$at" \
        "OPENPETE_LAUNCHER_INPUT=${act:+step+500:$act}" "OPENPETE_LAUNCHER_INPUT_GATES=$PSR/gates" \
        "OPENPETE_LAUNCHER_SHOT=$PSR/shot" OPENPETE_DEVUI_ROW_CENSUS=1 \
        timeout -k 10 300 "${OP_XVFB[@]}" \
        "$BIN" --game "$PG_GAME" --no-config --disc "$DISC" --disc-cache 0 --no-card --mute 1 \
            --input-lock --vibration 0 --renderer vk --frame-limit "${PS_FRAMES:-30}" --mods-dir "$PSM" "$@" > "$PSL" 2>&1
    PSRC=$?
    [ -z "$watch" ] || kill "$watch" 2> /dev/null
}
# ps_from <label> <directory> <image side> [listed]: the last boot took every kind of file from there.
ps_from() {
    local label="$1" dir="$2" side="$3" got
    got="$(cut -f1,5 "$PS/served.tsv" 2> /dev/null | grep '^title_ui' | cut -f2 | sort -u)"
    if [ "$got" = "$dir/textures" ]; then ok "$label: the game's texture"; else bad "$label: the game's texture is drawn from '${got:-nothing}'"; fi
    got="$(sed -n 's/.*texture: id 0x0f21 \([0-9x]*\) .*/\1/p' "$PSL" | tail -1)"
    if [ "$got" = "${side}x$side" ]; then ok "$label: a texture of its own"; else bad "$label: its own texture is ${got:-absent}, want ${side}x$side"; fi
    # A session with a window keys no sound of the game in its demo: there the list of replacements has to name the directory.
    if [ "${4:-played}" = played ]; then ps_says "$label: the game's sound" "sfxpack: $dir/sfx/spyroCharge.wav replaces [0-9a-f]{16}\$"
    else ps_says "$label: the game's sound is listed" "sfxpack: mod prepare-probe: 1 file \\($dir/sfx"; fi
    ps_says "$label: the sound the entry plays" "sfx_play: $dir/sfx/own/probe.wav loaded\$"
    ps_says "$label: a track" "wav override selected: track 20 -> $dir/music/track_20.wav\$"
}
