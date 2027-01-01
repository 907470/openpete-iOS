# mods_prepare_session_rungs.sh - section prepare_session of check_mods.sh, sourced by it:
# a mod's prepare step beside a running game, on copies of the fixture mods/prepare-probe.
#
# Every game: an enable and an Apply that land on their own tick with nothing
# stored. Spyro 1 also: the player's enable, its Cancel, a step that does not
# stop, the end of the game during a step, the Mods tab's Apply with settings
# that change, go back or cannot be prepared, Rebuild, edits of the sources,
# and files that are written all the time.
# Its parts (enable, apply, waits, files, edits, optional, menu, kept) share nothing and may run side by side.
#
# Windowed on a private display, as a player's session is: a mod that is off
# at the start is loaded there only, and ticks take their real time, so a step
# that stopped them would show.

# shellcheck source=tests/harness/mods_prepare_lib.sh
source tests/harness/mods_prepare_lib.sh

if ! op_xvfb_set 1024x768; then
    echo "[modtest] prepare_session: SKIP ($OP_XVFB_WHY)"
    bad "the session legs did not run"
else

# pss_mods <name>: a leg whose fixture is off at the start. A bystander is on, since a start without a mod loads none.
pss_mods() {
    ps_mods "$1"
    PS_HOLD="$PS/$1/hold"
    mkdir -p "$PS_HOLD" "$PSM/bystander"
    printf '[mod]\nid = "bystander"\nversion = "1"\n' > "$PSM/bystander/mod.toml"
    echo bystander > "$PSM/enabled.txt"
}
# pss_disc: hash the disc before the leg, with files made for another setting, so that a step runs soon after a click.
pss_disc() {
    echo prepare-probe > "$PSM/enabled.txt"
    printf '[gen]\nscale = 77\n' > "$PSP/config.toml"
    ps_boot
    rm -f "${PSP:?}/config.toml"
    echo bystander > "$PSM/enabled.txt"
}
# pss_on <name>: a leg whose fixture is on, with its files made and a config.toml whose bytes an edit of a value would keep.
pss_on() {
    pss_mods "$1"
    echo prepare-probe > "$PSM/enabled.txt"
    printf '# the player'"'"'s own\n[gen]\nscale   = 1   # first\nother=7\n' > "$PSP/config.toml"
    PSC="$(sha256sum < "$PSP/config.toml")"
    ps_boot; ps_want "$1: the start" runs=1 records=1
}
# pss_run <VBLs> [flags...]: a session of that length; the schedules come in from the environment.
pss_run() { local n="$1"; shift; PS_FRAMES="$n" ps_window none "$@"; }
# pss_tick <regex with one group>: the first tick a line of the log names, or nothing.
pss_tick() { sed -nE "s/.*$1.*/\1/p" "$PSL" | head -1; }
# pss_at <label> <regex with one group> <tick>.
pss_at() { local t; t="$(pss_tick "$2")"; if [ "$t" = "$3" ]; then ok "$1: tick $t"; else bad "$1: tick ${t:-none}, want $3"; fi; }
# pss_go <seconds>: let the held step go on that long after it began.
pss_go() { ( ps_wait "$PS_HOLD/step-started-*"; sleep "$1"; touch "$PS_HOLD/go" ) & }
# ps_line <regex> <n>: wait up to 60 s until the log has n lines that match.
ps_line() { local i; for ((i = 0; i < 1200; i++)); do [ "$(grep -cE "$1" "$PSL" 2> /dev/null || true)" -ge "$2" ] 2> /dev/null && return 0; sleep 0.05; done; return 1; }
# pss_ran: wait up to 60 s until the log shows that a run of the fixture's step is over.
pss_ran() {
    local i
    for ((i = 0; i < 1200; i++)); do
        awk '/prepare: run started/ { on = 1 } on && /prepare-probe: prepare finished/ { found = 1 } END { exit !found }' "$PSL" 2> /dev/null && return 0
        sleep 0.05
    done
    return 1
}
# pss_ms: milliseconds of a clock that nobody sets.
pss_ms() { local up; read -r up _ < /proc/uptime; echo $((${up/./} * 10)); }
# pss_same <label>: config.toml has the bytes it had at the start of the leg.
pss_same() {
    if [ "$(sha256sum < "$PSP/config.toml")" = "$PSC" ]; then ok "$1: config.toml is as it was"
    else bad "$1: config.toml has changed: $(tr '\n' '|' < "$PSP/config.toml")"; fi
}
# pss_file <label> <text>: config.toml holds a line with that text.
pss_file() { if grep -qF "$2" "$PSP/config.toml"; then ok "$1"; else bad "$1: config.toml holds $(tr '\n' '|' < "$PSP/config.toml")"; fi; }
# pss_count <label> <regex> <n>.
pss_count() { local n; n="$(grep -cE "$2" "$PSL")"; if [ "$n" = "$3" ]; then ok "$1"; else bad "$1: $n lines, want $3"; fi; }
# pss_pair <label> <n> <scale>: the mod entered n times, the last time with the files and the setting of that scale.
pss_pair() {
    pss_count "$1: entries" 'probe: entered' "$2"
    local files set
    files="$(sed -n 's/.*probe: entered, .* scale=\([0-9-]*\) .*/\1/p' "$PSL" | tail -1)"
    set="$(sed -n 's/.*probe: scale at entry \([0-9-]*\).*/\1/p' "$PSL" | tail -1)"
    if [ "$files/$set" = "$3/$3" ]; then ok "$1: files and setting are those of scale $3"
    else bad "$1: files of scale ${files:-none} with the setting ${set:-none}, want $3"; fi
}
# pss_ended <label> <status> <want>: how a game that was sent SIGTERM ended.
pss_ended() {
    local ms; ms=$(($(pss_ms) - $(cat "$PS_HOLD/sent" 2> /dev/null || echo 0)))
    if [ "$2" = "$3" ]; then ok "$1: status $2"; else bad "$1: status $2, want $3"; fi
    if [ "$ms" -le 4000 ]; then ok "$1: $ms ms after the signal"; else bad "$1: $ms ms after the signal"; fi
    if [ -z "$(find "$(ps_store)" -name unfinished)" ]; then ok "$1: no mark is left"; else bad "$1: a mark is left"; fi
}
# pss_shaders <n>: that many shaders of the fixture's own, each another text.
pss_shaders() {
    local i
    mkdir -p "$PSP/shaders"
    for ((i = 0; i < $1; i++)); do
        printf '#version 450\n#extension GL_GOOGLE_include_directive : require\n#include "openpete_psx_material.glsl"\nvec4 op_material(vec4 base) { return vec4(base.rgb * %s.5, base.a); }\n' "$i" > "$PSP/shaders/s$i.frag"
    done
}
ENTERED='live toggle: prepare-probe ENABLED \(tick ([0-9]+)\)'
CHANGED='prepare-probe runs with its new files from tick ([0-9]+)'

if part_on enable; then

say "prepare step in a session: a schedule's enable and Apply on $PG_GAME"
pss_mods scheduled
sed -i 's/^sim_mutative = false/sim_mutative = true/' "$PSP/mod.toml"
OPENPETE_MODS_TOGGLE=20:prepare-probe:1 OPENPETE_MODS_CFG_APPLY=60:prepare-probe:gen.scale=3 pss_run 900
[ "$PSRC" -eq 0 ] || bad "scheduled: exit $PSRC"
ps_want "nothing stored" runs=2 records=2 active_max=1 abandoned=0
pss_at "the enable lands on its own tick" "$ENTERED" 20
pss_at "and so does the Apply" "$CHANGED" 60
pss_pair "after both" 2 3
pss_file "the setting is saved" 'scale = 3'

if [ "$PG_GAME" = spyro-1 ]; then

say "prepare step in a session: the player's enable"
pss_mods enable
sed -i 's/^sim_mutative = false/sim_mutative = true/' "$PSP/mod.toml"
pss_go 1
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:prepare-probe:p,30:prepare-probe:p \
    OPENPETE_BUGREPORT_AT=700 OPENPETE_BUGREPORT_NOTE=0 pss_run 800
ps_want "clicked twice during one step" runs=1 records=1 active_max=1
ps_says "it enters with its files" 'probe: entered, dir /.* note=note-1'
t="$(pss_tick "$ENTERED")"
if [ -n "$t" ] && [ "$t" -ge 45 ]; then ok "the game ran on during the step: clicked at tick 20, entered at $t"
else bad "clicked at tick 20 with a step of a second, entered at tick ${t:-none}"; fi
pss_count "it enters once" "$ENTERED" 1
z="$(compgen -G "$PSR/data/openpete/bugreports/bug-*.zip" | head -1)"
got="$(unzip -p "$z" mods.txt 2> /dev/null | sed -n 's/^prepare-probe .*last_toggle_tick=\([0-9]*\).*/\1/p')"
if [ -n "$t" ] && [ "$got" = "$t" ]; then ok "a bug report has the tick of the entry"; else bad "a bug report says tick ${got:-none}, the log $t"; fi

# Two clicks on a mod whose step then fails are one try.
pss_mods enable-fails; pss_disc
ps_mode late-fail
pss_go 1
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:prepare-probe:p,30:prepare-probe:p pss_run 500
ps_want "clicked twice during a step that fails" runs=1 records=0
pss_count "it says so once" 'prepare-probe: stays off: .*the probe failed at the end' 1
# A result made while the mod is off belongs to the settings of that moment.
pss_mods enable-later; pss_disc
rm -f "${PSL:?}"
( pss_ran; sleep 0.5; printf '[gen]\nscale = 3\n' > "$PSP/config.toml" ) &
OPENPETE_MODS_TOGGLE=20:prepare-probe:r,260:prepare-probe:p pss_run 900
ps_want "a setting edited between Rebuild and the enable" runs=2 records=2
pss_pair "a setting edited between Rebuild and the enable" 1 3
# A source edited while the mod is off: the code that runs is the one loaded at the start, and what it makes is not
# taken for that of the sources.
pss_mods enable-edited; pss_disc
rm -f "${PSL:?}"
( ps_line 'loaded prepare-probe .*entry deferred' 1; sleep 0.5; sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h" ) &
OPENPETE_MODS_TOGGLE=60:prepare-probe:p pss_run 500
ps_says "a source edited while the mod is off: the loaded code makes the files" 'probe: entered, dir /.* note=note-1'
echo prepare-probe > "$PSM/enabled.txt"; ps_boot
ps_want "and the next start makes them with the new code" runs=1 records=1
ps_says "which its files show" 'probe: entered, dir /.* note=note-2'

say "prepare step in a session: Cancel"
for how in c 0; do
    pss_mods "cancel-$how"; pss_disc
    ps_mode wait
    OPENPETE_MODS_TOGGLE="20:prepare-probe:p,60:prepare-probe:$how" pss_run 400
    [ "$PSRC" -eq 0 ] || bad "cancel by $how: exit $PSRC"
    ps_want "cancel by $how" runs=1 records=0 abandoned=0
    ps_silent "cancel by $how: no entry" 'probe: entered'
    ps_silent "cancel by $how: no reason is left on the row" 'prepare-probe: stays off'
done
pss_mods cancel-hashing
OPENPETE_MODS_TOGGLE=20:prepare-probe:p,22:prepare-probe:c pss_run 200
ps_want "cancelled while the disc is hashed" runs=0 records=0 abandoned=0
ps_silent "cancelled while the disc is hashed: no entry" 'probe: entered'
# Two mods wait for one library: the cancel of one leaves the step to the other.
pss_mods "cancel-shared"
for m in first-user second-user; do
    mkdir -p "$PSM/$m"; printf '[mod]\nid = "%s"\nversion = "1"\ndeps = ["prepare-probe"]\n' "$m" > "$PSM/$m/mod.toml"
done
pss_go 2
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:first-user:p,22:second-user:p,40:first-user:c pss_run 600
ps_want "a step that a second mod needs goes on" runs=1 records=1 abandoned=0
ps_says "and that mod enters" 'live toggle: second-user ENABLED'
ps_silent "the cancelled one does not" 'live toggle: first-user ENABLED'

say "prepare step in a session: a step that does not stop"
pss_mods stuck
ps_mode hang
cp -r "$PSM/prepare-probe" "$PSM/second-probe"
sed -i 's/^id .*/id      = "second-probe"/' "$PSM/second-probe/mod.toml"
cp -r "$PSM/second-probe" "$PSM/third-probe"
sed -i 's/^id .*/id      = "third-probe"/' "$PSM/third-probe/mod.toml"
rm -f "${PSM:?}/second-probe/config.toml" "${PSM:?}/third-probe/config.toml"
echo third-probe > "$PSM/enabled.txt"; ps_boot; ps_want "the third mod's files" runs=1 records=1
echo bystander > "$PSM/enabled.txt"
OPENPETE_MODS_TOGGLE=20:prepare-probe:p,40:prepare-probe:c,60:second-probe:p,150:third-probe:p,200:second-probe:c,220:second-probe:1 \
    pss_run 700
if [ "$PSRC" -eq 0 ]; then ok "the session ends with 0"; else bad "a session with a stuck step: exit $PSRC"; fi
ps_want "one step is given up and none runs beside it" runs=1 abandoned=1 active_max=1
ps_says "a mod whose files are stored enters meanwhile" 'mod:third-probe.*probe: entered, dir /'
ps_says "a scheduled enable names what it would wait for" 'second-probe: its files wait for .*prepare-probe.*does not stop'
ps_silent "and does not enter" 'mod:second-probe.*probe: entered'
ps_says "the process ends beside the step" 'did not stop: the process ends without waiting for it'

pss_mods stuck-wait; pss_disc
ps_mode hang
cp -r "$PSM/prepare-probe" "$PSM/second-probe"
sed -i 's/^id .*/id      = "second-probe"/' "$PSM/second-probe/mod.toml"
rm -f "${PSM:?}/second-probe/config.toml"
OPENPETE_MODS_TOGGLE=20:prepare-probe:p,60:prepare-probe:c,64:second-probe:1 RUN_TIMEOUT=60 pss_run 300
if [ "$PSRC" -eq 0 ]; then ok "a scheduled enable just after the cancel of a stuck step: the game goes on"
else bad "a scheduled enable just after the cancel of a stuck step: exit $PSRC"; fi
ps_want "it waits until that one is given up" runs=1 abandoned=1 active_max=1
ps_says "and names it" 'second-probe: its files wait for .*prepare-probe.*does not stop'

say "prepare step in a session: a step that returns after it was given up"
pss_mods tardy; pss_disc
ps_mode tardy
cp -r "$PSM/prepare-probe" "$PSM/second-probe"
sed -i 's/^id .*/id      = "second-probe"/' "$PSM/second-probe/mod.toml"
rm -f "${PSM:?}/second-probe/config.toml"
OPENPETE_MODS_TOGGLE=20:prepare-probe:p,60:prepare-probe:c,80:second-probe:p pss_run 1000
if [ "$PSRC" -eq 0 ]; then ok "the session ends with 0"; else bad "a step that returns late: exit $PSRC"; fi
ps_want "it is given up, and the next one runs after it" runs=2 records=1 abandoned=1 active_max=1
ps_says "the mod that waited enters" 'live toggle: second-probe ENABLED'
ps_silent "the one given up does not" 'live toggle: prepare-probe ENABLED'
ps_silent "the process has nothing to leave behind" 'the process ends without waiting for it'
echo prepare-probe > "$PSM/enabled.txt"
ps_boot; ps_want "its late files are not taken by the next start" runs=1 hits=0

say "prepare step in a session: the game ends during a step"
for m in wait hang; do
    pss_mods "end-$m"; pss_disc
    ps_mode "$m"
    OPENPETE_MODS_TOGGLE=100:prepare-probe:p pss_run 260
    if [ "$PSRC" -eq 0 ]; then ok "mode $m: exit 0"; else bad "mode $m: exit $PSRC"; fi
    ps_want "mode $m" runs=1 records=0 "abandoned=$([ "$m" = hang ] && echo 1 || echo 0)"
    if [ -z "$(find "$(ps_store)" -name unfinished)" ]; then ok "mode $m: no mark is left"; else bad "mode $m: a mark is left"; fi
done
# pss_term <point> <go: before, after or never>: SIGTERM to the game once the fixture holds at that point; go lets it on.
pss_term() {
    ( ps_wait "$PS_HOLD/$1-started-*" || exit
      [ "$2" != before ] || { touch "$PS_HOLD/go"; sleep 0.5; }
      sleep 0.5; pss_ms > "$PS_HOLD/sent"
      kill -TERM "$(basename "$PS_HOLD/$1-started-"* | sed 's/.*-//')"
      [ "$2" != after ] || { sleep 0.5; touch "$PS_HOLD/go"; } ) &
}
# With a window SIGTERM is a quit as any other: a step must not change the status the game has without one.
pss_mods asked-control; pss_disc
pss_term entry before
PREPARE_PROBE_HOLD="entry:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:prepare-probe:p pss_run 3000
plain="$PSRC"
pss_ended "SIGTERM without a step" "$plain" 0
for how in after never; do
    pss_mods "asked-$how"; pss_disc
    pss_term step "$how"
    PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_TOGGLE=100:prepare-probe:p pss_run 3000
    what="SIGTERM, a step that $([ "$how" = never ] && echo "does not stop" || echo stops)"
    pss_ended "$what" "$PSRC" "$plain"
    ps_want "$what" runs=1 "abandoned=$([ "$how" = never ] && echo 1 || echo 0)"
done
# Without a window too, and nothing of an Apply is saved.
pss_on asked-headless
pss_term step never
PS_FRAMES=1000000 ps_boot "PREPARE_PROBE_HOLD=step:$PS_HOLD" OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p; rc=$?
pss_ended "SIGTERM without a window" "$rc" 0
pss_same "SIGTERM during an Apply"

say "prepare step in a session: a library that cannot be prepared"
pss_mods library; pss_disc
mkdir -p "$PSM/needs-probe"
printf '[mod]\nid = "needs-probe"\nversion = "1"\ndeps = ["prepare-probe"]\n' > "$PSM/needs-probe/mod.toml"
ps_mode fail
rm -f "${PSL:?}"
( for ((i = 0; i < 600; i++)); do grep -q 'needs-probe" failed to start' "$PSL" 2> /dev/null && break; sleep 0.1; done
  ps_mode seven
  for ((i = 0; i < 600; i++)); do [ "$(grep -c 'needs-probe" failed to start' "$PSL")" = 2 ] && break; sleep 0.1; done
  ps_mode "" ) & edits=$!
OPENPETE_MODS_TOGGLE=20:needs-probe:p,200:needs-probe:p,400:needs-probe:p pss_run 1300; kill "$edits" 2> /dev/null
ps_want "three clicks" runs=3 records=1
ps_says "its user stays off and names it with the reason" 'needs-probe: stays off: it needs prepare-probe, which stays off: .*the probe was told to fail'
ps_says "with the new reason when it fails in another way" 'needs-probe: stays off: it needs prepare-probe, which stays off: .*returned 7'
ps_says "it enters once the library does" 'live toggle: needs-probe ENABLED'

fi
fi # part enable

if [ "$PG_GAME" = spyro-1 ]; then

if part_on apply; then

say "prepare step in a session: the Mods tab's Apply"
pss_on apply
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=3:p pss_run 400
ps_want "a listed setting" runs=1 records=1
pss_pair "a listed setting" 2 3
pss_file "it is written into the player's file" 'scale   = 3   # first'
pss_on apply-fails
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1:p pss_run 400
ps_want "a step that fails" runs=1 records=0
pss_same "a step that fails"
pss_pair "a step that fails" 1 1
ps_says "a step that fails: the line says why" 'prepare-probe: 1 setting\(s\) not saved: the probe was told to fail$'
ps_boot; ps_want "a step that failed: the next start" runs=0 hits=1
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1:p pss_run 400
ps_want "a remembered failure, applied again" runs=1 records=0
pss_same "a remembered failure"
pss_on apply-cancelled
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=4:p OPENPETE_MODS_TOGGLE=30:prepare-probe:c \
    PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 400
pss_same "a cancelled Apply"
pss_pair "a cancelled Apply" 1 1
pss_on apply-four
pss_go 1
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p,24:prepare-probe:gen.scale=3:p,28:prepare-probe:gen.other=9:p,32:prepare-probe:gen.scale=5:p \
    PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 700
pss_pair "four quick Applies" 2 5
pss_file "the last listed value is saved" 'scale   = 5   # first'
pss_file "and the unlisted one" 'other=9'
ps_boot; ps_want "the start after four Applies" runs=0 hits=1

say "prepare step in a session: an Apply that changes on the way"
pss_on apply-back
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p,40:prepare-probe:gen.scale=1:p \
    PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 400
pss_same "a setting that goes back during its step"
pss_pair "a setting that goes back" 1 1
pss_on apply-tab
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=3:p pss_run 400
ps_want "an unlisted setting" runs=0
pss_pair "an unlisted setting" 2 1
pss_file "an unlisted setting is saved" 'other=3'
pss_mods apply-without
echo prepare-probe > "$PSM/enabled.txt"
sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
printf '[gen]\nfail = 1\nother = 1\n' > "$PSP/config.toml"; ps_boot
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=3:p pss_run 400
pss_count "an unlisted setting of a mod without files: it reloads" 'probe: entered, dir NULL' 2
pss_file "and is saved" 'other = 3'
pss_on apply-hand
( ps_wait "$PS_HOLD/step-started-*"; sed -i 's/^other=7/other=8/' "$PSP/config.toml"; sleep 3; touch "$PS_HOLD/go" ) &
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 900
pss_pair "a hand edit during the step" 2 2
pss_file "the hand edit is kept" 'other=8'
# The ticks are a tenth as fast: an edit after the end of the step and before the tick that takes its files.
pss_on apply-between
rm -f "${PSL:?}"
( pss_ran && echo 'fail = 1' >> "$PSP/config.toml" ) &
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p pss_run 120 --tick-scale 0.1
ps_says "a listed hand edit just after the step: it starts over and fails" '1 setting\(s\) not saved: the probe was told to fail'
pss_file "nothing is written over it" 'scale   = 1   # first'
pss_on apply-off
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p OPENPETE_MODS_TOGGLE=40:prepare-probe:0 \
    PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 400
pss_same "a mod switched off during an Apply"
ps_says "a line says that the setting is not saved" '1 setting\(s\) not saved: the mod was switched off'

say "prepare step in a session: a failed Apply without a config.toml"
pss_on no-file
rm -f "${PSP:?}/config.toml"
ps_boot; ps_want "the files of the settings' defaults" runs=1 records=1
for c in "gen.fail=1:the probe was told to fail" "gen.scale=4:cancelled"; do
    rm -f "${PS_HOLD:?}"/*
    PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_CFG_APPLY="20:prepare-probe:${c%%:*}:p" \
        OPENPETE_MODS_TOGGLE="$([ "${c#*:}" != cancelled ] || echo 60:prepare-probe:c)" pss_run 300
    ps_says "${c%%:*}: the change is dropped" "1 setting\\(s\\) not saved: ${c#*:}"
    if [ -e "$PSP/config.toml" ]; then bad "${c%%:*}: a config.toml has come up"; else ok "${c%%:*}: there is still no config.toml"; fi
done
ps_boot; ps_want "the next start" runs=0 hits=1
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=4:p pss_run 400
pss_pair "an Apply that goes well" 2 4
pss_file "makes the file" 'scale = 4'

fi # part apply

if part_on waits; then

say "prepare step in a session: while a reload waits"
# pss_park <name>: a leg whose mod has a call on the stack at every tick boundary until it is switched off.
pss_park() {
    pss_on "$1"
    printf '[gen]\nscale = 1\nother = 7\npark = 1\n' > "$PSP/config.toml"
}
WAITS='hot reload of prepare-probe deferred'
pss_park park-quit
OPENPETE_MODS_CFG_APPLY=200:prepare-probe:gen.scale=3:p pss_run 900
ps_says "the reload waits" "$WAITS"
pss_pair "the end of the game while it waits: the old pair ran" 1 1
pss_file "the setting is saved already" 'scale = 3'
ps_boot; ps_want "and the next start has its files" runs=0 hits=1
pss_pair "the next start" 1 3
pss_park park-twice
OPENPETE_MODS_CFG_APPLY=200:prepare-probe:gen.scale=3:p,400:prepare-probe:gen.scale=4:p OPENPETE_MODS_TOGGLE=600:prepare-probe:0 pss_run 1500
ps_says "a second Apply: the first reload waits" "$WAITS"
ps_want "a second Apply" runs=2 records=2
pss_pair "a second Apply" 2 4
pss_park park-back
OPENPETE_MODS_CFG_APPLY=200:prepare-probe:gen.scale=3:p,400:prepare-probe:gen.scale=1:p OPENPETE_MODS_TOGGLE=600:prepare-probe:0 pss_run 1500
ps_want "a second Apply that goes back" runs=1 records=1
pss_pair "a second Apply that goes back" 2 1
pss_file "and is saved" 'scale = 1'
for hot in 0 1; do
    pss_park "park-edit-$hot"
    rm -f "${PSL:?}"
    ( for ((i = 0; i < 600; i++)); do grep -q "$WAITS" "$PSL" 2> /dev/null && break; sleep 0.1; done
      sed -i 's/^scale .*/scale = 5/' "$PSP/config.toml" ) &
    OPENPETE_MOD_HOT_RELOAD=$hot OPENPETE_MODS_CFG_APPLY=200:prepare-probe:gen.scale=3:p OPENPETE_MODS_TOGGLE=600:prepare-probe:0 pss_run 1700
    ps_says "a hand edit, hot reload $hot: the reload waits" "$WAITS"
    ps_want "a hand edit, hot reload $hot" runs=2 records=2
    pss_pair "a hand edit, hot reload $hot" 2 5
done

fi # part waits

if part_on files; then

say "prepare step in a session: savestates about an enable"
# pss_state <file>: the mods a state's tag names, "none" without any. The tag ends where the two last sections of the file begin.
pss_state() {
    python3 - "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
tag, registry, textures = (struct.unpack_from('<I', d, at)[0] for at in (0x50, 0x78, 0x7C))
end = len(d) - registry - textures
print(d[end - tag:end].decode() or 'none')
PY
}
# pss_tag <label> <file> <want: with or without>: whether the state's tag names the fixture.
pss_tag() {
    local tag got=without; tag="$(pss_state "$2" 2>&1)"
    case "$tag" in *prepare-probe*) got=with ;; none) ;; *) got="unreadable: $tag" ;; esac
    if [ "$got" = "$3" ]; then ok "$1: a tag $3 the mod"; else bad "$1: the tag is '$tag', want it $3 the mod"; fi
}
# pss_states <go: seconds after the step began, or never> <VBLs> [flags...]: a session that asks for the fixture at tick 100.
pss_states() {
    local go="$1" n="$2"; shift 2
    rm -f "${PS_HOLD:?}"/*
    [ "$go" = never ] || pss_go "$go"
    PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_TOGGLE=100:prepare-probe:p pss_run "$n" "$@"
}
pss_mods states; pss_disc
sed -i 's/^sim_mutative = false/sim_mutative = true/' "$PSP/mod.toml"
B="$PSR/before.state" D="$PSR/during.state" A="$PSR/after.state"
pss_states never 420 --state-save-on-frame 100 --state-save-output "$B"
pss_tag "saved before the click" "$B" without
pss_states 6 900 --state-save-on-frame 330 --state-save-output "$D" --state-load-on-frame 360 --state-load-input "$B"
pss_tag "saved during the step" "$D" without
ps_says "one from before the click loads during the step" 'savestate: loaded'
pss_count "and the mod enters after it, once" "$ENTERED" 1
ps_want "with one run" runs=1 records=1 abandoned=0
OPENPETE_BUGREPORT_AT=800 OPENPETE_BUGREPORT_NOTE=0 pss_states never 900 --state-save-on-frame 700 --state-save-output "$A" \
    --state-load-on-frame 720 --state-load-input "$D"
t="$(pss_tick "$ENTERED")"
pss_tag "saved after the entry" "$A" with
ps_says "one from during the step is refused after the entry" 'MODSET MISMATCH \(mods\).*load refused'
z="$(compgen -G "$PSR/data/openpete/bugreports/bug-*.zip" | head -1)"
unzip -p "$z" press.state > "$PSR/press.state" 2> /dev/null
pss_tag "the state in a bug report" "$PSR/press.state" with
got="$(unzip -p "$z" mods.txt 2> /dev/null | sed -n 's/^prepare-probe .*last_toggle_tick=\([0-9]*\).*/\1/p')"
if [ -n "$t" ] && [ "$got" = "$t" ]; then ok "the bug report's tick is the log's, $t"; else bad "a bug report says tick ${got:-none}, the log ${t:-none}"; fi
pss_states never 900 --state-load-on-frame 720 --state-load-input "$A"
ps_says "one from after an entry loads after the entry of another session" 'savestate: loaded'
# An Apply that comes to other files: the tag names them, as after a start with that setting. The reload itself refuses older states.
echo prepare-probe > "$PSM/enabled.txt"
printf '[gen]\nscale = 1\n' > "$PSP/config.toml"; ps_boot
OPENPETE_MODS_CFG_APPLY=60:prepare-probe:gen.scale=2:p pss_run 900 --state-save-on-frame 100 --state-save-output "$PSR/first.state" \
    --state-load-on-frame 700 --state-load-input "$PSR/first.state"
ps_says "a state from before an Apply is refused after it" 'MODSET MISMATCH .*load refused'
files() { pss_state "$1" | sed -n 's/.*~//p'; }
printf '[gen]\nscale = 1\n' > "$PSP/config.toml"
OPENPETE_MODS_CFG_APPLY=60:prepare-probe:gen.scale=2:p pss_run 760 --state-save-on-frame 700 --state-save-output "$PSR/applied.state"
PS_ARGS=(--state-save-on-frame 100 --state-save-output "$PSR/started.state"); PS_FRAMES=130 ps_boot; PS_ARGS=()
if [ -n "$(files "$PSR/applied.state")" ] && [ "$(files "$PSR/applied.state")" = "$(files "$PSR/started.state")" ] &&
   [ "$(files "$PSR/applied.state")" != "$(files "$PSR/first.state")" ]; then ok "after an Apply the tag names the new files"
else bad "files in the tags: before $(files "$PSR/first.state"), after the Apply $(files "$PSR/applied.state"), at a start $(files "$PSR/started.state")"; fi
echo bystander > "$PSM/enabled.txt"
rm -f "${PSP:?}/config.toml"
for at in 100 330; do
    printf '[gen]\nscale = %d\n' "$at" > "$PSP/config.toml"
    pss_states 6 900 --state-load-on-frame "$at" --state-load-input "$A"
    ps_says "it is refused at VBL $at, before the entry" 'MODSET MISMATCH \(mods\).*load refused'
    ps_silent "and nothing is loaded at $at" 'savestate: loaded'
    pss_count "the mod enters all the same" "$ENTERED" 1
done

say "prepare step in a session: files the engine finds by itself, after the player's enable"
# The attract demo runs four times as fast. The title draws the replaced texture a few times only:
# a run that never drew it is made again.
pss_mods found; pss_disc
printf '[gen]\nassets = 1\n' > "$PSP/config.toml"
printf '\n[[material]]\nfrag    = "shaders/probe.frag"\nchannel = "moby"\n' >> "$PSP/mod.toml"
for try in 1 2 3; do
    rm -f "${PS:?}/served.tsv"
    OPENPETE_SFXPACK_LOG=1 OPENPETE_TEXPACK_SERVED_CENSUS="$PS/served.tsv" OPENPETE_MODS_TOGGLE=5:prepare-probe:p \
        pss_run 6000 --tick-scale 4
    [ "$try" != 1 ] || ps_want "the first run makes them" runs=1 records=1
    grep -q '^title_ui' "$PS/served.tsv" 2> /dev/null && break
    say "run $try drew no replaced title texture"
done
made="$(sed -n 's/.*prepare-probe: prepared files: //p' "$PSL" | tail -1)"
pss_count "it enters once" "$ENTERED" 1
ps_from "after the enable" "$made/assets" 4 listed
ps_says "the shader the entry registers" 'probe: shader yes$'
ps_says "and its material" 'prepare-probe: shader shaders/probe.frag \[stock\]: composition ok$'
ps_says "compiled beside the game" 'glslang runs after the first tick: 0 on the sim thread, [1-9][0-9]* on the prepare worker'
ps_says "the level the demo plays" "wad overlay: level 11 data served from prepare-probe \\($made/assets/wad/level11.data.bin\\)\$"

say "prepare step in a session: files the engine finds, after a change"
pss_mods roots
echo prepare-probe > "$PSM/enabled.txt"
printf '[gen]\nassets = 1\n' > "$PSP/config.toml"; ps_boot
old="$(sed -n 's/.*prepare-probe: prepared files: //p' "$PSL" | tail -1)"
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.assets=2:p pss_run 400
new="$(sed -n 's/.*prepare-probe: prepared files: //p' "$PSL" | tail -1)"
if [ -n "$new" ] && [ "$new" != "$old" ]; then ok "an Apply comes to other files"; else bad "the files are ${new:-none}, before $old"; fi
ps_says "the new roots stand in for the old ones" "asset root registered: $new/assets \\(prepare-probe\\)"
ps_says "with the new reload's sound" "sfx_play: $new/assets/sfx/own/probe.wav loaded\$"

fi # part files

if part_on edits; then

say "prepare step in a session: Rebuild"
pss_on rebuild
OPENPETE_MODS_TOGGLE=20:prepare-probe:r pss_run 400
ps_want "of a running mod" runs=1 records=1
pss_pair "of a running mod" 2 1
ps_says "the new result is taken" 'probe: entered, dir .*-2/files'
pss_same "a rebuild"
pss_mods rebuild-off
OPENPETE_MODS_TOGGLE=20:prepare-probe:r pss_run 400
ps_want "of a mod that is off" runs=1 records=1
ps_silent "of a mod that is off: no entry" 'probe: entered'
echo prepare-probe > "$PSM/enabled.txt"; ps_boot; ps_want "the next start has its files" runs=0 hits=1
pss_mods rebuild-failed
ps_mode fail
echo prepare-probe > "$PSM/enabled.txt"
( ps_wait "$PSL"; for ((i = 0; i < 300; i++)); do grep -q 'stays off: its files' "$PSL" && break; sleep 0.1; done
  ps_mode "" ) &
OPENPETE_MODS_TOGGLE=60:prepare-probe:r pss_run 500
ps_says "of a mod that failed: it is switched on" "$ENTERED"

say "prepare step in a session: edits, with hot reload"
pss_on edits
rm -f "${PSL:?}"
( for ((i = 0; i < 600; i++)); do grep -q 'probe: entered' "$PSL" 2> /dev/null && break; sleep 0.1; done
  sleep 1; sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
  sleep 9; sed -i 's/^version = 1 *$/version = 2/' "$PSP/mod.toml"
  sleep 8; sed -i 's/^scale .*/scale = 6/' "$PSP/config.toml" ) & edits=$!
OPENPETE_MOD_HOT_RELOAD=1 pss_run 1900; wait "$edits"
ps_want "a header, the version and a setting" runs=3 records=3
pss_pair "three edits" 4 6
ps_says "the new code made the files" 'probe: entered, dir .* note=note-2 scale=1'
pss_on edits-fail
rm -f "${PSL:?}"
( for ((i = 0; i < 600; i++)); do grep -q 'probe: entered' "$PSL" 2> /dev/null && break; sleep 0.1; done
  sleep 1; echo 'fail = 1' >> "$PSP/config.toml" ) &
OPENPETE_MOD_HOT_RELOAD=1 pss_run 900
ps_want "a hand edit that fails is tried once" runs=1 records=0
pss_pair "a hand edit that fails" 1 1
pss_file "and stays in the file" 'fail = 1'
pss_on edits-manifest
rm -f "${PSL:?}"
( for ((i = 0; i < 600; i++)); do grep -q 'probe: entered' "$PSL" 2> /dev/null && break; sleep 0.1; done
  sleep 6; sed -i 's/^name .*/name = "Another Name"/' "$PSP/mod.toml" ) & edits=$!
OPENPETE_MOD_HOT_RELOAD=1 pss_run 900; wait "$edits"
ps_want "an edit of the manifest that no file depends on" runs=0 records=0
pss_count "reloads the mod once" 'hot reload: prepare-probe live$' 1

say "prepare step in a session: files that are written all the time"
RESTLESS='the change is dropped: something keeps changing its files or settings; try again when nothing writes to them - keeping the running mod'
# "dated" writes contents with old times, whose hashes are trusted at once: there the number of tries ends it, not the wait.
# Its step takes 5 s, so that every run sees a change; one that is over between two writings is taken, as it should be.
for what in content dated time; do
    pss_on "restless-$what"
    n=90 length=1800
    if [ "$what" = dated ]; then n=140 length=3000; echo 'mode = "tardy"' >> "$PSP/config.toml"; fi
    mkdir -p "$PSP/data"; echo 0 > "$PSP/data/extra.txt"; ps_boot
    rm -f "${PSL:?}"
    ( for ((i = 0; i < 600; i++)); do grep -q 'probe: entered' "$PSL" 2> /dev/null && break; sleep 0.1; done
      for ((i = 1; i < n; i++)); do
          [ "$what" = time ] || echo "$i" > "$PSP/data/extra.txt.new"
          case "$what" in
              time) touch "$PSP/data/extra.txt" ;;
              dated) touch -d "2001-01-01 +$i minutes" "$PSP/data/extra.txt.new" ;;&
              *) mv "$PSP/data/extra.txt.new" "$PSP/data/extra.txt" ;;
          esac
          sleep 0.2
      done ) & writer=$!
    OPENPETE_MOD_HOT_RELOAD=1 pss_run "$length"; wait "$writer"
    pss_count "$what: given up once" "$RESTLESS" 1
    if [ "$what" != time ]; then ps_says "$what: taken once it stands still" 'probe: entered, dir .* extra='"$((n - 1)) "
    else pss_pair "time: the mod goes on" 1 1; fi
done

fi # part edits

if part_on optional; then

# pss_optional <name>: a leg whose fixture may run without its files, and is on.
pss_optional() {
    pss_mods "$1"
    echo prepare-probe > "$PSM/enabled.txt"
    sed -i 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSP/mod.toml"
}
# pss_without <label> <n>: the mod entered n times, the last time without files.
pss_without() {
    pss_count "$1: entries" 'probe: entered' "$2"
    if grep 'probe: entered' "$PSL" | tail -1 | grep -q 'dir NULL'; then ok "$1: it runs without files"; else bad "$1: it has files"; fi
}

say "prepare step in a session: a mod that may run without files takes settings"
pss_optional optional-later
printf '[gen]\nmode = "later"\nother = 1\nscale = 1\n' > "$PSP/config.toml"
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=3:p,200:prepare-probe:gen.scale=4:p pss_run 700
pss_file "its step asks for another try: an unlisted setting is saved" 'other = 3'
pss_file "its step asks for another try: a listed one too" 'scale = 4'
pss_without "its step asks for another try" 3
pss_optional optional-store
printf '[gen]\nscale = 1\nother = 1\n' > "$PSP/config.toml"
mkdir -p "$PSR/state/openpete/cache/prepared"; chmod 555 "$PSR/state/openpete/cache/prepared"
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.other=3:p pss_run 400
chmod 755 "$PSR/state/openpete/cache/prepared"
pss_file "nothing can be stored: a setting is saved" 'other = 3'
pss_without "nothing can be stored" 2
# One that has its files keeps them: a setting they cannot be made for is not taken.
pss_optional optional-ready
printf '[gen]\nscale = 1\n' > "$PSP/config.toml"
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1:p pss_run 400
pss_pair "one that has files keeps them when a setting fails" 1 1
pss_optional optional-rebuild
printf '[gen]\nscale = 1\n' > "$PSP/config.toml"; ps_boot
rm -f "${PSL:?}"
( ps_line 'probe: entered' 1; find "$(ps_store)" -type d -exec chmod 555 {} + ) &
OPENPETE_MODS_TOGGLE=100:prepare-probe:r pss_run 400
find "$(ps_store)" -type d -exec chmod 755 {} +
ps_says "a Rebuild that cannot be stored is dropped" 'the change is dropped: .* - keeping the running mod'
pss_pair "one that has files keeps them when a Rebuild fails" 1 1

say "prepare step in a session: a mod that may run without files, with a listed file nobody can read"
for how in p 1; do
    pss_optional "optional-unread-$how"; pss_disc
    mkdir -p "$PSP/data"; echo x > "$PSP/data/extra.txt"; chmod 000 "$PSP/data/extra.txt"
    OPENPETE_MODS_TOGGLE="20:prepare-probe:$how" pss_run 300
    pss_without "switched on by $how" 1
    pss_count "switched on by $how: it is said once" 'enters without prepared files' 1
    [ "$how" = p ] || pss_at "switched on by $how: on its own tick" "$ENTERED" 20
    chmod 644 "$PSP/data/extra.txt"
done

say "prepare step in a session: new code for a mod that runs without files"
pss_optional optional-code
ps_mode late-fail; ps_boot; pss_without "its step fails" 1
rm -f "${PSL:?}"
( ps_line 'probe: entered' 1; sleep 1; sed -i 's/probe: scale at entry/probe: NEWCODE scale at entry/' "$PSP/src/main.c"
  ps_wait "$PS_HOLD/step-started-*"; sleep 8; touch "$PS_HOLD/go" ) &
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MOD_HOT_RELOAD=1 pss_run 1300
ps_says "a step longer than two polls that fails: the new code runs" 'probe: NEWCODE'
# Edits that do not end, beside a step of 5 s: once it is given up, no outcome of the step has the shaders compiled again.
pss_optional optional-restless
printf '[gen]\nmode = "tardy"\n' > "$PSP/config.toml"
pss_shaders 40
mkdir -p "$PSP/data" "$PSR/state/openpete/cache/prepared"; chmod 555 "$PSR/state/openpete/cache/prepared"
rm -f "${PSL:?}"
( ps_line 'probe: entered' 1; chmod 755 "$PSR/state/openpete/cache/prepared"
  sed -i 's/probe: scale at entry/probe: NEWCODE scale at entry/' "$PSP/src/main.c"
  for ((i = 1; i < 60; i++)); do
      echo "$i" > "$PSP/data/extra.txt.new"; touch -d "2001-01-01 +$i minutes" "$PSP/data/extra.txt.new"
      mv "$PSP/data/extra.txt.new" "$PSP/data/extra.txt"; sleep 0.3
  done ) & writer=$!
OPENPETE_MOD_HOT_RELOAD=1 pss_run 2000; wait "$writer"
ps_says "a listed file that keeps changing: the new code runs" 'probe: NEWCODE'
pss_count "and it is given up once" 'enters without prepared files: something keeps changing' 1

fi # part optional

if part_on menu; then

# pss_tab <VBLs> <presses, or "">: a session with the Mods tab open, whose buttons are pressed as OPENPETE_DEVUI_PRESS says.
pss_tab() { OPENPETE_DEVUI_PRESS="$2" pss_run "$1" --devui-open 1; }
# pss_row / pss_no_row <label> <regex>: a line of the fixture's row that the tab drew, and its absence.
pss_row()    { ps_says "$1" "row census: mod prepare-probe $2 drawn in Mods"; }
pss_no_row() { ps_silent "$1" "row census: mod prepare-probe $2 drawn in Mods"; }
# pss_told <label> <text> <n>: that many notices of that text, and none of another.
pss_told() {
    local all; all="$(grep -c 'prepare-probe: notice: ' "$PSL")"
    pss_count "$1" "prepare-probe: notice: $2\$" "$3"
    [ "$all" = "$3" ] || bad "$1: $all notices in all, want $3"
}
# pss_first <label> <regex> <regex>: the first line that matches the one comes before that of the other.
pss_first() {
    local a b; a="$(grep -nEm1 "$2" "$PSL" | cut -d: -f1)" b="$(grep -nEm1 "$3" "$PSL" | cut -d: -f1)"
    if [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ]; then ok "$1"; else bad "$1: lines ${a:-none} and ${b:-none}"; fi
}

# pss_still <label> <mod>...: the tab drew the title of each mod at one place, whatever its row showed.
pss_still() {
    local label="$1" m all; shift
    for m in "$@"; do
        all="$(sed -nE "s/.*row census: mod $m title at ([0-9]+,[0-9]+) drawn in Mods.*/\1/p" "$PSL" | sort -u)"
        if [ "$(grep -c . <<< "$all")" = 1 ]; then ok "$label: the title of $m stays at $all"
        else bad "$label: the title of $m stood at $(tr '\n' ' ' <<< "${all:-nothing}")"; fi
    done
}

say "prepare step in the Mods tab: a step with an end, and its files"
pss_mods menu-ready; pss_disc
mkdir "$PSM/row-below"; printf '[mod]\nid = "row-below"\nversion = "1"\n' > "$PSM/row-below/mod.toml"
rm -rf "$(ps_store)"
( ps_wait "$PS_HOLD/half-started-*"; ps_line 'mod prepare-probe bar: 50%' 1; ps_line 'mod prepare-probe Made from your disc: none' 1; touch "$PS_HOLD/go" ) &
PREPARE_PROBE_HOLD="half:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:prepare-probe:p pss_tab 700 "60:mod prepare-probe button Delete off"
ps_want "one step" runs=1 records=1
pss_row "the bar stands at the half" 'bar: 50%'
pss_row "the line has the mod's own words" 'step: Making files: reading the disc'
pss_row "the row has its checkbox" 'checkbox'
pss_row "and Cancel during the step" 'button Cancel'
pss_row "beside Cancel it stands switched off, with the state to come" 'checkbox off, set'
pss_row "the bar says how far it is" 'mark: Making files [0-9]+%'
pss_still "over a whole step" prepare-probe row-below
pss_row "nothing is stored before" 'Made from your disc: none'
pss_row "the size is there after" 'Made from your disc: (less than 1|[0-9]+) MB'
pss_row "files in use cannot be deleted" 'button Delete off'
pss_no_row "at no time" 'button Delete'
ps_says "and the engine refuses it too" 'prepare-probe: its files are in use and stay'
if [ -n "$(find "$(ps_store)" -name fold.bin)" ]; then ok "they are there"; else bad "the files of a running mod are gone"; fi
pss_told "one notice" 'FILES READY' 1

say "prepare step in the Mods tab: Cancel"
pss_mods menu-cancel; pss_disc
ps_mode wait
OPENPETE_MODS_TOGGLE=20:prepare-probe:p pss_tab 500 "40:mod prepare-probe button Cancel"
ps_want "the button ends the step" runs=1 records=0 abandoned=0
pss_row "a step without a known end has a bar" 'bar: no end known'
ps_says "the button was pressed" 'pressed by the harness: mod prepare-probe button Cancel'
ps_silent "the mod does not enter" 'probe: entered'
pss_count "nothing is told of a cancel" 'prepare-probe: notice: ' 0

say "prepare step in the Mods tab: Rebuild and Delete"
pss_mods menu-delete; pss_disc
PSD="$PSR/state/openpete/cache/prepared"
for m in gone-mod lost-mod; do
    mkdir -p "$PSD/$m"; cp -r "$(ps_store)" "$PSD/$m/spyro-2"
    for d in "$PSD/$m/spyro-2"/[0-9a-f]*-[0-9]*/; do head -c 3000000 /dev/zero > "$d/more.bin"; done
done
pss_tab 600 "30:mod prepare-probe button Rebuild;60:mod prepare-probe button Delete;30:mod gone-mod button Delete;30:mod lost-mod button Delete"
ps_want "Rebuild makes the files again" runs=1 records=1
pss_told "one notice for it" 'FILES READY' 1
pss_row "the size of what there was" 'Made from your disc: (less than 1|[0-9]+) MB'
ps_says "Delete was pressed" 'pressed by the harness: mod prepare-probe button Delete'
pss_row "none after Delete" 'Made from your disc: none'
if [ -z "$(find "$PSR/state/openpete/cache/prepared/prepare-probe" -name '*.bin' 2> /dev/null)" ]; then ok "the files are gone"; else bad "Delete left files"; fi
ps_says "a mod that is not installed has a row" 'row census: mod gone-mod stored: gone-mod, Spyro 2: [0-9]+ MB \(mod not installed\)'
if [ -z "$(find "$PSD/gone-mod" "$PSD/lost-mod" -type f ! -name .lock)" ]; then ok "two Deletes at once take the files of both"
else bad "two Deletes at once left $(find "$PSD/gone-mod" "$PSD/lost-mod" -type f ! -name .lock | sed "s,$PSD/,," | head -2 | tr '\n' ' ')"; fi

say "prepare step in the Mods tab: a setting that waits, and one that is dropped"
pss_on menu-setting
printf '\n[[config]]\nkey = "gen.scale"\ntype = "int"\ndefault = 1\nmin = 1\nmax = 100\nlabel = "Scale"\n' >> "$PSP/mod.toml"
ps_boot
pss_go 2
PREPARE_PROBE_HOLD="step:$PS_HOLD" \
    OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1:p,300:prepare-probe:gen.scale=5:p,320:prepare-probe:gen.fail=0:p pss_tab 900 ""
pss_still "over a change" prepare-probe
pss_row "it says that a setting waits" 'change: 1 setting is saved when the files are ready'
pss_row "a dropped one leaves its reason" 'change: The last change was not made: the probe was told to fail'
pss_row "the row of a setting is marked" 'setting gen.scale waits for its files'
pss_count "a notice for the bad end" 'prepare-probe: 1 setting\(s\) not saved' 1
pss_told "and one for the good end" 'FILES READY' 1
pss_pair "the next one is taken" 2 5

say "prepare step in the Mods tab: a file of the player's own"
pss_on menu-own
printf '[gen]\nassets = 1\n' > "$PSP/config.toml"
mkdir -p "$PSP/assets/sfx/own"; echo own > "$PSP/assets/sfx/own/probe.wav"
pss_tab 400 ""
pss_row "the row names it" '1 file is replaced by the mod.s own: assets/sfx/own/probe.wav '

say "prepare step in the Mods tab: a step that does not stop"
pss_mods menu-stuck; pss_disc
ps_mode hang
cp -r "$PSP" "$PSM/second-probe"
sed -i -e 's/^id .*/id      = "second-probe"/' -e 's/^\[prepare\]/[prepare]\nrequired = false/' "$PSM/second-probe/mod.toml"
rm -f "${PSM:?}/second-probe/config.toml"
OPENPETE_MODS_TOGGLE=20:prepare-probe:p,60:prepare-probe:c,64:second-probe:p pss_tab 700 ""
ps_want "it is given up, and nothing runs beside it" runs=1 abandoned=1 active_max=1
pss_row "the row says that it stops" 'step: Stopping'
ps_says "another mod's row names it" 'row census: mod second-probe step: Waiting until Prepare Probe has its files drawn'
ps_says "one that may run without files enters" 'mod:second-probe.*probe: entered, dir NULL'
ps_says "and says so" 'second-probe: notice: ON WITHOUT ITS FILES'

# pss_keys <ms> <key>...: a script that taps the keys, 400 ms apart, from that time after the start.
pss_keys() {
    local at="$1" k; shift
    for k in "$@"; do printf '%sms keydown %s\n%sms keyup %s\n' "$at" "$k" "$((at + 100))" "$k"; at=$((at + 400)); done > "$PSM/../keys"
}
say "prepare step in the pause menu"
pss_mods menu-pause; pss_disc
pss_keys 4000 Up Up Up Right Right
PREPARE_PROBE_HOLD="half:$PS_HOLD" OPENPETE_MODS_TOGGLE=20:prepare-probe:p OPENPETE_MENU_DEMO=1 \
    OPENPETE_MOUSE_INJECT="$PSM/../keys" pss_run 900
ps_says "the row shows how far the step is" 'cursor: \[MOD FILES\] = 50 OF 100'
ps_says "a press asks" 'set: \[MOD FILES\] = CANCEL\?'
ps_want "a second one cancels" runs=1 records=0
ps_silent "the mod does not enter" 'probe: entered'

say "prepare step: what the menus cost without one"
pss_mods menu-off
OPENPETE_MENU_DEMO=1 pss_run 300
ps_want "a mod that has a step and is off: one copy at the start" menu_copies=1 store_counts=0
pss_mods menu-idle
rm -rf "${PSP:?}"
pss_keys 3000 Up Up Up
OPENPETE_MENU_DEMO=1 OPENPETE_MOUSE_INJECT="$PSM/../keys" pss_run 600
ps_want "no mod has a step: nothing is copied and nothing counted" menu_copies=0 store_counts=0
ps_says "the pause menu goes from ADVANCED" 'cursor: \[ADVANCED\]'
ps_says "to FREECAM" 'cursor: \[FREECAM\]'
ps_silent "without a row for files" 'MOD FILES'

fi # part menu

if part_on kept; then

say "prepare step in a session: a library is mended"
pss_mods mended; pss_disc
cp -r "$PSP" "$PSM/second-probe"
sed -i 's/^id .*/id      = "second-probe"\ndeps = ["prepare-probe"]/' "$PSM/second-probe/mod.toml"
ps_mode fail
rm -f "${PSL:?}"
( ps_line 'second-probe" failed to start' 1; ps_mode "" ) &
OPENPETE_MODS_TOGGLE=20:second-probe:r,300:second-probe:p,600:second-probe:p pss_run 1500
ps_says "its user was held for it" 'second-probe: stays off: it needs prepare-probe'
ps_says "its user, whose own files were there all the time, enters" 'live toggle: second-probe ENABLED'

say "prepare step in a session: a request to end the game"
# pss_hup: SIGHUP to the process that holds at the step.
pss_hup() { pss_ms > "$PS_HOLD/sent"; kill -HUP "$(basename "$PS_HOLD"/step-started-* | sed 's/.*-//')"; }
# pss_quit <label>: the game ended as by a quit, soon after the signal, and left no mark.
pss_quit() {
    pss_ended "$1" "$PSRC" 0
    ps_says "$1: it is an ordinary quit" 'reason=user-quit'
}
pss_on hup-window
( ps_wait "$PS_HOLD/step-started-*"; sleep 1; pss_hup; sleep 0.5; touch "$PS_HOLD/go" ) &
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p pss_run 1500
pss_quit "SIGHUP during a step"
pss_same "SIGHUP during a step"
for form in "" ":p"; do
    pss_on "hup-headless${form/:/-}"
    ( ps_wait "$PS_HOLD/step-started-*"; sleep 1; pss_hup ) &
    PS_FRAMES=1000000 ps_boot "PREPARE_PROBE_HOLD=step:$PS_HOLD" "OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2$form"; PSRC=$?
    pss_quit "SIGHUP without a window${form:+, in the background}"
done
# The ticks are a tenth as fast: a signal after the end of the step and before the tick that takes its files.
pss_on hup-last
rm -f "${PSL:?}"
( ps_wait "$PS_HOLD/step-started-*"; touch "$PS_HOLD/go"; pss_ran; pss_hup ) &
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_CFG_APPLY=10:prepare-probe:gen.scale=2:p pss_run 200 --tick-scale 0.1
pss_quit "SIGHUP as the step ends"

say "prepare step in a session: a setting beside an edit of the sources"
for c in "goes back:gen.scale=2:p,210:prepare-probe:gen.scale=1:p" "fails:gen.fail=1:p"; do
    pss_on "beside-${c:0:4}"
    rm -f "${PSL:?}"
    n="$(tr -cd , <<< "$c" | wc -c)"; n=$((n + 1))
    # The step of the edit is held until the last Apply, and let go before it is given up.
    ( ps_line 'probe: entered' 1; sleep 1; sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
      ps_line 'config-apply schedule: .* at tick 2[0-9]*' "$n"; touch "$PS_HOLD/go" ) &
    PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MOD_HOT_RELOAD=1 OPENPETE_MODS_CFG_APPLY="200:prepare-probe:${c#*:}" pss_run 1400
    pss_same "a setting that ${c%%:*}"
    ps_says "a setting that ${c%%:*}: the edit is loaded all the same" 'probe: entered, dir .* note=note-2'
done
pss_on beside-inline
printf 'gen = { scale = 1, other = 7 }\n' > "$PSP/config.toml"; PSC="$(sha256sum < "$PSP/config.toml")"
rm -f "${PSL:?}"
( ps_line 'probe: entered' 1; sleep 1; sed -i 's/note-1/note-2/' "$PSP/src/prepare/gen.h"
  ps_line 'config-apply schedule: .* at tick 200' 1; touch "$PS_HOLD/go" ) &
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MOD_HOT_RELOAD=1 OPENPETE_MODS_CFG_APPLY=200:prepare-probe:gen.scale=2:p pss_run 1400
pss_same "a setting that config.toml cannot take"
ps_says "a setting that config.toml cannot take: the edit is loaded all the same" 'probe: entered, dir .* note=note-2'

say "prepare step in a session: the Mods tab mends what a hand broke"
pss_on mends
printf '\n[[config]]\nkey = "gen.scale"\ntype = "int"\ndefault = 1\n[[config]]\nkey = "gen.mode"\ntype = "string"\ndefault = ""\n' >> "$PSP/mod.toml"
ps_boot
rm -f "${PSL:?}"
( ps_line 'probe: entered' 1; sleep 1; sed -i 's/^scale .*/scale = 5\nmode = "fail"/' "$PSP/config.toml" ) &
OPENPETE_MODS_CFG_APPLY=300:prepare-probe:gen.other=9:p pss_run 700
ps_silent "the Apply is not dropped" 'the change is dropped'
pss_file "the running value replaces the broken one" 'scale = 1'
pss_file "and so does an empty text" 'mode = ""'
pss_pair "the mod" 2 1
pss_file "with the setting that was applied" 'other=9'

say "prepare step in a session: a setting that is not saved is told"
export OPENPETE_LOG="osd:debug,*:info"
TOLD='key=mods\.config: .*Prepare Probe: SETTING NOT SAVED'
pss_on told-fails
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.fail=1:p pss_run 300
pss_count "a step that fails: on the screen" "$TOLD" 1
pss_on told-write
OPENPETE_WRITE_FAIL=config.toml OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p pss_run 300
pss_count "a file that cannot be written: on the screen" "$TOLD" 1
pss_same "a file that cannot be written"
pss_on told-back
OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p,40:prepare-probe:gen.scale=1:p PREPARE_PROBE_HOLD="step:$PS_HOLD" pss_run 300
pss_count "a setting the player takes back: nothing to tell" "$TOLD" 0
unset OPENPETE_LOG
# An Apply comes between two ticks. One after the last tick is taken by no other.
pss_on told-last
last=0
for ((t = 28; t <= 34; t++)); do
    OPENPETE_MODS_CFG_APPLY="$t:prepare-probe:gen.other=9:p" pss_run 60
    grep -q "config-apply schedule: .* at tick $t" "$PSL" || break
    last=$t
    grep -q 'other=9' "$PSP/config.toml" && { sed -i 's/^other=9/other=7/' "$PSP/config.toml"; continue; }
    ps_says "an Apply at tick $t, which is not saved, has a line" 'prepare-probe: .*1 setting\(s\) not saved: the game ends'
done
pss_same "an Apply after the last tick, $last"

say "prepare step in a session: shaders among the new files of a change"
pss_mods change-shaders
echo prepare-probe > "$PSM/enabled.txt"
printf '\n[[material]]\nfrag    = "shaders/probe.frag"\nchannel = "moby"\n' >> "$PSP/mod.toml"
printf '[gen]\nassets = 0\n' > "$PSP/config.toml"; ps_boot
OPENPETE_MODS_CFG_APPLY=100:prepare-probe:gen.assets=1:p pss_run 700
ps_says "the new files have a shader" 'probe: shader yes$'
ps_says "which was compiled beside the game" 'glslang runs after the first tick: 0 on the sim thread, [1-9][0-9]* on the prepare worker'
# A texture filter is checked there too, and the check is one run.
pss_mods change-filter
echo prepare-probe > "$PSM/enabled.txt"
printf '\n[[filter]]\nname = "made"\nshader = "shaders/made.glsl"\nfootprint = "2x2"\npicks = 1\nsees = "nothing"\n[texture_filter.channels]\nany = "made"\n' >> "$PSP/mod.toml"
printf '[gen]\nassets = 0\n' > "$PSP/config.toml"; ps_boot
OPENPETE_MODS_CFG_APPLY=100:prepare-probe:gen.assets=4:p pss_run 700
pss_count "the new files have the texture filter: missing at the start alone" 'draws hard squares' 1
ps_says "which was checked beside the game" 'glslang runs after the first tick: 0 on the sim thread, 1 on the prepare worker'

say "prepare step in a session: a quit while the shaders of a change are compiled"
pss_on quit-compile
pss_shaders 60
rm -f "${PSL:?}"; touch "$PS_HOLD/go"
( pss_ran; sleep 1; pss_ms > "$PS_HOLD/sent"; kill -TERM "$(basename "$PS_HOLD"/step-started-* | sed 's/.*-//')" ) &
PREPARE_PROBE_HOLD="step:$PS_HOLD" OPENPETE_MODS_CFG_APPLY=20:prepare-probe:gen.scale=2:p pss_run 3000
pss_ended "a quit during a compile of 60 shaders" "$PSRC" 0
n="$(sed -n 's/.*glslang runs after the first tick: 0 on the sim thread, \([0-9]*\) on the prepare worker.*/\1/p' "$PSL")"
if [ "${n:-0}" -gt 0 ] && [ "$n" -lt 120 ]; then ok "it does not wait for the rest: $n runs"; else bad "it waits for the rest: ${n:-no} runs, want 1 to 119"; fi
pss_same "a quit during a compile"

fi # part kept

fi
fi
