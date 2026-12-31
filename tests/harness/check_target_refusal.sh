#!/usr/bin/env bash
# check_target_refusal.sh - a scene is never drawn without the key-contest
# images it reads, however little memory the device has.
#
# The images are as large as the scene target and several times its memory,
# so under supersampling a device can hold the target and refuse the images.
# A draw without them is undefined: the software rasteriser faults in it.
#
# Legs, one game process at a time, windowed 320x224 on a private Xvfb
# display from the boot on, with the Vulkan validation layer when
# scripts/setup_vk_validation.sh has installed it:
#   clean  --ssaa 4; its last census line (OPENPETE_RHI_CENSUS) gives the
#          render target memory M;
#   step   --ssaa 4 under OPENPETE_VK_FAULT=target:66% of M, which holds the
#          4x scene target, refuses its key images and holds all of 3x; in
#          play 4x is written again, then 1x and 4x are picked
#          (OPENPETE_LIVE_SWITCH);
#   shell  --ssaa 4 under 78% of M, which holds the five images every scene
#          binds and refuses the front shell's two;
#   stand  --ssaa 4 under 13% of M, which refuses the key images of the window;
#   none   --ssaa 4 under 7% of M, which refuses the one image that stands in
#          for them too, until 1200 creations were refused;
#   swing  --ssaa 4, to 1 and back to 4 in play.
#
# PASS: every leg ends with exit code 0 and no validation error; step and
# shell log that a factor between 1 and 4 is in use, step twice (at the start
# and when 4x is picked after 1x) and shell once; step makes no target and
# waits for nothing where 4x is written again; stand logs once that one image
# stands in; none logs once that nothing can be drawn, skips presents, and
# presents again once the limit is gone; swing holds less than half of M at factor 1 and M at the end.
# FAIL otherwise. VACUOUS (exit 3): a fault never armed or a leg printed too
# few census lines.
#
#   tests/harness/check_target_refusal.sh [--game SLUG] [--build-dir=DIR] [--out=DIR]
#
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (no binary, disc or xvfb-run).
# About 5 minutes on an idle machine.
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
# shellcheck source=scripts/lib/live_leg.sh
source scripts/lib/live_leg.sh
# shellcheck source=scripts/lib/tools_dir.sh
source scripts/lib/tools_dir.sh

export OPENPETE_VIBRATION=0

OUT=""
pg_only "--game: --game= --build-dir= --out=" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
[[ -x "$PG_BIN" ]] || { echo "target-refusal: SKIP (no binary at $PG_BIN)"; exit 64; }
[[ -f "$PG_DISC" ]] || { echo "target-refusal: SKIP (no disc at $PG_DISC)"; exit 64; }
op_xvfb_prefix target-refusal 640x448
[[ -n "$OUT" ]] || OUT="${PG_BUILD_DIR:-build/linux-release}/target-refusal/$GAME"

VVL=()
LAYER="$(openpete_tools_dir . 2>/dev/null)/vulkan-validation/explicit_layer.d"
[[ -f "$LAYER/VkLayer_khronos_validation.json" ]] &&
    VVL=(--env OPENPETE_VK_VALIDATION=1 --env VK_LAYER_DUPLICATE_MESSAGE_LIMIT=2147483647 --env "VK_LAYER_PATH=$LAYER")

# A leg that faults leaves no dump: WSL pipes a core to a handler that writes gigabytes.
prlimit --core=1:1 --pid $$ 2>/dev/null

leg() {  # name [--env K=V]... ; every leg asks for 4x
    local name="$1"; shift
    op_leg "$OUT/$name" live --env OPENPETE_RHI_CENSUS=1 "${VVL[@]}" "$@" -- --renderer vk \
        --window 320x224 --aspect 4:3 --render-fps 0 --vsync 0 --osd off --perf-stats off --no-card \
        --ssaa 4 --frame-limit "${LIMIT:-900}"
}

leg clean
mib="$(grep -a 'census: frames=' "$OUT/clean/run.log" | tail -1 | grep -oE ' rt_dev=[0-9]+' | cut -d= -f2)"
[[ -n "$mib" ]] || { echo "[target-refusal] game=$GAME verdict=VACUOUS reason=no census in $OUT/clean/run.log"; exit 3; }
# Values of OPENPETE_LIVE_SWITCH are rows of the factor list: 0 = 1x, 3 = 4x.
LIMIT=1700 leg step --env "OPENPETE_VK_FAULT=target:$((mib * 66 / 100))" \
    --env "OPENPETE_LIVE_SWITCH=300:ssaa=3,600:ssaa=0,800:ssaa=3"
leg shell --env "OPENPETE_VK_FAULT=target:$((mib * 78 / 100))"
leg stand --env "OPENPETE_VK_FAULT=target:$((mib * 13 / 100))"
LIMIT=1500 leg none --env "OPENPETE_VK_FAULT=target:$((mib * 7 / 100)):1200"
LIMIT=1500 leg swing --env "OPENPETE_LIVE_SWITCH=300:ssaa=0,600:ssaa=3"

python3 - "$GAME" "$OUT" <<'PY'
import re, sys
game, out = sys.argv[1:]
bad, void, mem = [], [], {}
for leg in ("clean", "step", "shell", "stand", "none", "swing"):
    log = open(f"{out}/{leg}/run.log", errors="replace").read()
    rc = open(f"{out}/{leg}/rc").read().strip()
    mem[leg] = [float(m) for m in re.findall(r"census: frames=.* rt_dev=([\d.]+)MiB", log)]
    errors = log.count("validation: error")
    steps = re.findall(r"SSAA 4x asked, (\d)x in use: (.*)", log)
    stand = len(re.findall(r"key-contest images \d+x\d+ refused by the device: one cleared image", log))
    print(f"[target-refusal] game={game} leg={leg} exit={rc} errors={errors} "
          f"layer={'on' if 'validation layer enabled' in log else 'off'} steps={steps} stand_in={stand} "
          f"rt_dev={mem[leg][-1:] or 'none'}MiB")
    if rc != "0":
        bad.append(f"{leg}: exit {rc}")
    elif not mem[leg]:
        void.append(f"{leg}: no census line")
    if errors:
        bad.append(f"{leg}: {errors} validation errors")
    if leg in ("step", "shell", "stand", "none") and "render targets hold at most" not in log:
        void.append(f"{leg}: the fault never armed")
    if leg in ("step", "shell") and (len(steps) != (2 if leg == "step" else 1) or steps[0][0] not in "23"):
        bad.append(f"{leg}: {len(steps)} lines name the factor in use")
    if leg == "step" and rc == "0":
        parts = re.split(r"live-switch: vbl \d+: ssaa -> \d", log)
        counts = [re.findall(r"rt_asked=(\d+) .*device_idle=(\d+)", p)[-1:] for p in parts]
        print(f"[target-refusal] game={game} leg=step creations and waits before 4x again, after it, after 1x, after 4x: "
              f"{[c[0] if c else None for c in counts]}")
        if len(parts) != 4 or not all(counts):
            void.append("step: a switch or a census line between two is missing")
        elif counts[0] != counts[1]:
            bad.append(f"step: 4x written again made targets or waited: {counts[0]} to {counts[1]}")
    if leg == "stand" and stand != 1:
        bad.append(f"stand: {stand} lines name the stand-in")
    if leg == "none" and rc == "0":
        nothing = len(re.findall(r"key-contest images \d+x\d+ refused by the device: nothing can be drawn", log))
        skipped = [int(n) for n in re.findall(r"(\d+) present\(s\) never began", log)][-1:]
        shown = [int(n) for n in re.findall(r"swapchain census: .* (\d+) presents,", log)][-1:]
        print(f"[target-refusal] game={game} leg=none skipped={skipped} shown={shown}")
        if nothing != 1:
            bad.append(f"none: {nothing} lines say that nothing can be drawn")
        if not skipped or skipped[0] == 0:
            void.append("none: no present was skipped")
        if not shown or shown[0] == 0:
            bad.append(f"none: {shown} presents after the memory came back")
if mem["swing"] and mem["clean"] and not (min(mem["swing"]) < mem["clean"][-1] / 2 and
                                          mem["swing"][-1] >= mem["clean"][-1]):
    bad.append(f"swing: {min(mem['swing'])} MiB at the least and {mem['swing'][-1]} at the end, clean {mem['clean'][-1]}")
verdict = "FAIL" if bad else "VACUOUS" if void else "PASS"
print(f"[target-refusal] game={game} verdict={verdict}" + (f" reason={'; '.join(bad or void)}" if bad or void else ""))
sys.exit({"PASS": 0, "FAIL": 1, "VACUOUS": 3}[verdict])
PY
