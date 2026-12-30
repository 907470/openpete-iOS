# mods_prepare_rungs.sh - section prepare_step of check_mods.sh, sourced by it:
# a mod's prepare step at boot, on copies of the fixture mods/prepare-probe.
#
# Every game: a cold and a warm boot, each key input, a killed run, two cold
# processes. Spyro 1 also: refused calls, disc identities, rebuild and repair,
# cleaning beside a second process, failures and dependencies, the files the
# engine finds in a result and in the mod's folder before it, a bug report and
# savestates with a result, the launcher's skip and quit with a step that does not stop.
#
# Every leg reads the engine's `prepare counts:` line, so one whose pass never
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
PS_STOPPED='prepare-probe: stays off: its files could not be prepared: the game stopped while it made them, by a fault in the mod or because it was forced to close. To try again, switch the mod on \(off and on when it is on\) and restart the game$'
# ps_wait <file glob>: wait up to 120 s for a file.
ps_wait() { local i; for ((i = 0; i < 1200; i++)); do compgen -G "$1" > /dev/null && return 0; sleep 0.1; done; return 1; }

say "prepare step: cold and warm boot on $PG_GAME"
ps_mods cold
mkdir -p "$PSP/assets/wad"; echo x > "$PSP/assets/wad/level10.data.bin"
ps_boot; rc=$?
[ "$rc" -eq 0 ] || bad "cold boot: exit $rc"
ps_want "cold boot" runs=1 hits=0 records=1 refusals=0 active_max=1 abandoned=0
ps_says "the entry reads the result" 'probe: entered, dir /.*, info note=note-1 scale=1 extra=absent sectors=[0-9]+ sha256=[0-9a-f]{64}'
ps_says "disc_info tells a larger struct what it filled" 'grown=1$'
ps_says "read_sectors reads the same for the step and the entry" "probe: the disc's sectors are the stored ones"
if cmp -s "$(find "$(ps_store)" -name sectors.bin)" <(dd if="$(ps_image)" bs=2352 skip=1000 count=3 2> /dev/null); then ok "and they are the disc's"
else bad "the stored sectors are not the disc's"; fi
if [ "$PG_GAME" = spyro-1 ]; then ps_says "a level data file makes the mod mutative" 'sim_mutative = false does not hold'
else ps_silent "a level data file is nothing to a game that reads none" 'sim_mutative = false does not hold'; fi
first="$(sed -n 's/.*probe: entered, .*info //p' "$PSL")"
ps_boot
ps_want "warm boot" runs=0 hits=1 records=0 disc_hashes=0
if [ -n "$first" ] && [ "$(sed -n 's/.*probe: entered, .*info //p' "$PSL")" = "$first" ]; then ok "the warm boot reads the same files"
else bad "the warm boot reads other files"; fi

say "prepare step: each input alone"
# ps_change <label> <runs>: one boot after a change; a run is followed by a hit.
ps_change() {
    ps_boot
    if [ "$2" = 1 ]; then ps_want "$1" runs=1 hits=0 records=1; else ps_want "$1" runs=0 hits=1; fi
}
sed -i 's/^version = 1 *$/version = 2/' "$PSP/mod.toml";                        ps_change "the version" 1
sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h";                             ps_change "a header under src/" 1
ps_says "the new code made the files" 'info note=note-2 scale=1'
mkdir -p "$PSP/data"; echo here > "$PSP/data/extra.txt";                        ps_change "a listed file that was absent" 1
ps_says "the step read the new file" 'extra=here'
printf '[gen]\nscale = 5\n' > "$PSP/config.toml";                               ps_change "a listed setting" 1
ps_says "the step read the new setting" 'scale=5'
printf '[gen]\nscale = 5\nother = 7\n# note\n' > "$PSP/config.toml";            ps_change "an unlisted setting" 0
echo x > "$PSP/data/unlisted.txt";                                              ps_change "an unlisted file" 0
rm -f "${PSP:?}/config.toml" "${PSP:?}/data/extra.txt";                       ps_change "the inputs of an earlier result" 0

say "prepare step: a run killed after its first output"
ps_mods killed
mkdir -p "$PS/killed/hold"
ps_keep
ps_boot "PREPARE_PROBE_HOLD=step:$PS/killed/hold" & job=$!
if ps_wait "$PS/killed/hold/step-started-*"; then
    kill -9 "$(basename "$PS/killed/hold/"step-started-* | sed 's/.*-//')"
    wait "$job" 2> /dev/null
    left="$(ps_gens)"
    if [ -n "$left" ] && [ -s "$(ps_store)/$left/files/big/fold.bin" ] && [ ! -e "$(ps_store)/$left/record" ]; then
        ok "the killed run left an output and no record"
    else bad "the killed run left: ${left:-nothing}"; fi
    ps_silent "the killed process entered nothing" 'probe: entered'
    ps_kept "the killed run"
    PS_FRAMES=900 ps_boot OPENPETE_MODS_TOGGLE=5:prepare-probe:1   # the first tick comes near VBL 570 on Spyro 2
    ps_want "the next boot" runs=0 hits=0
    ps_says "it says that the game stopped" "$PS_STOPPED"
    ps_silent "and the mod stays off" 'probe: entered'
    ps_says "switched on it asks for a restart" 'prepare-probe: stays off: its files are prepared when the game starts; restart the game$'
    ps_boot
    ps_want "which tries again" runs=1 hits=0 records=1
    ps_says "it enters with the files" 'probe: entered, dir /'
    if [ "$(find "$(ps_store)" -name record | wc -l)" = 1 ] && [ "$(ps_gens | wc -l)" = 1 ]; then ok "the incomplete result is gone"
    else bad "results after the next boot: $(ps_gens | tr '\n' ' ')"; fi
else
    bad "killed run: the step never started"; wait "$job"
fi

say "prepare step: the game is asked to end during a step"
# A shell starts a background job with SIGINT ignored, which a game would keep.
printf '#!/bin/sh\nexec env --default-signal=INT,HUP,TERM "%s" "$@"\n' "$BIN" > "$PS/plain-signals.sh"
chmod +x "$PS/plain-signals.sh"
# The step is held, which no input of its key tells: the next start has the same key. "stops" lets it go on after the signal.
for leg in TERM:stops:0 INT:stops:0 HUP:stops:0 TERM:hangs:1; do
    IFS=: read -r sig how given <<< "$leg"
    hold="$PS/asked-$sig-$how/hold"; what="$sig, a step that $how"
    ps_mods "asked-$sig-$how"
    mkdir -p "$hold"
    ( PG_BIN="$PS/plain-signals.sh"; ps_boot "PREPARE_PROBE_HOLD=step:$hold" ) & job=$!
    if ! ps_wait "$hold/step-started-*"; then bad "$what: it never started"; touch "$hold/go"; wait "$job"; continue; fi
    if [ -e "$(ps_store)/$(ps_gens)/unfinished" ]; then ok "$what: the run is marked"; else bad "$what: no mark"; fi
    kill "-$sig" "$(basename "$hold/"step-started-* | sed 's/.*-//')"
    # The signal is taken before the step goes on, and the step goes on before it is given up.
    [ "$how" = hangs ] || { sleep 0.5; touch "$hold/go"; }
    wait "$job"; rc=$?
    if [ "$rc" = $((128 + $(kill -l "$sig"))) ]; then ok "$what: the game ends by the signal"; else bad "$what: exit $rc"; fi
    ps_want "$what" runs=1 records=0 abandoned="$given"
    ps_silent "$what: no entry" 'probe: entered'
    if [ -z "$(find "$(ps_store)" -name unfinished)" ]; then ok "$what: the mark is gone"; else bad "$what: a mark is left"; fi
    ps_boot; ps_want "$what: the next start" runs=1 records=1
done

say "prepare step: two processes started cold"
ps_mods pair
mkdir -p "$PS/pair/hold"
two_log="$PSL.2"
ps_boot "PREPARE_PROBE_HOLD=step:$PS/pair/hold" & job=$!
( PSL="$two_log"; ps_boot "PREPARE_PROBE_HOLD=step:$PS/pair/hold" ) & job2=$!
for ((i = 0; i < 1200; i++)); do [ "$(find "$PS/pair/hold" -name 'step-started-*' | wc -l)" = 2 ] && break; sleep 0.1; done
touch "$PS/pair/hold/go"
wait "$job"; wait "$job2"
a="$(sed -n 's/.*probe: entered, .*info //p' "$PSL")"; b="$(sed -n 's/.*probe: entered, .*info //p' "$two_log")"
ps_want "the first process" runs=1 records=1
( PSL="$two_log"; ps_want "the second process" runs=1 records=1; exit "$fail" ) || fail=1
if [ -n "$a" ] && [ "$a" = "$b" ]; then ok "both enter with the same files"; else bad "the two differ: '$a' and '$b'"; fi
if [ "$(ps_gens | wc -l)" = 2 ]; then ok "each wrote a result of its own"; else bad "results: $(ps_gens | tr '\n' ' ')"; fi

if [ "$PG_GAME" = spyro-1 ]; then

say "prepare step: undeclared inputs"
ps_mods refused
echo x > "$PSP/src/.table"; echo x > "$PSP/src/table~"
for m in file key disc info installed dot tilde path; do
    ps_mode "$m"
    ps_boot
    ps_want "mode $m" runs=1 records=0 refusals=1
    ps_says "mode $m: the refusal names the call, and the mod stays off" 'prepare-probe: stays off: its files could not be prepared: '
    ps_silent "mode $m: no entry" 'probe: entered'
    case "$m" in dot | tilde)
        ps_says "mode $m: a pattern matches the path, and the line says why it is refused" \
            'file_read asked for "src/(\.table|table~)", but a name that starts with a dot or ends in ~, and a file more than 16 folders deep, is never an input$' ;;
    esac
done
ps_says "a bad output path is named" 'output_write refused "\.\./escape\.txt"'
if find "$PS/refused" -name escape.txt | grep -q .; then bad "the refused path was written"; else ok "the refused path was not written"; fi

say "prepare step: a failed call that the step ignores"
ps_mods ignored
mkdir -p "$PSP/data"; echo first > "$PSP/data/extra.txt"
# ps_ignored <mode> <runs of the second boot> <the line>: the run fails, whatever the step returns.
ps_ignored() {
    ps_mode "$1"
    ps_boot; ps_want "mode $1" records=0
    ps_says "mode $1: a line names the call" "mod:prepare-probe: $3"
    ps_says "mode $1: the mod stays off" "prepare-probe: stays off: its files could not be prepared: "
    ps_silent "mode $1: no entry" 'probe: entered'
    ps_boot; ps_want "mode $1, the next start" runs="$2" hits=0
}
ps_ignored null 1 'output_write was called with a null pointer'
ps_ignored past 0 'read_sector asked for 1 sectors from [0-9]+, but the disc of spyro-1 has [0-9]+'
ps_ignored case 0 'output_write failed: the outputs tex/a.txt and Tex/a.txt cannot both be stored'
ps_ignored flood 0 'read_sector asked for "spyro-3", which `discs`'
ps_boot OPENPETE_MODS_PREPARE_REBUILD=prepare-probe
if [ "$(grep -c 'mod:prepare-probe: read_sector' "$PSL")" = 2 ]; then ok "1000 refused calls give two lines"
else bad "1000 refused calls give $(grep -c 'mod:prepare-probe: read_sector' "$PSL") lines"; fi
ps_says "the second one has the number" 'read_sector failed 1000 times in this run'
ps_mode reread
ps_boot; ps_want "a file read with other content" runs=3 records=0
ps_says "the read fails" 'probe: the changed file reads as -1'

say "prepare step: calls from the step's own threads"
ps_mods threads
printf '[gen]\nmode = "threads"\nscale = 7\n' > "$PSP/config.toml"
ps_boot; ps_want "four threads" runs=1 records=1 refusals=0
ps_says "each call gives what it gives on the step's thread" 'probe: the calls of 4 threads are right$'
if [ "$(find "$(ps_store)" -path '*/files/threads/*.bin' -size 2352c | wc -l)" = 800 ]; then ok "every output is whole"
else bad "outputs of the threads: $(find "$(ps_store)" -path '*/files/threads/*' | wc -l)"; fi
n="$(find "$(ps_store)" -name record -exec grep -c ' 2352 threads/' {} +)"
if [ "$n" = 800 ]; then ok "the record lists each"; else bad "the record lists ${n:-no} outputs of the threads, want 800"; fi
ps_mode strays
ps_boot; ps_want "refused calls of four threads" runs=1 records=0 refusals=800
if [ "$(grep -c 'mod:prepare-probe: config_int' "$PSL")" = 2 ]; then ok "they give two lines"
else bad "they give $(grep -c 'mod:prepare-probe: config_int' "$PSL") lines"; fi
ps_says "and fail the run" 'prepare-probe: stays off: .*config_int asked for "gen.other"'

say "prepare step: what the step returns"
ps_mods returned
ps_mode later
ps_boot; ps_want "2, not now" runs=1 records=0
ps_says "it says so" 'could not be prepared: the mod.s prepare step returned 2$'
ps_boot; ps_want "is tried again" runs=1
ps_mode seven
ps_boot; ps_want "a reserved value" runs=1 records=0
ps_boot; ps_want "is a failure that is remembered" runs=0 hits=0

say "prepare step: a step that ends the game"
for m in crash exit; do
    ps_mods "$m"
    ps_mode "$m"
    ps_crash_boot; rc=$?
    if [ "$rc" -ne 0 ]; then ok "mode $m: the game ends, status $rc"; else bad "mode $m: the game went on"; fi
    [ "$m" = exit ] || {
        ps_says "mode $m: a crash report" 'OP-E-CRASH'
        ps_says "mode $m: it names the mod" 'in progress on this thread: the prepare step of the mod prepare-probe'
    }
    ps_crash_boot; rc=$?
    if [ "$rc" -eq 0 ]; then ok "mode $m: the next start reaches the game"; else bad "mode $m: the next start: exit $rc"; fi
    ps_want "mode $m: without a run" runs=0 hits=0
    ps_says "mode $m: it says why the mod is off" "$PS_STOPPED"
    rm -f "${PSP:?}/config.toml"
    ps_boot; ps_want "mode $m: another setting is tried" runs=1 records=1
done

say "prepare step: required = false after a run that was killed"
ps_mods optional
sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
mkdir -p "$PS/optional/hold"
ps_boot "PREPARE_PROBE_HOLD=step:$PS/optional/hold" & job=$!
if ps_wait "$PS/optional/hold/step-started-*"; then
    kill -9 "$(basename "$PS/optional/hold/"step-started-* | sed 's/.*-//')"
    wait "$job" 2> /dev/null
    for i in next second; do
        ps_boot; ps_want "the $i start" runs=0 hits=0
        ps_says "the mod enters without files" 'probe: entered, dir NULL'
        ps_says "the log says why" 'prepare-probe: enters without prepared files: the game stopped while it made them'
    done
    PS_FRAMES=900 ps_boot OPENPETE_MODS_TOGGLE=5:prepare-probe:0,10:prepare-probe:1
    ps_says "switched off and on" 'live toggle: prepare-probe ENABLED'
    ps_says "it says what follows" 'prepare-probe: runs without prepared files: the next start with the mod on makes them again$'
    ps_boot; ps_want "the next start" runs=1 records=1
    ps_says "enters with the files" 'probe: entered, dir /'
else
    bad "required = false: the step never started"; wait "$job"
fi

say "prepare step: a source that changes during the run"
ps_mods moving
mkdir -p "$PS/moving/hold"
ps_boot "PREPARE_PROBE_HOLD=step:$PS/moving/hold" & job=$!
if ps_wait "$PS/moving/hold/step-started-*"; then
    sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
    touch "$PS/moving/hold/go"
    wait "$job"
    ps_want "the run starts over" runs=2 records=1
    ps_says "from the sources, and the new code's files are used" 'probe: entered, dir .* info note=note-2'
else
    bad "a changing source: the step never started"; touch "$PS/moving/hold/go"; wait "$job"
fi

say "prepare step: a mod shipped as an object alone"
ps_mods newer
sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
ps_boot
new_obj="$(find "$PSP/.build/$PG_GAME" -name 'prepare-probe.so' | head -1)"
ps_mods binary
ps_boot
rm -rf "${PSP:?}/src"
ps_boot; ps_want "without sources the object is an input" runs=1 records=1
ps_says "and makes its files" 'probe: entered, dir .* info note=note-1'
ps_boot; ps_want "the same object finds them" runs=0 hits=1
cp "$new_obj" "$PSP/.build/$PG_GAME/prepare-probe.so"
ps_boot; ps_want "another object does not" runs=1 hits=0 records=1
ps_says "and makes its own" 'probe: entered, dir .* info note=note-2'

say "prepare step: a mod with a texture filter too"
ps_mods filter
mkdir -p "$PSP/shaders"
cat >> "$PSP/mod.toml" <<'FILTER'

[[filter]]
name = "soft"
shader = "shaders/soft.glsl"
footprint = "2x2"
picks = 1
sees = "nothing"
[texture_filter]
[texture_filter.channels]
terrain = "soft"
FILTER
printf 'void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n    w[0] = 1.0;\n}\n' > "$PSP/shaders/soft.glsl"
PS_ARGS=(--texture-filter mod:prepare-probe)
ps_boot; ps_want "its step runs" runs=1 records=1
ps_says "its filter is drawn from the start" 'texture filter table 1: mod:prepare-probe terrain=soft [^,]*$'
ps_boot; ps_want "a checked filter's stored result is no input" runs=0 hits=1
ps_mode fail
ps_boot; ps_want "its step fails" runs=1 records=0
ps_says "its filter stays off with it" 'texture filter table 1: mod:prepare-probe terrain=nearest .*, SWITCHED OFF$'
PS_ARGS=()

say "prepare step: a disc outside the library"
ps_mods disc
cp "$(ps_image)" "$PS/disc/game.bin"; sed "0,/^FILE \".*\"/s//FILE \"game.bin\"/" "$DISC" > "$PS/disc/game.cue"
keep_disc="$PG_DISC"; PG_DISC="$PS/disc/game.cue"
ps_boot; ps_want "first boot" runs=1 disc_hashes=1
sum="$(sha256sum "$PS/disc/game.bin" | cut -d' ' -f1)"
ps_says "disc_info gives the image's hash" "sha256=$sum"
ps_boot; ps_want "the hash is kept" runs=0 hits=1 disc_hashes=0
touch "$PS/disc/game.bin"
ps_boot; ps_want "a new modification time hashes again" runs=0 hits=1 disc_hashes=1
printf 'X' | dd of="$PS/disc/game.bin" bs=1 seek=$(($(stat -c %s "$PS/disc/game.bin") - 1000)) conv=notrunc 2> /dev/null
ps_boot; ps_want "one changed byte near the end" runs=1 records=1 disc_hashes=1
PG_DISC="$keep_disc"
rm -f "${PS:?}/disc/game.bin"

say "prepare step: rebuild, repair and verify"
ps_mods repair
ps_boot
ps_boot OPENPETE_MODS_PREPARE_REBUILD=other,prepare-probe
ps_want "a rebuild" runs=1 records=1
ps_says "its result is a new one and is used" 'prepared files: .*-2/files'
ps_boot; ps_want "the boot after it" runs=0 hits=1
ps_says "it uses the rebuilt one" 'prepared files: .*-2/files'
gen="$(ps_store)/$(ps_gens | tail -1)/files"
rm -f "${gen:?}/info.txt"
ps_boot; ps_want "a missing file is repaired" runs=1 records=1
gen="$(ps_store)/$(ps_gens | tail -1)/files"
printf 'Z' | dd of="$gen/big/fold.bin" bs=1 seek=100 conv=notrunc 2> /dev/null
ps_boot; ps_want "a changed byte is kept without verify" runs=0 hits=1
sed -i 's/^\[prepare\]/[prepare]\nverify = true/' "$PSP/mod.toml"
ps_boot; ps_want "and repaired with it" runs=1 records=1

say "prepare step: a result in use by a second process"
ps_mods clean
ps_boot
mkdir -p "$PS/clean/hold"
old="$(ps_gens)"
( PSL="$PSL.2"; ps_boot "PREPARE_PROBE_HOLD=entry:$PS/clean/hold" ) & job=$!
if ps_wait "$PS/clean/hold/entry-started-*"; then
    ps_boot OPENPETE_MODS_PREPARE_REBUILD=prepare-probe
    ps_boot
    if [ -s "$(ps_store)/$old/files/info.txt" ] && [ "$(ps_gens | wc -l)" = 2 ]; then ok "a clean leaves it while the process runs"
    else bad "results beside the running process: $(ps_gens | tr '\n' ' ')"; fi
    touch "$PS/clean/hold/go"; wait "$job"
    ps_boot
    if [ ! -e "$(ps_store)/$old" ] && [ "$(ps_gens | wc -l)" = 1 ]; then ok "a clean after it has ended deletes it"
    else bad "results after it ended: $(ps_gens | tr '\n' ' ')"; fi
else
    bad "the second process never entered"; touch "$PS/clean/hold/go"; wait "$job"
fi

say "prepare step: failures"
ps_mods failed
mkdir -p "$PSM/needs-probe"
printf '[mod]\nid = "needs-probe"\nversion = "1"\ndeps = ["prepare-probe"]\n' > "$PSM/needs-probe/mod.toml"
printf 'prepare-probe\nneeds-probe\n' > "$PSM/enabled.txt"
printf '[gen]\nmode = "fail"\n' > "$PSP/config.toml"
ps_keep
ps_boot; rc=$?
if [ "$rc" -eq 0 ]; then ok "the game starts without the mod"; else bad "a failed step: exit $rc"; fi
ps_want "a step that fails" runs=1 records=0
ps_says "the mod's first reason is shown" 'prepare-probe: stays off: its files could not be prepared: the probe was told to fail$'
ps_says "the mod that needs it stays off and names it" 'needs-probe: stays off: it needs prepare-probe, which stays off: its files could not be prepared: the probe'
ps_silent "neither enters" 'probe: entered|loaded needs-probe v1 \(declarative\)$'
ps_boot; ps_want "the failure is remembered" runs=0 hits=0
ps_says "with its reason" 'stays off: .*the probe was told to fail$'
ps_kept "a failure"
sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
ps_boot
ps_says "required = false enters without a directory" 'probe: entered, dir NULL, info none'
ps_silent "and its dependent with it" 'needs-probe: stays off'
rm -f "${PSP:?}/config.toml"
ps_boot; ps_want "a good setting runs again" runs=1 records=1
ps_says "a dependency is prepared before its dependent enters" 'probe: entered, dir /'
# A store that cannot be written: the run fails and is tried again. Root writes past the mode unless it drops that right.
printf '#!/bin/sh\n[ "$(id -u)" != 0 ] || exec setpriv --inh-caps=-all --bounding-set=-all "%s" "$@"\nexec "%s" "$@"\n' "$BIN" "$BIN" > "$PS/no-caps.sh"
chmod +x "$PS/no-caps.sh"
printf '[gen]\nscale = 9\n' > "$PSP/config.toml"
chmod a-w "$(ps_store)"
( PG_BIN="$PS/no-caps.sh"; ps_boot ); ps_want "a store that refuses writes" records=0
chmod u+w "$(ps_store)"
ps_boot; ps_want "is tried again" runs=1 records=1
# A write that fails while the store itself still takes a failure's record.
printf '[gen]\nscale = 10\n' > "$PSP/config.toml"
mkdir -p "$PS/failed/hold"
( PG_BIN="$PS/no-caps.sh"; ps_boot "PREPARE_PROBE_HOLD=step:$PS/failed/hold" ) & job=$!
if ps_wait "$PS/failed/hold/step-started-*"; then
    part="$(ps_store)/$(for g in $(ps_gens); do [ -e "$(ps_store)/$g/record" ] || echo "$g"; done | head -1)/files"
    chmod a-w "$part"
    touch "$PS/failed/hold/go"; wait "$job"
    chmod u+w "$part"
    ps_want "one write that fails" runs=1 records=0
    ps_silent "gives the mod no directory" 'probe: entered, dir /'
    ps_boot; ps_want "and is not remembered" runs=1 records=1
else
    bad "a failing write: the step never started"; touch "$PS/failed/hold/go"; wait "$job"
fi

say "prepare step: a setting that changes between the step and the entry"
ps_mods meddle
mkdir -p "$PSM/meddler/src"
printf '[mod]\nid = "meddler"\nversion = "1"\napi = 14\n' > "$PSM/meddler/mod.toml"
cat > "$PSM/meddler/src/main.c" <<MEDDLE
#include "openpete_mod_api.h"
#include <stdio.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    FILE* f = fopen("$PSP/config.toml", "w");
    if (!f) return 1;
    fputs("[gen]\\nscale = 3\\n", f);
    fclose(f);
    api->log(self, 2, "meddler: wrote");
    return 0;
}
MEDDLE
printf 'meddler\nprepare-probe\n' > "$PSM/enabled.txt"
ps_boot
ps_says "the change was made before the entry" 'meddler: wrote'
ps_says "the mod does not enter with files of other settings" 'prepare-probe: stays off: its files or settings changed while it was loaded'
ps_silent "no entry" 'probe: entered'
sed -i '/meddler/d' "$PSM/enabled.txt"
ps_boot; ps_want "the next start prepares" runs=1 records=1
ps_says "and enters" 'probe: entered, dir .* scale=3'

say "prepare step: a mod reloaded in the session"
ps_mods reload
ps_boot; ps_want "the start" runs=1 records=1
# ps_entries <label> <n>: how often the mod entered in the last boot.
ps_entries() {
    local n; n="$(grep -c 'probe: entered' "$PSL")"
    if [ "$n" = "$2" ]; then ok "$1: entered $n times"; else bad "$1: entered $n times, want $2"; fi
}
PS_FRAMES=200 ps_boot OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=4
ps_want "an unlisted setting applied" runs=0 hits=1
ps_entries "it reloads with the same files" 2
ps_silent "and is not refused" 'keeping the running mod'
PS_FRAMES=200 ps_boot OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=3
ps_want "a listed setting applied" runs=0 hits=1
ps_entries "the running mod stays" 1
ps_says "and the line names the next start" 'prepare-probe: the change needs its files prepared again, which the next start does - keeping the running mod'
ps_boot; ps_want "the next start" runs=1 records=1
ps_says "makes the files of the new setting" 'probe: entered, dir .* scale=3'
printf '[gen]\nscale = 1\n' > "$PSP/config.toml"
ps_boot
PS_FRAMES=200 ps_boot OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=3
ps_entries "a setting whose files exist" 2
ps_says "enters with them" 'probe: entered, dir .* scale=3'
ps_says "the old object keeps the directory it was given" 'probe: at the end the directory is the same'
ps_silent "until its shutdown hook has run" 'probe: at the end the directory has changed'
rm -f "${PSP:?}/config.toml"
printf '[gen]\nfail = 1\n' > "$PSP/config.toml"
ps_boot
rm -f "${PSP:?}/config.toml"
PS_FRAMES=200 ps_boot OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1
ps_entries "a setting whose files could not be made" 1
ps_says "says that, and why" 'prepare-probe: the files of the change could not be prepared: the probe was told to fail - keeping the running mod'
sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
PS_FRAMES=200 ps_boot OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=5
ps_entries "required = false after a failed step: any setting is applied" 2
ps_says "without files" 'probe: entered, dir NULL'
cp "$MODS_SRC/prepare-probe/mod.toml" "$PSP/mod.toml"
rm -f "${PSP:?}/config.toml"
rm -f "${PSL:?}"
PS_FRAMES=3000 ps_boot OPENPETE_MOD_HOT_RELOAD=1 & job=$!
for ((i = 0; i < 600; i++)); do grep -q 'probe: entered' "$PSL" 2> /dev/null && break; sleep 0.1; done
sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
wait "$job"
ps_entries "an edited source leaves the running mod" 1
if [ "$(grep -c 'keeping the running mod' "$PSL")" = 1 ]; then ok "the poll tries it once"
else bad "the poll tried it $(grep -c 'keeping the running mod' "$PSL") times"; fi

say "prepare step: a mod without a step, reloaded"
ps_mods plain
mkdir -p "$PSM/plain/src"
printf '[mod]\nid = "plain"\nversion = "1"\napi = 12\nsim_neutral = true\n' > "$PSM/plain/mod.toml"
cat > "$PSM/plain/src/main.c" <<'PLAIN'
#include "openpete_mod_api.h"
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, 2, "plain: entered");
    return 0;
}
PLAIN
echo plain > "$PSM/enabled.txt"
PS_FRAMES=900 ps_boot OPENPETE_MODS_CFG_APPLY=5:plain:x.y=1
n="$(grep -c 'plain: entered' "$PSL")"
if [ "$n" = 2 ]; then ok "it enters again"; else bad "a mod without a step entered $n times, want 2"; fi
n="$(sed '1,/plain: entered/d' "$PSL" | grep -c 'sim_neutral is obsolete')"
if [ "$n" = 1 ]; then ok "a warning about its manifest comes once"; else bad "a warning about the manifest comes $n times in one reload"; fi

say "prepare step: files the engine finds by itself"
# ps_found: a boot of 6000 yields, in which Spyro charges, with a line for each file at its first use. The title draws the
# replaced texture a few times only, and not before it is decoded beside the game: a run that never drew it is made again.
ps_found() {
    local try cfg; cfg="$(cat "$PSP/config.toml")"
    PS_ARGS=(--renderer vk --screenshot-on-frame 5900 --screenshot-output "$PS/found-{n}.png")
    for try in 1 2 3; do
        rm -f "${PS:?}/served.tsv"
        printf '%s\n' "$cfg" > "$PSP/config.toml"   # an Apply of the run before has changed it
        PS_FRAMES=6000 ps_boot OPENPETE_SFXPACK_LOG=1 "OPENPETE_TEXPACK_SERVED_CENSUS=$PS/served.tsv" "$@"
        grep -q '^title_ui' "$PS/served.tsv" 2> /dev/null && break
        say "run $try drew no replaced title texture"
    done
    PS_ARGS=()
}
# ps_from <label> <directory> <image side>: the last boot took every kind of file from there.
ps_from() {
    local label="$1" dir="$2" side="$3" got
    got="$(cut -f1,5 "$PS/served.tsv" 2> /dev/null | grep '^title_ui' | cut -f2 | sort -u)"
    if [ "$got" = "$dir/textures" ]; then ok "$label: the game's texture"; else bad "$label: the game's texture is drawn from '${got:-nothing}'"; fi
    got="$(sed -n 's/.*texture: id 0x0f21 \([0-9x]*\) .*/\1/p' "$PSL" | tail -1)"
    if [ "$got" = "${side}x$side" ]; then ok "$label: a texture of its own"; else bad "$label: its own texture is ${got:-absent}, want ${side}x$side"; fi
    ps_says "$label: the game's sound" "sfxpack: $dir/sfx/spyroCharge.wav replaces [0-9a-f]{16}\$"
    ps_says "$label: the sound the entry plays" "sfx_play: $dir/sfx/own/probe.wav loaded\$"
    ps_says "$label: a track" "wav override selected: track 20 -> $dir/music/track_20.wav\$"
}
# ps_put <directory> <image side>: the author's files of the same paths.
ps_put() {
    mkdir -p "$1/textures/own" "$1/sfx/own" "$1/music"
    python3 - "$1" "$2" <<'PY'
import struct, sys, wave, zlib
root, side = sys.argv[1], int(sys.argv[2])
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', side, side, 8, 6, 0, 0, 0)) +
       chunk(b'IDAT', zlib.compress((b'\0' + b'\xff\0\0\xff' * side) * side)) + chunk(b'IEND', b''))
for name in ('textures/own/0f21.png', 'textures/title_ui.png'):
    open(f'{root}/{name}', 'wb').write(png)
for name in ('sfx/spyroCharge.wav', 'sfx/own/probe.wav', 'music/track_20.wav'):
    w = wave.open(f'{root}/{name}', 'wb'); w.setparams((1, 2, 22050, 0, 'NONE', None)); w.writeframes(b'\0\x10' * 2000); w.close()
PY
}
# ps_stamp <file>: whether the shader the entry registered was built from a file of that path.
ps_stamp() { grep -qh "^[0-9a-f]\{64\} $1\$" "$PSP/.build/shaders/"*.hash; }
ps_mods found
printf '[gen]\nassets = 1\n' > "$PSP/config.toml"
printf '\n[[material]]\nfrag    = "shaders/probe.frag"\nchannel = "moby"\n' >> "$PSP/mod.toml"
cp -r "$MODS_SRC/mat-chain-b" "$PSM/"
rm -rf "${PSM:?}/mat-chain-b/.build"
echo mat-chain-b >> "$PSM/enabled.txt"
ps_boot; ps_want "the step makes them" runs=1 records=1
ps_found
made="$(sed -n 's/.*prepare-probe: prepared files: //p' "$PSL")"
ps_from "made" "$made/assets" 4
ps_says "made: the shader the entry registers" 'probe: shader yes$'
ps_says "made: the level the demo plays" "wad overlay: level 11 data served from prepare-probe \($made/assets/wad/level11.data.bin\)\$"
ps_says "and the game runs on with it" 'openpete-exit: reason=frame-limit'
if ps_stamp "$made/shaders/probe_part.glsl"; then ok "made: the shader's include"; else bad "made: no build names the made include"; fi
ps_says "the made material can be composed" 'prepare-probe: shader shaders/probe.frag \[stock\]: composition ok$'
ps_says "and is, with another mod's" 'combined module [0-9]+ built: 2 scene member shader'
ps_silent "no file is reported as overridden" 'in place of the generated'
# A bundle of a boot with the result: the mod's manifest and its key, and no file of the store.
rm -rf "${PSR:?}/data/openpete/bugreports"
PS_FRAMES=230 ps_boot OPENPETE_BUGREPORT_AT=200 OPENPETE_BUGREPORT_NOTE=0
key="$(basename "$(dirname "$made")")"
got="$(python3 - "$(compgen -G "$PSR/data/openpete/bugreports/bug-*.zip" | head -1)" "$made" "${key%%-*}" <<'PY' 2>&1
import hashlib, os, re, sys, zipfile
z, made, key = zipfile.ZipFile(sys.argv[1]), sys.argv[2], sys.argv[3]
assert 'mods/prepare-probe/mod.toml' in z.namelist(), 'no manifest'
line = next(l for l in z.read('mods.txt').decode().splitlines() if re.search(r'\bprepare-probe\b', l))
assert re.search(rf' prepared={key}[0-9a-f]{{48}} files=[0-9a-f]{{64}} overridden=0$', line), f'the list says: {line}'
store = {hashlib.sha256(open(os.path.join(d, f), 'rb').read()).digest(): f for d, _, fs in os.walk(os.path.dirname(made)) for f in fs}
held = [n for n in z.namelist() if hashlib.sha256(z.read(n)).digest() in store]
assert len(store) >= 8 and not held, f'of the store: {held}'
print('ok')
PY
)"
if [ "$got" = ok ]; then ok "a bug report names the result and holds none of its files"; else bad "bug report: $(tail -1 <<< "$got")"; fi
# The author's files outrank the made ones, first in the flat form, then in the game's.
ps_put "$PSP/assets" 8
mkdir -p "$PSP/shaders"
echo 'vec3 probe_part(vec3 c) { return c.bgr; }' > "$PSP/shaders/probe_part.glsl"
ps_found; ps_want "with files of the author" runs=0 hits=1
ps_from "flat" "$PSP/assets" 8
if ps_stamp "<mod>/shaders/probe_part.glsl"; then ok "flat: the include"; else bad "flat: no build names the author's include"; fi
for f in textures/own/0f21.png textures/title_ui.png sfx/spyroCharge.wav sfx/own/probe.wav music/track_20.wav; do
    ps_says "a line names $f" "prepare-probe: assets/$f in the mod's folder is used in place of the generated assets/$f; delete it to use the generated one\$"
done
ps_says "and the include" "shaders/probe_part.glsl in the mod's folder is used in place of the generated"
if [ "$(grep -c 'in place of the generated' "$PSL")" = 6 ]; then ok "and no other file"; else bad "$(grep -c 'in place of the generated' "$PSL") files reported, want 6"; fi
ps_put "$PSP/assets/spyro-1" 16
cp "$made/shaders/probe.frag" "$PSP/shaders/"
ps_found
ps_from "per game" "$PSP/assets/spyro-1" 16
ps_says "per game: a line names the file that serves" "prepare-probe: assets/spyro-1/sfx/spyroCharge.wav in the mod's folder is used in place of the generated assets/sfx/spyroCharge.wav"
if ps_stamp "<mod>/shaders/probe_part.glsl"; then ok "per game: the shader"; else bad "per game: no build of the author's shader"; fi
# A shipped track list that names a made file.
rm -rf "${PSP:?}/assets" "${PSP:?}/shaders"
mkdir -p "$PSP/assets/music"; echo '20 named.wav' > "$PSP/assets/music/manifest.txt"
PS_FRAMES=300 ps_boot
ps_says "a track the mod's list names is the made file" "wav override selected: track 20 -> $made/assets/music/named.wav\$"
rm -rf "${PSP:?}/assets"
# Reloads that come to another result: what only the old one had is served no more, also when the entry of the reload that
# chose the new one failed.
printf '[gen]\nassets = 2\n' > "$PSP/config.toml"; ps_boot; ps_want "a second result" runs=1 records=1
next="$(sed -n 's/.*prepare-probe: prepared files: //p' "$PSL")"
printf '[gen]\nassets = 1\n' > "$PSP/config.toml"
ps_found OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.refuse=1,40:prepare-probe:gen.assets=2,60:prepare-probe:gen.refuse=0
if [ "$(grep -c 'prepare-probe: reload entry failed' "$PSL")" = 2 ]; then ok "two reloads fail at the entry"
else bad "$(grep -c 'prepare-probe: reload entry failed' "$PSL") reloads failed at the entry, want 2"; fi
ps_says "the third goes live" 'hot reload: prepare-probe live'
ps_says "the reload takes it" "asset root registered: $next/assets \(prepare-probe\)"
if [ "$(cut -f1,5 "$PS/served.tsv" | grep '^title_ui' | cut -f2 | sort -u | tail -1)" ] &&
   ! cut -f1,5 "$PS/served.tsv" | grep -q "^title_ui.*$made/"; then ok "the texture comes from the new one"
else bad "textures of the last boot: $(cut -f1,5 "$PS/served.tsv" | sort -u | tr '\n\t' '; ')"; fi
ps_silent "a sound only the old one had is not served" 'spyroCharge.wav replaces'

say "prepare step: savestates and the files of a result"
ps_mods state
sed -i 's/^sim_mutative = false/sim_mutative = true/' "$PSP/mod.toml"
printf '[gen]\nassets = 3\n' > "$PSP/config.toml"
mkdir -p "$PSP/assets/wad" "$PSP/assets/music"
echo x > "$PSP/assets/wad/level11.data.bin"; echo '# no tracks' > "$PSP/assets/music/manifest.txt"
PS_FRAMES=900 ps_boot; ps_want "the result" runs=1 records=1
ps_says "the mod's own track list stands alone" 'wav override selected: track 20 -> .*/assets/music/track_20.wav$'
PS_ARGS=(--state-save-on-frame 700 --state-save-output "$PSR/made.state"); PS_FRAMES=760 ps_boot
[ -s "$PSR/made.state" ] || bad "no state was written"
PS_ARGS=(--state-load-on-frame 700 --state-load-input "$PSR/made.state")
sed -i 's/^version = 1 *$/version = 2/' "$PSP/mod.toml"
PS_FRAMES=900 ps_boot; ps_want "other inputs" runs=1 records=1
ps_says "with the same files the state loads" 'savestate: loaded'
ps_silent "and is not refused" 'MODSET MISMATCH'
rm "${PSP:?}/assets/wad/level11.data.bin"
PS_FRAMES=900 ps_boot; ps_want "a level file of the mod's folder removed" runs=0 hits=1
ps_says "the made one takes its place, and the state is refused" 'MODSET MISMATCH \(generated files differ\).*load refused'
ps_silent "and not loaded" 'savestate: loaded'
echo x > "$PSP/assets/wad/level11.data.bin"
printf '[gen]\nassets = 3\nscale = 5\n' > "$PSP/config.toml"
PS_FRAMES=900 ps_boot; ps_want "a setting that changes a file" runs=1 records=1
ps_says "the state is refused, and why" 'MODSET MISMATCH \(generated files differ\).*load refused'
ps_silent "nothing is loaded" 'savestate: loaded'
PS_ARGS=()

say "prepare step: a library of the mod"
ps_mods library
mkdir -p "$PSM/borrower/src" "$PSM/borrower/lib"
printf 'int answer(void) { return 41 + 1; }\n' > "$PS/library/answer.c"
"${CC:-cc}" -shared -fPIC -o "$PSM/borrower/lib/libanswer.so" "$PS/library/answer.c" || bad "the library was not built"
printf '[mod]\nid = "borrower"\nversion = "1"\napi = 14\n[prepare]\nfiles = ["src/**", "lib/*"]\n' > "$PSM/borrower/mod.toml"
cat > "$PSM/borrower/src/main.c" <<'BORROW'
#include "openpete_mod_api.h"
#include "openpete_mod_prepare.h"
#include <dlfcn.h>
#include <stdio.h>
int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    char path[4096], text[16];
    snprintf(path, sizeof path, "%s/lib/libanswer.so", api->mod_dir(self));
    void* lib = dlopen(path, RTLD_NOW);
    int (*answer)(void) = lib ? (int (*)(void))dlsym(lib, "answer") : NULL;
    if (!answer) {
        api->fail(self, "no library at %s", path);
        return OPENPETE_MOD_PREPARE_FAILED;
    }
    const int n = snprintf(text, sizeof text, "%d", answer());
    dlclose(lib);
    return api->output_write(self, "answer.txt", text, (uint64_t)n);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    char path[4096], text[16] = "";
    snprintf(path, sizeof path, "%s/answer.txt", api->prepared_dir(self));
    FILE* f = fopen(path, "r");
    if (f) {
        (void)!fgets(text, sizeof text, f);
        fclose(f);
    }
    api->log(self, 2, "borrower: the library said %s", text);
    return 0;
}
BORROW
echo borrower > "$PSM/enabled.txt"
ps_boot; ps_want "a step that loads a library through mod_dir" runs=1 records=1
ps_says "and calls it" 'borrower: the library said 42$'

say "prepare step: a manifest and an object that disagree"
ps_mods halves
sed -i '/^\[prepare\]/,$d' "$PSP/mod.toml"
ps_boot; ps_says "an export without a block" 'exports openpete_mod_prepare, but its manifest has no \[prepare\] block'
ps_silent "is not entered" 'probe: entered'
cp "$MODS_SRC/prepare-probe/mod.toml" "$PSP/mod.toml"
sed -i 's/^int openpete_mod_prepare(/int other_name(/' "$PSP/src/gen.c"
ps_boot; ps_says "a block without an export" 'has a \[prepare\] block, but the mod exports no openpete_mod_prepare'
ps_silent "is not entered either" 'probe: entered'
printf '\n[prepare]\ndiscs = ["spyro-3"]\n' > "$PSP/tail"
sed '/^\[prepare\]/,$d' "$MODS_SRC/prepare-probe/mod.toml" | cat - "$PSP/tail" > "$PSP/mod.toml"
ps_boot; ps_says "a disc the manifest does not list among its games" 'discs names "spyro-3", which is neither'

cp "$MODS_SRC/prepare-probe/mod.toml" "$PSP/mod.toml"
sed -i 's/^api .*/api     = 13/' "$PSP/mod.toml"
ps_boot; ps_says "an api without prepare steps" 'a \[prepare\] block needs api = 14 or higher'
sed 's/^\[prepare\]/[[prepare]]/' "$MODS_SRC/prepare-probe/mod.toml" > "$PSP/mod.toml"
ps_boot; ps_says "an array of blocks" 'prepare is one table, written \[prepare\]'
ps_mods misspelt
sed 's/^config /confg  /' "$MODS_SRC/prepare-probe/mod.toml" > "$PSP/mod.toml"
ps_boot; ps_says "a key that does not exist" 'mod\.toml: \[prepare\] has no key "confg" - disabled$'
ps_silent "disables the mod" 'probe: entered|probe: step runs'
ps_mods uncovered
sed -i 's|^files .*|files = ["data/*.txt"]|' "$PSP/mod.toml"
ps_boot; ps_says "sources that no pattern covers" '`files` in \[prepare\] names no pattern for 3 compiled source\(s\) \(src/assets.c, src/gen.c, src/main.c\)'
ps_want "is a warning" runs=1 records=1

say "prepare step: the launcher"
if ! op_xvfb_set 1024x768; then
    echo "[modtest] prepare_step launcher legs: SKIP ($OP_XVFB_WHY)"
    bad "the launcher legs did not run"
else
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
for m in wait hang; do
    ps_mods "skip-$m"
    printf '[gen]\nmode = "%s"\n' "$m" > "$PSP/config.toml"
    cp -r "$PSM/prepare-probe" "$PSM/second-probe"
    sed -i 's/^id .*/id      = "second-probe"/' "$PSM/second-probe/mod.toml"
    rm -f "${PSM:?}/second-probe/config.toml"
    printf 'prepare-probe\nsecond-probe\n' > "$PSM/enabled.txt"
    ps_keep
    PS_FRAMES=150 ps_window skip --devui-open 1
    if [ "$PSRC" -eq 0 ]; then ok "skip, mode $m: the boot goes on and exits 0"; else bad "skip, mode $m: exit $PSRC"; fi
    ps_says "skip, mode $m: the reason stands on the row" 'prepare-probe: stays off: its files could not be prepared: cancelled'
    ps_says "skip, mode $m: the Mods tab draws the reason" 'row census: mod prepare-probe held: its files could not be prepared: cancelled'
    if [ "$m" = wait ]; then
        ps_want "skip, mode wait" runs=2 records=1 abandoned=0 active_max=1
        ps_says "the other mod is prepared and enters" 'mod:second-probe.*probe: entered, dir /'
    else
        ps_want "skip, mode hang" runs=1 records=0 abandoned=1 active_max=1
        ps_says "the process ends beside the step that still runs" "did not stop: the process ends without waiting for it"
        ps_says "the other mod waits for the one that does not stop" 'second-probe: stays off: its files wait for prepare-probe'
    fi
    ps_window quit
    if [ "$PSRC" -eq 0 ]; then ok "quit, mode $m: exit 0"; else bad "quit, mode $m: exit $PSRC"; fi
    ms="$(sed -n 's/.*the launcher closed \([0-9]*\)\..* ms after the quit.*/\1/p' "$PSL" | tail -1)"
    if [ -n "$ms" ] && [ "$ms" -le 3500 ]; then ok "quit, mode $m: closed $ms ms after the quit"
    else bad "quit, mode $m: closed ${ms:-never} ms after the quit"; fi
    ps_silent "quit, mode $m: no game starts" 'probe: entered'
    for how in close sigterm; do
        ps_window "$how"
        ps_silent "$how, mode $m: no game starts" 'probe: entered'
        ps_silent "$how, mode $m: no exit handler runs without its role" 'thread-roles\] assert failed'
        if [ -z "$(find "$(ps_store)" -name unfinished)" ]; then ok "$how, mode $m: no mark is left"; else bad "$how, mode $m: a mark is left"; fi
        ps_window quit
        ps_says "$how, mode $m: the next start runs the step again" 'prepare: run started'
    done
    ps_kept "skip and quit, mode $m"
done
# A step that makes a call after it was given up, and one whose exit handler does not return.
ps_mods "skip-late"
ps_mode late
PS_FRAMES=600 ps_window skip
if [ "$PSRC" -eq 0 ]; then ok "a call after the skip: exit 0"; else bad "a call after the skip: exit $PSRC"; fi
ps_says "the step makes it" 'probe: a call after the end of the wait'
ps_silent "and it does not return" 'probe: that call came back'
ps_says "the process ends beside it" "did not stop: the process ends without waiting for it"
ps_mods "skip-exit"
ps_mode exithang
ps_window skip
if [ "$PSRC" -eq 0 ]; then ok "an exit handler that hangs: exit 0"; else bad "an exit handler that hangs: exit $PSRC"; fi
ps_mode hang
ps_window skip --bk2 "$PSR/none.bk2"
if [ "$PSRC" -gt 0 ] && [ "$PSRC" -lt 100 ]; then ok "a session that fails beside such a step keeps its status, $PSRC"
else bad "a session that fails beside such a step: exit $PSRC"; fi
ps_says "with the step still there" "did not stop: the process ends without waiting for it"
ps_mods "skip-by"
printf '[gen]\nmode = "wait"\n' > "$PSP/config.toml"
for m in click west; do
    ps_window "$m"
    if [ "$PSRC" -eq 0 ]; then ok "skip by $m: the boot goes on and exits 0"; else bad "skip by $m: exit $PSRC"; fi
    ps_says "skip by $m: it is taken" "progress view: skip taken by $([ "$m" = click ] && echo 'a click' || echo West)"
    ps_want "skip by $m" runs=1 records=0 abandoned=0
    ps_says "skip by $m: the mod stays off" 'prepare-probe: stays off: its files could not be prepared: cancelled'
done
ps_says "the screen with the offer was drawn" 'screen skip: [1-9][0-9]* of [0-9]+ pixels drawn'
# A mod off at boot is loaded only in a run with a window.
ps_mods late
mkdir -p "$PSM/needs-probe"
printf '[mod]\nid = "needs-probe"\nversion = "1"\ndeps = ["prepare-probe"]\n' > "$PSM/needs-probe/mod.toml"
mkdir -p "$PSM/bystander"
printf '[mod]\nid = "bystander"\nversion = "1"\n' > "$PSM/bystander/mod.toml"
echo bystander > "$PSM/enabled.txt"
OPENPETE_MODS_TOGGLE=20:prepare-probe:1,40:needs-probe:1 PS_FRAMES=200 ps_window none
ps_want "enabled without a result" runs=0 hits=0
ps_says "it stays off and names the list it is not in" "prepare-probe: stays off: its files are prepared when the game starts; add it to $PSM/enabled.txt and restart the game\$"
ps_silent "it does not enter, also through the mod that needs it" 'probe: entered'
echo prepare-probe > "$PSM/enabled.txt"
printf '[gen]\nassets = 2\n' > "$PSP/config.toml"
printf '\n[[material]]\nfrag    = "shaders/probe.frag"\nchannel = "moby"\n' >> "$PSP/mod.toml"
ps_boot; ps_want "the start with the mod on" runs=1 records=1
echo bystander > "$PSM/enabled.txt"
rm -r "${PSP:?}/.build/shaders"
OPENPETE_MODS_TOGGLE=20:needs-probe:1 PS_FRAMES=600 ps_window none
ps_want "enabled with a result, through the mod that needs it" runs=0
ps_says "it enters with its files" 'probe: entered, dir /.* note=note-1'
ps_says "and its shader" 'probe: shader yes$'
ps_says "which the worker compiled" 'glslang runs after the first tick: 0 on the sim thread, [1-9][0-9]* on the prepare worker'
# The user of a library is refused: the library enters as it does without a prepare step anywhere.
mkdir -p "$PSM/orphan"
printf '[mod]\nid = "orphan"\nversion = "1"\ndeps = ["prepare-probe", "not-there"]\n' > "$PSM/orphan/mod.toml"
echo orphan > "$PSM/enabled.txt"
PS_FRAMES=30 ps_window none
ps_says "a mod whose library is missing is refused" '"orphan" requires "not-there"'
ps_says "its other library enters" 'probe: entered, dir /'
rm -r "${PSM:?}/orphan"
# The settings the entry reads are those of the files, also when config.toml changed since the start.
# The step has made level data, which the game reads: the enable does not wait for a compile beside the game.
printf '[gen]\nscale = 3\nassets = 1\n' > "$PSP/config.toml"
echo prepare-probe > "$PSM/enabled.txt"; ps_boot; echo bystander > "$PSM/enabled.txt"
rm -f "${PSP:?}/config.toml"
rm -f "${PSL:?}"
( until grep -q 'loaded prepare-probe .*entry deferred' "$PSL" 2> /dev/null; do sleep 0.1; done
  printf '[gen]\nscale = 3\nassets = 1\n' > "$PSP/config.toml" ) & watch2=$!
OPENPETE_MODS_TOGGLE=300:prepare-probe:1 PS_FRAMES=900 ps_window none
kill "$watch2" 2> /dev/null
ps_says "a setting edited while the mod was off: its files" 'probe: entered, dir .* scale=3 '
ps_says "and the same setting at entry" 'probe: scale at entry 3'
ps_says "with a shader" 'probe: shader yes$'
ps_silent "it enters on the tick of the enable" 'waits for its shader compile'
sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
printf '[gen]\nfail = 1\n' > "$PSP/config.toml"
echo prepare-probe > "$PSM/enabled.txt"; ps_boot; echo bystander > "$PSM/enabled.txt"
OPENPETE_MODS_TOGGLE=20:prepare-probe:1 PS_FRAMES=200 ps_window none
ps_says "required = false after a failed step: enabled in the session" 'probe: entered, dir NULL'
echo prepare-probe > "$PSM/enabled.txt"; ps_boot   # the failure again, which the enable has forgotten
PS_FRAMES=150 ps_window none --devui-open 1
ps_says "the Mods tab says why it runs without files" \
    'row census: mod prepare-probe: Runs without its prepared files: the probe was told to fail'
fi
fi
