#!/usr/bin/env bash
# What a mod's texture filter looks like when the graphics driver does not take
# it, runs out of memory over it, or ended the game with it before: mods/
# filter-example over the start of a level, with a mod's material on every moby.
#
# Legs, each but pair-goes a headless run with two captures, six VBLs apart. A headless run
# waits for every compile, and the loader answers what came of it a tick later:
# where the game composes nothing ahead of the first capture, the answer falls
# between the two.
#   near          nearest
#   own           the mod's filter
#   nomoby        the same filter, which leaves the mobys out
#   engine        every pipeline of the engine with the filter is refused
#   engine-once   the first one is
#   pair          every pipeline of the material with the filter is refused
#   pair-once     the first one is
#   pair-lost     as pair, and the graphics device is lost at a submit behind both
#                 captures; exit 1 is wanted, and the mark stays with the lines
#                 it had, the filter's and those of the refused pairs: a headless
#                 run presents nothing, so none goes before its end
#   pair-goes     as pair, in a window on a virtual display, without captures: the
#                 lines go while the game runs, those of the refused pairs too
#   memory        memory runs out over the engine's
#   pair-memory   memory runs out over the material's
#   malformed     the material's cached modules with the filter are damaged
#   stopped       the process ends at the first compile of the material with the
#                 filter; exit 137 is wanted, and no picture
#   held          the start after it, the filter's own line taken out of the mark
# Pass, to the byte, in both captures: engine and memory = near; engine-once and
# pair-once = own; pair, pair-lost, malformed and held = nomoby; pair-memory = near in every
# capture that the log has behind the change to nearest, and nomoby in one ahead
# of it, since the material alone lacks memory then. The log of each says what
# the menu does; a malformed module is never told as a want of memory.
# Engagement: near, own and nomoby differ from one another, and each fault's
# line is in the log.
#
# Usage: tests/harness/check_filter_refused.sh [--game SLUG] [--out DIR]
# Exit: 0 pass, 1 failures, 3 vacuous, 64 skip (no binary, disc, PIL or xvfb-run).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh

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
op_xvfb_prefix filter-refused 1280x960
case "$GAME" in
    spyro-1) LEVEL=artisans V=1900 ;;
    spyro-2) LEVEL=glimmer V=2600 ;;
    spyro-3) LEVEL=sunrise_spring V=1900 ;;
    *) echo "[filter-refused] SKIP: no level for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[filter-refused] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-refused] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-refused] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-refused.$$}"
MODS="$WORK/mods" BOX="$WORK/box"
rm -rf "${WORK:?}/mods" "${WORK:?}/box" "${WORK:?}/build.kept"
mkdir -p "$MODS"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
for m in filter-example mat-chain-a; do
    cp -r "mods/$m" "$MODS/$m"
    rm -rf "${MODS:?}/$m/.build"
done
# A table of constants that the loader moves out of the module: only of such a
# material's modules does the loader read each instruction ahead of the driver.
python3 - "$MODS/mat-chain-a/shaders/tint.frag" <<'PY' || exit 1
import sys

text = open(sys.argv[1]).read()
shades = ", ".join(f"vec4({1 - i / 128})" for i in range(64))
new = text.replace("vec4 op_material(", f"const vec4 k_shade[64] = vec4[]({shades});\n\nvec4 op_material(", 1)
new = new.replace("tint.rgb,", "tint.rgb * k_shade[int(gl_FragCoord.x) & 63].rgb,", 1)
if new.count("k_shade") != 2:
    sys.exit("[filter-refused]   FAIL the material's text has no place for a table")
open(sys.argv[1], "w").write(new)
PY
cp -r "$MODS/filter-example" "$MODS/filter-nomoby"
sed -i 's/^id .*/id = "filter-nomoby"/; s/^label = .*/label = "NO MOBYS"/' "$MODS/filter-nomoby/mod.toml"
echo 'moby = "none"' >> "$MODS/filter-nomoby/mod.toml"
printf '%s\n' filter-example filter-nomoby mat-chain-a > "$MODS/enabled.txt"
LATER=$((V + 6))
MARK="$BOX/state/openpete/texture-filter.mark"
# What a run is claimed at (scripts/lib/mem_claim.sh), far above its class: the
# driver compiles inside the game, and the software device keeps what it built
# for each filter.
MIB=1600
fail=0

# leg <tag> <filter> [env...]: one run, the pictures at $WORK/<tag>.<VBL>-vk.png and the log beside them. WANT: its exit code, else 0. MORE: the VBLs it runs on for.
leg() {
    local tag="$1" filter="$2" rc shot="$WORK/$1.$V-vk.png,$WORK/$1.$LATER-vk.png"
    shift 2
    [ "${WANT:-0}" = 0 ] || shot=""
    rm -f "${WORK:?}/$tag.$V-vk.png" "${WORK:?}/$tag.$LATER-vk.png"
    op_sandbox_xdg "$BOX" || exit 1
    # shellcheck disable=SC2034  # read by pg_capture
    local -a PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$BOX" "OPENPETE_CARD_DIR=$BOX/cards" "${OP_SANDBOX_XDG_ENV[@]}" "$@")
    # shellcheck disable=SC2034
    local PG_CAPTURE_TIMEOUT=1200
    op_mem_claim "$MIB" "a game with a mod's filter" || exit $?
    pg_capture "$WORK/$tag.log" "$shot" -- \
        --mute 1 --vibration 0 --no-card --mods-dir "$MODS" --texture-filter "$filter" --skip-to-level "$LEVEL" \
        --lod extended --screenshot-native-only --screenshot-on-frame "$V,$LATER" \
        --screenshot-output "$WORK/$tag.{n}.png" --frame-limit $((LATER + 9 + ${MORE:-0}))
    rc=$?
    op_mem_release
    [ "$rc" = "${WANT:-0}" ] || { echo "[filter-refused]   FAIL $tag: exit $rc (log $WORK/$tag.log)"; fail=1; }
}
# line_of <log>: the key of the filter as a log under OPENPETE_LOG=mods:debug names it.
line_of() { sed -n 's/.*filter-example: texture filter "smooth" has the key \([0-9a-f]\{64\}\)$/\1/p' "$1" | head -1; }
X=mod:filter-example
leg near nearest
leg own "$X"
leg nomoby mod:filter-nomoby
for t in engine pair; do
    leg $t "$X" OPENPETE_FORM_FAULT=$t,refuse OPENPETE_RHI_CENSUS=1 OPENPETE_LOG=mods:debug
    leg $t-once "$X" OPENPETE_FORM_FAULT=$t,refuse,1
done
leg memory "$X" OPENPETE_FORM_FAULT=engine,memory
leg pair-memory "$X" OPENPETE_FORM_FAULT=pair,memory
# The id bound in each header: the file stays a whole module, and no reader takes it.
cp -r "$MODS/mat-chain-a/.build" "$WORK/build.kept"
python3 - "$MODS/mat-chain-a/.build" <<'PY' || fail=1
import pathlib
import sys

files = list(pathlib.Path(sys.argv[1]).rglob("*.flt-*.spv"))
for p in files:
    words = bytearray(p.read_bytes())
    words[12:16] = b"\xff\xff\xff\x7f"
    p.write_bytes(words)
print(f"[filter-refused]   {len(files)} cached module(s) damaged")
sys.exit(0 if files else 1)
PY
leg malformed "$X"
rm -rf "${MODS:?}/mat-chain-a/.build"
mv "$WORK/build.kept" "$MODS/mat-chain-a/.build"
if [ -e "$MARK" ]; then echo "[filter-refused]   FAIL a run with an orderly end left a mark"; fail=1; fi
# The census names every 60th frame begun, one submit each: the last ahead of the
# second capture, and 210 more, lie behind it by 150 at least, and the refusal is
# ahead of it or at the next tick. The refusal is no place to count from: a game
# may draw the material before its first census.
at="$(sed -n '/vk screenshot .*\.'"$LATER"'-vk\.png/q; s/.*census: frames=\([0-9]*\) .*/\1/p' "$WORK/pair.log" | tail -1)"
WANT=1 MORE=480 leg pair-lost "$X" OPENPETE_FORM_FAULT=pair,refuse "OPENPETE_VK_FAULT=submit:$((${at:-0} + 210))" OPENPETE_LOG=mods:debug
key="$(line_of "$WORK/pair-lost.log")"
lines="$(sed -n 's/.*texture filter mark: \([0-9]*\) line.*/\1/p' "$WORK/pair.log" | sort -n | tail -1)"
# What happened, in the order of the log: the refusals and captures, then the loss, once and last.
seen="$(sed -n 's/.*the graphics driver refused a material.*/refused/p; s/.*vk screenshot .*-vk\.png.*/capture/p; s/.*FATAL: device lost.*/lost/p' "$WORK/pair-lost.log" | uniq -c | awk '{ printf "%s%s x%s", (NR > 1 ? ", " : ""), $2, $1 }')"
if [ -n "$at" ] && [ -n "$key" ] && [[ "$seen" = *refused* && "$seen" = *", lost x1" && "$(grep -c 'vk screenshot .*-vk\.png' "$WORK/pair-lost.log")" = 2 ]] &&
   grep -q "$key" "$MARK" && [ "${lines:-0}" -ge 2 ] && [ "$(grep -c . "$MARK")" = "$lines" ]; then
    echo "[filter-refused]   ok   pair-lost: $seen, at submit $((at + 210)); the mark keeps its $lines lines"
else echo "[filter-refused]   FAIL pair-lost: wanted are a refusal, two captures and then the loss at submit ${at:-?} + 210 with ${lines:-no} lines in the mark, seen: ${seen:-nothing}; the mark holds: $(cat "$MARK" 2>&1)"; fail=1; fi
rm -f "${MARK:?}"
# The run ends as soon as its log has a census behind the change to no line, so
# the game still ran then: the end takes the lines too. The limit is for a
# machine on which the software device presents a few pictures a second.
goes() {
    python3 - "$WORK/pair-goes.log" "$1" <<'PY'
import re
import sys

text, tell = open(sys.argv[1], errors="replace").read(), sys.argv[2] == "tell"
refused = text.rfind("the graphics driver refused a material of it")
had = re.findall(r"texture filter mark: (\d+) line", text[:max(refused, 0)])
gone = text.find("texture filter mark: 0 line", max(refused, 0))
after = gone >= 0 and "census: frames=" in text[gone:]
ok = bool(had) and int(had[-1]) >= 2 and after
if tell:
    print(f"[filter-refused]   {'ok  ' if ok else 'FAIL'} pair-goes: {had[-1] if had else 'no'} lines at the last refusal, then "
          + ("none, and the game ran on" if after else "none at its end" if gone >= 0 else "never none"))
sys.exit(not ok)
PY
}
op_sandbox_xdg "$BOX" || exit 1
op_mem_claim "$MIB" "a game with a mod's filter" || exit $?
timeout -k 10 1200 env "OPENPETE_SANDBOX=$BOX" "OPENPETE_CARD_DIR=$BOX/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
    OPENPETE_VIBRATION=0 OPENPETE_FORM_FAULT=pair,refuse OPENPETE_RHI_CENSUS=1 OPENPETE_LOG=mods:debug \
    "${OP_XVFB[@]}" "$PG_BIN" \
    --no-config --disc "$PG_DISC" --disc-cache 0 --no-card --mute 1 --vibration 0 --input-lock --background 1 --renderer vk \
    --window 640x448 "${PG_RUN_ARGS[@]}" --mods-dir "$MODS" --texture-filter "$X" --skip-to-level "$LEVEL" \
    --lod extended --frame-limit $((V + 4800)) </dev/null >"$WORK/pair-goes.log" 2>&1 &
game=$!
while kill -0 "$game" 2>/dev/null && ! goes ask; do sleep 2; done
kill "$game" 2>/dev/null   # timeout passes it on to all it started
wait "$game"
op_mem_release
goes tell || fail=1
[ ! -e "$MARK" ] || { echo "[filter-refused]   FAIL pair-goes: the mark is left"; fail=1; }
rm -f "${MARK:?}"
WANT=137 leg stopped "$X" OPENPETE_FILTER_STOP_PLANT=pair OPENPETE_LOG=mods:debug
key="$(line_of "$WORK/stopped.log")"
lines="$(grep -c . "$MARK" 2>/dev/null)"
if [ -n "$key" ] && [ "${lines:-0}" -ge 2 ] && grep -q "$key" "$MARK"; then
    echo "[filter-refused]   ok   stopped: the filter and $((lines - 1)) material(s) with it are in the mark"
    sed -i "/$key/d" "$MARK"
else echo "[filter-refused]   FAIL stopped: the mark holds: $(cat "$MARK" 2>&1)"; fail=1; fi
leg held "$X"

python3 - "$WORK" "$GAME" "$fail" "$V" "$LATER" <<'PY'
import sys
import numpy as np
from PIL import Image

w, game, bad, vbls = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4:]
vacuous = 0


def px(a, b, vbl):
    """Pixels that differ between two legs at a VBL, or -1 without a picture."""
    try:
        x, y = (np.asarray(Image.open(f"{w}/{t}.{vbl}-vk.png").convert("RGB")).astype(int) for t in (a, b))
    except OSError:
        return -1
    return int((np.abs(x - y).max(axis=2) > 0).sum())


for a, b in (("near", "own"), ("near", "nomoby"), ("own", "nomoby")):
    n = [px(a, b, v) for v in vbls]
    vacuous |= min(n) <= 0
    print(f"[filter-refused]   {a} against {b}: {n[0]} and {n[1]} px differ (engagement)")
for tag, like, words in (
        ("engine", "near", "SHADER ERROR"),
        ("engine-once", "own", ""),
        ("pair", "nomoby", "mat-chain-a: the graphics driver refused a material of it"),
        ("pair-once", "own", ""),
        ("pair-lost", "nomoby", "mat-chain-a: the graphics driver refused a material of it"),
        ("memory", "near", "NOT ENOUGH MEMORY"),
        ("pair-memory", "", "NOT ENOUGH MEMORY"),
        ("malformed", "nomoby", "the compiled module is malformed"),
        ("held", "nomoby", "mat-chain-a: a material of it and the texture filter")):
    text = open(f"{w}/{tag}.log", errors="replace").read()
    if not like:   # by what the log has ahead of each capture
        gone = text.find("texture-filter -> nearest")
        shots = [text.find(f"{tag}.{v}-vk.png") for v in vbls]
        bad |= gone < 0 or min(shots) < 0
        like = " ".join("near" if 0 <= gone < at else "nomoby" for at in shots)
    n = [px(tag, k, v) for k, v in zip((like.split() * 2)[:2], vbls)]
    ok = n == [0, 0] and words in text
    if tag == "malformed":
        ok &= "NOT ENOUGH MEMORY" not in text and "memory ran out" not in text
    if tag.endswith("-once"):
        ok &= "SHADER ERROR" not in text
    bad |= not ok
    print(f"[filter-refused]   {'ok  ' if ok else 'FAIL'} {tag} against {like.replace(' ', ', then ')}: {n[0]} and {n[1]} px" + (f", the log has '{words}': {words in text}" if words else ""))
print(f"[filter-refused] {game}: " + ("FAIL" if bad else "VACUOUS" if vacuous else "PASS"))
sys.exit(1 if bad else 3 if vacuous else 0)
PY
