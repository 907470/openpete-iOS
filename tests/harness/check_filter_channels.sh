#!/usr/bin/env bash
# A texel filter for each kind of surface: a change of one channel builds only
# what is new, and every surface changes at one present.
#
# OPENPETE_FILTER_CHANNELS names a filter for each channel and the VBL it holds
# from (nr_filter_plan.h). A pipeline holds an object for each filter in use;
# what stands when the table changes is taken over. The drawn table changes at
# the present that has every pipeline it names, never before: while a mod
# material's filtered twin is out, or the compiles are in flight, the picture
# is the old one to the byte, ground, mobys and the material alike.
#
# mods/mat-fx-fog (mode 0, the engine's own colour) stands on the mobys of one
# level, so that a material's pipelines and twins are among those that change.
# Captures at VBL F (the change), F+2, ... F+12.
# Legs:
#   near, on, ground   nearest, bilinear, and bilinear on the terrain alone, throughout
#   any                the table any:bilinear, which must be `on` in every way
#   switch             bilinear; from F the terrain alone; from F+6 bilinear again
#   hold               nearest; from F+2 bilinear, the plant holding the change
#                      up for two captures by a twin and two by the compiles
# Pass:
#   any = on at every capture, with the same pipelines;
#   switch = ground from F, = on from F+6, to the byte; the first change compiles
#   something, the second nothing;
#   hold = near while it is held, = on from the capture after the swap.
# Engagement: near, on and ground differ from one another by at least 500
# pixels; the material drew in every leg; the plant held four captures; no
# textured triangle of a filtered pipeline is without a channel.
#
# Usage: tests/harness/check_filter_channels.sh [--game SLUG] [--out DIR] [--leg-only]
#   --leg-only judges the captures DIR holds already.
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" RUN=1 ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --leg-only) RUN=0; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 64
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=artisans LEVEL_ID=10 F=1900 ;;
    spyro-2) LEVEL=glimmer LEVEL_ID=11 F=2473 ;;
    spyro-3) LEVEL=sunrise_spring LEVEL_ID=10 F=1900 ;;
    *) echo "[filter-channels] SKIP: no level for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[filter-channels] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-channels] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-channels] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-channels.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0
CAPS="$F" LAST=$((F + 12))
for ((v = F + 2; v <= LAST; v += 2)); do CAPS+=",$v"; done

# leg <tag> <filter> [env]: the captures at $WORK/<tag>.<VBL>-vk.png, the log beside them.
leg() {
    local tag="$1" filter="$2" md="$WORK/mods-$1"
    shift 2
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-fog "$md/mat-fx-fog"
    rm -rf "${md:?}/mat-fx-fog/.build"
    sed -i "s/^channel = .*/&\nlevel   = $LEVEL_ID/" "$md/mat-fx-fog/mod.toml"
    echo mat-fx-fog > "$md/enabled.txt"
    rm -f "$WORK/$tag".*-vk.png "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_PIPE_CENSUS=2 OPENPETE_MATERIAL_STATS=1 "$@")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag.$LAST-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$filter" \
        --skip-to-level "$LEVEL" --lod extended --screenshot-native-only \
        --screenshot-on-frame "$CAPS" \
        --screenshot-output "$WORK/$tag.{n}.png" --frame-limit $((LAST + 10)) ||
        { echo "[filter-channels] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; }
}
if [ "$RUN" = 1 ]; then
    leg near nearest
    leg on bilinear
    leg ground nearest OPENPETE_FILTER_CHANNELS=terrain:bilinear
    leg any nearest OPENPETE_FILTER_CHANNELS=any:bilinear
    leg switch nearest "OPENPETE_FILTER_CHANNELS=any:bilinear;$F=terrain:bilinear;$((F + 6))=any:bilinear"
    leg hold nearest "OPENPETE_FILTER_CHANNELS=any:nearest;$((F + 2))=any:bilinear" OPENPETE_FILTER_HOLD_PLANT=2,2
fi
[ "$fail" = 0 ] || exit 1

python3 - "$WORK" "$F" <<'PY' || fail=1
import re
import sys
from collections import Counter
import numpy as np
from PIL import Image

w, first = sys.argv[1], int(sys.argv[2])
caps = range(first, first + 13, 2)
bad = 0


def log(tag):
    return open(f"{w}/{tag}.log", errors="replace").read()


def px(a, b, v):
    """Pixels that differ between two legs at one capture."""
    x, y = (np.asarray(Image.open(f"{w}/{t}.{v}-vk.png").convert("RGB")).astype(int) for t in (a, b))
    return int((np.abs(x - y).max(axis=2) > 0).sum())


def say(ok, text):
    global bad
    print(f"[filter-channels]   {'ok  ' if ok else 'FAIL'} {text}")
    bad |= not ok


for a, b in (("near", "on"), ("near", "ground"), ("on", "ground")):
    n = min(px(a, b, v) for v in caps)
    say(n >= 500, f"{a} against {b}: at least {n} px differ at a capture (engagement, 500)")


def keys(tag):
    return Counter(re.findall(r"pipe-key: key=(\w+)", log(tag)))


same = sum(px("any", "on", v) for v in caps)
say(same == 0 and keys("any") == keys("on") and sum(keys("on").values()) > 50,
    f"any against on: {same} px, {sum(keys('any').values())} and {sum(keys('on').values())} pipeline creates")

swaps = [(int(a), int(b), int(c)) for a, b, c in
         re.findall(r"rebuilt (\d+) pipelines.*?; (\d+) compiles, (\d+) objects held", log("switch"))]
want = [("ground", v) for v in caps if v < first + 6] + [("on", v) for v in caps if v >= first + 6]
d = [px("switch", t, v) for t, v in want]
say(not any(d), f"switch against ground, then on: {d} px")
say(len(swaps) == 2 and swaps[0][1] > 0 and swaps[1][1] == 0,
    "switch: (pipelines rebuilt, compiles, objects held) at the two changes: " + ", ".join(map(str, swaps)))

held = re.findall(r"filter-hold-plant: present (\d+) held, (.*)", log("hold"))
say([h[1] for h in held] == ["twin out"] * 2 + ["in flight"] * 2, f"hold: the plant held {len(held)} captures")
last = first + 2 + 2 * len(held)      # the capture that swaps
d = [px("hold", "near", v) for v in caps if v < last]
say(not any(d), f"hold against near while held: {d} px")
d = [px("hold", "on", v) for v in caps if v > last]
say(bool(d) and not any(d), f"hold against on after the swap: {d} px")

for t in ("ground", "any", "switch", "hold"):
    m = re.search(r"filter-channels: (composes=\d+ draws=\d+ binds=\d+)", log(t))
    ch = re.findall(r"filter-channel: (\S+) filter=(\d+) runs=(\d+) tris=(\d+)", log(t))
    loose = sum(int(x[3]) for x in ch if x[0] in ("untagged", "other"))
    say(m is not None and len(ch) > 1 and loose == 0,
        f"{t}: {m and m[1]}; {loose} textured triangles without a channel; " +
        " ".join(f"{c}/{f}:{r}r/{n}t" for c, f, r, n in ch))
drew = {t: sum(int(n) for n in re.findall(r"^\[material-census\] +\d+ mat-fx-fog [^|]*\| (\d+)", log(t), re.M))
        for t in ("near", "on", "ground", "any", "switch", "hold")}
say(all(drew.values()) and "compile FAILED" not in log("on"),
    "draws with the material: " + ", ".join(f"{t} {n}" for t, n in drew.items()))
sys.exit(1 if bad else 0)
PY
[ "$fail" = 0 ] && echo "[filter-channels] $GAME PASS" || echo "[filter-channels] $GAME FAIL"
exit "$fail"
