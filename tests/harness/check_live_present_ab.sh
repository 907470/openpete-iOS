#!/usr/bin/env bash
# check_live_present_ab.sh - the live present draws the same images in two
# builds, and eager presentation keeps its ownership rules.
#
# The presentation golden and the oracle run headless, so neither reaches
# the live present driver (native_render.c render_frame_common), the arms of
# its compose or the present thread. This harness drives them in a window
# on a private Xvfb display.
#
# Input: games/<slug>/corpus/live-present-ab.manifest, rows
#   <row> | inline | <first VBL> | <count> | <frame limit> | <want> | <launch tokens>
#   <row> | eager  | -           | -       | <frame limit> | <want> | <launch tokens>
# The first VBL counts from boot; the frame limit is the feed key, which runs
# 573 VBLs ahead of it on Spyro 2 and 3.
# Launch tokens follow the presentation corpus convention (KEY=VALUE with an
# upper-case key is an environment entry).
#
# Inline legs (--render-fps 0, every present composes the tick's own scene
# on the host loop). Two builds, A (--against DIR) and B (--build-dir), run
# the row at once; each writes the window image of the first <count> presents
# from the first VBL on (OPENPETE_PT_DUMP). PASS: both legs presented the
# same scenes at the same VBLs and every pair of images is equal, 0
# differing pixels. Without --against both legs run B: the verdict is then
# about the row (it repeats, and it engages), and the last line says so.
#
# Eager legs (--render-fps 120 --vsync 0) run B alone and compare no image:
# each scene is extracted for an instant planned from the wall clock, so two
# runs of one build differ. PASS: eager engaged, canonical and intermediate
# ring slots were presented, the ring audit (OPENPETE_PRESENT_TRACE)
# compared presents and none drew less than its scene held, and no device
# call came from a thread that did not own the display.
#
# Engagement, on both legs, refused as VACUOUS and never PASS: the images
# asked for exist, the first is not one flat colour, two presents of one leg
# differ (a repeated image passes any comparison; the token `still` waives
# it for a picture that stands), and each token of <want>:
#   differs=ROW   every image differs from the one ROW, run before it at the
#                 same VBLs and window size, wrote: the row's option reached
#                 the picture ("unchecked" when --filter left ROW out)
#   arm=direct|ssaa|base|base-ssaa|psycross  the compose arm of every dumped present
#   shows=scene|vram-fb|psycross-ref         what every dumped present shows
#   wide          the live layout widens above 1 ([render-res] why=exit wf=)
#   cache         every dumped present draws retained terrain sectors
#   precompile    the boot precompile installed pipelines
#   frozen        every dumped present draws the freeze backdrop, and one was
#                 rendered
#   overlays      the stats, menu, toast and version blocks published glyphs
#   log=TEXT      a log line holds TEXT (_ for a space)
#   staged        a present ended in a stage image; unstaged: none did
# --mods A,B in a row runs copies of those mods, one set per leg, from
# tests/harness/live_present_mods.sh (filters made for these rows, which
# read neither time nor the last present) or else the in-tree mods/.
# Overlay rows hold the stats readout at a fixed rate (OPENPETE_FPS_HOLD)
# and give both builds one version text (OPENPETE_VERSION_LINE_DEMO).
#
# What proves a claim is a planted fault: a patch under
# tests/harness/live_present_faults/ that breaks one arm, path or rule and
# names the row that must refuse it. tests/harness/live_present_faults.py
# plants each into a binary of its own and runs its rows:
#   arm_direct_key_extent: The direct arm gives the key pass half the window width.
#   arm_ssaa_key_extent: The supersampled arm gives the key pass the window extent, not its target's.
#   arm_ssaa_off: The supersampled arm is never chosen, so its row composes directly.
#   arm_base_key_extent: The --resolution arm at one sample gives the key pass half the base's width.
#   arm_base_ssaa_key_extent: The supersampled --resolution arm gives the key pass the base's extent, not its target's.
#   arm_psycross_panel: The PsyCross arm draws its picture through the native panel.
#   map_wide_key: The direct arm packs the key pass under the full-extent mapping, which equals the live one at a widen of 1 alone.
#   cache_map: The retained terrain's own copy of the screen mapping is one line off.
#   cache_unselected: The live present selects no retained terrain state.
#   precompile_wrong_slot: The boot precompile builds the pixelation pass into the dither pass's slot.
#   precompile_off: The precompile never runs.
#   overlay_perf_missing: The live chrome leaves out the stats block.
#   overlay_version_missing: The live chrome leaves out the version block.
#   overlay_osd_missing: The live chrome leaves out the toast block.
#   overlay_menu_missing: The live chrome leaves out the settings menu block.
#   mods_scene_after_hud: The direct arm runs the SCENE postfx point after the mod HUD.
#   mods_no_composite: The live present leaves out the COMPOSITE postfx point.
#   mods_no_hud: The direct arm leaves out the mod HUD.
#   prelude_no_upload: The live present records no VRAM upload.
#   prelude_no_prepass: The live present records no depth pre-pass.
#   repeat_clock: The direct arm gives the key pass a width taken from the clock, so the build does not repeat itself.
#   eager_no_slot: No finished scene moves into a ring slot.
#   eager_short_scene: A ring slot composes half of its scene.
#   eager_no_stage: The present thread never renders into a stage image.
#   eager_stage_always: OPENPETE_PT_STAGED=0 no longer selects the unstaged path.
#   eager_no_claim: The present thread uses the display without claiming it.
#   filter_window_nearest: A filter reads the window image through the nearest sampler.
#   filter_target_linear: A second filter pass reads the first one's target through the linear sampler.
#   filter_rect_term: The width term of op_scene_rect holds the widened picture, not its 4:3 part.
#   backdrop_span: The freeze backdrop is sampled over the span of a widen of 1.
# The engagement tokens and the eager counts are proven on synthetic legs by
# tests/harness/test_live_present_judge.py. The faults of the eager leg are
# planted on Spyro 1 alone.
#
# Not claimed: the --record, thumbnail and player-screenshot tail, the dev
# overlay, a resize, and any image under eager presentation.
#
# Verdict line per row:
#   [live-present] game=<g> row=<row> leg=<inline|eager> verdict=... <figures>
#
# Usage:
#   tests/harness/check_live_present_ab.sh [--game SLUG] [--build-dir=DIR]
#       [--against=DIR] [--filter=ROW[,ROW...]] [--leg=inline|eager] [--out=DIR]
# DIR of --against is a build directory, or any directory holding that
# build's openpete, its spyro<N>-recomp.so files and its sdk/ (rows with
# mods compile them). A build older than the arm= field of the [pt-dump]
# line cannot show which arm drew, so its legs are VACUOUS.
# Exit 0 PASS, 1 FAIL, VACUOUS or a missing manifest, 64 SKIP (no xvfb-run,
# binary, disc or movie).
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
# shellcheck source=tests/harness/live_present_mods.sh
source tests/harness/live_present_mods.sh

# Unattended launcher: every run this script starts is silenced.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0

AGAINST=""; FILTER=""; ONLY_LEG=""; OUT=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --against=*)   AGAINST="${a#--against=}";;
        --filter=*)    FILTER="${a#--filter=}";;
        --leg=*)       ONLY_LEG="${a#--leg=}";;
        --out=*)       OUT="${a#--out=}";;
    esac
done
GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME"

MANIFEST="$(pg_corpus_manifest "$GAME" live-present-ab.manifest)"
pg_manifest "$MANIFEST" pipe
op_xvfb_prefix live-present 1600x1200
BIN_B="$PG_BIN"
BIN_A="$BIN_B"
[[ -n "$AGAINST" ]] && BIN_A="$(pg_tree_bin "$AGAINST" "$GAME")"
for bin in "$BIN_A" "$BIN_B"; do
    [[ -x "$bin" ]] || { echo "live-present: SKIP (no binary at $bin)"; exit 64; }
done
[[ -f "$PG_DISC" ]] || { echo "live-present: SKIP (no disc at $PG_DISC)"; exit 64; }
[[ -n "$OUT" ]] || OUT="${PG_BUILD_DIR:-build/linux-release}/live-present/$GAME"
mkdir -p "$OUT"

# Copy the mods a row names into DIR and point ROW_MODS at them.
row_mods() {  # dir
    local m
    ROW_MODS=()
    [[ -n "$MODS" ]] || return 0
    rm -rf "${1:?}"; mkdir -p "$1"
    for m in ${MODS//,/ }; do
        lp_write_mod "$m" "$1" || cp -r "mods/$m" "$1/" || return 1
    done
    ROW_MODS=(--mods-dir "$1" --mods "$MODS")
}

# One leg of the row in hand (ROW_ENV, ROW_ARGS, MODS, FIRST, COUNT, LIMIT).
leg() {  # dir binary inline|eager
    local dir="$1" kind="$3" e; local LEG_BIN="$2"
    local -a ROW_MODS
    row_mods "$dir-mods" || return 1
    local -a env=(--env OPENPETE_PRESENT_TRACE=1 --env OPENPETE_TEXT_GLYPH_CENSUS=1) pace=(--render-fps 0)
    for e in "${ROW_ENV[@]}"; do env+=(--env "$e"); done
    if [[ "$kind" == inline ]]; then
        env+=(--env "OPENPETE_PT_DUMP=$FIRST" --env "OPENPETE_PT_DUMP_COUNT=$COUNT"
              --env "OPENPETE_PT_DUMP_PATH=$dir")
    else
        pace=(--render-fps 120 --vsync 0)
    fi
    op_leg "$dir" live "${env[@]}" -- --renderer vk --lod original --no-card "${pace[@]}" \
        --perf-stats off --osd off --frame-limit "$LIMIT" "${ROW_ARGS[@]}" "${ROW_MODS[@]}"
}

rows=0; failed=0; ran=","
while IFS='|' read -r row kind FIRST COUNT LIMIT want launch; do
    row="${row//[[:space:]]/}"; kind="${kind//[[:space:]]/}"
    [[ -z "$row" || "${row:0:1}" == "#" ]] && continue
    [[ -n "$FILTER" && ",$FILTER," != *",$row,"* ]] && continue
    [[ -n "$ONLY_LEG" && "$kind" != "$ONLY_LEG" ]] && continue
    FIRST="${FIRST//[[:space:]]/}"; COUNT="${COUNT//[[:space:]]/}"; LIMIT="${LIMIT//[[:space:]]/}"
    rows=$((rows + 1))
    pg_split_launch "${launch:-}"
    MODS=""
    for ((i = 0; i < ${#ROW_ARGS[@]}; i++)); do
        [[ "${ROW_ARGS[i]}" == --mods ]] || continue
        MODS="${ROW_ARGS[i + 1]}"
        ROW_ARGS=("${ROW_ARGS[@]:0:i}" "${ROW_ARGS[@]:i + 2}")
        break
    done
    # The row a differs= token names, when this invocation ran it.
    ref=(); r="$(sed -nE 's/.*differs=([^ ]+).*/\1/p' <<<"$want")"
    [[ -n "$r" && "$ran" == *",$r,"* ]] && ref=(--ref "$OUT/$r/a")
    t0=$SECONDS
    if [[ "$kind" == inline ]]; then
        # Two game processes at once, one per build.
        leg "$OUT/$row/a" "$BIN_A" inline &
        leg "$OUT/$row/b" "$BIN_B" inline &
        wait
        verdict="$(python3 tests/harness/live_present_judge.py inline --count "$COUNT" --want "$want" \
                   "${ref[@]}" "$OUT/$row/a" "$OUT/$row/b")"
    else
        leg "$OUT/$row/b" "$BIN_B" eager
        verdict="$(python3 tests/harness/live_present_judge.py eager --want "$want" "$OUT/$row/b")"
    fi
    rc=$?
    ran+="$row,"
    [[ $rc -eq 0 ]] || failed=$((failed + 1))
    echo "[live-present] game=$GAME row=$row leg=$kind ${verdict:-verdict=FAIL reason=the judge printed nothing} seconds=$((SECONDS - t0))"
done <"$MANIFEST"

echo "[live-present] game=$GAME rows=$rows failed=$failed against=${AGAINST:-the build itself: the inline rows repeat, no second build was judged}"
if (( rows == 0 )); then
    echo "live-present: FAIL ($MANIFEST has no selected rows)"; exit 1
fi
(( failed )) && exit 1
exit 0
