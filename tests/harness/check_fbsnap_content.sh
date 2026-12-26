#!/usr/bin/env bash
# check_fbsnap_content.sh - the picture a game copies out of its framebuffer
# holds the scene alone: no mod HUD, no SCENE or COMPOSITE postfx.
#
# The present that draws the copy adds the mod HUD and runs the postfx chains
# over the whole picture, so a copy that already held them would show them
# twice. Spyro 3's pause Options page copies a 256x128 window of the frozen
# frame to scratch VRAM and re-displays it every tick at its source position.
# The run boots Seashell Shore headless, opens Options from the pause menu
# (window copy 1), backs out, unpauses, warps to Molten Crater through
# OPENPETE_LEVELWARP_TEST and opens Options again (window copy 2).
#
# Two legs run the same movie: clean, without mods, and mod, with a fixture
# written under OUT that inverts the picture (255 - c in every channel, a pass
# that a second application undoes) at the COMPOSITE point, and draws a
# large text over the window's rect until present context tick TEXT_UNTIL, so
# the text is on screen when the second window is copied (tick 6149) and gone
# at the capture (about tick 6727: the context counts host ticks, which lag the
# movie's VBL key by the level loads).
#
# PASS: every pixel of the mod leg's capture is 255 - c of the clean leg's.
# FAIL otherwise, with the differing pixels counted inside the window's screen
# rect and outside it. VACUOUS (exit 3) when a leg took fewer than 2 copies or
# drew no window, the clean capture is flat inside the window, or the mod leg
# never armed its pass or drew no text.
#
#   tests/harness/check_fbsnap_content.sh [--build-dir=DIR] [--out=DIR]
#
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (no Spyro 3 binary or disc, no PIL
# or numpy). Two game processes run at once (about 70 s).
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
export OPENPETE_VIBRATION=0

BUILD="build/linux-release" OUT=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD="${a#--build-dir=}";;
        --out=*)       OUT="${a#--out=}";;
        *) echo "check_fbsnap_content: unknown argument $a" >&2; exit 64;;
    esac
done
python3 -c "import PIL, numpy" 2>/dev/null || { echo "check_fbsnap_content: SKIP (no PIL or numpy)"; exit 64; }
PG_BUILD_DIR="$BUILD" pg_resolve spyro-3 >/dev/null 2>&1 || true
if [[ ! -x "${PG_BIN:-}" || ! -f "${PG_DISC:-}" ]]; then
    echo "check_fbsnap_content: SKIP (Spyro 3 binary or disc missing)"; exit 64
fi
[[ -n "$OUT" ]] || OUT="$BUILD/fbsnap-content"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
rm -f "${OUT:?}/movie.bk2" "${OUT:?}"/*.log "${OUT:?}"/*.png
rm -rf "${OUT:?}/mods"

# The fixture. --screenshot-overlays below loads the glyph font the text draws with.
SHOT=7300
LIMIT=7400
TEXT_UNTIL=6400
FX="$OUT/mods/snap-content"
mkdir -p "$FX/src" "$FX/shaders"
echo snap-content > "$OUT/mods/enabled.txt"
cat > "$FX/mod.toml" <<EOF
[mod]
id      = "snap-content"
name    = "Copied Picture Content"
version = "0.1.0"
game    = "spyro-3"
api     = 1
state    = "none"
runahead = "pure"
sim_mutative = false
EOF
cat > "$FX/shaders/invert.frag" <<'EOF'
#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_POSTFX_STAGE_FRAGMENT 1
#include "openpete_shader_api.glsl"
void main() { op_color = vec4(vec3(1.0) - texture(op_prev_pass, op_uv).rgb, 1.0); }
EOF
cat > "$FX/src/snap_content.c" <<EOF
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api;
/** @brief Draw the text over the copied window's screen rect on presents before tick $TEXT_UNTIL. */
static void on_present(const openpete_present_ctx_t* ctx) {
    if (ctx->tick < ${TEXT_UNTIL}u) g_api->draw_text(0.45f, 0.30f, 0.20f, 0xFFFFFFu, "HUD");
}
/** @brief Arm the inverting COMPOSITE pass and the text. */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api;
    const int fs = api->shader_register(self, "shaders/invert.frag");
    const int fx = fs < 0 ? -1 : api->postfx_register(self, fs, OP_POSTFX_COMPOSITE, 0);
    if (fx < 0 || api->postfx_enable(self, fx, 1) != 0) return 0;
    api->log(self, OP_MOD_LOG_INFO, "snap-content: armed");
    return api->register_present_hook(self, on_present);
}
EOF

# Pause (Start), Down twice and Cross select Options; Triangle backs out and
# Start unpauses (the movie of check_fbsnap_resolve.sh).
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
[[ -f "$OUT/movie.bk2" ]] || { echo "check_fbsnap_content: FAIL (no movie)"; exit 1; }

# leg TAG [ARGS...]: one headless run of the movie; log and capture under OUT.
leg() {
    local tag="$1"; shift
    op_mem_run env OPENPETE_FBSNAP_CENSUS=1 OPENPETE_LEVELWARP_TEST=3300:molten_crater \
        timeout -k 10 600 "$PG_BIN" --game spyro-3 --headless --no-config --disc "$PG_DISC" \
        ${PG_RUN_ARGS[@]+"${PG_RUN_ARGS[@]}"} --no-card --mute 1 --input-lock --vibration 0 \
        --renderer vk --aspect 4:3 --lod original --bk2 "$OUT/movie.bk2" \
        --skip-to-level seashell_shore --screenshot-native-only --screenshot-overlays --perf-stats off \
        --screenshot-on-frame "$SHOT" --screenshot-output "$OUT/$tag-{n}.png" \
        --frame-limit "$LIMIT" "$@" >"$OUT/$tag.log" 2>&1
}
leg clean &
leg mod --mods-dir "$OUT/mods" &
wait

python3 - "$OUT" "$SHOT" <<'EOF'
import re, sys
import numpy as np
from PIL import Image
out, shot = sys.argv[1], sys.argv[2]
T = "check_fbsnap_content"
why, logs = [], {t: open(f"{out}/{t}.log", errors="replace").read() for t in ("clean", "mod")}
for t, log in logs.items():
    taken = max([int(m) for m in re.findall(r"\[fbsnap\] f=\d+ taken=(\d+)", log)] or [0])
    if taken < 2:
        why.append(f"{t} took {taken} window copies")
    if not re.search(r"\[fbsnap\] present vbl=\S+ .*rect=128\.00,65\.00\.\.384\.00,193\.00", log):
        why.append(f"{t} capture drew no window")
if "snap-content: armed" not in logs["mod"]:
    why.append("the mod leg armed no pass")
if "draw service live" not in logs["mod"]:
    why.append("the mod leg drew no text")
try:
    c, m = (np.asarray(Image.open(f"{out}/{t}-{shot}-vk.png").convert("RGB")).astype(int) for t in ("clean", "mod"))
except OSError as e:
    print(f"{T}: FAIL (capture missing or unreadable: {e})"); sys.exit(1)
if c.shape != m.shape:
    print(f"{T}: FAIL (capture sizes {c.shape} and {m.shape})"); sys.exit(1)
# The window's source rect (VRAM 128,65 256x128) in capture pixels: the
# capture spans the 512x216 draw area whose clip starts at VRAM row 12.
h, w = c.shape[:2]
win = np.zeros((h, w), bool)
win[(65 - 12) * h // 216:(193 - 12) * h // 216, 128 * w // 512:384 * w // 512] = True
if len(np.unique(c[win], axis=0)) < 16:
    why.append("the clean capture is flat inside the window")
bad = (m != 255 - c).any(axis=2)
print(f"{T}: capture {w}x{h}, pixels off the effect applied once: "
      f"inside the window {int(bad[win].sum())} of {int(win.sum())}, outside {int(bad[~win].sum())}")
if why:
    print(f"{T}: VACUOUS (" + "; ".join(why) + ")"); sys.exit(3)
if bad.any():
    print(f"{T}: FAIL (the copied picture does not hold the scene alone)"); sys.exit(1)
print(f"{T}: PASS"); sys.exit(0)
EOF
