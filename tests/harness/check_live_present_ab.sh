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
# differing pixels; the line says pictures=<count> and pair=<A>..<B>, the
# first 12 digits of a hash over each build's openpete and game module.
# Without --against both legs run B: the verdict is then about the row (it
# repeats, and it engages), and the line says pair=self:<B>.
#
# Eager legs (--render-fps 120 --vsync 0) run B alone and COMPARE NO
# PICTURE: each scene is extracted for an instant planned from the wall
# clock, so two runs of one build differ. A green eager line, which says
# pictures=0 (counts only), means: eager engaged, canonical and intermediate
# ring slots were presented (in half and in a quarter of the eager ticks at
# least), the ring audit (OPENPETE_PRESENT_TRACE) compared every canonical present and
# none drew less than its scene held, and no device call came from a thread
# that did not own the display. A wrong pixel under eager presentation passes.
# With fewer presents than that the row is VACUOUS; it is BUSY, neither passed
# nor failed, when other programs used a quarter of the machine's cores or
# more during the run and some canonical scene was presented. A seam or a
# short present is a FAIL on any machine.
#
# A leg counts when it is this row's own whole run, else the row is VACUOUS:
#   - the row's directory is deleted before the row, and each leg's files
#     name this invocation, the leg and the build it was started from, which
#     no one replaced during the run;
#   - the run ended at the row's frame limit with exit 0 (leg B with another
#     is a FAIL) and a closed log, and traced every present its census counts;
#   - the log names the row's game, the leg's own game module, the row's
#     movie, a level taken when one was asked for, and exactly the mods the
#     row names;
#   - each image lies in the leg's own directory, has the row's window size, or
#     its resized= one, and stands under the trace line of its own present; the images are
#     <count> presents in a row, and no file serves both legs.
# Before any row runs, the whole manifest is read: an unknown token or
# variable, a wrong value, a differs= that names no row above it, or a
# --filter name without a row ends the run with exit 1. So do an unknown
# argument, an OPENPETE_* knob in the environment, which both legs would
# inherit, and an --against that is the build under test itself.
#
# Engagement, on both legs, refused as VACUOUS and never PASS: the images
# asked for exist, no colour covers more than 95 % of one, two presents of
# one leg differ (a repeated image passes any comparison; the token `still`
# waives it for a picture that stands), and each token of <want> (an inline
# row owes arm= and shows=, an eager row staged or unstaged):
#   differs=ROW   every image differs from the one ROW, a row above it at the
#                 same VBLs and window size, wrote: the row's option reached
#                 the picture (leg A of ROW runs when --filter left ROW out)
#   arm=direct|ssaa|base|base-ssaa|psycross  the compose arm of every dumped present
#   shows=scene|vram-fb|psycross-ref         what every dumped present shows
#   wide          the live layout widens above 1 ([render-res] why=exit wf=)
#   resized=WxH   the images have that size, not --window's, and the swapchain
#                 was made again (OPENPETE_RESIZE_AT_VBL): the presents from
#                 the first VBL on are compared, those of the resize before it not
#   cache         every dumped present draws retained terrain sectors, as many
#                 in either leg
#   precompile    the boot precompile installed pipelines
#   frozen        every dumped present draws the freeze backdrop, and one was
#                 rendered
#   overlays      the stats, menu, toast and version blocks published glyphs
#   log=TEXT      a log line holds TEXT (_ for a space)
#   staged        a present ended in a stage image; unstaged: none did
# --mods A,B in a row runs copies of those mods, one set per leg, from
# tests/harness/live_present_mods.sh (made for these rows; none reads
# time) or else the in-tree mods/.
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
#   map_ssaa_key: The supersampled arm packs the key pass under the full-extent mapping, which equals the live one at a widen of 1 alone.
#   map_base_widen: The --resolution arms compose the base at a widen of 1.
#   scene_direct_widen: The direct arm draws the scene under the mapping of a widen of 1.
#   scene_direct_form: The direct arm draws the scene under the whole-image form of its own widen, which differs from the live one by rounding alone (12 pixels in the wide row) while no bar stands beside the picture.
#   scene_ssaa_widen: The supersampled arm draws the scene under the mapping of a widen of 1.
#   scene_ssaa_form: The supersampled arm draws the scene under the whole-image form of its own widen, which equals the live one while no bar stands beside the picture.
#   scene_base_window: The --resolution arm at one sample draws the scene under the window picture's mapping, which equals the base's own while no bar stands beside the picture.
#   scene_base_ssaa_window: The supersampled --resolution arm draws the scene under the window picture's mapping, which equals the base's own while no bar stands beside the picture.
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
#   scene_filter_psycross: The PsyCross arm leaves out the SCENE postfx point.
#   order_ssaa: The supersampled arm runs the SCENE postfx point after the mod HUD.
#   order_base: The --resolution arms run the SCENE postfx point after the mod HUD.
#   empty_direct: The direct arm draws nothing for an empty scene.
#   empty_ssaa: The supersampled arm draws nothing for an empty scene.
#   empty_base: The --resolution arms draw nothing for an empty scene.
#   history_composite: The COMPOSITE postfx point leaves the last-present image as the SCENE point wrote it.
#   postfx_no_depth: A filter reads its own input where the opaque depth belongs.
#   load_clears: The pass that resumes the window image clears it, which is valid use of the API: the filtered scene is lost under the HUD.
#   resize_layout_kept: The scene's mapping stays the first window size's.
#   resize_ssaa_kept: The supersampled target keeps the size of the first window.
# The faults of a barrier, a layout or an object's life are refused by the
# validation layer: tests/harness/check_vk_validation.sh lists them.
# The engagement tokens and the eager counts are proven on synthetic legs by
# tests/harness/test_live_present_judge.py. The faults of the eager leg are
# planted on Spyro 1 alone.
#
# Not claimed: the place of the mod HUD in the PsyCross arm, where no mod
# text is laid out, so nothing can show it; the --record, thumbnail and
# player-screenshot tail; the dev overlay; the presents while a resize settles;
# a held scene; and any image under eager presentation.
#
# Comparing vertex buffers between two runs: the sy field of the packed depth
# pre-pass vertices can differ between two runs of one build. rv_drain finds a
# triangle's drain record by the triangle's address, and the pre-pass packs
# before its present builds those records, so it matches against an earlier
# present's buffer and the result follows the heap layout. prepass.vert does
# not read that field and the pictures are equal: a difference there alone is
# not a finding.
#
# Verdict line per row:
#   [live-present] game=<g> row=<row> leg=<inline|eager> verdict=PASS pictures=... <figures> pair=... seconds=N
#   [live-present] game=<g> row=<row> leg=<inline|eager> verdict=FAIL|VACUOUS|BUSY cause=<word> reason=... pair=... seconds=N
#
# Usage:
#   tests/harness/check_live_present_ab.sh [--game SLUG] [--build-dir=DIR]
#       [--against=DIR] [--filter=ROW[,ROW...]] [--leg=inline|eager] [--out=DIR]
#       [--one-at-a-time]
# --one-at-a-time runs the two legs of an inline row one after the other: each
# leg's scenes follow from its input alone, so the verdict is the same, in
# half the memory and up to twice the time.
# DIR of --against is a build directory, or any directory holding that
# build's openpete, its spyro<N>-recomp.so files and its sdk/ (rows with
# mods compile them). A build older than the arm= field of the [pt-dump]
# line cannot show which arm drew, so its legs are VACUOUS.
# Exit 0 PASS, 1 FAIL, VACUOUS, a wrong manifest or argument or an --against
# without a binary, 64 not judged: SKIP (no xvfb-run, disc or build under
# test), or no row failed and one or more were BUSY.
set -u
cd "$(dirname "$0")/../.."

die() { echo "live-present: FAIL ($*)"; exit 1; }

# A knob of the caller's would reach both legs and change what a row shows.
for k in $(compgen -e | grep '^OPENPETE_'); do
    [[ -n "${!k}" ]] || continue
    case "$k" in
        OPENPETE_BIN|OPENPETE_DISC|OPENPETE_SANDBOX*|OPENPETE_CARD_DIR|OPENPETE_CARD_GUARD|\
        OPENPETE_BACKGROUND|OPENPETE_VIBRATION|OPENPETE_HARNESS_*|OPENPETE_TIMING_*) ;;
        *) die "$k is set in the environment; both legs would inherit it";;
    esac
done
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh
# shellcheck source=scripts/lib/live_leg.sh
source scripts/lib/live_leg.sh
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
# shellcheck source=tests/harness/live_present_mods.sh
source tests/harness/live_present_mods.sh

# Unattended launcher: every run this script starts is silenced.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0

AGAINST=""; FILTER=""; ONLY_LEG=""; OUT=""; IN_TURN=0; value_of=""
for a in "$@"; do
    if [[ -n "$value_of" ]]; then value_of=""; continue; fi
    case "$a" in
        --game) value_of=game;;
        --game=*|--help|-h) ;;
        --build-dir=?*) PG_BUILD_DIR="${a#--build-dir=}";;
        --against=?*)   AGAINST="${a#--against=}";;
        --filter=?*)    FILTER="${a#--filter=}";;
        --leg=inline|--leg=eager) ONLY_LEG="${a#--leg=}";;
        --out=?*)       OUT="${a#--out=}";;
        --one-at-a-time) IN_TURN=1;;
        *) die "argument '$a': see --help";;
    esac
done
[[ -z "${OPENPETE_BIN:-}" || -z "${PG_BUILD_DIR:-}" ]] || die "OPENPETE_BIN and --build-dir both name the build under test"
GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME"

MANIFEST="$(pg_corpus_manifest "$GAME" live-present-ab.manifest)"
pg_manifest "$MANIFEST" pipe
op_xvfb_prefix live-present 1600x1200
BIN_B="$PG_BIN"
BIN_A="$BIN_B"
[[ -x "$BIN_B" ]] || { echo "live-present: SKIP (no binary at $BIN_B)"; exit 64; }
if [[ -n "$AGAINST" ]]; then
    BIN_A="$(pg_tree_bin "$AGAINST" "$GAME")"
    [[ -x "$BIN_A" ]] || die "no binary at $BIN_A"
fi
[[ -f "$PG_DISC" ]] || { echo "live-present: SKIP (no disc at $PG_DISC)"; exit 64; }

# No build may replace a binary between its hash and the last row.
op_build_read_lock "$BIN_B" live-present || die "cannot hold the build directory of $BIN_B"
op_build_read_lock "$BIN_A" live-present || die "cannot hold the build directory of $BIN_A"

# Print the game module beside a binary, or nothing for a build without one.
module_of() { local m; m="$(dirname "$1")/spyro${GAME#spyro-}-recomp.so"; [[ ! -e "$m" ]] || echo "$m"; }
# Print the identity of a build: a hash over its binary and its game module.
build_of() { sha256sum "$1" ${2:+"$2"} | cut -d' ' -f1 | sha256sum | cut -c1-12; }
# Print what a replaced file changes.
stamp_of() { stat -Lc '%d:%i:%s:%.9Y' "$1" ${2:+"$2"}; }
MODULE_A="$(module_of "$BIN_A")"; MODULE_B="$(module_of "$BIN_B")"
STAMP_A="$(stamp_of "$BIN_A" "$MODULE_A")"; STAMP_B="$(stamp_of "$BIN_B" "$MODULE_B")"
BUILD_A="$(build_of "$BIN_A" "$MODULE_A")"; BUILD_B="$(build_of "$BIN_B" "$MODULE_B")"
PAIR="$BUILD_A..$BUILD_B"
[[ -n "$AGAINST" ]] || PAIR="self:$BUILD_B"
[[ -z "$AGAINST" || "$BUILD_A" != "$BUILD_B" ]] ||
    die "$BIN_A and $BIN_B are one build ($BUILD_B); leave --against out to compare a build with itself"

# The last line names the rows a differs= token needs and --filter left out.
plan="$(python3 tests/harness/live_present_judge.py manifest --filter="$FILTER" --leg="$ONLY_LEG" \
        --bin "$BIN_A" --bin "$BIN_B" "$MANIFEST")" || { echo "$plan"; die "$MANIFEST or the selection is wrong"; }
REFS="$(sed -n 's/^refs=//p' <<<"$plan")"

[[ -n "$OUT" ]] || OUT="${PG_BUILD_DIR:-build/linux-release}/live-present/$GAME"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)" || die "no output directory"
exec {out_lock}>"$OUT/.lock"
flock -n "$out_lock" || die "another run writes to $OUT"
RUN="$$-$(date +%s%N)"

# Copy the mods a row names into DIR and point ROW_MODS at them.
row_mods() {  # dir
    local m
    ROW_MODS=()
    [[ -n "$MODS" ]] || return 0
    rm -rf "${1:?}"; mkdir -p "$1"
    for m in ${MODS//,/ }; do
        lp_write_mod "$m" "$1" || cp -r "mods/$m" "$1/" || return 1
        rm -rf "${1:?}/${m:?}/.build"   # a module another build compiled
    done
    ROW_MODS=(--mods-dir "$1" --mods "$MODS")
}

# Set CPU_USED, CPU_ALL and CPU_OWN: the ticks the machine spent working and in
# all, and those of the programs this shell has waited for.
cpu_read() {
    local -a c; local i
    read -ra c </proc/stat
    CPU_ALL=0; for ((i = 1; i <= 8; i++)); do CPU_ALL=$((CPU_ALL + ${c[i]:-0})); done
    CPU_USED=$((CPU_ALL - c[4] - c[5]))
    read -ra c </proc/$$/stat
    CPU_OWN=$((c[15] + c[16]))
}

# One leg of the row in hand (ROW_ENV, ROW_ARGS, MODS, FIRST, COUNT, LIMIT).
# DIR/leg, written after the run, says which run, leg and build DIR holds.
leg() {  # dir A|B inline|eager
    local dir="$1" kind="$3" e; local LEG_BIN="$BIN_B" build="$BUILD_B" module="$MODULE_B" stamp="$STAMP_B"
    if [[ "$2" == A ]]; then LEG_BIN="$BIN_A" build="$BUILD_A" module="$MODULE_A" stamp="$STAMP_A"; fi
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
    cpu_read; local used=$CPU_USED all=$CPU_ALL own=$CPU_OWN others=0
    op_leg "$dir" live "${env[@]}" -- --renderer vk --lod original --no-card "${pace[@]}" \
        --perf-stats off --osd off --frame-limit "$LIMIT" "${ROW_ARGS[@]}" "${ROW_MODS[@]}" || return 1
    [[ "$(stamp_of "$LEG_BIN" "$module")" == "$stamp" ]] || build="replaced during the run"
    cpu_read
    # An inline leg can run beside its twin in a shell of its own, and needs no share.
    [[ "$kind" == inline ]] || others=$((100 * (CPU_USED - used - CPU_OWN + own) / (CPU_ALL - all + 1)))
    printf '%s\n' "run=$RUN" "leg=$2" "build=$build" "others=$others" >"$dir/leg"
}

# Make the row's directory anew, holding its order alone.
row_open() {
    rm -rf "${OUT:?}/${row:?}"
    [[ ! -e "$OUT/$row" ]] || return 1
    mkdir -p "$OUT/$row" &&
        printf '%s\n' "run=$RUN" "game=$GAME" "row=$row" "kind=$kind" "first=$FIRST" "count=$COUNT" "limit=$LIMIT" \
            "want=$want" "launch=$launch" "a_build=$BUILD_A" "a_module=$MODULE_A" \
            "b_build=$BUILD_B" "b_module=$MODULE_B" >"$OUT/$row/row"
}

rows=0; failed=0; busy=0; pictured=0; counted=0
while IFS='|' read -r row kind FIRST COUNT LIMIT want launch || [[ -n "$row" ]]; do
    row="${row//[[:space:]]/}"; kind="${kind//[[:space:]]/}"
    [[ -z "$row" || "${row:0:1}" == "#" ]] && continue
    judged=1
    [[ -n "$FILTER" && ",$FILTER," != *",$row,"* ]] && judged=0
    [[ -n "$ONLY_LEG" && "$kind" != "$ONLY_LEG" ]] && judged=0
    (( judged )) || [[ ",$REFS," == *",$row,"* ]] || continue
    FIRST="${FIRST//[[:space:]]/}"; COUNT="${COUNT//[[:space:]]/}"; LIMIT="${LIMIT//[[:space:]]/}"
    pg_split_launch "${launch:-}"
    MODS=""
    for ((i = 0; i < ${#ROW_ARGS[@]}; i++)); do
        [[ "${ROW_ARGS[i]}" == --mods ]] || continue
        MODS="${ROW_ARGS[i + 1]}"
        ROW_ARGS=("${ROW_ARGS[@]:0:i}" "${ROW_ARGS[@]:i + 2}")
        break
    done
    t0=$SECONDS; started=1
    row_open || die "$OUT/$row cannot be emptied"
    if (( ! judged )); then
        # Leg A alone, for the rows whose differs= token names this one.
        leg "$OUT/$row/a" A inline || true
        echo "[live-present] game=$GAME reference=$row seconds=$((SECONDS - t0))"
        continue
    fi
    rows=$((rows + 1))
    if [[ "$kind" == inline ]]; then
        # The row a differs= token names.
        ref=(); r="$(sed -nE 's/.*differs=([^ ]+).*/\1/p' <<<"$want")"
        [[ -n "$r" ]] && ref=(--ref "$OUT/$r/a" --ref-row "$OUT/$r/row")
        if (( IN_TURN )); then
            leg "$OUT/$row/a" A inline || started=0
            leg "$OUT/$row/b" B inline || started=0
        else   # two game processes at once, one per build
            leg "$OUT/$row/a" A inline & leg_a=$!
            leg "$OUT/$row/b" B inline & leg_b=$!
            wait "$leg_a" || started=0
            wait "$leg_b" || started=0
        fi
        verdict="$(python3 tests/harness/live_present_judge.py inline --row "$OUT/$row/row" \
                   "${ref[@]}" "$OUT/$row/a" "$OUT/$row/b")"; rc=$?
        pictured=$((pictured + 1))
    else
        leg "$OUT/$row/b" B eager || started=0
        verdict="$(python3 tests/harness/live_present_judge.py eager --row "$OUT/$row/row" "$OUT/$row/b")"; rc=$?
        counted=$((counted + 1))
    fi
    if (( ! started )); then verdict="verdict=VACUOUS cause=setup reason=a leg did not start"; rc=3; fi
    case "$rc $verdict" in
        "0 verdict=PASS "*) ;;
        "75 verdict=BUSY "*) busy=$((busy + 1));;
        *) failed=$((failed + 1));;
    esac
    echo "[live-present] game=$GAME row=$row leg=$kind ${verdict:-verdict=FAIL cause=judge reason=the judge printed nothing} pair=$PAIR seconds=$((SECONDS - t0))"
done <"$MANIFEST"

against="the build itself: the inline rows repeat, no second build was judged"
[[ -n "$AGAINST" ]] && against="$BIN_A ($BUILD_A)"
echo "[live-present] game=$GAME rows=$rows failed=$failed busy=$busy; $pictured inline row(s) compare pictures," \
     "$counted eager row(s) compare counts and no picture; build=$BIN_B ($BUILD_B) against=$against"
(( rows )) || die "$MANIFEST has no selected rows"
(( failed )) && exit 1
(( busy )) && { echo "live-present: NOT JUDGED ($busy eager row(s) on a busy machine; run them again)"; exit 64; }
exit 0
