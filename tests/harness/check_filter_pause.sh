#!/usr/bin/env bash
# The texture filter switched on and off while the sim is paused reaches the
# mobys of the held scene, and its terrain: the CPU walk's, which the software
# device draws, and the retained cache's, which reads a neighbour table.
#
# A producer gives its faces their texel bounds only while a filter wants
# them, and a paused run feeds no scene. The held one was fed without bounds,
# so its mobys stayed unfiltered beside filtered terrain until the next tick.
# The paused repaint re-extracts the held scene for the same instant instead
# (host_present.c paused_reextract).
#
# Windowed only, on a private Xvfb: the paused repaint returns under
# --headless. OPENPETE_PAUSE_AT_VBL pauses, OPENPETE_LIVE_SWITCH turns the
# filter on at one repaint of the pause and off at a later one, and
# OPENPETE_BOUND_CENSUS=1 prints a line a compose: the filter shown, the
# textured moby and Spyro faces, how many have no bound, a hash of the scene's
# vertices, and how far one moved since the compose before; and one of the walked
# terrain's textured triangles and those with a bound.
# Legs:
#   eager   the default, scenes produced ahead for the present thread
#   inline  OPENPETE_EAGER=0
#   cache   as eager, with the retained terrain cache forced on
#           (OPENPETE_TERRAIN_CACHE_FORCE=1); the filter goes on, off and on again
#           in the pause and stays on past the resume. That terrain filters
#           across its tiles' borders by the neighbour table alone, which a tick's
#           build publishes; the joins between records enter it over the next ones.
#           OPENPETE_TEXFILTER_NBR_CENSUS=2 prints a line a published table, and
#           after the resume compares the state built in the pause with a fresh
#           build and the published words at every build.
#   mix     as cache, the changes made by OPENPETE_FILTER_CHANNELS while the
#           setting stays at nearest: the mobys alone, the terrain alone,
#           nearest, and the terrain with the mobys, which stays past the resume.
#   kept    Spyro 1 and 3: held behind a screen of the game's own, whose last
#           tick draws no ground, by a movie (KEPT_MOVIE) that opens it. The
#           backdrop is the world as the game drew it once, at nearest, with a
#           table that lacks its joins; the filter goes on in the hold and stays.
#           check_live_freeze_backdrop.sh compares the picture.
#   own     that screen without a hold: the run goes on, and the filter goes on
#           by OPENPETE_LIVE_SWITCH at a VBL (OWN_VBL) while the game stands behind
#           it. One scene a tick (--render-fps 0), so only the tick's own commit
#           can settle the joins; the ticks slow down first, since the movie
#           leaves the filter's pipelines a second to build.
#   drag    a slider of a mod's texture filter, dragged from 1 to 0 in the pause
#           (OPENPETE_MODS_CFG_APPLY=p<n>:...), then the switch to a filter
#           without numbers. The player's screenshot is taken at 1, at 0 and after
#           the switch: the second differs from the first by MIN_MOVED pixels at
#           least, and the third is the first again, since at 1 the filter with the
#           number is the one without. Within the drag no pipeline is built and no
#           text compiled, and config.toml has the 0 once. The filter has a loop
#           that runs up to the number, so its line in the mark, gone before the
#           pause, is back ahead of the first numbers that the device reads in it.
#   dragkept  Spyro 1 and 3: the same behind the kept leg's screen, whose backdrop
#           was drawn once and has to be drawn anew. The mark is not judged: a
#           movie may open the screen before the filter is proven.
#   menu    no pause: the slider itself in the Mods tab, by a scripted mouse
#           (OPENPETE_MOUSE_INJECT). It is dragged and let go, then dragged again
#           while a key closes the menu: each time config.toml is written once,
#           within the game and not by its end.
# With interpolation off the held scene is the game render's own, which stays as
# it is until the next tick; no leg covers that.
# Pass, per leg: while the filter is shown no face and no terrain triangle lacks
# a bound, one on an odd tile aside; the pause has
# one re-extract, at the switch on (on the mix leg a second, when the filter
# reaches the terrain; with the terrain cache one more a slice of the joins
# between its tiles, until the table has them), which leaves guest RAM and the scratchpad
# as they were (a hash of both around it) and stores nothing in guest RAM on
# the way (OPENPETE_SUBTICK_RAM_GUARD=1 maps it read-only and counts); every
# compose of the pause has the same scene. An inline scene is built while its
# clock runs, so on that leg a vertex can move a little: printed, not judged.
# Where scenes are produced ahead the pause is judged from the line "eager:
# disengaged" on: between the pause's own line and that one the present thread
# still finishes a scene of the time before.
# On the cache and mix legs a sector can pass from the walk to the cache at the
# re-extract, which changes the scene's faces: not judged either.
# The cache and mix legs also pass only with exactly one neighbour table with face words
# and slots built in the pause, and its joins shown once: none means that the ground keeps the lines
# between its tiles, two that the second switch on built it again. On the mix
# leg it comes after the mobys' filter shows and before the terrain's does, and no
# filter changes after the resume. From
# the pause to the end no census line may name a difference.
# The kept leg passes when no joins stand before the filter goes on, they are
# shown once after it, the published table is right, and the hold has no more
# than KEPT_BUILDS re-extracts: no ground is built in one, so none may ask for
# the next. The own leg passes on the first three.
# Engagement: at least MIN_LINES composes ahead of the switch, with the filter
# and after it, at least MIN_FACES faces and as many terrain triangles in each,
# and ahead of the switch every one of them without a bound. On those two legs the
# re-extract has to keep sectors in the cache, in place of the walked triangles,
# and at least one build after the resume has to be compared.
#
# Usage: tests/harness/check_filter_pause.sh [--game SLUG] [--drag] [--out DIR]
#        --drag: the legs drag, dragkept and menu alone
# Exit: 0 pass, 1 failures, 64 skip (no xvfb-run, binary or disc).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh

# Unattended launcher: every run this script starts is silenced.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0

pg_only "--game: --game= --out: --drag" "$@" || exit 2
OUT="" ONLY_DRAG=0 ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --drag) ONLY_DRAG=1; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans VBL=2600 ;;
    spyro-2) LEVEL=summer_forest VBL=2673 ;;
    spyro-3) LEVEL=sunrise_spring VBL=2773 ;;
    *) echo "[filter-pause] SKIP: no level for $GAME"; exit 64 ;;
esac
MIN_LINES=5 MIN_FACES=50
# The hold's place in the movie, behind the screen: Spyro 1's pause screen draws
# the world at VBL 1667, Spyro 3's options screen at 1162. Spyro 2 keeps none so.
# OWN_VBL is the same place in the count OPENPETE_LIVE_SWITCH goes by, which
# starts anew with a level the movie skips to.
KEPT_MOVIE="" KEPT_VBL=0 KEPT_BUILDS=3 OWN_VBL=0
case "$GAME" in
    spyro-1) KEPT_MOVIE=games/spyro-1/bk2/pause-unpause.bk2 KEPT_VBL=1690 OWN_VBL=1690 ;;
    spyro-3) KEPT_MOVIE=games/spyro-3/bk2/open-options.bk2 KEPT_VBL=1740 OWN_VBL=1166 ;;
esac
op_xvfb_prefix filter-pause 1280x960
[ -x "$PG_BIN" ] || { echo "[filter-pause] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-pause] SKIP: no disc at $PG_DISC"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-pause.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# kept_verdict <log> <rc> <name>: the verdict of the kept and the own leg.
kept_verdict() {
    python3 - "$1" "$2" "$KEPT_BUILDS" "$GAME" "$3" <<'PY' || fail=1
import re
import sys
log, rc, most, game, name = sys.argv[1:6]
text = open(log, errors="replace").read()
held = re.search(r"frame-step: paused at.*?(?=frame-step: resumed at)", text, re.S)
before, pause = (text[:held.start()], held[0]) if held else ("", "")
if name == "own" and ": texture-filter -> 1" in text:   # asked for, ahead of its pipelines
    at = text.index(": texture-filter -> 1")
    before, pause = text[:at], text[at:]
made = re.findall(r"^\[paused-reextract\] frame=\d+ guest=(\w+)", pause, re.M)
tables = [len(re.findall(r"^\[tcnbr\] publish .* slots=[1-9]", t, re.M)) for t in (before, pause)]
joins = [len(re.findall(r"^\[tcnbr\] joins ", t, re.M)) for t in (before, pause)]
wrong = len(re.findall(r"^\[tcnbr\] pubcheck ", text, re.M))
why = []
if rc != "0": why.append(f"the run ended with rc {rc}")
if not tables[0] or "texture-filter -> bilinear" not in pause: why.append("VACUOUS: no table before the filter or no filter")
if joins != [0, 1]: why.append(f"joins shown {joins[0]} times before the filter and {joins[1]} after it, 0 and 1 wanted")
if name == "kept" and not made: why.append("VACUOUS: no re-extract")
if name == "kept" and len(made) > int(most) or set(made) - {"same"}: why.append(f"{len(made)} re-extracts, {most} at most, guest {'/'.join(sorted(set(made))) or '-'}")
if wrong: why.append(f"the published table is wrong {wrong} times")
print(f"[filter-pause] {game} {name}: tables before the filter {tables[0]}, joins shown after it {joins[1]}, re-extracts {len(made)}"
      f"{'; FAIL: ' + ', '.join(why) + f' (log {log})' if why else ''}")
sys.exit(1 if why else 0)
PY
}

# leg <name>: one run, judged from its census lines between the pause and the resume.
leg() {
    local name="$1" log="$WORK/$GAME-$1.log" root rc eager=1 pause=300 past=30 limit=900
    local switch=p20:texture-filter=1,p200:texture-filter=0
    local -a cache=()
    [ "$name" = inline ] && eager=0
    if [ "$name" = cache ] || [ "$name" = mix ]; then
        # The filtered terrain pipelines take a software device longer to build,
        # and the census prints its totals every 512 terrain builds.
        # Its 2200 presents take a quarter of an hour on a loaded machine.
        pause=1500 past=700 limit=3000
        switch=p20:texture-filter=1,p600:texture-filter=0,p1000:texture-filter=1
        cache=(OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_TERRAIN_GPU_CENSUS=1 OPENPETE_TEXFILTER_NBR_CENSUS=2)
    fi
    if [ "$name" = mix ]; then
        switch=
        cache+=("OPENPETE_FILTER_CHANNELS=any:nearest;p20=moby:bilinear;p400=terrain:bilinear;p800=any:nearest;p1100=terrain:bilinear,moby:bilinear;$((VBL + 1))=terrain:bilinear,moby:bilinear")
    fi
    local -a scene=("${PG_RUN_ARGS[@]}" --skip-to-level "$LEVEL")
    local at="$VBL"
    local -a hold
    if [ "$name" = kept ] || [ "$name" = own ]; then
        at="$KEPT_VBL" switch=p20:texture-filter=1 eager=0
        scene=("${PG_RUN_ARGS[@]}" --bk2 "$KEPT_MOVIE")
        cache=(OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_TEXFILTER_NBR_CENSUS=2)
        if [ "$name" = own ]; then
            switch="$((OWN_VBL - 5)):tick_scale=0.05,$OWN_VBL:texture-filter=1"
            scene+=(--render-fps 0)
        fi
    fi
    hold=("OPENPETE_PAUSE_AT_VBL=$at,$pause,0")
    [ "$name" = own ] && hold=()
    root="$(op_sandbox_run_root)" || exit 1
    op_sandbox_xdg "$root" || exit 1
    op_own_run env "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_VIBRATION=0 OPENPETE_BOUND_CENSUS=1 OPENPETE_SUBTICK_RAM_GUARD=1 "${hold[@]+"${hold[@]}"}" \
        OPENPETE_LIVE_SWITCH="$switch" "OPENPETE_EAGER=$eager" OPENPETE_TEXFILTER_NBR_CENSUS=1 "${cache[@]+"${cache[@]}"}" \
        "${OP_XVFB[@]}" timeout -k 10 $((limit + 60)) "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 \
        --vibration 0 --input-lock --background 1 --renderer vk --window 640x448 \
        "${scene[@]}" --texture-filter nearest \
        --frame-limit $((at + past)) --max-runtime-seconds "$limit" </dev/null >"$log" 2>&1
    rc=$?
    rm -rf "${root:?}"
    { [ "$name" = kept ] || [ "$name" = own ]; } && { kept_verdict "$log" "$rc" "$name"; return; }
    python3 - "$log" "$name" "$rc" "$MIN_LINES" "$MIN_FACES" "$GAME" <<'PY' || fail=1
import itertools
import re
import sys
log, name, rc, least, faces, game = sys.argv[1:7]
text = open(log, errors="replace").read()
held = re.search(r"frame-step: paused at.*?(?=frame-step: resumed at)", text, re.S)
stopped = text.find("eager: disengaged", held.start(), held.end()) if held else -1
if stopped >= 0: held = re.compile(r".*?(?=frame-step: resumed at)", re.S).match(text, stopped)
rows = re.findall(r"^\[bound-census\] frame=\d+ shown=(\d+) faces=(\d+) bare=(\d+) scene=(\w+) moved=(\S+)", held[0] if held else "", re.M)
rows = [(int(s), int(f), int(b), h, float(m)) for s, f, b, h, m in rows]
kinds = re.findall(r"^\[(bound-census|walk-bound)\]", held[0] if held else "", re.M)   # a compose prints both, in this order
split = kinds[:1] == ["walk-bound"]        # the pause's line fell between the two of a compose
if kinds[-1:] == ["bound-census"]: rows.pop()      # and so the resume's
ground = [tuple(map(int, g)) for g in re.findall(r"^\[walk-bound\] frame=\d+ shown=(\d+) tris=(\d+) word=(\d+) odd=(\d+)", held[0] if held else "", re.M)][split:]
sharp = max((t - w - o for s, t, w, o in ground if s), default=0)
runs = [(k, list(g)) for k, g in itertools.groupby(rows, key=lambda r: r[0] != 0)]   # the pause by the filter shown
shown = [f"{'on' if k else 'off'} {len(g)}" for k, g in runs]
want = [False, True, False] + [True] * (name in ("cache", "mix"))
bare = max((r[2] for r in rows if r[0]), default=0)
scenes = len({r[3] for r in rows})
moved = [r[4] for r in rows[1:]]
why = []
if rc != "0": why.append(f"the run ended with rc {rc}")
if [k for k, _ in runs] != want or any(len(g) < int(least) for _, g in runs) or any(r[1] < int(faces) for r in rows) or not all(r[2] == r[1] for r in rows[:1]):
    why.append("VACUOUS")
if len(ground) != len(rows) or (name not in ("cache", "mix") and any(g[1] < int(faces) for g in ground)) or any(g[2] for g in ground[:1]):
    why.append("VACUOUS: the walked terrain")
if sharp: why.append("walked terrain without a bound under the filter")
made = re.findall(r"^\[paused-reextract\] frame=\d+ guest=(\w+)", held[0] if held else "", re.M)
guard = re.search(r"RAM guard: armed_presents=(\d+).* hits=(\d+)", text)
# Past the first table the scene is built again a slice of its tiles' joins at a time. The census of each leg counts them.
slices = sum(int(n) for n in re.findall(r"^\[tcnbr\] joins .* builds=(\d+) ", held[0] if held else "", re.M))
# A publish the device thread kept from being taken is made again by one more build ("late").
slices += len(re.findall(r"^\[tcnbr\] late ", held[0] if held else "", re.M))
if made != ["same"] * (1 + (name == "mix") + slices): why.append(f"{len(made)} re-extracts in the pause, guest {'/'.join(sorted(set(made))) or '-'}")
if not guard or guard[1] == "0" or guard[2] != "0": why.append(f"RAM guard: {guard[0] if guard else 'no line'}")
if bare: why.append("faces without a bound under the filter")
if name == "eager" and scenes != 1: why.append("the held scene changed")
nbr = ""
if name in ("cache", "mix"):
    # The neighbour table: built once in the pause, its joins shown once, right for the ticks after it.
    pause = held[0] if held else ""
    tail = text[held.end():] if held else ""
    kept = max((int(s) for s in re.findall(r"^\[tgpu-cen f=\d+\] sub=1 secs=(\d+)", pause, re.M)), default=0)
    sizes = re.findall(r"^\[tcnbr\] publish .* faces_word=(\d+) slots=(\d+) .* face_pass=-1 ", pause, re.M)
    joins = len(re.findall(r"^\[tcnbr\] joins ", pause, re.M))
    tables = sum(int(w) > 0 and int(s) > 0 for w, s in sizes)
    total = re.findall(r"^\[tcnbr\] \w+ ticks=\d+ builds=(\d+) .* full=(\d+) .* pub_checks=\d+ pub_bad=(\d+)", tail, re.M)
    builds, full, wrong = map(int, total[-1]) if total else (0, 0, 0)
    for m in re.findall(r"^\[tcnbr\] check frame=\d+ faces=(\d+) fresh=(\d+) keys_differ=(\d+) .* words_differ=(\d+) words_anim=\d+ slots_wrong=(\d+) used_differ=(\d+)", pause + tail, re.M):
        wrong += m[0] != m[1] or any(int(v) for v in m[2:])
    wrong += len(re.findall(r"^\[tcnbr\] pubcheck ", pause + tail, re.M))
    if not kept: why.append("VACUOUS: the terrain cache drew no sector")
    if builds <= full: why.append("VACUOUS: no build after the pause was compared")
    if tables != 1 or joins != 1: why.append(f"{tables} neighbour tables and {joins} times joins in the pause, 1 of each wanted")
    if name == "mix":
        order = [m[1] or "table" for m in re.finditer(r"texture-filter -> (\S+)|^\[tcnbr\] publish .* faces_word=[1-9]\d* slots=[1-9].* face_pass=-1 ", pause, re.M)]
        if order[:3] != ["moby:bilinear", "table", "terrain:bilinear"]: why.append(f"filters and table in the pause: {', '.join(order) or 'none'}")
        later = re.findall(r"texture-filter -> (\S+)", tail)
        if later: why.append(f"the filter changed after the resume: {', '.join(later)}")
    if wrong: why.append("the neighbour table differs from a fresh one")
    nbr = f"; cached sectors {kept}, neighbour tables in the pause {tables}, builds compared {builds - full} (whole builds {full}), differing {wrong}"
print(f"[filter-pause] {game} {name}: composes {', '.join(shown)}; faces {rows[0][1] if rows else 0}, "
      f"without a bound under the filter {bare}; walked terrain {ground[0][1] if ground else 0}, {sharp}; scenes in the pause {scenes}{f' (moved {max(moved, default=0)} px)' if name == 'inline' else ''}, re-extracts {len(made)}, "
      f"stores into guest RAM {guard[2] if guard else '-'}{nbr}{'; FAIL: ' + ', '.join(why) + f' (log {log})' if why else ''}")
sys.exit(1 if why else 0)
PY
}
MIN_MOVED=2000
MENU_KEY=M   # opens the dev overlay, and closes it when it is let go

# drag_mod <dir>: the example's bilinear, drawn back towards the nearest texel by a slider, and the example.
drag_mod() {
    mkdir -p "$1"
    cp -r mods/filter-example "$1/filter-example"
    rm -rf "${1:?}/filter-example/.build"
    cp -r "$1/filter-example" "$1/filter-slider"
    sed -i 's/^id .*/id = "filter-slider"/; s/^name    = .*/name = "filter-slider"/; s/^label = .*/label = "slider"/; s/^picks .*/&\nparams = { softness = "look.softness" }/' "$1/filter-slider/mod.toml"
    printf '\n[[config]]\nkey = "look.softness"\ntype = "float"\ndefault = 1.0\nmin = 0.0\nmax = 1.0\n' >> "$1/filter-slider/mod.toml"
    sed -i 's/^{$/{\n    f = mix(step(0.5, f), f, softness);\n    for (float i = 1.0; i < softness; i *= 2.0) f *= 1.0;/' "$1/filter-slider/shaders/smooth.glsl"
    printf 'filter-example\nfilter-slider\n' > "$1/enabled.txt"
}

# drag_leg <name>: the slider under a pause.
drag_leg() {
    local name="$1" dir="$WORK/$GAME-$1" log="$WORK/$GAME-$1.log" at=$((VBL + 600)) root rc i steps="" eager=1   # past the level's start: a new filter is proven by then
    local -a scene=("${PG_RUN_ARGS[@]}" --skip-to-level "$LEVEL")
    [ "$name" = drag ] || { at="$KEPT_VBL" eager=0; scene=("${PG_RUN_ARGS[@]}" --bk2 "$KEPT_MOVIE"); }
    rm -rf "${dir:?}"
    drag_mod "$dir/mods"
    for i in 1 2 3 4 5 6 7 8 9; do steps+="p$((60 + i)):filter-slider:look.softness=0.$((10 - i)):l,"; done
    root="$(op_sandbox_run_root)" || exit 1
    op_sandbox_xdg "$root" || exit 1
    op_own_run env "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_VIBRATION=0 OPENPETE_LOG=mods:debug "OPENPETE_PAUSE_AT_VBL=$at,900,0" "OPENPETE_EAGER=$eager" \
        "OPENPETE_MODS_CFG_APPLY=${steps}p70:filter-slider:look.softness=0:s" \
        "OPENPETE_LIVE_SWITCH=p40:screenshot=1,p120:screenshot=1,p160:texture_filter=mod:filter-example,p800:screenshot=1" \
        "${OP_XVFB[@]}" timeout -k 10 1260 "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 \
        --vibration 0 --input-lock --background 1 --renderer vk --window 640x448 --mods-dir "$dir/mods" \
        "${scene[@]}" --texture-filter mod:filter-slider \
        --frame-limit $((at + 30)) --max-runtime-seconds 1200 </dev/null >"$log" 2>&1
    rc=$?
    find "$root" -name 'openpete-*.png' -exec cp -p -t "$dir" {} +
    rm -rf "${root:?}"
    python3 - "$log" "$rc" "$dir" "$MIN_MOVED" "$GAME" "$name" <<'PY' || fail=1
import re
import sys
from pathlib import Path
import numpy as np
from PIL import Image
log, rc, at, least, game, name = sys.argv[1:7]
text = open(log, errors="replace").read()
held = re.search(r"frame-step: paused at.*?(?=frame-step: resumed at)", text, re.S)
pause = held[0] if held else ""
first, last = pause.find("look.softness=0.9 dragged at paused repaint"), pause.find("texture_filter -> mod:filter-example")
drag = pause[first:last] if 0 <= first < last else ""
files = sorted(Path(at).glob("openpete-*.png"), key=lambda p: p.stat().st_mtime_ns)
why = []
if rc != "0": why.append(f"the run ended with rc {rc}")
if len(re.findall(r"look\.softness=\S+ (?:dragged|let go) at paused repaint", drag)) != 10: why.append("VACUOUS: not ten steps in the pause")
if re.search(r"rebuilt [1-9]\d* pipelines|texture filter table|pipelines re-baked", drag): why.append("the drag built pipelines or a table")
if len(re.findall(r"filter-slider: config\.toml: 1 key\(s\) written", text)) != 1: why.append("config.toml not written once")
saved = Path(at, "mods/filter-slider/config.toml")
if not saved.exists() or not re.search(r"^softness = 0(\.0)?$", saved.read_text(), re.M): why.append("the last value is not in config.toml")
lines = [int(n) for n in re.findall(r"texture filter mark: (\d+) line", text[:held.start() if held else 0])]
if name == "drag" and (not lines or lines[-1] or max(lines) < 1): why.append(f"VACUOUS: the mark ahead of the pause: {lines or 'no line of the log'}")
events = re.findall(r"(texture filter mark: 1 line|draws with the numbers )", drag)
if events.count("draws with the numbers ") < 2: why.append("VACUOUS: the device read no new numbers")
if name == "drag" and events[:1] != ["texture filter mark: 1 line"]: why.append("a new value of a number that a loop runs up to was read before its mark stood")
if re.search(r"given to glslang", drag) or not re.search(r"glslang runs after the first tick: 0 on the sim thread, 0 on the prepare worker", text): why.append("a text was compiled in the game")
moved = back = -1
if len(files) != 3: why.append(f"{len(files)} pictures, 3 wanted")
else:
    one, none, other = (np.asarray(Image.open(p).convert("RGB")).astype(int) for p in files)
    moved, back = (int((np.abs(one - x).max(2) > 0).sum()) for x in (none, other))
    if moved < int(least): why.append(f"the picture moved by {moved} px, {least} wanted")
    if back: why.append(f"{back} px between the filter without numbers and the one whose number makes it the same")
print(f"[filter-pause] {game} {name}: the slider moves {moved} px, the filter without numbers after it differs in {back}{'; FAIL: ' + ', '.join(why) + f' (log {log})' if why else ''}")
sys.exit(1 if why else 0)
PY
}

# menu_leg: the slider under the mouse. The panel stands where it does without an openpete.toml, the slider's row is the only one of the only mod.
menu_leg() {
    local dir="$WORK/$GAME-menu" log="$WORK/$GAME-menu.log" root rc
    rm -rf "${dir:?}"
    drag_mod "$dir/mods"
    echo filter-slider > "$dir/mods/enabled.txt"
    printf '%s\n' "20000ms move 390 158" "20600ms down left" "21200ms move 300 158" "21800ms move 100 158" "22600ms up left" \
        "24000ms move 100 158" "24600ms down left" "25200ms move 200 158" "25800ms move 300 158" "26600ms keydown $MENU_KEY" "27200ms keyup $MENU_KEY" \
        "29000ms up left" "36000ms close" > "$dir/mouse"
    root="$(op_sandbox_run_root)" || exit 1
    op_sandbox_xdg "$root" || exit 1
    op_own_run env "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_VIBRATION=0 OPENPETE_LOG=mods:debug "OPENPETE_MOUSE_INJECT=$dir/mouse" \
        "${OP_XVFB[@]}" timeout -k 10 300 "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 \
        --vibration 0 --input-lock --background 1 --renderer vk --window 1280x896 --mods-dir "$dir/mods" \
        "${PG_RUN_ARGS[@]}" --skip-to-level "$LEVEL" --texture-filter mod:filter-slider --devui-open 1 \
        --max-runtime-seconds 240 </dev/null >"$log" 2>&1
    rc=$?
    rm -rf "${root:?}"
    python3 - "$log" "$rc" "$dir" "$GAME" <<'PY' || fail=1
import re
import sys
from pathlib import Path
log, rc, at, game = sys.argv[1:5]
text = open(log, errors="replace").read()
when = lambda what: [float(m) for m in re.findall(r"^\s*([\d.]+) \[\w+ *\] " + what, text, re.M)]
saved, end = when(r"mod:filter-slider: config\.toml: 1 key\(s\) written"), when(r"mods: glslang runs after the first tick")
drawn = re.findall(r"draws with the numbers (\w+)", text)
file = Path(at, "mods/filter-slider/config.toml")
value = re.search(r"^softness = ([\d.]+)$", file.read_text(), re.M) if file.exists() else None
why = []
if rc != "0": why.append(f"the run ended with rc {rc}")
if len(set(drawn)) < 3: why.append(f"VACUOUS: the picture had {len(set(drawn))} values of the slider, the start's among them")
if len(saved) != 2: why.append(f"config.toml written {len(saved)} times, once for each drag wanted")
if not end or len(saved) == 2 and end[0] - saved[1] < 3: why.append("the second value was saved by the end of the game")
if not value or not .6 < float(value[1]) < .85: why.append(f"config.toml has {value[1] if value else 'no value'}, the place of the second drag wanted")
print(f"[filter-pause] {game} menu: {len(set(drawn))} values drawn, saved {len(saved)} times, at last {value[1] if value else '-'}{'; FAIL: ' + ', '.join(why) + f' (log {log})' if why else ''}")
sys.exit(1 if why else 0)
PY
}

[ "$ONLY_DRAG" = 1 ] || {
leg eager
leg inline
leg cache
leg mix
[ -z "$KEPT_MOVIE" ] || { leg kept; leg own; }
}
drag_leg drag
[ -z "$KEPT_MOVIE" ] || drag_leg dragkept
menu_leg
[ "$fail" = 0 ] && echo "[filter-pause] $GAME PASS" || echo "[filter-pause] $GAME FAIL"
exit "$fail"
