#!/usr/bin/env bash
# check_tercache_env_gate.sh - which environment variables take the terrain
# from the retained GPU cache back to the CPU walk, and which keep the walk on
# one thread, headless on llvmpipe.
#
# The table k_tn_knobs (games/common/renderer/terrain.c) holds the variables,
# each with its default and its gate. One set to its default must leave the
# cache on, the walk on the pool's threads and the picture as it is without
# the variable. One of the cache gate set to anything else must turn the cache
# off for the walk; one of the serial gate, an instrument of the walk, must
# keep the walk on one thread; one of both does both.
# With a texture filter chosen, which stops at a tile's edge on walked ground,
# the log then names the reason, once (tgpu_walk_note).
#
# Table check, no run: the variables of the code's table and of ROWS below are
# the same set with the same gates; the default spelling here is the one the dev overlay shows
# (core/config/knob_registry.c), and the table re-reads a variable during a
# run exactly when its registry row is live.
#
# Runs, one pose at one pinned VBL, the cache forced on under software vk,
# --texture-filter bilinear:
#   plain      no variable
#   defaults   every variable that has a default, set to it, all at once
#   other      LP_ADMIT=0
#   serial     TERRAIN_TIMERS=1
#   switched   LP_ADMIT=0 in the attract demo, the filter off at the start,
#              on at VBL 100, off at 160, on at 220
# Pass: defaults and serial equal plain at every pixel; the log names no reason
# in plain, defaults and serial, LP_ADMIT=0 once in other, and once after each
# switch that turned the filter on in switched. Engagement, from the last
# [tgpu-cen] and [nearcen] lines: plain, defaults and serial drew retained
# sectors; other drew none and drew terrain on the host; the walk ran on
# THREADS threads in plain, defaults and other, on 1 in serial.
#
# --reasons runs the other reasons instead: the cache switched off, a software
# renderer, and a variable the native renderer reads, one short run each.
#
# --each runs every variable by itself, at its default and at its other value,
# with the same criteria (two runs a variable, over an hour in all).
# --ref-bin BIN, with --each, also draws the other value with BIN, an earlier
# build, and fails when the two pictures differ.
#
# Usage: tests/harness/check_tercache_env_gate.sh [--game spyro-1] [--out DIR]
#            [--reasons | --each [--only SUBSTR] [--ref-bin BIN]]
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" EACH=0 REASONS=0 ONLY="" REF="" ARGS=()
pg_only "--game: --game= --out: --each --reasons --only: --ref-bin:" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --each) EACH=1; shift ;;
        --reasons) REASONS=1; shift ;;
        --only) ONLY="$2"; shift 2 ;;
        --ref-bin) REF="$2"; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
case "$GAME" in
    spyro-1) LEVEL=dream_weavers POSE="pos=(78707, 18103, 11657) yaw=291 pitch=86" ;;
    *) echo "[env-gate] SKIP: no pose for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[env-gate] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[env-gate] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[env-gate] SKIP: PIL or numpy unavailable"; exit 64; }

# variable | default ("-": any value blocks) | a value that is not the default | gate
ROWS="OPENPETE_TERRAIN_TIERCOLOR|0|1|cache
OPENPETE_TERRAIN_NOTEX|0|1|cache
OPENPETE_TERRAIN_FLAT|0|1|cache
OPENPETE_TERRAIN_TIERONLY|0|1|cache
OPENPETE_TERRAIN_TEXTBL|0|1|cache
OPENPETE_TERRAIN_CULL|3|1|cache
OPENPETE_TERRAIN_LP_FARCULL|1|0|cache
OPENPETE_TERRAIN_LP_ADMIT|1|0|cache
OPENPETE_TERRAIN_HP_DROP|1|0|cache
OPENPETE_TERRAIN_FILL_DILATE|0|2|cache
OPENPETE_TERRAIN_FILL_FOGSLACK|0|4096|cache
OPENPETE_TERRAIN_FILL_UP|0.7|3|cache
OPENPETE_TERRAIN_FILL_THINPX|16|64|cache
OPENPETE_TERRAIN_HQSCALE|4.0|1|cache
OPENPETE_TERRAIN_NEARZ|1.0|40|cache
OPENPETE_TERRAIN_HIDETAIL|-1|1|cache
OPENPETE_TERRAIN_LOD_FAITHFUL|1|0|cache
OPENPETE_TERRAIN_NEARBAND_CONTEST|1|0|cache
OPENPETE_TERRAIN_FOGDPCS|1|0|cache
OPENPETE_TERRAIN_FOGSCALE|-|2.0|cache
OPENPETE_PORTAL_GUARD|0|1|cache
OPENPETE_MOBY_TRUESCOPE|1|0|cache
OPENPETE_TRUE_W|7|3|cache
OPENPETE_TERRAIN_VERIFY|0|1|both
OPENPETE_TERRAIN_FARDBG|0|100000|both
OPENPETE_TERRAIN_SECTORDUMP|0|1|both
OPENPETE_TERRAIN_CALDBG|0|1|both
OPENPETE_TERRAIN_NEARQ|0|1|both
OPENPETE_TERRAIN_CULLDBG|0|100000,0,0,9,9|both
OPENPETE_TERRAIN_NEARDBG|0|1|both
OPENPETE_TERRAIN_BINDBG|0|1|both
OPENPETE_TERRAIN_LPKEEP|0|1|cache
OPENPETE_TERRAIN_LPKEEPDBG|0|100000|both
OPENPETE_TERRAIN_PORTAL_CONFORM_DBG|0|5,5|cache
OPENPETE_TERRAIN_HPDROP_CENSUS|-1|100000|cache
OPENPETE_TERRAIN_TIMERS|0|1|serial
OPENPETE_TERRAIN_FACEMAP|0|100000|serial
OPENPETE_TERRAIN_FOGDBG|0|1|serial
OPENPETE_TERRAIN_BINCHECK|0|100000|serial
"

ROWS="$ROWS" python3 - <<'PY' || exit 1
import os, re, sys
rows = {v: (d, g) for v, d, _, g in (r.split("|") for r in os.environ["ROWS"].split())}
src = open("games/common/renderer/terrain.c").read()
body = re.search(r"k_tn_knobs\[TK_COUNT\] = \{\n(.*?)\n\};", src, re.S)
code = {m[0]: (int(m[1]), m[2].lower()) for m in re.findall(
    r'\{ "(OPENPETE_\w+)",[^}]*?,\s+([01]), TKG_(\w+) \}', body.group(1))} if body else {}
count = len(re.findall(r"^\s*\[TK_\w+\]", body.group(1), re.M)) if body else 0
reg = {"OPENPETE_" + m[1]: (m[0] == "LIVE", m[2]) for m in re.findall(
    r'ENVROW_(LIVE|LATCHED)\("(\w+)", "[^"]*", "([^"]*)"', open("core/config/knob_registry.c").read())}
bad = [] if code and len(code) == count else [f"read {len(code)} of the code's {count} rows"]
bad += [f"{v} is in k_tn_knobs and not in this script" for v in sorted(code.keys() - rows.keys())]
bad += [f"{v} is in this script and not in k_tn_knobs" for v in sorted(rows.keys() - code.keys())]
bad += [f"{v}: gate {rows[v][1]} here, {code[v][1]} in k_tn_knobs"
        for v in sorted(code.keys() & rows.keys()) if rows[v][1] != code[v][1]]
for v in sorted(code.keys() & rows.keys() & reg.keys()):
    live, shown = reg[v]
    if live != bool(code[v][0]):
        bad.append(f"{v}: the registry row is {'live' if live else 'latched'}, the table's is not")
    if rows[v][0] not in ("-", shown):
        bad.append(f"{v}: default {rows[v][0]} here, {shown} in the registry")
for b in bad:
    print("[env-gate] FAIL: table:", b)
print(f"[env-gate] table: {len(code)} variables, {len(code.keys() & reg.keys())} with a registry row")
sys.exit(1 if bad else 0)
PY

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-env-gate.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0
VBL=1900
THREADS=4   # the work pool's size, so that a walk on one thread shows on any machine

# leg <tag> [env...]: one capture at $WORK/<tag>-vk.png, the log beside it.
# short <tag> <filter> <flags> [env...]: 300 VBLs of the attract demo.
leg() {
    local tag="$1"; shift
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_TERRAIN_GPU_CENSUS=1
                             OPENPETE_TERRAIN_NEARCEN=1 "$@")
    local PG_CAPTURE_TIMEOUT=900
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --renderer vk --lod original --aspect 4:3 \
        --texture-filter bilinear --extract-threads "$THREADS" \
        --skip-to-level "$LEVEL" --freecam-pose "$POSE" --screenshot-native-only \
        --screenshot-on-frame "$VBL" --screenshot-output "$WORK/$tag.png" \
        --frame-limit $((VBL + 20)) ||
        { echo "[env-gate] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return 1; }
}

short() {
    local tag="$1" filter="$2" flags="$3"; shift 3
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_NEARCEN=1 "$@")
    local PG_CAPTURE_TIMEOUT=900
    # shellcheck disable=SC2086
    pg_capture "$WORK/$tag.log" "$WORK/$tag-vk.png" -- \
        --mute 1 --vibration 0 --no-card --renderer vk --texture-filter "$filter" $flags \
        --screenshot-native-only --screenshot-on-frame 290 --screenshot-output "$WORK/$tag.png" \
        --frame-limit 300 ||
        { echo "[env-gate] FAIL: $tag: run failed (log $WORK/$tag.log)"; fail=1; return 1; }
}

# noted <tag> <count> [text]: how often the log says why the ground shows lines between its tiles, each time with the text.
noted() {
    local all with
    all="$(grep -ac 'texture filter: the ground shows fine lines' "$WORK/$1.log")"
    with="$(grep -a 'texture filter: the ground shows fine lines' "$WORK/$1.log" | grep -cF -- "${3:-}")"
    if [ "$all" = "$2" ] && [ "$with" = "$2" ]; then
        echo "[env-gate] ok   $1: reason logged $all time(s)${3:+: $3}"
    else
        echo "[env-gate] FAIL: $1: reason logged $all time(s), $with with '${3:-}'; $2 wanted"; fail=1
    fi
}

# judge <tag> <cache|walk> <threads> [picture to equal]: the feed the leg drew with, the threads
# of its walk (0: not judged), and its picture.
judge() {
    python3 - "$WORK" "$@" <<'PY' || fail=1
import re, sys
import numpy as np
from PIL import Image
w, tag, want, threads = sys.argv[1:4] + [int(sys.argv[4])]
log = open(f"{w}/{tag}.log", errors="replace").read()
last = lambda pat: int((re.findall(pat, log) or ["0"])[-1])
secs = last(r"\[tgpu-cen f=\d+\] sub=\d+ secs=(\d+)")
tris = last(r"\[nearcen\] frame=\d+ nearFaces=\d+ subTris=\d+ terrainTris=(\d+)")
ran = last(r"\[nearcen\] frame=.* workers=(\d+)")
ok = (secs > 0 if want == "cache" else secs == 0 and tris > 0) and threads in (0, ran)
msg = f"retained sectors {secs}, walked triangles {tris}, {ran} thread(s)"
pic = lambda t: np.asarray(Image.open(f"{w}/{t}-vk.png").convert("RGB")).astype(int)
for ref in sys.argv[5:]:
    a, b = pic(tag), pic(ref)
    px = int((np.abs(a - b).max(axis=2) > 0).sum()) if a.shape == b.shape else -1
    msg += f", {px} px against {ref}"
    ok = ok and px == 0
print(f"[env-gate] {'ok  ' if ok else 'FAIL:'} {tag}: {msg}")
sys.exit(0 if ok else 1)
PY
}

if [ "$REASONS" = 1 ]; then
    short off bilinear "--terrain-cache 0" OPENPETE_TERRAIN_CACHE_FORCE=1 && noted off 1 "--terrain-cache 0"
    short software bilinear "" && noted software 1 "software renderer"
    short box bilinear "" OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_SCENE_BOXDBG=0,0,9,9,1,2 &&
        noted box 1 "OPENPETE_SCENE_BOXDBG=0,0,9,9,1,2 "
    [ "$fail" = 0 ] && echo "[env-gate] $GAME reasons PASS" || echo "[env-gate] $GAME reasons FAIL"
    exit "$fail"
fi

leg plain && judge plain cache "$THREADS" && noted plain 0
[ "$fail" = 0 ] || exit 1
if [ "$EACH" = 0 ]; then
    all=()
    for r in $ROWS; do
        IFS='|' read -r var def _ _ <<<"$r"
        [ "$def" = - ] || all+=("$var=$def")
    done
    leg defaults "${all[@]}" && judge defaults cache "$THREADS" plain && noted defaults 0
    leg other OPENPETE_TERRAIN_LP_ADMIT=0 && judge other walk "$THREADS" &&
        noted other 1 "OPENPETE_TERRAIN_LP_ADMIT=0 "
    leg serial OPENPETE_TERRAIN_TIMERS=1 && judge serial cache 1 plain && noted serial 0
    short switched nearest "" OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_TERRAIN_LP_ADMIT=0 \
        OPENPETE_LIVE_SWITCH=100:texture-filter=1,160:texture-filter=0,220:texture-filter=1 &&
        noted switched 2 "OPENPETE_TERRAIN_LP_ADMIT=0 "
else
    for r in $ROWS; do
        IFS='|' read -r var def other gate <<<"$r"
        [[ "$var" == *"$ONLY"* ]] || continue
        if [ "$def" != - ]; then
            leg "$var-default" "$var=$def" && judge "$var-default" cache "$THREADS" plain
        fi
        leg "$var-other" "$var=$other" || continue
        feed=walk threads=1 reasons=1
        [ "$gate" = cache ] && threads="$THREADS"
        [ "$gate" = serial ] && feed=cache reasons=0
        noted "$var-other" "$reasons" "$var=$other "
        if [ -n "$REF" ]; then
            PG_BIN="$REF" leg "$var-ref" "$var=$other" && judge "$var-other" "$feed" "$threads" "$var-ref"
        else
            judge "$var-other" "$feed" "$threads"
        fi
    done
fi
[ "$fail" = 0 ] && echo "[env-gate] $GAME PASS" || echo "[env-gate] $GAME FAIL"
exit "$fail"
