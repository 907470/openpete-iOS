#!/usr/bin/env bash
# The texture filter switched on and off while the sim is paused reaches the
# mobys of the held scene, and its terrain, which the software device draws by
# the CPU walk.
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
# With interpolation off the held scene is the game render's own, which stays as
# it is until the next tick; no leg covers that.
# Pass, per leg: while the filter is shown no face and no terrain triangle lacks
# a bound, one on an odd tile aside; the pause has
# one re-extract, at the switch on, which leaves guest RAM and the scratchpad
# as they were (a hash of both around it) and stores nothing in guest RAM on
# the way (OPENPETE_SUBTICK_RAM_GUARD=1 maps it read-only and counts); every
# compose of the pause has the same scene. An inline scene is built while its
# clock runs, so on that leg a vertex can move a little: printed, not judged.
# Engagement: at least MIN_LINES composes ahead of the switch, with the filter
# and after it, at least MIN_FACES faces and as many terrain triangles in each,
# and ahead of the switch every one of them without a bound.
#
# Usage: tests/harness/check_filter_pause.sh [--game SLUG] [--out DIR]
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
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 64
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans VBL=2600 ;;
    spyro-2) LEVEL=summer_forest VBL=2673 ;;
    spyro-3) LEVEL=sunrise_spring VBL=2773 ;;
    *) echo "[filter-pause] SKIP: no level for $GAME"; exit 64 ;;
esac
MIN_LINES=5 MIN_FACES=50
op_xvfb_prefix filter-pause 1280x960
[ -x "$PG_BIN" ] || { echo "[filter-pause] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-pause] SKIP: no disc at $PG_DISC"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-pause.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

# leg <name>: one run, judged from its census lines between the pause and the resume.
leg() {
    local name="$1" log="$WORK/$GAME-$1.log" root rc eager=1
    [ "$name" = inline ] && eager=0
    root="$(op_sandbox_run_root)" || exit 1
    op_sandbox_xdg "$root" || exit 1
    op_own_run env "OPENPETE_SANDBOX=$root" "OPENPETE_CARD_DIR=$root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_VIBRATION=0 OPENPETE_BOUND_CENSUS=1 OPENPETE_SUBTICK_RAM_GUARD=1 OPENPETE_PAUSE_AT_VBL="$VBL,300,0" \
        OPENPETE_LIVE_SWITCH=p20:texture-filter=1,p200:texture-filter=0 "OPENPETE_EAGER=$eager" \
        "${OP_XVFB[@]}" timeout -k 10 960 "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 \
        --vibration 0 --input-lock --background 1 --renderer vk --window 640x448 \
        "${PG_RUN_ARGS[@]}" --texture-filter nearest --skip-to-level "$LEVEL" \
        --frame-limit $((VBL + 30)) --max-runtime-seconds 900 </dev/null >"$log" 2>&1
    rc=$?
    rm -rf "${root:?}"
    python3 - "$log" "$name" "$rc" "$MIN_LINES" "$MIN_FACES" "$GAME" <<'PY' || fail=1
import re
import sys
log, name, rc, least, faces, game = sys.argv[1:7]
text = open(log, errors="replace").read()
held = re.search(r"frame-step: paused at.*?(?=frame-step: resumed at)", text, re.S)
rows = re.findall(r"^\[bound-census\] frame=\d+ shown=(\d+) faces=(\d+) bare=(\d+) scene=(\w+) moved=(\S+)", held[0] if held else "", re.M)
rows = [(int(s), int(f), int(b), h, float(m)) for s, f, b, h, m in rows]
ground = [tuple(map(int, g)) for g in re.findall(r"^\[walk-bound\] frame=\d+ shown=(\d+) tris=(\d+) word=(\d+) odd=(\d+)", held[0] if held else "", re.M)]
sharp = max((t - w - o for s, t, w, o in ground if s), default=0)
on = [i for i, r in enumerate(rows) if r[0]]
part = {"before": rows[:on[0]] if on else rows, "on": [rows[i] for i in on], "after": rows[on[-1] + 1:] if on else []}
bare = max((r[2] for r in part["on"]), default=0)
scenes = len({r[3] for r in rows})
moved = [r[4] for r in rows[1:]]
why = []
if rc != "0": why.append(f"the run ended with rc {rc}")
if any(len(p) < int(least) for p in part.values()) or any(r[1] < int(faces) for r in rows) or not all(r[2] == r[1] for r in part["before"][:1]):
    why.append("VACUOUS")
if len(ground) != len(rows) or any(g[1] < int(faces) for g in ground) or any(g[2] for g in ground[:1]):
    why.append("VACUOUS: the walked terrain")
if sharp: why.append("walked terrain without a bound under the filter")
made = re.findall(r"^\[paused-reextract\] frame=\d+ guest=(\w+)", held[0] if held else "", re.M)
guard = re.search(r"RAM guard: armed_presents=(\d+).* hits=(\d+)", text)
if made != ["same"]: why.append(f"{len(made)} re-extracts in the pause, guest {'/'.join(sorted(set(made))) or '-'}")
if not guard or guard[1] == "0" or guard[2] != "0": why.append(f"RAM guard: {guard[0] if guard else 'no line'}")
if bare: why.append("faces without a bound under the filter")
if name != "inline" and scenes != 1: why.append("the held scene changed")
print(f"[filter-pause] {game} {name}: composes {', '.join(f'{k} {len(p)}' for k, p in part.items())}; faces {rows[0][1] if rows else 0}, "
      f"without a bound under the filter {bare}; walked terrain {ground[0][1] if ground else 0}, {sharp}; scenes in the pause {scenes}{f' (moved {max(moved, default=0)} px)' if name == 'inline' else ''}, re-extracts {len(made)}, "
      f"stores into guest RAM {guard[2] if guard else '-'}{'; FAIL: ' + ', '.join(why) + f' (log {log})' if why else ''}")
sys.exit(1 if why else 0)
PY
}
leg eager
leg inline
[ "$fail" = 0 ] && echo "[filter-pause] $GAME PASS" || echo "[filter-pause] $GAME FAIL"
exit "$fail"
