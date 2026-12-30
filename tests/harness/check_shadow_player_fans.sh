#!/usr/bin/env bash
# check_shadow_player_fans.sh - every player shadow of a scene is drawn from
# its own fan.
#
# A mod that draws more avatars feeds one shadow fan per avatar into a scene,
# and the footprint decal reads each fan's points and ground height from the
# scene's list by the index its hull triangles carry. A decal that reads
# another fan's block draws nothing under the avatar.
#
# Scene: the spyro-coop mod with four idle dragons in Artisans, one of them on
# a wall beside the others, at the tick present TICK and at the intermediate
# present TICK + 1 (alpha 0.5). Three runs: the player shadows under
# --shadow-quality classic and high, and none (OPENPETE_SHADOW_PLAYER=0), each
# with OPENPETE_SHADOW_PLAYER_TRACE=1.
#
# Per quality and present (shadow_player_fans.py), from the fans the trace
# lists, against the run without shadows:
#   - exactly FANS fans were fed, at indices 0 to FANS - 1 (else VACUOUS);
#   - in each fan's box on the screen the two captures differ in at least a
#     tenth of the box's pixels;
#   - no pixel farther than MARGIN from every box differs.
# The pictures of the two qualities differ, else high drew classic: VACUOUS.
#
# The mod is not in-tree. Name its source dir with SPYRO_COOP_DIR (the dir
# holding mod.toml); the harness copies it to a scratch mods root and writes
# the players setting there.
#
# Usage: tests/harness/check_shadow_player_fans.sh [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL or VACUOUS, 64 SKIP (binary, disc, mod, python3 or
# Pillow missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        *) echo "usage: $0 [--build-dir=DIR]" >&2; exit 64;;
    esac
done
pg_resolve spyro-1

FANS=4 TICK=1759 MARGIN=8
COOP="${SPYRO_COOP_DIR:-}"
[[ -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "shadow-player-fans: SKIP (binary or disc missing)"; exit 64; }
[[ -n "$COOP" && -f "$COOP/mod.toml" ]] ||
    { echo "shadow-player-fans: SKIP (SPYRO_COOP_DIR must name the spyro-coop mod dir; got '$COOP')"; exit 64; }
python3 -c 'import PIL' 2>/dev/null || { echo "shadow-player-fans: SKIP (python3 or Pillow missing)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/shadow-player-fans"
rm -rf "${OUT:?}"
mkdir -p "$OUT/mods"
cp -r "$COOP" "$OUT/mods/spyro-coop"
rm -rf "${OUT:?}/mods/spyro-coop/.build"
mkdir -p "$OUT/mods/spyro-coop/data"

# $1: the leg's name; $2: 1 with the player shadows, 0 without; $3: the shadow quality.
run_leg() {
    # The mod rewrites its settings, so each run starts from the same ones.
    printf 'players = %s\nrespawn = modern\nsplit = vertical\nextra_controls = controller\ndraw_p2 = 1\n' \
        "$FANS" >"$OUT/mods/spyro-coop/data/settings.txt"
    local -a PG_CAPTURE_ENV=(OPENPETE_SHADOW_PLAYER="$2" OPENPETE_SHADOW_PLAYER_TRACE=1
                             OPENPETE_INTERMEDIATE_ALPHA=0.5)
    local PG_CAPTURE_TIMEOUT=600
    pg_capture "$OUT/$1.log" "$OUT/$1-$TICK-vk.png,$OUT/$1-$((TICK + 1))-vk.png" -- \
        --renderer vk --mute 1 --render-fps 60 --aspect 4:3 --lod original --shadow-quality "$3" \
        --mods-dir "$OUT/mods" --mods spyro-coop --skip-to-level artisans \
        --screenshot-native-only --screenshot-on-frame "$TICK" \
        --screenshot-intermediate-on-frame "$((TICK + 1))" \
        --screenshot-output "$OUT/$1-{n}.png" --frame-limit "$((TICK + 3))"
}
run_leg classic 1 classic && run_leg high 1 high && run_leg none 0 classic ||
    { echo "shadow-player-fans: FAIL (capture incomplete; see $OUT)"; exit 1; }

fail=0
for quality in classic high; do
    echo "shadow-player-fans: $quality"
    for vbl in "$TICK" "$((TICK + 1))"; do
        python3 tests/harness/shadow_player_fans.py "$OUT/$quality.log" "$vbl" "$FANS" "$MARGIN" \
            "$OUT/$quality-$vbl-vk.png" "$OUT/none-$vbl-vk.png" || fail=1
    done
done
for vbl in "$TICK" "$((TICK + 1))"; do
    if cmp -s "$OUT/classic-$vbl-vk.png" "$OUT/high-$vbl-vk.png"; then
        echo "shadow-player-fans: VACUOUS (classic and high are one picture at $vbl)"; fail=1
    fi
done
exit $fail
