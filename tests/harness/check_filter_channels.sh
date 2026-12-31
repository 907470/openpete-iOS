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
# Captures at VBL F (the change), F+2, ... F+12. These legs run with the joins
# between the ground's tiles of different texture records off
# (OPENPETE_TEXFILTER_NBR=2): the table takes them some ticks after the filter
# comes on, by which two legs that switch at different VBLs would differ. Two
# more legs have them, compared at F+90, when both tables carry them.
# Legs:
#   near, on, ground   nearest, bilinear, and bilinear on the terrain alone, throughout
#   any                the table any:bilinear, which must be `on` in every way
#   switch             bilinear; from F the terrain alone; from F+6 bilinear again
#   hold               nearest; from F+2 bilinear, the plant holding the change
#                      up for two captures by a twin and two by the compiles
#   moby               bilinear on the mobys alone, throughout
#   mixhold            as hold, from the terrain alone to the mobys alone
#   turn               the mobys alone; from F+2 the terrain alone
#   joinon, joinhold   on and hold with the joins
# Pass:
#   any = on at every capture, with the same pipelines;
#   switch = ground from F, = on from F+6, to the byte; the first change compiles
#   something, the second nothing;
#   hold = near while it is held, = on from the capture after the swap;
#   mixhold = ground, then = moby;
#   turn = moby at F, = ground from F+4: the terrain's neighbour table, which the
#   mobys' filter does not ask for, is built at the terrain build after the
#   change. At F+2 the ground may still keep the lines between its tiles:
#   printed, not judged.
#   joinhold = joinon at F+90.
# Engagement: near, on and ground differ from one another, and ground from
# moby, by at least 500 pixels; the material drew in every leg; the plant
# held four captures of each hold leg; the joins stood in both join legs before
# F+90 and change at least 500 pixels there against on; no textured triangle of a filtered
# pipeline is without a channel, and the mobys, the material's among them, drew
# through the filters of their table.
#
# Usage: tests/harness/check_filter_channels.sh [--game SLUG] [--out DIR] [--leg-only]
#   --leg-only judges the captures DIR holds already.
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" RUN=1 ARGS=()
pg_only "--game: --game= --out: --leg-only" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --leg-only) RUN=0; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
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
CAPS="$F" JOINED=$((F + 90))
for ((v = F + 2; v <= F + 12; v += 2)); do CAPS+=",$v"; done

# leg <tag> <filter> [env]: the captures of CAPS at $WORK/<tag>.<VBL>-vk.png, the log beside them, NBR the neighbour table's mode.
leg() {
    local tag="$1" filter="$2" md="$WORK/mods-$1" last="${CAPS##*,}"
    shift 2
    rm -rf "${md:?}"
    mkdir -p "$md"
    cp -r mods/mat-fx-fog "$md/mat-fx-fog"
    rm -rf "${md:?}/mat-fx-fog/.build"
    sed -i "s/^channel = .*/&\nlevel   = $LEVEL_ID/" "$md/mat-fx-fog/mod.toml"
    echo mat-fx-fog > "$md/enabled.txt"
    rm -f "$WORK/$tag".*-vk.png "$WORK/$tag.log"
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_PIPE_CENSUS=2 OPENPETE_MATERIAL_STATS=1
        "${NBR[@]+"${NBR[@]}"}" "$@")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag.$last-vk.png" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$md" --texture-filter "$filter" \
        --skip-to-level "$LEVEL" --lod extended --screenshot-native-only \
        --screenshot-on-frame "$CAPS" \
        --screenshot-output "$WORK/$tag.{n}.png" --frame-limit $((last + 10)) ||
        { echo "[filter-channels] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; }
}
if [ "$RUN" = 1 ]; then
    NBR=(OPENPETE_TEXFILTER_NBR=2)
    leg near nearest
    CAPS="$CAPS,$JOINED" leg on bilinear
    leg ground nearest OPENPETE_FILTER_CHANNELS=terrain:bilinear
    leg any nearest OPENPETE_FILTER_CHANNELS=any:bilinear
    leg switch nearest "OPENPETE_FILTER_CHANNELS=any:bilinear;$F=terrain:bilinear;$((F + 6))=any:bilinear"
    leg hold nearest "OPENPETE_FILTER_CHANNELS=any:nearest;$((F + 2))=any:bilinear" OPENPETE_FILTER_HOLD_PLANT=2,2
    leg moby nearest OPENPETE_FILTER_CHANNELS=moby:bilinear
    leg mixhold nearest "OPENPETE_FILTER_CHANNELS=terrain:bilinear;$((F + 2))=moby:bilinear" OPENPETE_FILTER_HOLD_PLANT=2,2
    leg turn nearest "OPENPETE_FILTER_CHANNELS=moby:bilinear;$((F + 2))=terrain:bilinear"
    NBR=(OPENPETE_TEXFILTER_NBR_CENSUS=1)
    CAPS+=",$JOINED"
    leg joinon bilinear
    leg joinhold nearest "OPENPETE_FILTER_CHANNELS=any:nearest;$((F + 2))=any:bilinear" OPENPETE_FILTER_HOLD_PLANT=2,2
fi
[ "$fail" = 0 ] || exit 1

python3 - "$WORK" "$F" "$JOINED" <<'PY' || fail=1
import re
import sys
from collections import Counter
import numpy as np
from PIL import Image

w, first, joined = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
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


for a, b in (("near", "on"), ("near", "ground"), ("on", "ground"), ("ground", "moby")):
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

for t, old, new in (("hold", "near", "on"), ("mixhold", "ground", "moby")):
    held = re.findall(r"filter-hold-plant: present (\d+) held, (.*)", log(t))
    say([h[1] for h in held] == ["twin out"] * 2 + ["in flight"] * 2, f"{t}: the plant held {len(held)} captures")
    last = first + 2 + 2 * len(held)      # the capture that swaps
    d = [px(t, old, v) for v in caps if v < last]
    say(not any(d), f"{t} against {old} while held: {d} px")
    d = [px(t, new, v) for v in caps if v > last]
    say(bool(d) and not any(d), f"{t} against {new} after the swap: {d} px")

d = [px("turn", "ground" if v > first else "moby", v) for v in caps]
say(not d[0] and not any(d[2:]), f"turn against moby, then ground: {d} px, the second not judged")

# A joins line names openpete_frame, the captures their key (first, joined), which runs ahead of it by a fixed
# count in Spyro 2 and 3: a line is held against the other leg's lines alone. That the joins stand at the capture
# is in its pixels, which differ from the leg without them. Joins judged after the change come later than those
# of the leg that had the filter from the start with the plant or without, so the plant's own lines are asked for.
stood = {t: [int(v) for v in re.findall(r"^\[tcnbr\] joins frame=(\d+) ", log(t), re.M)]
         for t in ("joinon", "joinhold")}
held = [h[1] for h in re.findall(r"filter-hold-plant: present (\d+) held, (.*)", log("joinhold"))]
say(held == ["twin out"] * 2 + ["in flight"] * 2, f"joinhold: the plant held {len(held)} captures")
n, d = px("joinon", "on", joined), px("joinhold", "joinon", joined)
say(all(stood.values()) and stood["joinhold"][-1] > stood["joinon"][-1] and n >= 500 and not d,
    f"joinhold against joinon at {joined}: {d} px; the joins, shown at {stood['joinon'][-1:]} and {stood['joinhold'][-1:]}, change {n} px of on")

MOBYS = {"ground": {"0"}, "any": {"7"}, "moby": {"7"}}      # the filters the mobys, the material's among them, may draw with
for t in ("ground", "any", "moby", "switch", "hold", "mixhold", "turn"):
    m = re.search(r"filter-channels: (composes=\d+ draws=\d+ binds=\d+)", log(t))
    ch = re.findall(r"filter-channel: (\S+) filter=(\d+) runs=(\d+) tris=(\d+)", log(t))
    loose = sum(int(x[3]) for x in ch if x[0] in ("untagged", "other"))
    mobys = {x[1] for x in ch if x[0] == "moby"}
    say(m is not None and len(ch) > 1 and loose == 0 and mobys == MOBYS.get(t, {"0", "7"}),
        f"{t}: {m and m[1]}; {loose} textured triangles without a channel; " +
        " ".join(f"{c}/{f}:{r}r/{n}t" for c, f, r, n in ch))
drew = {t: sum(int(n) for n in re.findall(r"^\[material-census\] +\d+ mat-fx-fog [^|]*\| (\d+)", log(t), re.M))
        for t in ("near", "on", "ground", "any", "moby", "switch", "hold", "mixhold", "turn")}
say(all(drew.values()) and "compile FAILED" not in log("on"),
    "draws with the material: " + ", ".join(f"{t} {n}" for t, n in drew.items()))
sys.exit(1 if bad else 0)
PY
[ "$fail" = 0 ] && echo "[filter-channels] $GAME PASS" || echo "[filter-channels] $GAME FAIL"
exit "$fail"
