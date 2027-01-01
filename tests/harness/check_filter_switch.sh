#!/usr/bin/env bash
# The player steps through the TEX FILTER row faster than the graphics driver
# compiles: mods' filters, the engine's and nearest in turn, with two mods'
# materials on the mobys and on the ground. Windowed runs, where nothing waits
# for a compile.
#
# Legs:
#   fast      the steps above
#   together  one step from a mod's filter that leaves the mobys out, two filters
#             at once, to one for every surface, each with time to be compiled
#   back      to and fro between two mods' filters, bilinear and nearest, then the
#             chosen mod switched off and on, as the mod list does it
#   own       through all that the engine brings (sharp-bilinear, jinc2, xbr,
#             bilinear, nearest) and two mods' filters, each with time to be
#             compiled, and back to some of them
# Pass of leg fast: the filter drawn last is the one chosen last, and every pipeline of the
# mods' materials holds an object of it when the run ends (the "filtered
# materials at the end" line, counted from the objects); no pipeline failed; no
# more rebuilds that build nothing than there were changes, nor more switches
# that only give the forms out anew; no step held the
# display thread for longer than a quarter of a second beyond the first use of
# a file; the mark against a filter that stops the game is gone at the end; the
# run ends by itself.
# Pass of leg together: the same, and the surfaces that drew two filters, which
# keep a form each until every material draws the new one, are put together then,
# once, by a switch that compiles nothing.
# Pass of leg back: the same, and a filter that was drawn before is drawn again
# without a set of modules being prepared, from the cache or by a compile: the
# count each change logs grows at the first change to each filter alone. Of leg
# own: the same.
# Engagement of leg fast: at least one step came while the one before was still being
# compiled, at least four different filters were drawn, and materials have
# pipelines at the end. Of leg together: the two filters were drawn, then the one.
# Of legs back and own: every step was drawn, and both filters had sets prepared.
#
# Usage: tests/harness/check_filter_switch.sh [--game SLUG] [--leg fast|together|back|own]... [--out DIR]
# Exit: 0 pass, 1 failures, 2 a wrong call, 3 vacuous, 64 skip (no binary, disc or Xvfb).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh

pg_only "--game: --game= --leg: --out:" "$@" || exit 2
OUT="" LEGS="" ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --leg)
            case "$2" in fast|together|back|own) LEGS="$LEGS $2" ;; *) echo "[filter-switch] no leg $2" >&2; exit 2 ;; esac
            shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans V=1900 ;;
    spyro-2) LEVEL=glimmer V=2600 ;;
    spyro-3) LEVEL=sunrise_spring V=1900 ;;
    *) echo "[filter-switch] SKIP: no level for $GAME"; exit 64 ;;
esac
op_xvfb_prefix filter-switch 1280x960
[ -x "$PG_BIN" ] || { echo "[filter-switch] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-switch] SKIP: no disc at $PG_DISC"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-switch.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
MODS="$WORK/mods"
rm -rf "${WORK:?}/mods" "${WORK:?}/box"
mkdir -p "$MODS"
: > "$MODS/enabled.txt"
for m in mat-chain-a mat-chain-b mat-chain-ter-a filter-example; do
    cp -r "mods/$m" "$MODS/$m"
    rm -rf "${MODS:?}/$m/.build"
    echo "$m" >> "$MODS/enabled.txt"
done
# Four more, whose weights differ, so that each is another filter; the last leaves the mobys out.
for k in 2 3 4 5; do
    cp -r "$MODS/filter-example" "$MODS/filter-$k"
    sed -i "s/^id .*/id = \"filter-$k\"/; s/^label = .*/label = \"FILTER $k\"/" "$MODS/filter-$k/mod.toml"
    sed -i "s/= f\.x \* f\.y;/= f.x * f.y * 0.$k;/" "$MODS/filter-$k/shaders/smooth.glsl"
    echo "filter-$k" >> "$MODS/enabled.txt"
done
echo 'moby = "none"' >> "$MODS/filter-5/mod.toml"

# Fast steps, then slow ones, each with the time that a loaded machine takes to
# compile, then to and fro.
A=$((V + 620)) B=$((V + 1420)) C=$((V + 3020)) END=$((V + 5820))
T="$((V + 60)):texture_filter=mod:filter-2,$((V + 63)):texture_filter=mod:filter-3,$((V + 66)):texture_filter=mod:filter-4"
T+=",$A:texture_filter=bilinear,$((A + 3)):texture_filter=mod:filter-2,$B:texture_filter=nearest"
T+=",$C:texture_filter=mod:filter-3,$((C + 2)):texture_filter=mod:filter-example,$((C + 4)):texture_filter=mod:filter-3,$((C + 6)):texture_filter=mod:filter-4"
# run_leg <leg> <steps> <last VBL> [NAME=VALUE...]: one windowed run and its verdict; returns what the check exits with.
run_leg() {
    local leg="$1" steps="$2" end="$3" log="$WORK/$GAME-$1.log" rc mark left
    shift 3
    op_sandbox_xdg "$WORK/box" || exit 1
    # What a run is claimed at (scripts/lib/mem_claim.sh), far above its class: the
    # driver compiles inside the game, and the software device keeps what it built
    # for each filter.
    op_mem_claim 2100 "a game that changes its filter" || exit $?
    op_own_run env "OPENPETE_SANDBOX=$WORK/box" "OPENPETE_CARD_DIR=$WORK/box/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        OPENPETE_VIBRATION=0 OPENPETE_LOG=mods:debug "OPENPETE_LIVE_SWITCH=$steps" "$@" "${OP_XVFB[@]}" timeout -k 10 1500 "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 --vibration 0 --input-lock --background 1 --renderer vk \
        --window 640x448 "${PG_RUN_ARGS[@]}" --mods-dir "$MODS" --texture-filter mod:filter-example --skip-to-level "$LEVEL" \
        --frame-limit "$end" --max-runtime-seconds 1400 </dev/null >"$log" 2>&1
    rc=$?
    op_mem_release
    mark="$WORK/box/state/openpete/texture-filter.mark"
    left=0
    [ -e "$mark" ] && left=1
    python3 - "$log" "$GAME" "$rc" "$left" "$leg" <<'PY'
import re
import sys

log, game, rc, left, leg = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
game += ", leg " + leg
text = open(log, errors="replace").read()
key = dict(re.findall(r'mods: (filter-\S+): texture filter "smooth" has the key ([0-9a-f]{8})', text))
name = {v: k for k, v in key.items()}
name.update((k[:8], n) for n, k in re.findall(r'\.builtin = "([^"]+)".*?\.key = "([0-9a-f]{64})"', open("core/mods/mod_filter_builtin.c").read(), re.S))
# A table of two filters is told channel by channel, and the line may be cut off: its first filter names it.
drawn = [f"{name.get(k, '?')} on a part" if part else name.get(k, "?") if k else w
         for w, part, k in re.findall(r"texture-filter -> ((?:(\w+:)?mod filter ([0-9a-f]{8}))|\S+)", text)]
sets = [tuple(map(int, m)) for m in re.findall(r"rebuilt (\d+) pipelines \((\d+) failed.*?(\d+) request\(s\)", text)]
idle = len(re.findall(r"rebuilt 0 pipelines \(0 failed.*; 0 compiles", text))
anew = len(re.findall(r"the pipelines' forms are given out anew, nothing compiled", text))
owner = [float(x) for x in re.findall(r"display owner ([\d.]+) ms", text)]
end = re.search(r"filtered materials at the end: (\d+) form\(s\) of their pipelines draw the filter, (\d+) do not", text)
filtered, plain = (int(end[1]), int(end[2])) if end else (0, 0)
bad = []
if rc:
    bad.append(f"exit {rc}")
if len(key) != 5:
    bad.append(f"{len(key)} filters have a key, not 5")
if not drawn or drawn[-1] != "filter-4":
    bad.append(f"drawn last: {drawn[-1] if drawn else 'nothing'}, not filter-4")
if sum(f for _, f, _ in sets):
    bad.append(f"{sum(f for _, f, _ in sets)} pipelines failed")
if not end:
    bad.append("no line says how the materials ended")
if plain:
    bad.append(f"{plain} form(s) of materials' pipelines end without the filter, {filtered} with it")
if owner and max(owner) > 250:
    bad.append(f"a change held the display thread for {max(owner):.0f} ms")
if idle > len(drawn):
    bad.append(f"{idle} rebuilds built nothing, in {len(drawn)} changes")
if anew > len(drawn):
    bad.append(f"the forms were given out anew {anew} times, in {len(drawn)} changes")
engaged = drawn[-2:] == ["filter-5 on a part", "filter-4"]
if leg == "together" and engaged and anew != 1:
    bad.append(f"two filters became one, and the forms were given out anew {anew} times, not once")
sets_made = [int(n) for n in re.findall(r"module sets prepared so far: (\d+)", text)]
BACK = {"back": ["filter-example", "filter-2", "filter-example", "bilinear", "filter-2", "nearest", "filter-4", "nearest", "filter-4"],
        "own": ["filter-example", "sharp-bilinear", "jinc2", "xbr", "bilinear", "jinc2", "filter-2", "xbr", "nearest", "sharp-bilinear", "filter-4"]}.get(leg, [])
went = BACK and drawn[-len(BACK):] == BACK and len(sets_made) == len(drawn)
if went:
    first, again = sets_made[-len(BACK):], drawn[-len(BACK):]
    for i in range(1, len(BACK)):
        if first[i] != first[i - 1] and again[i] in again[:i]:
            bad.append(f"step {i}, to {again[i]}, prepared {first[i] - first[i - 1]} set(s) of modules anew")
if left:
    bad.append("the mark is still there")
print(f"[filter-switch] {game}: drawn: {' -> '.join(drawn)}; {len(sets)} rebuilds, {idle} of them of nothing, forms given out anew {anew} times, display thread at most {max(owner, default=0):.1f} ms; at the end {filtered} form(s) of materials' pipelines draw the filter")
if bad:
    print(f"[filter-switch] {game}: FAIL: " + "; ".join(bad) + f" (log {log})")
    sys.exit(1)
if leg == "together" and not engaged:
    print(f"[filter-switch] {game}: VACUOUS: the two filters at once, then the one, were not drawn")
    sys.exit(3)
if BACK and not (went and sets_made[-len(BACK)] > 0 and first[1] > first[0]):
    print(f"[filter-switch] {game}: VACUOUS: not every step was drawn, or no filter had modules prepared: {drawn}, {sets_made}")
    sys.exit(3)
steps = 11
ended = "openpete-exit: reason=frame-limit " in text
if not ended or len(sets) < len(set(drawn)) - 1 or len(owner) < len(sets) or not filtered:
    print(f"[filter-switch] {game}: VACUOUS: {len(sets)} rebuilds with {len(owner)} times of the display thread for {len(set(drawn))} filters, {filtered} form(s) of materials with the filter, {'the run ended at its limit' if ended else 'no end of the run'}")
    sys.exit(3)
if leg == "fast" and (len(set(drawn)) < 4 or len(drawn) >= steps or not filtered):
    print(f"[filter-switch] {game}: VACUOUS: {len(set(drawn))} filters drawn in {len(drawn)} changes of {steps}, {filtered} form(s) of materials")
    sys.exit(3)
print(f"[filter-switch] {game}: PASS")
PY
}
# leg_on <leg>: whether it is to run.
leg_on() { [ -z "$LEGS" ] || [[ "$LEGS " == *" $1 "* ]]; }
fast=0 together=0 back=0 own=0
if leg_on fast; then run_leg fast "$T" "$END"; fast=$?; fi
if leg_on together; then
    P=$((V + 60)) O=$((V + 60 + 1500))
    run_leg together "$P:texture_filter=mod:filter-5,$O:texture_filter=mod:filter-4" $((O + 1500))
    together=$?
fi
if leg_on back; then
    # The mod is switched at a tick. A tick is two VBLs, and the first comes with
    # the level, some 1000 to 2000 VBLs after the start: after the last step of the
    # row in every game, and well before the end.
    S1=$((V + 1500)) D=700
    run_leg back "$S1:texture_filter=mod:filter-2,$((S1 + D)):texture_filter=mod:filter-example,$((S1 + 2 * D)):texture_filter=bilinear,$((S1 + 3 * D)):texture_filter=mod:filter-2,$((S1 + 4 * D)):texture_filter=nearest,$((S1 + 5 * D)):texture_filter=mod:filter-4" \
        $((S1 + 12 * D)) "OPENPETE_MODS_TOGGLE=$(((S1 + 6 * D) / 2)):filter-4:0,$(((S1 + 7 * D) / 2)):filter-4:1"
    back=$?
fi
if leg_on own; then
    # The software device compiles the wide filters for long, the first time.
    S1=$((V + 1500)) D=700 W=2400 T=""
    for f in sharp-bilinear:D jinc2:W xbr:W bilinear:D jinc2:D mod:filter-2:D xbr:D nearest:D sharp-bilinear:D mod:filter-4:D; do
        T+="${T:+,}$S1:texture_filter=${f%:*}"
        S1=$((S1 + ${f##*:}))
    done
    run_leg own "$T" "$((S1 + D))"
    own=$?
fi
[ "$fast" != 1 ] && [ "$together" != 1 ] && [ "$back" != 1 ] && [ "$own" != 1 ] || exit 1
[ "$fast" = 0 ] && [ "$together" = 0 ] && [ "$back" = 0 ] && [ "$own" = 0 ] || exit 3
