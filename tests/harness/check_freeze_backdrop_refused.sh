#!/usr/bin/env bash
# check_freeze_backdrop_refused.sh - a frozen backdrop whose render the device
# refuses is rendered at a later present, and never shows the image of an
# earlier pause.
#
# The movie pauses Spyro 1's Artisans twice, walking and turning between the
# pauses, so the two backdrops differ. Two modes, two legs each: headless,
# where the pinned scene is rendered for the capture, and live, windowed on a
# private Xvfb display with inline presents (--render-fps 0), where the
# present renders it before its own frame. The clean leg counts the backdrop
# renders up to the capture (OPENPETE_FREEZE_LEG_PROBE); the refused leg makes
# the last of them, the second pause's, fail with OPENPETE_VK_FAULT=offline:N.
# A run of Spyro 1 opens no other offline frame before its capture.
#
# Compared per mode, during the second pause: the headless capture, or
# the live present's picture and its backdrop image (OPENPETE_PT_DUMP).
#
# PASS: every compared picture is byte-identical between the legs. FAIL
# otherwise. VACUOUS (exit 3) when a clean leg rendered fewer than two
# backdrops, the refused leg logged no injected refusal, or the two pauses'
# backdrops are one image.
#
#   tests/harness/check_freeze_backdrop_refused.sh [--build-dir=DIR] [--out=DIR]
#
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (no Spyro 1 binary or disc, no
# xvfb-run, no PIL or numpy). One game process at a time (about 2 min).
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
export OPENPETE_VIBRATION=0
T=check_freeze_backdrop_refused

BUILD="build/linux-release" OUT=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
        *) echo "$T: unknown argument $a" >&2; exit 64;;
    esac
done
python3 -c "import PIL, numpy" 2>/dev/null || { echo "$T: SKIP (no PIL or numpy)"; exit 64; }
PG_BUILD_DIR="$BUILD" pg_resolve spyro-1 >/dev/null 2>&1 || true
[[ -x "${PG_BIN:-}" && -f "${PG_DISC:-}" ]] || { echo "$T: SKIP (Spyro 1 binary or disc missing)"; exit 64; }
op_xvfb_prefix freeze-refused 640x448
[[ -n "$OUT" ]] || OUT="$BUILD/freeze-backdrop-refused"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
rm -f "${OUT:?}/movie.bk2" "${OUT:?}"/*.log "${OUT:?}"/*.png
rm -rf "${OUT:?}"/live-* "${OUT:?}"/headless-*

# The movie and the capture count VBL keys; OPENPETE_PT_DUMP counts host frames,
# which lag them by the level load (437 here). Artisans is up at key 2080.
PAUSE1=2200 PAUSE2=2560 SHOT=2620 DUMP=2220 LIMIT=2700
python3 - "$OUT/movie.bk2" "$LIMIT" "$PAUSE1" "$PAUSE2" <<'EOF'
import sys, zipfile
path, n, p1, p2 = sys.argv[1], *(int(v) for v in sys.argv[2:5])
start = [p1, p1 + 40, p2]          # pause, resume, pause
key = ("LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|"
       "P1 RStick Y|P1 Up|P1 Down|P1 Left|P1 Right|P1 Select|P1 Start|P1 Square|"
       "P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|P1 L3|P1 R3|P1 MODE|")
rows = []
for i in range(n):
    f = ["."] * 17
    if any(v <= i < v + 6 for v in start): f[5] = "S"
    if p1 + 80 <= i < p2 - 60: f[0] = "U"
    if p1 + 120 <= i < p1 + 220: f[3] = "R"
    rows.append(f"|    1,...|  128,  128,  128,  128,{''.join(f)}|")
header = ("MovieVersion BizHawk v2.0\nAuthor openpete\nemuVersion openpete-bk2-record\n"
          "Platform PSX\nCore Octoshock\nrerecordCount 0\nLoadDelay 0\nOpenpeteFeedKey vbl\n")
with zipfile.ZipFile(path, "w") as z:
    z.writestr("Header.txt", header)
    z.writestr("Input Log.txt", "[Input]\n" + key + "\n" + "\n".join(rows) + "\n")
EOF
[[ -f "$OUT/movie.bk2" ]] || { echo "$T: FAIL (no movie)"; exit 1; }

# leg MODE TAG FAULT: one run; its log, pictures and backdrop dumps under OUT/MODE-TAG.
leg() {
    local mode="$1" dir="$OUT/$1-$2" fault="$3" run_root
    mkdir -p "$dir"
    local -a env=(OPENPETE_FREEZE_LEG_PROBE=1 "OPENPETE_FREEZE_BD_DUMP=$dir" "OPENPETE_VK_FAULT=$fault")
    local -a args=(--no-config --disc "$PG_DISC" --disc-cache 0 "${PG_RUN_ARGS[@]}" --no-card --mute 1
                   --vibration 0 --input-lock --renderer vk --aspect 4:3 --lod original
                   --window 640x448 --bk2 "$OUT/movie.bk2" --skip-to-level artisans
                   --frame-limit "$LIMIT" --max-runtime-seconds 570)
    local -a pre=()
    if [[ "$mode" == headless ]]; then
        args+=(--headless --screenshot-native-only --screenshot-on-frame "$SHOT"
               --screenshot-output "$dir/shot-{n}.png")
    else
        env+=("OPENPETE_PT_DUMP=$DUMP" OPENPETE_PT_DUMP_COUNT=1 OPENPETE_PT_DUMP_FROZEN=1 "OPENPETE_PT_DUMP_PATH=$dir")
        args+=(--background 1 --render-fps 0 --perf-stats off --osd off)
        pre=("${OP_XVFB[@]}")
    fi
    run_root="$(op_sandbox_run_root)" || return 1
    op_sandbox_xdg "$run_root" || return 1
    op_own_run env "OPENPETE_SANDBOX=$run_root" "OPENPETE_CARD_DIR=$run_root/cards" "${OP_SANDBOX_XDG_ENV[@]}" \
        "${env[@]}" ${pre[@]+"${pre[@]}"} timeout -k 10 600 "$PG_BIN" "${args[@]}" \
        </dev/null >"$dir/run.log" 2>&1
    rm -rf "${run_root:?}"
}

rc=0
for mode in headless live; do
    leg "$mode" clean offline:0
    n="$(grep -ac '^\[freezeleg-render f=' "$OUT/$mode-clean/run.log")"
    leg "$mode" refused "offline:$n"
    python3 - "$T" "$OUT" "$mode" "$n" <<'EOF'
import glob, os, sys
import numpy as np
from PIL import Image
t, out, mode, n = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
c, r = f"{out}/{mode}-clean", f"{out}/{mode}-refused"
load = lambda p: np.asarray(Image.open(p).convert("RGB")).astype(int)
def px(a, b):
    return -1 if a.shape != b.shape else int((a != b).any(axis=2).sum())
if n < 2:
    print(f"{t}: {mode} VACUOUS ({n} backdrop render(s) in the clean leg)"); sys.exit(3)
if f"fault injection: offline frame {n} refused" not in open(f"{r}/run.log", errors="replace").read():
    print(f"{t}: {mode} VACUOUS (no refusal injected)"); sys.exit(3)
bds = sorted(glob.glob(f"{c}/bd-*.png"), key=lambda p: int(p.rsplit("-f", 1)[1][:-4]))
bds = [p for p in bds if "/bd-ref-" not in p]
apart = px(load(bds[-2]), load(bds[-1])) if len(bds) >= 2 else 0
if apart == 0:
    print(f"{t}: {mode} VACUOUS (the pauses' backdrops are one image)"); sys.exit(3)
pat = "shot-*-vk.png" if mode == "headless" else "p*.png"
def pics(d):
    """The compared pictures of a leg, keyed picture or backdrop."""
    return {"backdrop" if p.endswith(".frozen.png") else "picture": p for p in glob.glob(f"{d}/{pat}")}
a, b = pics(c), pics(r)
want = {"picture"} if mode == "headless" else {"picture", "backdrop"}
if set(a) != want or set(b) != want:
    print(f"{t}: {mode} FAIL (pictures clean={sorted(a)} refused={sorted(b)})"); sys.exit(1)
d = {k: px(load(a[k]), load(b[k])) for k in sorted(want)}
ok = not any(d.values())
print(f"{t}: {mode} render {n} refused; pauses apart {apart} px; "
      + " ".join(f"{k}_diff={v}" for k, v in d.items()) + (" PASS" if ok else " FAIL"))
sys.exit(0 if ok else 1)
EOF
    m=$?
    (( m == 1 || rc == 0 )) && rc=$m
done
case "$rc" in 0) echo "$T: PASS";; 3) echo "$T: VACUOUS";; *) echo "$T: FAIL";; esac
exit "$rc"
