#!/usr/bin/env bash
# check_fbsnap_mode_parity.sh - a framebuffer window resolve composes its
# scene with that scene's own draw-environment clear in every present mode.
#
# A window copy names the game render's frame; the resolve composes that
# frame's scene a present later. Headless and inline presents find it in the
# completed-scene ring, whose entries carry their clear word. Under eager
# presentation a re-extract has replaced the accumulator by then, and the
# resolve composes the kept game-render scene (game_sel=1), which must carry
# its clear word as well: the live word belongs to whatever DRAWENV the game
# put since (Spyro 3 puts an auto-clear-off env on its pause and transition
# screens).
#
# The run is check_fbsnap_resolve.sh's movie: Spyro 3 boots Seashell Shore,
# opens Options from the pause menu, backs out, warps to Molten Crater
# through OPENPETE_LEVELWARP_TEST and opens Options again. Two legs run it
# concurrently: headless, and windowed under Xvfb with eager presentation
# (--vsync 0 --render-fps 120).
#
# Instrument: the `[fbsnap] resolve` census line (OPENPETE_FBSNAP_CENSUS),
# which names the frame the copy wants, whether the kept game-render scene
# was composed, and the clear word the compose used.
#
# PASS: every frame both legs resolved was composed with the same clear
# word. FAIL: a frame resolved with different clear words. VACUOUS (exit 3):
# eager never engaged, the eager leg composed no kept game-render scene, or
# no frame was resolved by both legs.
#
#   tests/harness/check_fbsnap_mode_parity.sh [--build-dir=DIR]
#
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (no Spyro 3 binary or disc, no
# private Xvfb display). Two game processes run at once (about 2 min).
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
export OPENPETE_VIBRATION=0

BUILD="build/linux-release"
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD="${a#--build-dir=}";;
        *) echo "check_fbsnap_mode_parity: unknown argument $a" >&2; exit 64;;
    esac
done
PG_BUILD_DIR="$BUILD" pg_resolve spyro-3 >/dev/null 2>&1 || true
if [[ ! -x "${PG_BIN:-}" || ! -f "${PG_DISC:-}" ]]; then
    echo "check_fbsnap_mode_parity: SKIP (Spyro 3 binary or disc missing)"; exit 64
fi
op_xvfb_prefix fbsnap-parity 640x448
OUT="${FBSNAP_PARITY_OUT:-$BUILD/fbsnap-mode-parity}"
mkdir -p "$OUT"
rm -f "${OUT:?}/movie.bk2" "${OUT:?}"/*.log "${OUT:?}"/*.png

# Pause (Start), Down twice and Cross select Options; Triangle backs out and
# Start unpauses. The warp fires at openpete_frame 3300; the second Options
# page opens at VBL 6670. The headless leg composes only for a capture, so
# it takes one at VBL 7300; the resolves ride on its composes.
SHOT=7300
LIMIT=7400
python3 - "$OUT/movie.bk2" "$LIMIT" <<'EOF'
import sys, zipfile
path, n = sys.argv[1], int(sys.argv[2])
ev = [(5, 3000), (1, 3104), (1, 3132), (9, 3170), (7, 3500), (5, 3700),
      (5, 6500), (1, 6604), (1, 6632), (9, 6670)]
key = ("LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|P1 RStick X|"
       "P1 RStick Y|P1 Up|P1 Down|P1 Left|P1 Right|P1 Select|P1 Start|P1 Square|"
       "P1 Triangle|P1 Circle|P1 Cross|P1 L1|P1 R1|P1 L2|P1 R2|P1 L3|P1 R3|P1 MODE|")
rows = []
for i in range(n):
    f = ["."] * 17
    for b, v in ev:
        if v <= i < v + 6: f[b] = "X"
    rows.append(f"|    1,...|  128,  128,  128,  128,{''.join(f)}|")
header = ("MovieVersion BizHawk v2.0\nAuthor openpete\nemuVersion openpete-bk2-record\n"
          "Platform PSX\nCore Octoshock\nrerecordCount 0\nLoadDelay 66\n"
          "OpenpeteFeedKey vbl\n")
with zipfile.ZipFile(path, "w") as z:
    z.writestr("Header.txt", header)
    z.writestr("Input Log.txt", "[Input]\n" + key + "\n" + "\n".join(rows) + "\n")
EOF
[[ -f "$OUT/movie.bk2" ]] || { echo "check_fbsnap_mode_parity: FAIL (no movie)"; exit 1; }

ARGS=(--game spyro-3 --no-config --disc "$PG_DISC" ${PG_RUN_ARGS[@]+"${PG_RUN_ARGS[@]}"}
      --no-card --mute 1 --input-lock --vibration 0 --renderer vk --aspect 4:3
      --lod original --bk2 "$OUT/movie.bk2" --skip-to-level seashell_shore
      --frame-limit "$LIMIT" --max-runtime-seconds 600)
ENV=(OPENPETE_FBSNAP_CENSUS=1 OPENPETE_LEVELWARP_TEST=3300:molten_crater)

op_mem_run env "${ENV[@]}" timeout -k 10 660 "$PG_BIN" --headless "${ARGS[@]}" \
    --screenshot-native-only --screenshot-on-frame "$SHOT" --screenshot-output "$OUT/headless-{n}.png" \
    </dev/null >"$OUT/headless.log" 2>&1 &
op_mem_run env "${ENV[@]}" "${OP_XVFB[@]}" timeout -k 10 660 "$PG_BIN" "${ARGS[@]}" \
    --background 1 --window 640x448 --vsync 0 --render-fps 120 \
    --perf-stats off --osd off </dev/null >"$OUT/eager.log" 2>&1 &
wait

python3 - "$OUT/headless.log" "$OUT/eager.log" <<'EOF'
import re, sys
pat = re.compile(r"\[fbsnap\] resolve want=(\d+) composed=\d+ game_sel=(\d) .* clear=([0-9a-f]{8})")

def resolves(path):
    """Map each wanted frame to (game_sel, clear) of its first resolve census line."""
    out = {}
    try:
        text = open(path, errors="replace").read()
    except OSError:
        return None, ""
    for m in pat.finditer(text):
        out.setdefault(int(m.group(1)), (int(m.group(2)), m.group(3)))
    return out, text

head, _ = resolves(sys.argv[1])
eager, etext = resolves(sys.argv[2])
if head is None or eager is None:
    print("check_fbsnap_mode_parity: FAIL (a leg wrote no log)"); sys.exit(1)
if "eager: engaged" not in etext:
    print("check_fbsnap_mode_parity: VACUOUS (eager never engaged)"); sys.exit(3)
if not any(sel for sel, _ in eager.values()):
    print("check_fbsnap_mode_parity: VACUOUS (the eager leg composed no kept game-render scene)")
    sys.exit(3)
both = sorted(set(head) & set(eager))
if not both:
    print("check_fbsnap_mode_parity: VACUOUS (no frame resolved by both legs)"); sys.exit(3)
bad = 0
for f in both:
    hs, hc = head[f]
    es, ec = eager[f]
    ok = hc == ec
    bad += not ok
    print(f"  want={f} headless game_sel={hs} clear={hc}  eager game_sel={es} clear={ec}  "
          f"{'ok' if ok else 'DIFFER'}")
if bad:
    print(f"check_fbsnap_mode_parity: FAIL ({bad} of {len(both)} resolved frames differ in clear word)")
    sys.exit(1)
print(f"check_fbsnap_mode_parity: PASS ({len(both)} resolved frames, same clear word in both modes)")
EOF
