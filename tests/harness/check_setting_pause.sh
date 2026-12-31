#!/usr/bin/env bash
# A setting changed while the sim is paused shows in the held scene at once.
#
# The producers read some settings as they feed a scene (LOD, field of view,
# aspect, sector visibility, fog, ...), and a paused run feeds none. The
# paused repaint re-extracts the held scene for the same instant when one of
# them changed (host_present.c paused_reextract, openpete_native_scene_stale);
# a setting the present reads by itself needs no re-extract and makes none.
#
# Windowed only, on a private Xvfb: the paused repaint returns under
# --headless. OPENPETE_PAUSE_AT_VBL pauses, OPENPETE_LIVE_SWITCH writes each
# row of ROWS through the knob table at one repaint of the pause and writes the
# first value back GAP repaints later, and OPENPETE_BOUND_CENSUS=1 prints a hash of
# the scene's vertices a compose and a line a re-extract.
# Pass, per row the producers read: one re-extract a write, another scene while
# the value stands, and the first scene again after it. Per row they do not:
# no re-extract and the same scene. A re-extract leaves guest RAM and the
# scratchpad as they were (a hash of both around it) and stores nothing in
# guest RAM on the way (OPENPETE_SUBTICK_RAM_GUARD=1).
# The occlusion cull is off: a changed field of view suspends it for two
# presents, and the scene fed then holds the sectors it would have dropped.
# Engagement: at least MIN_LINES composes under each value.
#
# Usage: tests/harness/check_setting_pause.sh [--game SLUG] [--out DIR]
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

OUT="" ARGS=()
pg_only "--game: --game= --out:" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans VBL=2600 ;;
    spyro-2) LEVEL=summer_forest VBL=2673 ;;
    spyro-3) LEVEL=sunrise_spring VBL=2773 ;;
    *) echo "[setting-pause] SKIP: no level for $GAME"; exit 64 ;;
esac
# <knob row>=<other value>/<the value of the launch>:<re-extracts a write>.
ROWS=(lod=1/0:1 fov=90/0:1 aspect=3/1:1 sector_visibility=0/1:1 hide_player=1/0:1
      vertex_precision=1/0:1 shadow_quality=1/0:1 fog=3/1:1 fog_scale=4/1:1
      dither=1/0:0 raster_quantize=2/0:0 hide_hud=1/0:0 osd=0/1:0)
GAP=30 MIN_LINES=5
op_xvfb_prefix setting-pause 1280x960
[ -x "$PG_BIN" ] || { echo "[setting-pause] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[setting-pause] SKIP: no disc at $PG_DISC"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-setting-pause.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT

switches="" at=$GAP
for r in "${ROWS[@]}"; do
    id="${r%%=*}" v="${r#*=}"; v="${v%:*}"
    switches+="${switches:+,}p$at:$id=${v%/*},p$((at + GAP)):$id=${v#*/}"
    at=$((at + 2 * GAP))
done
log="$WORK/$GAME.log"
root="$(op_sandbox_run_root)" || exit 1
op_sandbox_xdg "$root" || exit 1
op_own_run env "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
    OPENPETE_VIBRATION=0 OPENPETE_BOUND_CENSUS=1 OPENPETE_SUBTICK_RAM_GUARD=1 \
    OPENPETE_TERRAIN_OCCL=0 OPENPETE_MOBY_OCCLUSION=0 \
    OPENPETE_PAUSE_AT_VBL="$VBL,$((at + GAP)),0" OPENPETE_LIVE_SWITCH="$switches" \
    "${OP_XVFB[@]}" timeout -k 10 960 "$PG_BIN" \
    --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 \
    --vibration 0 --input-lock --background 1 --renderer vk --window 640x448 \
    "${PG_RUN_ARGS[@]}" --aspect 4:3 --lod original --fog original --sector-visibility frustum \
    --skip-to-level "$LEVEL" --frame-limit $((VBL + 30)) --max-runtime-seconds 900 </dev/null >"$log" 2>&1
rc=$?
rm -rf "${root:?}"
python3 - "$log" "$rc" "$MIN_LINES" "$GAME" "${ROWS[@]}" <<'PY'
import re
import sys
log, rc, least, game, *rows = sys.argv[1:]
text = open(log, errors="replace").read()
held = re.search(r"frame-step: paused at.*?(?=frame-step: resumed at)", text, re.S)
parts = re.split(r"live-switch: paused repaint \d+: (\S+ -> \S+)", held[0] if held else "")
fail = [] if rc == "0" else [f"the run ended with rc {rc}"]
seen = {}
for label, body in zip(["start"] + parts[1::2], parts[0::2]):
    seen[len(seen)] = (label, re.findall(r"^\[bound-census\].* scene=(\w+)", body, re.M),
                       re.findall(r"^\[paused-reextract\] frame=\d+ guest=(\w+)", body, re.M))
if len(seen) != 2 * len(rows) + 1:
    fail.append(f"VACUOUS: {len(seen) - 1} of {2 * len(rows)} writes")
    rows = []
for n, row in enumerate(rows):
    want = int(row[-1])
    before, on, off = (seen[2 * n + k] for k in range(3))
    why = []
    if any(len(s[1]) < int(least) for s in (before, on, off)):
        why.append("VACUOUS")
    else:
        if (on[1][-1] != before[1][-1]) != bool(want): why.append("the scene " + ("stayed" if want else "changed"))
        if off[1][-1] != before[1][-1]: why.append("the first scene did not come back")
    for s in (on, off):
        if s[2] != ["same"] * want: why.append(f"{s[0]}: {len(s[2])} re-extracts, guest {'/'.join(sorted(set(s[2]))) or '-'}")
    print(f"[setting-pause] {game} {row[:-2]}: re-extracts {len(on[2])}+{len(off[2])}, scene {before[1][-1:]} {on[1][-1:]} {off[1][-1:]}"
          f"{'; FAIL: ' + ', '.join(why) if why else ''}")
    fail += [row] if why else []
guard = re.search(r"RAM guard: armed_presents=(\d+).* hits=(\d+)", text)
if not guard or guard[1] == "0" or guard[2] != "0": fail.append(f"RAM guard: {guard[0] if guard else 'no line'}")
print(f"[setting-pause] {game} " + (f"FAIL: {', '.join(fail)} (log {log})" if fail else "PASS"))
sys.exit(1 if fail else 0)
PY
